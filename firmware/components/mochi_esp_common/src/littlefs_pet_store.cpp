#include "mochi_esp_common/littlefs_pet_store.hpp"
#include "mochi_esp_common/ota_updater.hpp"

#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_partition.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <errno.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace tama::esp32 {

namespace {
constexpr const char* TAG = "mochi_lfs";
constexpr const char* PETS_MOUNT = "/pets";
constexpr const char* FOODS_DIR = "/pets/foods";
constexpr const char* GAMES_DIR = "/pets/games";
constexpr const char* PETS_PART = "pets";
constexpr size_t MAX_TSPR_BYTES = 36940u;
constexpr size_t MIN_MFD_BYTES = 24u;
constexpr size_t MAX_MFD_BYTES = 2048u;
constexpr size_t MIN_MGM_BYTES = 32u;
constexpr size_t MAX_MGM_BYTES = 8192u;
constexpr size_t BLANK_SCAN_CHUNK = 4096u;
} // namespace

bool LittleFsPetStore::valid_slug(const char* id) {
    if (!id || id[0] == '\0') return false;
    size_t n = 0;
    for (; id[n] != '\0'; ++n) {
        const char c = id[n];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok || n >= 15) return false;
    }
    return n > 0;
}

bool LittleFsPetStore::is_reserved_food_slug(const char* id) {
    if (!id) return true;
    return std::strcmp(id, "rice") == 0 || std::strcmp(id, "drink") == 0 ||
           std::strcmp(id, "meat") == 0 || std::strcmp(id, "cake") == 0;
}

bool LittleFsPetStore::is_reserved_game_slug(const char* id) {
    if (!id) return true;
    return std::strcmp(id, "guess_lr") == 0;
}

bool LittleFsPetStore::is_partition_all_erased(const char* partition_label, bool& found_partition) {
    found_partition = false;
    const esp_partition_t* part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, partition_label
    );
    if (!part || part->size == 0) {
        return false;
    }
    found_partition = true;

    std::vector<uint8_t> buf(BLANK_SCAN_CHUNK);
    size_t offset = 0;
    while (offset < part->size) {
        const size_t n = std::min(BLANK_SCAN_CHUNK, static_cast<size_t>(part->size - offset));
        if (esp_partition_read(part, offset, buf.data(), n) != ESP_OK) {
            return false;
        }
        for (size_t i = 0; i < n; ++i) {
            if (buf[i] != 0xFFu) {
                return false;
            }
        }
        offset += n;
    }
    return true;
}

void LittleFsPetStore::ensure_plugin_dirs() {
    auto ensure_one = [](const char* path) {
        struct stat st{};
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            return;
        }
        if (mkdir(path, 0755) != 0 && errno != EEXIST) {
            ESP_LOGW(TAG, "mkdir(%s) failed (errno=%d)", path, errno);
        }
    };
    ensure_one(FOODS_DIR);
    ensure_one(GAMES_DIR);
}

void LittleFsPetStore::clean_stale_tmp_in_dir(const char* dir_path) {
    // Bounded stack-allocated batch cleanup: zero heap vector, zero nested DIR+unlink handles.
    constexpr size_t BATCH_CAP = 8u;
    for (int pass = 0; pass < 32; ++pass) {
        DIR* dir = opendir(dir_path);
        if (!dir) return;

        char batch[BATCH_CAP][40]{};
        size_t count = 0;
        while (count < BATCH_CAP) {
            struct dirent* ent = readdir(dir);
            if (!ent) break;
            const size_t namelen = std::strlen(ent->d_name);
            if (namelen > 4 && namelen < sizeof(batch[0]) &&
                std::strcmp(ent->d_name + namelen - 4, ".tmp") == 0) {
                std::memcpy(batch[count], ent->d_name, namelen + 1);
                ++count;
            }
        }
        closedir(dir);

        if (count == 0) break;
        size_t removed = 0;
        for (size_t i = 0; i < count; ++i) {
            char fullpath[96]{};
            std::snprintf(fullpath, sizeof(fullpath), "%s/%s", dir_path, batch[i]);
            if (unlink(fullpath) == 0) {
                ++removed;
                ESP_LOGI(TAG, "Cleaned stale temp file %s", fullpath);
            }
        }
        if (removed == 0 || count < BATCH_CAP) break;
    }
}

