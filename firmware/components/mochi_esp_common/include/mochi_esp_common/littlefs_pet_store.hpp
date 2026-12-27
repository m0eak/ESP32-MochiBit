#pragma once
#include "hal/hal_interface.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>

namespace tama::esp32 {

// Shared LittleFS `/pets` storage backend for all ESP32 boards (4/8/16 MiB Flash).
// - Non-destructive mount: only auto-formats a verified all-0xFF blank factory partition when
//   not in OTA PENDING_VERIFY; corrupt non-blank partitions enter CorruptNeedsFormat degraded mode.
// - All filesystem I/O is serialized by `io_mutex_` (lock ordering: `app_mutex_` -> `io_mutex_`).
// - Supports both one-shot atomic writes and 2 KiB streaming writes to `.tmp -> fsync -> rename`.
class LittleFsPetStore {
public:
    bool mount();
    bool is_mounted() const;
    hal::StorageHealth health() const;

    // Explicit user-confirmed recovery format (refused while OTA is PENDING_VERIFY).
    bool format_and_remount();

    // Deferred post-OTA-confirm maintenance: creates `/pets/foods` & `/pets/games` and cleans stale `*.tmp`.
    void post_ota_confirm_maintenance();

    bool usage(size_t& total_bytes, size_t& used_bytes) const;
    size_t list(hal::PetPackMeta* out_list, size_t max_count) const;
    void scan(hal::Platform::PetScanVisitor visitor, void* ctx) const;
    bool read(const char* id, uint8_t* dst, size_t max_len, size_t& out_len) const;
    bool stream_read(const char* id, hal::Platform::PetStreamChunkVisitor visitor, void* ctx) const;
    bool write(const char* id, const uint8_t* src, size_t len);
    bool remove(const char* id);

    // Streaming atomic write session (one active stream at a time; safe for esp_http_server single worker)
    bool stream_open(const char* id);
    bool stream_write(const uint8_t* chunk, size_t len);
    bool stream_read_staged(const char* id, hal::Platform::PetStreamChunkVisitor visitor, void* ctx);
    bool stream_commit(const char* id, bool allow_overwrite = true, bool* out_exists_conflict = nullptr);
    void stream_abort(const char* id);

    // External `.mfd` food plugins stored in `/pets/foods/<id>.mfd`
    void scan_foods(hal::Platform::FoodScanVisitor visitor, void* ctx) const;
    bool read_food(const char* id, uint8_t* dst, size_t max_len, size_t& out_len) const;
    bool write_food(const char* id, const uint8_t* src, size_t len, bool allow_overwrite = true, bool* out_exists_conflict = nullptr);
    bool remove_food(const char* id);

    // External `.mgm` mini-game plugins stored in `/pets/games/<id>.mgm`
    void scan_games(hal::Platform::GameScanVisitor visitor, void* ctx) const;
    bool read_game(const char* id, uint8_t* dst, size_t max_len, size_t& out_len) const;
    bool write_game(const char* id, const uint8_t* src, size_t len, bool allow_overwrite = true, bool* out_exists_conflict = nullptr);
    bool remove_game(const char* id);

private:
    static bool valid_slug(const char* id);
    static bool is_reserved_food_slug(const char* id);
    static bool is_reserved_game_slug(const char* id);
    static bool is_partition_all_erased(const char* partition_label, bool& found_partition);
    static void ensure_plugin_dirs();
    static void clean_stale_tmp_in_dir(const char* dir_path);

    mutable std::recursive_mutex io_mutex_{};
    bool mounted_ = false;
    bool maintenance_done_ = false;
    hal::StorageHealth health_ = hal::StorageHealth::Unmounted;
    FILE* stream_fp_ = nullptr;
    size_t stream_written_ = 0;
    char stream_id_[16]{};
};

} // namespace tama::esp32
