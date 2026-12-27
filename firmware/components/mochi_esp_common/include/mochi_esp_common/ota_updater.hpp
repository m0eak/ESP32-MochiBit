#pragma once

#include "esp_http_server.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace tama::esp32 {

enum class OtaBootState : uint8_t {
    Normal = 0,         // Confirmed valid / factory / non-otadata boot; persistent writes allowed
    PendingVerify = 1,  // Running partition == boot partition AND state == ESP_OTA_IMG_PENDING_VERIFY
    Unknown = 2,        // State query failed or running != boot slot; fail-closed read-only, do NOT confirm/rollback
};

// Initializes and returns the single authoritative latched boot OTA state used consistently across
// App, LittleFS, NVS, OTA, and WifiPortal. PendingVerify transitions to Normal ONLY via mark_ota_boot_confirmed().
OtaBootState init_ota_boot_state();
OtaBootState ota_boot_state();
void mark_ota_boot_confirmed();
bool is_ota_pending_verify();

struct OtaDeviceInfo {
    std::string board_id;
    std::string version;
    std::string running_slot;
    std::string next_slot;
    size_t ota_max_bytes = 0;
    uint16_t chip_id = 0;
};

// Board-agnostic HTTP OTA receiver & flash writer (ready to move verbatim into mochi_esp_common).
// - Validates ESP image header, chip_id, esp_app_desc_t (blocks 0x0 full.bin), segment bounds,
//   and .rodata_custom_desc board_id BEFORE erasing a single flash sector.
// - Streams 4 KiB chunks with OTA_WITH_SEQUENTIAL_WRITES and hardware SHA-256 verification.
// - Verifies exact ESP image length against received bytes before committing boot partition.
// - Mutually excludes portal shutdown (PortalStopping) vs OTA uploads so httpd_stop() can never race.
class OtaUpdater {
public:
    enum class State : uint8_t {
        Idle = 0,
        Receiving,
        Rebooting,
        PortalStopping,
    };

    // pause_app_cb(true) must flush dirty saves & pause app.tick(), returning true ONLY when ACKed.
    OtaUpdater(
        const char* board_id,
        uint16_t expected_chip_id,
        std::function<bool(bool paused)> pause_app_cb
    );

    OtaDeviceInfo device_info() const;
    bool is_busy() const { return state_.load() != State::Idle; }
    State state() const { return state_.load(); }

    // Atomically claim Idle -> PortalStopping so no POST /api/ota can start while httpd_stop() runs.
    bool try_begin_portal_stop();
    void end_portal_stop();

    // Handles GET /api/info
    esp_err_t handle_get_info(httpd_req_t* req) const;

    // Handles POST /api/ota[?sha256=<64-hex>].
    // Optional commit_gate_cb() is re-checked right before pausing and again AFTER pause_app_cb_(true)
    // (before esp_ota_begin()) so a portal exit can never race an in-flight OTA flash write.
    esp_err_t handle_post_ota(httpd_req_t* req, std::function<bool()> commit_gate_cb = {});

private:
    static void schedule_delayed_reboot(uint32_t delay_ms);

    const char* board_id_;
    uint16_t expected_chip_id_;
    std::function<bool(bool paused)> pause_app_cb_;
    std::atomic<State> state_{State::Idle};
};

} // namespace tama::esp32