bool LittleFsPetStore::is_mounted() const {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    return mounted_;
}

hal::StorageHealth LittleFsPetStore::health() const {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    return health_;
}

bool LittleFsPetStore::mount() {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (mounted_) return true;

    esp_vfs_littlefs_conf_t conf{};
    conf.base_path = PETS_MOUNT;
    conf.partition_label = PETS_PART;
    conf.format_if_mount_failed = false;  // NEVER silently format non-blank user partitions!
    conf.dont_mount = false;

    const esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err == ESP_OK) {
        mounted_ = true;
        health_ = hal::StorageHealth::Ok;
        size_t total = 0, used = 0;
        if (esp_littlefs_info(PETS_PART, &total, &used) == ESP_OK) {
            ESP_LOGI(TAG, "LittleFS mounted at %s (%u / %u KB used)",
                     PETS_MOUNT, static_cast<unsigned>(used / 1024), static_cast<unsigned>(total / 1024));
        }
        return true;
    }

    // Mount failed: inspect raw flash partition before deciding whether factory format is safe.
    bool found_part = false;
    const bool all_blank = is_partition_all_erased(PETS_PART, found_part);
    if (!found_part) {
        ESP_LOGE(TAG, "LittleFS partition '%s' not found in partition table", PETS_PART);
        mounted_ = false;
        health_ = hal::StorageHealth::Error;
        return false;
    }

    if (all_blank) {
        if (is_ota_pending_verify()) {
            ESP_LOGI(TAG, "Blank factory LittleFS '%s' detected during OTA PENDING_VERIFY; deferring format", PETS_PART);
            mounted_ = false;
            health_ = hal::StorageHealth::Unmounted;
            return false;
        }
        ESP_LOGI(TAG, "Blank factory LittleFS '%s' partition detected; formatting once", PETS_PART);
        const esp_err_t fmt_err = esp_littlefs_format(PETS_PART);
        if (fmt_err != ESP_OK) {
            ESP_LOGE(TAG, "Factory LittleFS format failed (%s)", esp_err_to_name(fmt_err));
            mounted_ = false;
            health_ = hal::StorageHealth::Error;
            return false;
        }
        const esp_err_t remount_err = esp_vfs_littlefs_register(&conf);
        if (remount_err != ESP_OK) {
            ESP_LOGE(TAG, "Factory LittleFS mount after format failed (%s)", esp_err_to_name(remount_err));
            mounted_ = false;
            health_ = hal::StorageHealth::Error;
            return false;
        }
        mounted_ = true;
        health_ = hal::StorageHealth::Ok;
        ESP_LOGI(TAG, "Factory LittleFS '%s' initialized and mounted at %s", PETS_PART, PETS_MOUNT);
        return true;
    }

    // Non-blank partition failed to mount: enter non-destructive degraded mode (no auto-format!).
    ESP_LOGW(TAG, "LittleFS '%s' mount failed (%s) on non-blank partition; entering read-only degraded mode (no auto-format)",
             PETS_PART, esp_err_to_name(err));
    mounted_ = false;
    health_ = hal::StorageHealth::CorruptNeedsFormat;
    return false;
}

