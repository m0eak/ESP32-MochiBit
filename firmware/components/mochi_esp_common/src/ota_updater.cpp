#include "mochi_esp_common/ota_updater.hpp"
#include "core/ota/ota_image_check.hpp"

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mbedtls/sha256.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

namespace tama::esp32 {

namespace {
std::atomic<bool> s_ota_boot_state_inited{false};
std::atomic<OtaBootState> s_latched_ota_boot_state{OtaBootState::Unknown};

OtaBootState query_ota_boot_state_once() {
    const esp_partition_t* running = esp_ota_get_running_partition();
    if (!running) {
        return OtaBootState::Unknown;
    }
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    const esp_err_t err = esp_ota_get_state_partition(running, &state);
    if (err == ESP_ERR_NOT_SUPPORTED) {
        // Factory partition or partition table without otadata
        return OtaBootState::Normal;
    }
    if (err != ESP_OK) {
        // Query error (e.g. ESP_ERR_NOT_FOUND when bootloader fell back to another slot):
        // stay fail-closed read-only and NEVER call confirm/rollback APIs against another slot.
        return OtaBootState::Unknown;
    }
    if (state == ESP_OTA_IMG_PENDING_VERIFY) {
        const esp_partition_t* boot = esp_ota_get_boot_partition();
        if (boot && boot->address == running->address) {
            return OtaBootState::PendingVerify;
        }
        return OtaBootState::Unknown;
    }
    if (state == ESP_OTA_IMG_VALID || state == ESP_OTA_IMG_UNDEFINED) {
        return OtaBootState::Normal;
    }
    return OtaBootState::Unknown;
}

struct OtaMallocDeleter {
    void operator()(uint8_t* p) const noexcept { std::free(p); }
};
} // namespace

OtaBootState init_ota_boot_state() {
    if (!s_ota_boot_state_inited.load(std::memory_order_acquire)) {
        const OtaBootState queried = query_ota_boot_state_once();
        s_latched_ota_boot_state.store(queried, std::memory_order_release);
        s_ota_boot_state_inited.store(true, std::memory_order_release);
    }
    return s_latched_ota_boot_state.load(std::memory_order_acquire);
}

OtaBootState ota_boot_state() {
    if (!s_ota_boot_state_inited.load(std::memory_order_acquire)) {
        return init_ota_boot_state();
    }
    return s_latched_ota_boot_state.load(std::memory_order_acquire);
}

void mark_ota_boot_confirmed() {
    // Only explicit post-3-frame confirmation unlocks PendingVerify -> Normal across all subsystems!
    OtaBootState exp = OtaBootState::PendingVerify;
    s_latched_ota_boot_state.compare_exchange_strong(exp, OtaBootState::Normal, std::memory_order_acq_rel);
}

bool is_ota_pending_verify() {
    return ota_boot_state() != OtaBootState::Normal;
}

namespace {

constexpr const char* TAG = "tama_ota";
constexpr size_t OTA_CHUNK_BYTES = 4096;  // 1 NOR flash sector per write to minimize cache-disable stall
constexpr int64_t OTA_IDLE_TIMEOUT_US = 30000000LL;   // 30s max without receiving bytes
constexpr int64_t OTA_TOTAL_TIMEOUT_US = 180000000LL; // 3 min total upload deadline

int recv_chunk_with_timeout(httpd_req_t* req, uint8_t* dst, size_t max_len, int64_t total_deadline) {
    const int64_t idle_deadline = esp_timer_get_time() + OTA_IDLE_TIMEOUT_US;
    while (true) {
        const int64_t now = esp_timer_get_time();
        if (now >= total_deadline || now >= idle_deadline) {
            return -2;
        }
        const int r = httpd_req_recv(req, reinterpret_cast<char*>(dst), max_len);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            return -1;
        }
        return r;
    }
}

bool hex_to_lower_equal(const uint8_t digest[32], const char* expected_hex) {
    char actual[65]{};
    static constexpr char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        actual[i * 2] = kHex[(digest[i] >> 4) & 0x0Fu];
        actual[i * 2 + 1] = kHex[digest[i] & 0x0Fu];
    }
    for (int i = 0; i < 64; ++i) {
        if (actual[i] != static_cast<char>(std::tolower(static_cast<unsigned char>(expected_hex[i])))) {
            return false;
        }
    }
    return true;
}

