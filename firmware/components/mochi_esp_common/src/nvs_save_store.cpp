#include "mochi_esp_common/nvs_save_store.hpp"
#include "mochi_esp_common/nvs_save_reconcile.hpp"
#include "mochi_esp_common/ota_updater.hpp"

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace tama::esp32 {

namespace {
constexpr const char* TAG = "mochi_nvs";
constexpr const char* NVS_NS = "tamagotchi";
// Cold boot starts with both slots marked dirty (0x03u) so each inactive slot is scrubbed of any
// surviving pre-reboot duplicate blob versions before its first overwrite; active slot stays untouched.
// Also set whenever a runtime write leaves an unresolved NVS duplicate/INVALID state (under nvs_io_mutex()).
uint8_t s_dirty_slots_mask = 0x03u;
// Per-slot remaining post-write NVS reinit verifications: starts at 2 on cold boot (verifies both
// VER_0 and VER_1 once even if boot-time orphan cleanup silently failed) and re-arms to 2 on BLOB_DATA erase error.
uint8_t s_verify_reinit_rem[2] = {2, 2};
} // namespace

std::mutex& nvs_io_mutex() {
    static std::mutex mu;
    return mu;
}

bool nvs_init_or_recover() {
    std::lock_guard<std::mutex> lk(nvs_io_mutex());
    s_dirty_slots_mask = 0x03u;
    s_verify_reinit_rem[0] = 2;
    s_verify_reinit_rem[1] = 2;
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        if (is_ota_pending_verify()) {
            ESP_LOGE(TAG, "NVS recovery would erase user data during pending OTA verification; preserving partition");
            return false;
        }
        ESP_LOGW(TAG, "Recovering NVS partition (%s)", esp_err_to_name(err));
        if (nvs_flash_erase() != ESP_OK) return false;
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_flash_init failed: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

bool nvs_storage_read(uint8_t slot, void* dst, size_t len) {
    std::lock_guard<std::mutex> lk(nvs_io_mutex());
    nvs_handle_t h{};
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    const char* key = (slot == 0) ? "slot0" : "slot1";
    size_t actual = len;
    const esp_err_t err = nvs_get_blob(h, key, dst, &actual);
    nvs_close(h);
    return err == ESP_OK && actual == len;
}

bool nvs_storage_write(uint8_t slot, const void* src, size_t len) {
    if (!src || len == 0) return false;
    std::lock_guard<std::mutex> lk(nvs_io_mutex());
    if (is_ota_pending_verify()) {
        ESP_LOGW(TAG, "Blocked NVS save write during pending/unknown OTA boot state");
        return false;
    }
    const size_t slot_idx = (slot == 0) ? 0u : 1u;
    const uint8_t slot_bit = (slot == 0) ? 0x01u : 0x02u;
    const char* key = (slot == 0) ? "slot0" : "slot1";
    bool slot_dirty = (s_dirty_slots_mask & slot_bit) != 0;
    uint8_t verify_rem = s_verify_reinit_rem[slot_idx];
    esp_err_t last_err = ESP_OK;

    const NvsWriteResult res = write_and_reconcile_nvs_blob(
        src,
        len,
        slot_dirty,
        verify_rem,
        [&](const void* data, size_t data_len) -> NvsBlobStatus {
            nvs_handle_t h{};
            const esp_err_t open_err = nvs_open(NVS_NS, NVS_READWRITE, &h);
            if (open_err != ESP_OK) {
                last_err = open_err;
                return NvsBlobStatus::OtherError;
            }
            const esp_err_t set_err = nvs_set_blob(h, key, data, data_len);
            if (set_err == ESP_OK) {
                const esp_err_t commit_err = nvs_commit(h);
                nvs_close(h);
                if (commit_err != ESP_OK) {
                    last_err = commit_err;
                    return NvsBlobStatus::OtherError;
                }
                return NvsBlobStatus::Ok;
            }
            nvs_close(h);
            last_err = set_err;
            return (set_err == ESP_ERR_NVS_REMOVE_FAILED)
                       ? NvsBlobStatus::RemoveFailed
                       : NvsBlobStatus::OtherError;
        },
        [&]() -> bool {
            const esp_err_t deinit_err = nvs_flash_deinit();
            if (deinit_err != ESP_OK && deinit_err != ESP_ERR_NVS_NOT_INITIALIZED) {
                last_err = deinit_err;
                return false;
            }
            const esp_err_t init_err = nvs_flash_init();
            if (init_err != ESP_OK) {
                last_err = init_err;
                return false;
            }
            return true;
        },
        [&]() -> bool {
            nvs_stats_t stats{};
            const esp_err_t st_err = nvs_get_stats(nullptr, &stats);
            if (st_err != ESP_OK) {
                last_err = st_err;
                return false;
            }
            return true;
        },
        [&](void* dst, size_t& io_len) -> NvsBlobStatus {
            nvs_handle_t h{};
            const esp_err_t open_err = nvs_open(NVS_NS, NVS_READONLY, &h);
            if (open_err != ESP_OK) {
                last_err = open_err;
                return (open_err == ESP_ERR_NVS_NOT_FOUND)
                           ? NvsBlobStatus::NotFound
                           : NvsBlobStatus::OtherError;
            }
            size_t required = 0;
            const esp_err_t sz_err = nvs_get_blob(h, key, nullptr, &required);
            if (sz_err != ESP_OK) {
                nvs_close(h);
                last_err = sz_err;
                return (sz_err == ESP_ERR_NVS_NOT_FOUND)
                           ? NvsBlobStatus::NotFound
                           : NvsBlobStatus::OtherError;
            }
            if (required != io_len) {
                nvs_close(h);
                io_len = required;
                return NvsBlobStatus::Ok;
            }
            const esp_err_t rd_err = nvs_get_blob(h, key, dst, &io_len);
            nvs_close(h);
            if (rd_err != ESP_OK) {
                last_err = rd_err;
                return NvsBlobStatus::OtherError;
            }
            return NvsBlobStatus::Ok;
        },
        [&]() -> NvsBlobStatus {
            nvs_handle_t h{};
            const esp_err_t open_err = nvs_open(NVS_NS, NVS_READONLY, &h);
            if (open_err == ESP_ERR_NVS_NOT_FOUND) return NvsBlobStatus::NotFound;
            if (open_err != ESP_OK) {
                last_err = open_err;
                return NvsBlobStatus::OtherError;
            }
            size_t required = 0;
            const esp_err_t sz_err = nvs_get_blob(h, key, nullptr, &required);
            nvs_close(h);
            if (sz_err == ESP_OK) return NvsBlobStatus::Ok;
            if (sz_err == ESP_ERR_NVS_NOT_FOUND) return NvsBlobStatus::NotFound;
            last_err = sz_err;
            return NvsBlobStatus::OtherError;
        },
        [&]() -> NvsBlobStatus {
            nvs_handle_t h{};
            const esp_err_t open_err = nvs_open(NVS_NS, NVS_READWRITE, &h);
            if (open_err == ESP_ERR_NVS_NOT_FOUND) return NvsBlobStatus::NotFound;
            if (open_err != ESP_OK) {
                last_err = open_err;
                return NvsBlobStatus::OtherError;
            }
            const esp_err_t erase_err = nvs_erase_key(h, key);
            if (erase_err == ESP_OK) {
                (void)nvs_commit(h);
            }
            nvs_close(h);
            if (erase_err == ESP_OK) return NvsBlobStatus::Ok;
            if (erase_err == ESP_ERR_NVS_NOT_FOUND) return NvsBlobStatus::NotFound;
            last_err = erase_err;
            return NvsBlobStatus::OtherError;
        });

    if (slot_dirty) {
        s_dirty_slots_mask |= slot_bit;
    } else {
        s_dirty_slots_mask &= static_cast<uint8_t>(~slot_bit);
    }
    s_verify_reinit_rem[slot_idx] = verify_rem;

    if (!res.ok) {
        ESP_LOGE(TAG, "nvs_storage_write(%s) failed (last_err=%s, reinit=%d, drain=%d, dirty=%d)",
                 key, esp_err_to_name(last_err), res.reinit_attempted ? 1 : 0,
                 res.drain_erases, slot_dirty ? 1 : 0);
        return false;
    }
    if (res.recovered_from_remove_failed || res.drain_erases > 0) {
        ESP_LOGW(TAG, "nvs_storage_write(%s) reconciled (reinit=%d, drain=%d)",
                 key, res.reinit_attempted ? 1 : 0, res.drain_erases);
    }
    return true;
}

int16_t nvs_load_tz_offset_min(int16_t default_min) {
    std::lock_guard<std::mutex> lk(nvs_io_mutex());
    nvs_handle_t h{};
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return default_min;
    int16_t val = default_min;
    if (nvs_get_i16(h, "tz_min", &val) == ESP_OK && val >= -720 && val <= 840) {
        nvs_close(h);
        return val;
    }
    nvs_close(h);
    return default_min;
}

void nvs_save_tz_offset_min(int16_t tz_offset_min) {
    std::lock_guard<std::mutex> lk(nvs_io_mutex());
    if (is_ota_pending_verify()) {
        return;
    }
    nvs_handle_t h{};
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_i16(h, "tz_min", tz_offset_min) == ESP_OK) {
        nvs_commit(h);
    }
    nvs_close(h);
}

} // namespace tama::esp32