bool LittleFsPetStore::format_and_remount() {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (is_ota_pending_verify()) {
        ESP_LOGW(TAG, "Refusing LittleFS format while OTA image is PENDING_VERIFY");
        return false;
    }
    if (stream_fp_) {
        stream_abort(stream_id_);
    }
    if (mounted_) {
        esp_vfs_littlefs_unregister(PETS_PART);
        mounted_ = false;
    }
    maintenance_done_ = false;

    const esp_err_t fmt_err = esp_littlefs_format(PETS_PART);
    if (fmt_err != ESP_OK) {
        ESP_LOGE(TAG, "Explicit LittleFS format failed (%s)", esp_err_to_name(fmt_err));
        health_ = hal::StorageHealth::Error;
        return false;
    }

    esp_vfs_littlefs_conf_t conf{};
    conf.base_path = PETS_MOUNT;
    conf.partition_label = PETS_PART;
    conf.format_if_mount_failed = false;
    conf.dont_mount = false;
    const esp_err_t reg_err = esp_vfs_littlefs_register(&conf);
    if (reg_err != ESP_OK) {
        ESP_LOGE(TAG, "LittleFS remount after format failed (%s)", esp_err_to_name(reg_err));
        health_ = hal::StorageHealth::Error;
        return false;
    }

    mounted_ = true;
    health_ = hal::StorageHealth::Ok;
    ensure_plugin_dirs();
    maintenance_done_ = true;
    ESP_LOGI(TAG, "LittleFS '%s' formatted and remounted cleanly", PETS_PART);
    return true;
}

void LittleFsPetStore::post_ota_confirm_maintenance() {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (is_ota_pending_verify()) {
        return;
    }
    if (!mounted_ && health_ == hal::StorageHealth::Unmounted) {
        mount();
    }
    if (!mounted_ || maintenance_done_) {
        return;
    }
    ensure_plugin_dirs();
    clean_stale_tmp_in_dir(PETS_MOUNT);
    clean_stale_tmp_in_dir(FOODS_DIR);
    clean_stale_tmp_in_dir(GAMES_DIR);
    maintenance_done_ = true;
}

bool LittleFsPetStore::usage(size_t& total_bytes, size_t& used_bytes) const {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    total_bytes = 0;
    used_bytes = 0;
    if (!mounted_) return false;
    return esp_littlefs_info(PETS_PART, &total_bytes, &used_bytes) == ESP_OK;
}

void LittleFsPetStore::scan(hal::Platform::PetScanVisitor visitor, void* ctx) const {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!mounted_ || !visitor) return;
    // Multi-pass bounded stack-allocated batch scan: zero heap vector, DIR closed BEFORE invoking visitor,
    // and stable skip cursor ensures >32 corrupt files can never starve valid plugins.
    constexpr size_t BATCH_CAP = 16u;
    size_t skip = 0;
    while (true) {
        DIR* dir = opendir(PETS_MOUNT);
        if (!dir) return;

        hal::PetPackMeta items[BATCH_CAP]{};
        size_t count = 0;
        size_t seen = 0;
        bool more = false;
        while (true) {
            struct dirent* ent = readdir(dir);
            if (!ent) break;
            const size_t namelen = std::strlen(ent->d_name);
            if (namelen <= 5 || std::strcmp(ent->d_name + namelen - 5, ".tspr") != 0) {
                continue;
            }
            const size_t stem_len = namelen - 5;
            if (stem_len == 0 || stem_len > 15) continue;

            char id_buf[16]{};
            std::memcpy(id_buf, ent->d_name, stem_len);
            if (!valid_slug(id_buf) || std::strcmp(id_buf, "mochi") == 0) {
                continue;
            }

            char fullpath[64]{};
            std::snprintf(fullpath, sizeof(fullpath), "%s/%s.tspr", PETS_MOUNT, id_buf);
            struct stat st{};
            if (stat(fullpath, &st) != 0 || st.st_size < 12 || static_cast<size_t>(st.st_size) > MAX_TSPR_BYTES) {
                continue;
            }

            if (seen < skip) {
                ++seen;
                continue;
            }
            if (count >= BATCH_CAP) {
                more = true;
                break;
            }

            hal::PetPackMeta& meta = items[count++];
            meta = hal::PetPackMeta{};
            std::strncpy(meta.id, id_buf, sizeof(meta.id) - 1);
            for (size_t i = 0; i < stem_len && i < sizeof(meta.name) - 1; ++i) {
                const char c = id_buf[i];
                meta.name[i] = (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
            }
            meta.size = static_cast<uint32_t>(st.st_size);
            ++seen;
        }
        closedir(dir);

        bool keep_going = true;
        for (size_t i = 0; i < count; ++i) {
            if (!visitor(items[i], ctx)) {
                keep_going = false;
                break;
            }
        }
        if (!keep_going || !more || count == 0) {
            break;
        }
        skip += count;
    }
}