void reboot_timer_cb(void* /*arg*/) {
    ESP_LOGI(TAG, "Rebooting into newly flashed OTA partition...");
    esp_restart();
}

} // namespace

OtaUpdater::OtaUpdater(
    const char* board_id,
    uint16_t expected_chip_id,
    std::function<bool(bool paused)> pause_app_cb
)
    : board_id_(board_id ? board_id : ""),
      expected_chip_id_(expected_chip_id),
      pause_app_cb_(std::move(pause_app_cb)) {}

bool OtaUpdater::try_begin_portal_stop() {
    State expected = State::Idle;
    return state_.compare_exchange_strong(expected, State::PortalStopping);
}

void OtaUpdater::end_portal_stop() {
    State expected = State::PortalStopping;
    state_.compare_exchange_strong(expected, State::Idle);
}

OtaDeviceInfo OtaUpdater::device_info() const {
    OtaDeviceInfo info{};
    info.board_id = board_id_;
    info.chip_id = expected_chip_id_;

    const esp_app_desc_t* desc = esp_app_get_description();
    info.version = (desc && desc->version[0] != '\0') ? desc->version : "0.0.0";

    const esp_partition_t* running = esp_ota_get_running_partition();
    info.running_slot = running ? running->label : "unknown";

    const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
    info.next_slot = next ? next->label : "none";
    info.ota_max_bytes = next ? next->size : 0;
    return info;
}

esp_err_t OtaUpdater::handle_get_info(httpd_req_t* req) const {
    const OtaDeviceInfo info = device_info();
    wifi_ap_record_t ap{};
    const bool has_rssi = (esp_wifi_sta_get_ap_info(&ap) == ESP_OK);
    char rssi_buf[16];
    if (has_rssi) {
        std::snprintf(rssi_buf, sizeof(rssi_buf), "%d", static_cast<int>(ap.rssi));
    } else {
        std::strncpy(rssi_buf, "null", sizeof(rssi_buf));
    }
    const unsigned free_int = static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    char buf[384];
    const int n = std::snprintf(
        buf, sizeof(buf),
        "{\"board_id\":\"%s\",\"version\":\"%s\",\"running_slot\":\"%s\","
        "\"next_slot\":\"%s\",\"ota_max_bytes\":%u,\"chip_id\":%u,\"ota_busy\":%s,"
        "\"rssi\":%s,\"free_internal_heap\":%u}",
        info.board_id.c_str(),
        info.version.c_str(),
        info.running_slot.c_str(),
        info.next_slot.c_str(),
        static_cast<unsigned>(info.ota_max_bytes),
        static_cast<unsigned>(info.chip_id),
        is_busy() ? "true" : "false",
        rssi_buf,
        free_int
    );
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, buf, n > 0 ? n : 0);
}

void OtaUpdater::schedule_delayed_reboot(uint32_t delay_ms) {
    static esp_timer_handle_t s_reboot_timer = nullptr;
    if (!s_reboot_timer) {
        esp_timer_create_args_t args{};
        args.callback = &reboot_timer_cb;
        args.name = "ota_reboot";
        if (esp_timer_create(&args, &s_reboot_timer) != ESP_OK) {
            esp_restart();
            return;
        }
    }
    esp_timer_stop(s_reboot_timer);
    if (esp_timer_start_once(s_reboot_timer, static_cast<uint64_t>(delay_ms) * 1000ULL) != ESP_OK) {
        esp_restart();
    }
}

