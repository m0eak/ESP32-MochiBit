#include "mochi_esp_common/mochi_app_main.hpp"

#include "core/app.hpp"
#include "mochi_esp_common/board_contract.hpp"
#include "mochi_esp_common/ota_updater.hpp"
#include "mochi_esp_common/wifi_portal.hpp"

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <atomic>

namespace tama::esp32 {

namespace {

constexpr const char* TAG = "mochi_main";

void rollback_if_pending_verify() {
    if (ota_boot_state() == OtaBootState::PendingVerify) {
        ESP_LOGE(TAG, "Init failed on pending-verify OTA image; rolling back immediately!");
        const esp_err_t err = esp_ota_mark_app_invalid_rollback_and_reboot();
        ESP_LOGE(TAG, "esp_ota_mark_app_invalid_rollback_and_reboot returned %s", esp_err_to_name(err));
    }
}

enum class VerifyState : uint8_t {
    Pending,
    Confirming,
    Confirmed,
    RollingBack,
};

} // namespace

void run_mochi_app_main(BoardPlatform& platform, const char* board_id, uint16_t chip_id) {
    constexpr int64_t ROLLBACK_DEADLINE_US = 10000000LL;
    constexpr int64_t CONFIRM_CUTOFF_US = ROLLBACK_DEADLINE_US - 500000LL;  // 9.5s cutoff leaves 500ms margin for otadata write
    const OtaBootState boot_ota = init_ota_boot_state();
    // Only arm rollback/confirm when running partition matches boot partition AND is explicitly PENDING_VERIFY.
    // On OtaBootState::Unknown, stay fail-closed read-only consistently across App, LittleFS, NVS, OTA, and Portal!
    const bool pending_verify = (boot_ota == OtaBootState::PendingVerify);
    const bool read_only_boot = (boot_ota != OtaBootState::Normal);
    if (boot_ota == OtaBootState::Unknown) {
        ESP_LOGW(TAG, "OTA boot state unknown or mismatched; staying fail-closed read-only without touching otadata");
    }
    const int64_t boot_time_us = esp_timer_get_time();

    // Atomic state machine ensures esp_ota_mark_app_valid_cancel_rollback() and
    // esp_ota_mark_app_invalid_rollback_and_reboot() can NEVER run concurrently.
    static std::atomic<VerifyState> verify_state{VerifyState::Confirmed};
    verify_state.store(pending_verify ? VerifyState::Pending : VerifyState::Confirmed);

    auto trigger_rollback_once = [&](const char* reason) -> bool {
        VerifyState exp = VerifyState::Pending;
        if (verify_state.compare_exchange_strong(exp, VerifyState::RollingBack)) {
            ESP_LOGE(TAG, "%s", reason);
            rollback_if_pending_verify();
            return true;
        }
        return exp == VerifyState::RollingBack;
    };

    // Independent esp_timer rollback watchdog armed BEFORE platform.init() so hangs in
    // platform.init(), app.init(), mutex wait, NVS save, or OTA confirm still roll back at 10s.
    // Fail-closed: if watchdog timer creation or start fails on a PENDING_VERIFY image,
    // roll back immediately instead of running unmonitored.
    esp_timer_handle_t rollback_timer = nullptr;
    if (pending_verify) {
        esp_timer_create_args_t targs{};
        targs.callback = [](void*) {
            VerifyState exp = VerifyState::Pending;
            if (verify_state.compare_exchange_strong(exp, VerifyState::RollingBack)) {
                ESP_LOGE(TAG, "Pending OTA image watchdog expired (10s); rolling back");
                rollback_if_pending_verify();
                return;
            }
            if (exp == VerifyState::Confirming) {
                // Confirm started before 9.5s cutoff yet is still stuck at 10s (>500ms stall):
                // reboot without touching otadata concurrently so bootloader aborts PENDING_VERIFY.
                ESP_LOGE(TAG, "OTA confirmation stalled past 10s deadline; restarting for bootloader rollback");
                esp_restart();
            }
        };
        targs.name = "ota_rb_wd";
        const esp_err_t tc_err = esp_timer_create(&targs, &rollback_timer);
        const esp_err_t ts_err = (tc_err == ESP_OK) ? esp_timer_start_once(rollback_timer, ROLLBACK_DEADLINE_US) : tc_err;
        if (tc_err != ESP_OK || ts_err != ESP_OK) {
            if (rollback_timer) {
                esp_timer_delete(rollback_timer);
                rollback_timer = nullptr;
            }
            ESP_LOGE(TAG, "Failed to arm OTA rollback watchdog (%s); rolling back immediately", esp_err_to_name(ts_err));
            trigger_rollback_once("Watchdog arm failure on pending-verify OTA image");
            return;
        }
    }

    auto disarm_rollback_timer = [&]() {
        if (rollback_timer) {
            esp_timer_stop(rollback_timer);
            esp_timer_delete(rollback_timer);
            rollback_timer = nullptr;
        }
    };

    if (!platform.init()) {
        ESP_LOGE(TAG, "Board platform init failed (%s), halting", board_id ? board_id : "?");
        disarm_rollback_timer();
        trigger_rollback_once("Board platform init failed on pending-verify OTA image");
        return;
    }

    SemaphoreHandle_t app_mutex = xSemaphoreCreateRecursiveMutex();
    if (!app_mutex) {
        ESP_LOGE(TAG, "Failed to create app mutex, halting");
        disarm_rollback_timer();
        trigger_rollback_once("Mutex allocation failed on pending-verify OTA image");
        return;
    }

    // Frame-boundary pause coordination during Web OTA flash writes (never holds app_mutex across OTA!)
    static std::atomic<uint32_t> ota_pause_next_gen{1};
    static std::atomic<uint32_t> ota_pause_req_gen{0};
    static std::atomic<uint32_t> ota_paused_ack_gen{0};
    static std::atomic<bool> ota_pause_save_ok{false};

    static TamagotchiApp app(platform, platform.display_byte_swap());
    static OtaUpdater ota(board_id, chip_id, [](bool paused) -> bool {
        if (paused) {
            uint32_t gen = ota_pause_next_gen.fetch_add(1);
            if (gen == 0) gen = ota_pause_next_gen.fetch_add(1);
            ota_pause_save_ok.store(false);
            ota_pause_req_gen.store(gen);
            for (int i = 0; i < 80 && ota_paused_ack_gen.load() != gen; ++i) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            if (ota_paused_ack_gen.load() != gen || !ota_pause_save_ok.load()) {
                ota_pause_req_gen.store(0);
                return false;
            }
            return true;
        }
        ota_pause_req_gen.store(0);
        return true;
    });
    static WifiPortal portal(app, platform, app_mutex, &ota);

    // Defer BOTH portal startup and shutdown until AFTER app_mutex is released so httpd_stop()
    // can NEVER deadlock against an in-flight HTTP handler waiting for app_mutex.
    // Track desired state (portal_want_on) separately from pending teardown (portal_need_stop_first)
    // so exiting while an OTA/handler is active and immediately re-entering ALWAYS stops the revoked
    // server instance first before starting a brand-new session with a fresh PIN!
    static bool portal_want_on = false;
    static bool portal_need_stop_first = false;
    platform.set_portal_callback([](bool on) {
        if (!on) {
            // Immediately revoke session tokens & bump generation so in-flight HTTP mutations
            // cannot commit after the watch exits Wi-Fi mode, while httpd_stop stays deferred outside app_mutex.
            portal.revoke_session();
            portal_want_on = false;
            portal_need_stop_first = true;
        } else {
            portal_want_on = true;
        }
        return true;
    });
    platform.set_portal_info_callback([]() {
        return portal.status_info();
    });

    if (read_only_boot) {
        // Zero disk-write side effects during OTA PENDING_VERIFY (or Unknown state) until confirmed!
        app.set_defer_autosave(true);
    } else {
        platform.pet_store_post_ota_confirm();
    }
    app.init();

    auto check_rollback_deadline = [&]() -> bool {
        const VerifyState st = verify_state.load();
        if (st == VerifyState::Confirmed) return false;
        if (st == VerifyState::RollingBack) return true;
        if (esp_timer_get_time() - boot_time_us >= ROLLBACK_DEADLINE_US) {
            return trigger_rollback_once("Pending OTA image failed to confirm within 10 seconds; rolling back");
        }
        return false;
    };

    if (check_rollback_deadline()) {
        return;
    }

    constexpr uint32_t TARGET_FRAME_MS = 50;  // 20 FPS cadence
    TickType_t last_wake = xTaskGetTickCount();
    int64_t last_us = esp_timer_get_time();
    int64_t last_stop_retry_us = 0;
    unsigned clean_frames = 0;

    while (true) {
        // Enforce 10-second pending-verify deadline before pause branch or any frame confirmation
        if (check_rollback_deadline()) {
            return;
        }

        // Pause rendering & NVS autosave cleanly at frame boundary while Web OTA writes flash
        const uint32_t req_gen = ota_pause_req_gen.load();
        if (req_gen != 0) {
            if (ota_paused_ack_gen.load() != req_gen) {
                xSemaphoreTakeRecursive(app_mutex, portMAX_DELAY);
                const bool ok = app.save_now();
                xSemaphoreGiveRecursive(app_mutex);
                ota_pause_save_ok.store(ok);
                ota_paused_ack_gen.store(req_gen);
            }
            vTaskDelay(pdMS_TO_TICKS(TARGET_FRAME_MS));
            last_wake = xTaskGetTickCount();
            last_us = esp_timer_get_time();
            continue;
        }

        const int64_t now_us = esp_timer_get_time();
        const uint32_t dt_ms = static_cast<uint32_t>((now_us - last_us) / 1000LL);
        last_us = now_us;

        xSemaphoreTakeRecursive(app_mutex, portMAX_DELAY);
        app.tick(dt_ms > 0 ? dt_ms : 1u);
        const bool need_stop = portal_need_stop_first;
        const bool want_on = portal_want_on;
        xSemaphoreGiveRecursive(app_mutex);

        // Enforce deadline BEFORE confirming valid so a stalled init/frame cannot confirm past 10s
        if (check_rollback_deadline()) {
            return;
        }

        // Confirm OTA image valid ONLY after 3 consecutive clean DMA frames within the 10s window,
        // serialized atomically against the 10s watchdog timer callback via VerifyState CAS.
        if (verify_state.load() == VerifyState::Pending) {
            if (platform.last_frame_flushed_cleanly()) {
                ++clean_frames;
            } else {
                clean_frames = 0;
            }
            if (clean_frames >= 3 && (esp_timer_get_time() - boot_time_us) < CONFIRM_CUTOFF_US) {
                VerifyState exp = VerifyState::Pending;
                if (verify_state.compare_exchange_strong(exp, VerifyState::Confirming)) {
                    const esp_err_t mark_err = esp_ota_mark_app_valid_cancel_rollback();
                    if (mark_err == ESP_OK) {
                        verify_state.store(VerifyState::Confirmed);
                        disarm_rollback_timer();
                        // Serialize OTA write-gate release, deferred PCF85063 RTC flush, and autosave release
                        // under app_mutex so /api/time and Settings set_clock() cannot race with deferred RTC flush!
                        // Lock order preserved: app_mutex -> LittleFS io_mutex / nvs_io_mutex().
                        xSemaphoreTakeRecursive(app_mutex, portMAX_DELAY);
                        mark_ota_boot_confirmed();
                        platform.pet_store_post_ota_confirm();
                        app.set_defer_autosave(false, true);
                        xSemaphoreGiveRecursive(app_mutex);
                    } else {
                        ESP_LOGW(TAG, "esp_ota_mark_app_valid_cancel_rollback returned %s; will retry",
                                 esp_err_to_name(mark_err));
                        verify_state.store(VerifyState::Pending);
                        if (check_rollback_deadline()) {
                            return;
                        }
                    }
                } else if (exp == VerifyState::RollingBack) {
                    return;
                }
            }
        }

        // Execute deferred portal teardown/startup with app_mutex RELEASED so httpd_stop() can never deadlock.
        // Always complete any pending teardown of a revoked session BEFORE allowing a fresh Start!
        if (need_stop) {
            if ((last_stop_retry_us == 0 || (esp_timer_get_time() - last_stop_retry_us) >= 500000LL) &&
                ota.try_begin_portal_stop()) {
                last_stop_retry_us = esp_timer_get_time();
                const bool stopped = portal.set_enabled(false);
                ota.end_portal_stop();
                if (stopped) {
                    xSemaphoreTakeRecursive(app_mutex, portMAX_DELAY);
                    portal_need_stop_first = false;
                    xSemaphoreGiveRecursive(app_mutex);
                    last_stop_retry_us = 0;
                } else {
                    portal.resume_deferred_sta_reconnect();
                }
            }
        } else if (want_on && !portal.is_running()) {
            const bool started = portal.set_enabled(true);
            if (!started) {
                xSemaphoreTakeRecursive(app_mutex, portMAX_DELAY);
                portal_want_on = false;
                portal_need_stop_first = true;
                app.set_wifi_portal_active(false);
                xSemaphoreGiveRecursive(app_mutex);
                last_stop_retry_us = esp_timer_get_time();
            } else {
                last_stop_retry_us = 0;
            }
        }

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(TARGET_FRAME_MS));
    }
}

} // namespace tama::esp32