size_t LittleFsPetStore::list(hal::PetPackMeta* out_list, size_t max_count) const {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!mounted_ || !out_list || max_count == 0) return 0;
    struct CollectCtx {
        hal::PetPackMeta* out;
        size_t cap;
        size_t count;
    };
    CollectCtx c{out_list, max_count, 0};
    scan([](const hal::PetPackMeta& meta, void* raw) -> bool {
        auto* cc = static_cast<CollectCtx*>(raw);
        if (cc->count >= cc->cap) return false;
        cc->out[cc->count++] = meta;
        return cc->count < cc->cap;
    }, &c);
    return c.count;
}

bool LittleFsPetStore::read(const char* id, uint8_t* dst, size_t max_len, size_t& out_len) const {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    out_len = 0;
    if (!mounted_ || !valid_slug(id) || !dst || max_len == 0) return false;

    char path[64]{};
    std::snprintf(path, sizeof(path), "%s/%s.tspr", PETS_MOUNT, id);
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;

    std::fseek(f, 0, SEEK_END);
    const long sz = std::ftell(f);
    if (sz <= 0 || static_cast<size_t>(sz) > max_len) {
        std::fclose(f);
        return false;
    }
    std::fseek(f, 0, SEEK_SET);
    const size_t rd = std::fread(dst, 1, static_cast<size_t>(sz), f);
    std::fclose(f);
    if (rd != static_cast<size_t>(sz)) return false;
    out_len = rd;
    return true;
}

bool LittleFsPetStore::stream_read(const char* id, hal::Platform::PetStreamChunkVisitor visitor, void* ctx) const {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!mounted_ || !valid_slug(id) || !visitor) return false;

    char path[64]{};
    std::snprintf(path, sizeof(path), "%s/%s.tspr", PETS_MOUNT, id);
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;

    std::fseek(f, 0, SEEK_END);
    const long sz = std::ftell(f);
    if (sz < 12 || static_cast<size_t>(sz) > MAX_TSPR_BYTES) {
        std::fclose(f);
        return false;
    }
    std::fseek(f, 0, SEEK_SET);

    uint8_t buf[2048];
    size_t remaining = static_cast<size_t>(sz);
    bool ok = true;
    while (remaining > 0) {
        const size_t want = std::min(sizeof(buf), remaining);
        const size_t rd = std::fread(buf, 1, want, f);
        if (rd != want || !visitor(buf, rd, ctx)) {
            ok = false;
            break;
        }
        remaining -= rd;
    }
    std::fclose(f);
    return ok;
}

bool LittleFsPetStore::write(const char* id, const uint8_t* src, size_t len) {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!mounted_ || is_ota_pending_verify() || !valid_slug(id) || !src || len == 0 || len > MAX_TSPR_BYTES) return false;
    if (!stream_open(id)) return false;
    if (!stream_write(src, len)) {
        stream_abort(id);
        return false;
    }
    return stream_commit(id);
}

bool LittleFsPetStore::remove(const char* id) {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!mounted_ || is_ota_pending_verify() || !valid_slug(id) || std::strcmp(id, "mochi") == 0) return false;
    char path[64]{};
    std::snprintf(path, sizeof(path), "%s/%s.tspr", PETS_MOUNT, id);
    return (unlink(path) == 0 || errno == ENOENT);
}

bool LittleFsPetStore::stream_open(const char* id) {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!mounted_ || is_ota_pending_verify() || !valid_slug(id) || std::strcmp(id, "mochi") == 0) return false;
    if (stream_fp_) {
        // Refuse overlapping stream transactions instead of silently clobbering an active upload
        return false;
    }

    char tmp_path[64]{};
    std::snprintf(tmp_path, sizeof(tmp_path), "%s/%s.tmp", PETS_MOUNT, id);
    // Open "w+b" so stream_read_staged() can pre-decode the staged `.tmp` BEFORE rename() using the same handle!
    stream_fp_ = std::fopen(tmp_path, "w+b");
    if (!stream_fp_) {
        return false;
    }
    stream_written_ = 0;
    std::memset(stream_id_, 0, sizeof(stream_id_));
    std::strncpy(stream_id_, id, sizeof(stream_id_) - 1);
    return true;
}