esp_err_t OtaUpdater::handle_post_ota(httpd_req_t* req, std::function<bool()> commit_gate_cb) {
    if (is_ota_pending_verify()) {
        httpd_resp_set_status(req, "409 Conflict");
        httpd_resp_set_type(req, "text/plain; charset=utf-8");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_set_hdr(req, "Connection", "close");
        httpd_resp_send(req, "Firmware verification pending or unknown; OTA blocked", HTTPD_RESP_USE_STRLEN);
        return ESP_FAIL;
    }
    State expected = State::Idle;
    if (!state_.compare_exchange_strong(expected, State::Receiving)) {
        httpd_resp_set_status(req, "409 Conflict");
        httpd_resp_set_type(req, "text/plain");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_set_hdr(req, "Connection", "close");
        httpd_resp_send(req, "OTA already in progress, rebooting, or portal stopping", HTTPD_RESP_USE_STRLEN);
        return ESP_FAIL;
    }

    bool app_paused = false;
    bool ota_started = false;
    bool sha_inited = false;
    esp_ota_handle_t ota_handle = 0;
    mbedtls_sha256_context sha_ctx;
    mbedtls_sha256_init(&sha_ctx);
    sha_inited = true;

    auto cleanup_resources = [&]() {
        if (ota_started) {
            esp_ota_abort(ota_handle);
            ota_started = false;
        }
        if (sha_inited) {
            mbedtls_sha256_free(&sha_ctx);
            sha_inited = false;
        }
        if (app_paused && pause_app_cb_) {
            pause_app_cb_(false);
            app_paused = false;
        }
        state_.store(State::Idle);
    };

    auto cleanup_fail = [&](httpd_err_code_t code, const char* reason, bool close_sock) -> esp_err_t {
        cleanup_resources();
        ESP_LOGW(TAG, "OTA rejected/aborted: %s", reason);
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        if (close_sock) {
            httpd_resp_set_hdr(req, "Connection", "close");
        }
        httpd_resp_send_err(req, code, reason);
        return close_sock ? ESP_FAIL : ESP_OK;
    };

    auto cleanup_conflict = [&](const char* reason) -> esp_err_t {
        cleanup_resources();
        ESP_LOGW(TAG, "OTA conflict/aborted: %s", reason);
        httpd_resp_set_status(req, "409 Conflict");
        httpd_resp_set_type(req, "text/plain; charset=utf-8");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_set_hdr(req, "Connection", "close");
        httpd_resp_send(req, reason, HTTPD_RESP_USE_STRLEN);
        return ESP_FAIL;
    };

    // 1. Strict ?sha256=<64-hex> parsing: reject bare `?sha256`, empty, truncated, duplicate, or non-hex values!
    char expected_sha[65]{};
    bool has_expected_sha = false;
    {
        const size_t qlen = httpd_req_get_url_query_len(req);
        if (qlen > 0) {
            if (qlen >= 192) {
                return cleanup_fail(HTTPD_400_BAD_REQUEST, "query string too long", true);
            }
            char qbuf[192]{};
            if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) != ESP_OK) {
                return cleanup_fail(HTTPD_400_BAD_REQUEST, "failed to read query string", true);
            }
            if (!tama::ota::parse_ota_sha256_query(qbuf, expected_sha, has_expected_sha)) {
                return cleanup_fail(HTTPD_400_BAD_REQUEST, "invalid sha256 query parameter", true);
            }
        }
    }

    // 2. Verify target OTA partition & declared Content-Length (known-length Blob/File required)
    const esp_partition_t* update_part = esp_ota_get_next_update_partition(nullptr);
    if (!update_part) {
        return cleanup_fail(HTTPD_500_INTERNAL_SERVER_ERROR, "no target OTA partition available", true);
    }
    if (req->content_len <= 0) {
        return cleanup_fail(HTTPD_411_LENGTH_REQUIRED, "Content-Length required (upload Blob/File)", true);
    }
    const size_t total_len = static_cast<size_t>(req->content_len);
    if (total_len < tama::ota::MIN_OTA_PROBE_BYTES || total_len > update_part->size) {
        return cleanup_fail(HTTPD_400_BAD_REQUEST, "firmware size out of OTA slot bounds", true);
    }

    // 3. Receive initial header chunk via direct malloc/free BEFORE pausing UI or erasing any flash sector
    std::unique_ptr<uint8_t[], OtaMallocDeleter> chunk(static_cast<uint8_t*>(std::malloc(OTA_CHUNK_BYTES)));
    if (!chunk) return cleanup_fail(HTTPD_500_INTERNAL_SERVER_ERROR, "OTA chunk buffer allocation failed", true);
    const int64_t total_deadline = esp_timer_get_time() + OTA_TOTAL_TIMEOUT_US;
    size_t first_fill = 0;
    const size_t need_first = std::min(total_len, static_cast<size_t>(tama::ota::MIN_OTA_PROBE_BYTES));
    while (first_fill < need_first) {
        const int r = recv_chunk_with_timeout(
            req, chunk.get() + first_fill, std::min(OTA_CHUNK_BYTES - first_fill, total_len - first_fill), total_deadline
        );
        if (r == -2) return cleanup_fail(HTTPD_408_REQ_TIMEOUT, "OTA header receive timeout", true);
        if (r < 0) return cleanup_fail(HTTPD_400_BAD_REQUEST, "OTA upload interrupted", true);
        if (esp_timer_get_time() >= total_deadline) return cleanup_fail(HTTPD_408_REQ_TIMEOUT, "OTA total upload timeout", true);
        first_fill += static_cast<size_t>(r);
    }

    // 4. Pre-erase strict validation (blocks 0x0 full.bin, truncated seg0, wrong chip, wrong board_id!)
    const char* err_msg = nullptr;
    if (!tama::ota::validate_ota_image_prefix(
            chunk.get(), first_fill, total_len, update_part->size, expected_chip_id_, board_id_, &err_msg)) {
        return cleanup_fail(HTTPD_400_BAD_REQUEST, err_msg ? err_msg : "invalid OTA image header", true);
    }

    // 4b. Pre-pause session & verification gate (fast-fail before pausing display/NVS)
    if (is_ota_pending_verify()) {
        return cleanup_conflict("Firmware verification pending or unknown; OTA blocked");
    }
    if (commit_gate_cb && !commit_gate_cb()) {
        return cleanup_conflict("Portal session closed; OTA aborted");
    }

    // 5. Pause main render/save loop at frame boundary — abort if ACK is not received!
    if (pause_app_cb_) {
        if (!pause_app_cb_(true)) {
            return cleanup_fail(HTTPD_500_INTERNAL_SERVER_ERROR, "failed to pause display loop for OTA", true);
        }
        app_paused = true;
    }

    // 5b. Post-pause commit permit check: main loop is now frozen so watch cannot exit portal
    // concurrently; verify portal session is still active BEFORE touching flash!
    if (is_ota_pending_verify()) {
        return cleanup_conflict("Firmware verification pending or unknown; OTA blocked");
    }
    if (commit_gate_cb && !commit_gate_cb()) {
        return cleanup_conflict("Portal session closed before flash write; OTA aborted");
    }

    ESP_LOGI(TAG, "Starting Web OTA -> slot '%s' (%u bytes, sha_check=%d)",
             update_part->label, static_cast<unsigned>(total_len), has_expected_sha ? 1 : 0);

    // 6. Begin sequential OTA write (erases sectors on demand per 4 KiB write)
    esp_err_t err = esp_ota_begin(update_part, OTA_WITH_SEQUENTIAL_WRITES, &ota_handle);
    if (err != ESP_OK) {
        return cleanup_fail(HTTPD_500_INTERNAL_SERVER_ERROR, "esp_ota_begin failed", true);
    }
    ota_started = true;

    if (has_expected_sha) {
        if (mbedtls_sha256_starts(&sha_ctx, 0) != 0 ||
            mbedtls_sha256_update(&sha_ctx, chunk.get(), first_fill) != 0) {
            return cleanup_fail(HTTPD_500_INTERNAL_SERVER_ERROR, "hardware SHA-256 init/update failed", true);
        }
    }
    err = esp_ota_write(ota_handle, chunk.get(), first_fill);
    if (err != ESP_OK) {
        return cleanup_fail(HTTPD_500_INTERNAL_SERVER_ERROR, "esp_ota_write failed on first chunk", true);
    }

    // 7. Stream remaining chunks
    size_t received = first_fill;
    while (received < total_len) {
        const size_t to_read = std::min(OTA_CHUNK_BYTES, total_len - received);
        const int r = recv_chunk_with_timeout(req, chunk.get(), to_read, total_deadline);
        if (r == -2) return cleanup_fail(HTTPD_408_REQ_TIMEOUT, "OTA stream timeout", true);
        if (r < 0) return cleanup_fail(HTTPD_400_BAD_REQUEST, "OTA stream disconnected", true);
        if (esp_timer_get_time() >= total_deadline) return cleanup_fail(HTTPD_408_REQ_TIMEOUT, "OTA total upload timeout", true);

        const size_t got = static_cast<size_t>(r);
        if (has_expected_sha && mbedtls_sha256_update(&sha_ctx, chunk.get(), got) != 0) {
            return cleanup_fail(HTTPD_500_INTERNAL_SERVER_ERROR, "hardware SHA-256 update failed", true);
        }
        err = esp_ota_write(ota_handle, chunk.get(), got);
        if (err != ESP_OK) {
            return cleanup_fail(HTTPD_500_INTERNAL_SERVER_ERROR, "esp_ota_write flash error", true);
        }
        received += got;
    }

    // 8. Verify optional expected SHA-256 against hardware-computed digest
    if (has_expected_sha) {
        uint8_t digest[32]{};
        if (mbedtls_sha256_finish(&sha_ctx, digest) != 0) {
            return cleanup_fail(HTTPD_500_INTERNAL_SERVER_ERROR, "hardware SHA-256 finish failed", true);
        }
        if (!hex_to_lower_equal(digest, expected_sha)) {
            return cleanup_fail(HTTPD_400_BAD_REQUEST, "SHA-256 mismatch; image rejected", true);
        }
    }
    mbedtls_sha256_free(&sha_ctx);
    sha_inited = false;

    // 9. Validate ESP-IDF image integrity AND verify exact parsed image length == uploaded bytes
    //    (prevents truncated uploads from passing by reading leftover flash bytes from sequential erase!)
    err = esp_ota_end(ota_handle);
    ota_started = false;
    if (err != ESP_OK) {
        return cleanup_fail(HTTPD_400_BAD_REQUEST, "esp_ota_end image integrity check failed", true);
    }

    const esp_partition_pos_t part_pos = {
        .offset = update_part->address,
        .size = update_part->size,
    };
    esp_image_metadata_t img_meta{};
    if (esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &part_pos, &img_meta) != ESP_OK ||
        img_meta.image_len != received) {
        return cleanup_fail(HTTPD_400_BAD_REQUEST, "uploaded byte count does not match ESP image length", true);
    }

    if (esp_timer_get_time() >= total_deadline) return cleanup_fail(HTTPD_408_REQ_TIMEOUT, "OTA total upload timeout", true);
    err = esp_ota_set_boot_partition(update_part);
    if (err != ESP_OK) {
        return cleanup_fail(HTTPD_500_INTERNAL_SERVER_ERROR, "esp_ota_set_boot_partition failed", true);
    }

    state_.store(State::Rebooting);
    schedule_delayed_reboot(1200);
    ESP_LOGI(TAG, "OTA verified & committed to '%s' (%u B)! Rebooting in 1200 ms...",
             update_part->label, static_cast<unsigned>(received));

    char resp[128];
    const int n = std::snprintf(
        resp, sizeof(resp),
        "{\"ok\":true,\"rebooting\":true,\"next_slot\":\"%s\",\"bytes\":%u}",
        update_part->label, static_cast<unsigned>(received)
    );
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t send_err = httpd_resp_send(req, resp, n > 0 ? n : 0);
    return send_err;
}

} // namespace tama::esp32