bool LittleFsPetStore::stream_write(const uint8_t* chunk, size_t len) {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!stream_fp_ || is_ota_pending_verify() || (!chunk && len > 0)) return false;
    if (len == 0) return true;
    if (stream_written_ + len > MAX_TSPR_BYTES) return false;
    const size_t wr = std::fwrite(chunk, 1, len, stream_fp_);
    if (wr != len) return false;
    stream_written_ += wr;
    return true;
}

bool LittleFsPetStore::stream_read_staged(const char* id, hal::Platform::PetStreamChunkVisitor visitor, void* ctx) {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!stream_fp_ || !visitor || !id || std::strcmp(id, stream_id_) != 0 || stream_written_ < 12) {
        return false;
    }
    if (std::fflush(stream_fp_) != 0 || std::fseek(stream_fp_, 0, SEEK_SET) != 0) {
        return false;
    }
    uint8_t buf[2048];
    size_t remaining = stream_written_;
    bool ok = true;
    while (remaining > 0) {
        const size_t want = std::min(sizeof(buf), remaining);
        const size_t rd = std::fread(buf, 1, want, stream_fp_);
        if (rd != want || !visitor(buf, rd, ctx)) {
            ok = false;
            break;
        }
        remaining -= rd;
    }
    if (std::fseek(stream_fp_, 0, SEEK_END) != 0) {
        ok = false;
    }
    return ok;
}

bool LittleFsPetStore::stream_commit(const char* id, bool allow_overwrite, bool* out_exists_conflict) {
    if (out_exists_conflict) *out_exists_conflict = false;
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!stream_fp_ || is_ota_pending_verify() || !id || std::strcmp(id, stream_id_) != 0 || stream_written_ == 0) {
        if (id && std::strcmp(id, stream_id_) == 0) {
            stream_abort(stream_id_);
        }
        return false;
    }
    char tmp_path[64]{};
    char dst_path[64]{};
    std::snprintf(tmp_path, sizeof(tmp_path), "%s/%s.tmp", PETS_MOUNT, stream_id_);
    std::snprintf(dst_path, sizeof(dst_path), "%s/%s.tspr", PETS_MOUNT, stream_id_);

    const bool flush_ok = (std::fflush(stream_fp_) == 0);
    const bool sync_ok = flush_ok && (fsync(fileno(stream_fp_)) == 0);
    const bool close_ok = (std::fclose(stream_fp_) == 0);
    stream_fp_ = nullptr;
    stream_written_ = 0;
    stream_id_[0] = '\0';

    if (!flush_ok || !sync_ok || !close_ok) {
        unlink(tmp_path);
        return false;
    }
    if (!allow_overwrite) {
        // Atomic on-disk existence check under io_mutex_ right before rename():
        // prevents silently replacing an unindexed .tspr already on LittleFS, and fails closed on stat I/O errors.
        struct stat st{};
        if (stat(dst_path, &st) == 0) {
            if (out_exists_conflict) *out_exists_conflict = true;
            unlink(tmp_path);
            return false;
        }
        if (errno != ENOENT) {
            unlink(tmp_path);
            return false;
        }
    }
    if (rename(tmp_path, dst_path) != 0) {
        unlink(tmp_path);
        return false;
    }
    return true;
}

void LittleFsPetStore::stream_abort(const char* id) {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    // Refuse foreign callers aborting a different active stream transaction
    if (stream_fp_ && id && id[0] != '\0' && std::strcmp(id, stream_id_) != 0) {
        return;
    }
    char tmp_id[16]{};
    if (stream_id_[0] != '\0') {
        std::strncpy(tmp_id, stream_id_, sizeof(tmp_id) - 1);
    } else if (id && valid_slug(id)) {
        std::strncpy(tmp_id, id, sizeof(tmp_id) - 1);
    }
    if (stream_fp_) {
        std::fclose(stream_fp_);
        stream_fp_ = nullptr;
    }
    stream_written_ = 0;
    stream_id_[0] = '\0';
    if (tmp_id[0] != '\0') {
        char tmp_path[64]{};
        std::snprintf(tmp_path, sizeof(tmp_path), "%s/%s.tmp", PETS_MOUNT, tmp_id);
        unlink(tmp_path);
    }
}

void LittleFsPetStore::scan_foods(hal::Platform::FoodScanVisitor visitor, void* ctx) const {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!mounted_ || !visitor) return;
    constexpr size_t BATCH_CAP = 16u;
    size_t skip = 0;
    while (true) {
        DIR* dir = opendir(FOODS_DIR);
        if (!dir) return;

        hal::FoodPackMeta items[BATCH_CAP]{};
        size_t count = 0;
        size_t seen = 0;
        bool more = false;
        while (true) {
            struct dirent* ent = readdir(dir);
            if (!ent) break;
            const size_t namelen = std::strlen(ent->d_name);
            if (namelen <= 4 || std::strcmp(ent->d_name + namelen - 4, ".mfd") != 0) {
                continue;
            }
            const size_t stem_len = namelen - 4;
            if (stem_len == 0 || stem_len > 15) continue;

            char id_buf[16]{};
            std::memcpy(id_buf, ent->d_name, stem_len);
            if (!valid_slug(id_buf) || is_reserved_food_slug(id_buf)) {
                continue;
            }

            char fullpath[64]{};
            std::snprintf(fullpath, sizeof(fullpath), "%s/%s.mfd", FOODS_DIR, id_buf);
            struct stat st{};
            if (stat(fullpath, &st) != 0 ||
                static_cast<size_t>(st.st_size) < MIN_MFD_BYTES ||
                static_cast<size_t>(st.st_size) > MAX_MFD_BYTES) {
                continue;
            }

            if (seen < skip) {
                ++seen;
                continue;
            }
            if (count >= BATCH_CAP) {
                more = true;
                break;
            }

            hal::FoodPackMeta& meta = items[count++];
            meta = hal::FoodPackMeta{};
            std::strncpy(meta.id, id_buf, sizeof(meta.id) - 1);
            meta.size = static_cast<uint32_t>(st.st_size);
            ++seen;
        }
        closedir(dir);

        bool keep_going = true;
        for (size_t i = 0; i < count; ++i) {
            if (!visitor(items[i], ctx)) {
                keep_going = false;
                break;
            }
        }
        if (!keep_going || !more || count == 0) {
            break;
        }
        skip += count;
    }
}

bool LittleFsPetStore::read_food(const char* id, uint8_t* dst, size_t max_len, size_t& out_len) const {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    out_len = 0;
    if (!mounted_ || !valid_slug(id) || is_reserved_food_slug(id) || !dst || max_len == 0) return false;

    char path[64]{};
    std::snprintf(path, sizeof(path), "%s/%s.mfd", FOODS_DIR, id);
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;

    std::fseek(f, 0, SEEK_END);
    const long sz = std::ftell(f);
    if (sz < static_cast<long>(MIN_MFD_BYTES) || static_cast<size_t>(sz) > max_len || static_cast<size_t>(sz) > MAX_MFD_BYTES) {
        std::fclose(f);
        return false;
    }
    std::fseek(f, 0, SEEK_SET);
    const size_t rd = std::fread(dst, 1, static_cast<size_t>(sz), f);
    std::fclose(f);
    if (rd != static_cast<size_t>(sz)) return false;
    out_len = rd;
    return true;
}

bool LittleFsPetStore::write_food(
    const char* id,
    const uint8_t* src,
    size_t len,
    bool allow_overwrite,
    bool* out_exists_conflict
) {
    if (out_exists_conflict) *out_exists_conflict = false;
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!mounted_ || is_ota_pending_verify() || !valid_slug(id) || is_reserved_food_slug(id) ||
        !src || len < MIN_MFD_BYTES || len > MAX_MFD_BYTES) {
        return false;
    }
    ensure_plugin_dirs();

    char tmp_path[64]{};
    char dst_path[64]{};
    std::snprintf(tmp_path, sizeof(tmp_path), "%s/%s.tmp", FOODS_DIR, id);
    std::snprintf(dst_path, sizeof(dst_path), "%s/%s.mfd", FOODS_DIR, id);

    if (!allow_overwrite) {
        struct stat st{};
        if (stat(dst_path, &st) == 0) {
            if (out_exists_conflict) *out_exists_conflict = true;
            return false;
        }
        if (errno != ENOENT) {
            return false;
        }
    }

    FILE* f = std::fopen(tmp_path, "wb");
    if (!f) return false;
    const size_t wr = std::fwrite(src, 1, len, f);
    const bool flush_ok = (wr == len) && (std::fflush(f) == 0);
    const bool sync_ok = flush_ok && (fsync(fileno(f)) == 0);
    const bool close_ok = (std::fclose(f) == 0);
    if (!flush_ok || !sync_ok || !close_ok) {
        unlink(tmp_path);
        return false;
    }
    if (!allow_overwrite) {
        struct stat st{};
        if (stat(dst_path, &st) == 0) {
            if (out_exists_conflict) *out_exists_conflict = true;
            unlink(tmp_path);
            return false;
        }
        if (errno != ENOENT) {
            unlink(tmp_path);
            return false;
        }
    }
    if (rename(tmp_path, dst_path) != 0) {
        unlink(tmp_path);
        return false;
    }
    return true;
}

bool LittleFsPetStore::remove_food(const char* id) {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!mounted_ || is_ota_pending_verify() || !valid_slug(id) || is_reserved_food_slug(id)) {
        return false;
    }
    char path[64]{};
    std::snprintf(path, sizeof(path), "%s/%s.mfd", FOODS_DIR, id);
    return (unlink(path) == 0 || errno == ENOENT);
}

void LittleFsPetStore::scan_games(hal::Platform::GameScanVisitor visitor, void* ctx) const {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!mounted_ || !visitor) return;
    // Multi-pass bounded stack-allocated batch scan: zero heap vector, DIR closed BEFORE invoking visitor,
    // and stable skip cursor ensures corrupt files never starve valid `.mgm` plugins.
    constexpr size_t BATCH_CAP = 16u;
    size_t skip = 0;
    while (true) {
        DIR* dir = opendir(GAMES_DIR);
        if (!dir) return;

        hal::GamePackMeta items[BATCH_CAP]{};
        size_t count = 0;
        size_t seen = 0;
        bool more = false;
        while (true) {
            struct dirent* ent = readdir(dir);
            if (!ent) break;
            const size_t namelen = std::strlen(ent->d_name);
            if (namelen <= 4 || std::strcmp(ent->d_name + namelen - 4, ".mgm") != 0) {
                continue;
            }
            const size_t stem_len = namelen - 4;
            if (stem_len == 0 || stem_len > 15) continue;

            char id_buf[16]{};
            std::memcpy(id_buf, ent->d_name, stem_len);
            if (!valid_slug(id_buf) || is_reserved_game_slug(id_buf)) {
                continue;
            }

            char fullpath[64]{};
            std::snprintf(fullpath, sizeof(fullpath), "%s/%s.mgm", GAMES_DIR, id_buf);
            struct stat st{};
            if (stat(fullpath, &st) != 0 ||
                static_cast<size_t>(st.st_size) < MIN_MGM_BYTES ||
                static_cast<size_t>(st.st_size) > MAX_MGM_BYTES) {
                continue;
            }

            if (seen < skip) {
                ++seen;
                continue;
            }
            if (count >= BATCH_CAP) {
                more = true;
                break;
            }

            hal::GamePackMeta& meta = items[count++];
            meta = hal::GamePackMeta{};
            std::strncpy(meta.id, id_buf, sizeof(meta.id) - 1);
            meta.size = static_cast<uint32_t>(st.st_size);
            ++seen;
        }
        closedir(dir);

        bool keep_going = true;
        for (size_t i = 0; i < count; ++i) {
            if (!visitor(items[i], ctx)) {
                keep_going = false;
                break;
            }
        }
        if (!keep_going || !more || count == 0) {
            break;
        }
        skip += count;
    }
}

bool LittleFsPetStore::read_game(const char* id, uint8_t* dst, size_t max_len, size_t& out_len) const {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    out_len = 0;
    if (!mounted_ || !valid_slug(id) || is_reserved_game_slug(id) || !dst || max_len == 0) return false;

    char path[64]{};
    std::snprintf(path, sizeof(path), "%s/%s.mgm", GAMES_DIR, id);
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;

    std::fseek(f, 0, SEEK_END);
    const long sz = std::ftell(f);
    if (sz < static_cast<long>(MIN_MGM_BYTES) || static_cast<size_t>(sz) > max_len || static_cast<size_t>(sz) > MAX_MGM_BYTES) {
        std::fclose(f);
        return false;
    }
    std::fseek(f, 0, SEEK_SET);
    const size_t rd = std::fread(dst, 1, static_cast<size_t>(sz), f);
    std::fclose(f);
    if (rd != static_cast<size_t>(sz)) return false;
    out_len = rd;
    return true;
}

bool LittleFsPetStore::write_game(
    const char* id,
    const uint8_t* src,
    size_t len,
    bool allow_overwrite,
    bool* out_exists_conflict
) {
    if (out_exists_conflict) *out_exists_conflict = false;
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!mounted_ || is_ota_pending_verify() || !valid_slug(id) || is_reserved_game_slug(id) ||
        !src || len < MIN_MGM_BYTES || len > MAX_MGM_BYTES) {
        return false;
    }
    ensure_plugin_dirs();

    char tmp_path[64]{};
    char dst_path[64]{};
    std::snprintf(tmp_path, sizeof(tmp_path), "%s/%s.tmp", GAMES_DIR, id);
    std::snprintf(dst_path, sizeof(dst_path), "%s/%s.mgm", GAMES_DIR, id);

    if (!allow_overwrite) {
        struct stat st{};
        if (stat(dst_path, &st) == 0) {
            if (out_exists_conflict) *out_exists_conflict = true;
            return false;
        }
        if (errno != ENOENT) {
            return false;
        }
    }

    FILE* f = std::fopen(tmp_path, "wb");
    if (!f) return false;
    const size_t wr = std::fwrite(src, 1, len, f);
    const bool flush_ok = (wr == len) && (std::fflush(f) == 0);
    const bool sync_ok = flush_ok && (fsync(fileno(f)) == 0);
    const bool close_ok = (std::fclose(f) == 0);
    if (!flush_ok || !sync_ok || !close_ok) {
        unlink(tmp_path);
        return false;
    }
    if (!allow_overwrite) {
        struct stat st{};
        if (stat(dst_path, &st) == 0) {
            if (out_exists_conflict) *out_exists_conflict = true;
            unlink(tmp_path);
            return false;
        }
        if (errno != ENOENT) {
            unlink(tmp_path);
            return false;
        }
    }
    if (rename(tmp_path, dst_path) != 0) {
        unlink(tmp_path);
        return false;
    }
    return true;
}

bool LittleFsPetStore::remove_game(const char* id) {
    std::lock_guard<std::recursive_mutex> lk(io_mutex_);
    if (!mounted_ || is_ota_pending_verify() || !valid_slug(id) || is_reserved_game_slug(id)) {
        return false;
    }
    char path[64]{};
    std::snprintf(path, sizeof(path), "%s/%s.mgm", GAMES_DIR, id);
    // Treat ENOENT as already absent so stale in-RAM entries can always be cleaned up
    return (unlink(path) == 0 || errno == ENOENT);
}

} // namespace tama::esp32
