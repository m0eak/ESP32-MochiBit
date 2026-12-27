#pragma once
#include <cstddef>
#include <cstdint>

namespace tama::hal {

enum class TouchKind : uint8_t {
    None = 0,
    Down,
    Move,
    Up,
};

struct TouchEvent {
    TouchKind kind = TouchKind::None;
    int16_t x = 0;  // Physical screen X coordinate (0 .. display_geometry().width - 1)
    int16_t y = 0;  // Physical screen Y coordinate (0 .. display_geometry().height - 1)
};

enum class ButtonId : uint8_t {
    User = 0,      // GPIO18 on Waveshare 2.16" (cycles visual theme)
    Boot = 1,      // GPIO0 (toggles StatsOverlay / back)
    Power = 2,     // PWR button
    NavLeft = 3,   // 3-button / encoder navigation: previous item or decrement value
    NavRight = 4,  // 3-button / encoder navigation: next item or increment value
    NavOk = 5,     // 3-button navigation: confirm / activate focused item
    NavBack = 6,   // Optional 4th / cancel button: back to previous scene
};

struct ButtonEvent {
    ButtonId id = ButtonId::User;
    bool pressed = false;
};

struct ImuSample {
    bool shook = false;
    uint32_t step_delta = 0;
};

struct DateTime {
    uint64_t epoch_sec = 0;  // Unix seconds from PCF85063 RTC
    uint8_t hour = 12;       // 0..23 local hour (for day/night sleep cycle)
    uint8_t minute = 0;      // 0..59
};

struct PowerStatus {
    uint8_t battery_percent = 100;
    bool charging = false;
};

// Physical panel description used by DotBlitter to compute integer dot-matrix viewport & touch mapping.
struct DisplayGeometry {
    int width = 480;
    int height = 480;
    bool round_screen = false;  // Inscribed square safe area for circular AMOLED/LCD panels
    bool even_align = false;    // Enforce even window coordinates (e.g. CO5300 QSPI panels)
};

// Metadata for a hot-loadable external .tspr pet pack stored in LittleFS / TF card.
struct PetPackMeta {
    char id[16]{};
    char name[12]{};
    uint32_t size = 0;
};

// Metadata for a hot-loadable external .mfd food pack stored in LittleFS `/pets/foods/<id>.mfd`.
struct FoodPackMeta {
    char id[16]{};
    uint32_t size = 0;
};

// Metadata for a hot-loadable external .mgm mini-game pack stored in LittleFS `/pets/games/<id>.mgm`.
struct GamePackMeta {
    char id[16]{};
    uint32_t size = 0;
};

// LittleFS `/pets` storage health state (distinguishes non-destructive mount failure from clean/unmounted).
enum class StorageHealth : uint8_t {
    Unmounted = 0,
    Ok = 1,
    CorruptNeedsFormat = 2,
    Error = 3,
};

// Runtime Wi-Fi portal status displayed on the watch WifiSync screen (LAN STA or MOCHI-AP fallback).
struct WifiPortalInfo {
    bool active = false;
    bool sta_connected = false;
    bool sta_connecting = false;
    char ssid[16] = "MOCHI-AP";
    char ip[16] = "192.168.4.1";
    char pin[5]{};
    char ap_pass[16]{};  // WPA2-PSK SoftAP password (e.g. "MOCHI4829")
};

struct Platform {
    virtual ~Platform() = default;

    // Called once at the beginning of each app tick (allows hardware adapters to sample I2C once/frame).
    virtual void begin_frame() {}

    // Physical panel geometry for dynamic DisplayViewport calculation.
    virtual DisplayGeometry display_geometry() const { return {480, 480, false, false}; }

    // --- Band-streaming display path (preferred on embedded ESP32: zero full-frame PSRAM required!) ---
    // Return true to have TamagotchiApp stream horizontal bands directly into internal DMA RAM.
    virtual bool supports_band_streaming() const { return false; }
    virtual int band_rows() const { return 40; }
    // Return writable DMA band buffer of at least (display_geometry().width * band_rows()) uint16_t pixels,
    // or nullptr if the previous DMA transfer is still busy (skips frame safely without corrupting buffer).
    virtual uint16_t* acquire_band_buffer() { return nullptr; }
    // Flush one physical row band [y0, y0 + rows) of full panel width to the display.
    virtual void flush_band(int /*y0*/, int /*rows*/, const uint16_t* /*band_rgb565*/) {}

    // --- Full-framebuffer display path (PC headless / SDL2 / unit tests) ---
    // Return writable RGB565 back-buffer (width * height), or nullptr when using band streaming.
    virtual uint16_t* framebuffer() { return nullptr; }
    virtual void present_frame(const uint16_t* /*fb_rgb565*/, int /*width*/, int /*height*/) {}

    // Non-blocking input polling. Return true if an event was popped.
    virtual bool poll_touch(TouchEvent& out) = 0;
    virtual bool poll_button(ButtonEvent& out) = 0;
    virtual ImuSample poll_imu() = 0;

    // Time & power status.
    virtual DateTime now() = 0;
    // Optional hook to update hardware RTC (PCF85063) & timezone when user edits Settings or receives POST /api/time.
    virtual void set_clock(uint64_t /*epoch_sec*/, uint8_t /*local_hour*/, uint8_t /*local_minute*/, int16_t /*tz_offset_min*/) {}
    // Optional hook so platforms apply saved NVS timezone offset on cold boot before calling now().
    virtual void set_tz_offset(int16_t /*tz_offset_min*/) {}
    // Optional hint from loaded save so platforms without a valid RTC never jump backward on cold boot.
    virtual void sync_fallback_epoch(uint64_t /*min_epoch_sec*/) {}

    virtual PowerStatus power_status() = 0;

    // Optional mono 16kHz PCM audio output (int16 samples) & hardware DAC volume (0..100%).
    virtual void push_audio_pcm(const int16_t* samples, size_t count) = 0;
    virtual void set_audio_volume(uint8_t /*percent*/) {}

    // Dual-slot persistent binary storage (slot = 0 or 1).
    virtual bool storage_read(uint8_t slot, void* dst, size_t len) = 0;
    virtual bool storage_write(uint8_t slot, const void* src, size_t len) = 0;

    // Screen power & brightness control for AMOLED burn-in protection, comfort, and battery life.
    virtual void set_display_power(bool on) = 0;
    virtual void set_display_brightness(uint8_t /*percent*/) {}

    // Option 3 pet-pack persistence & Wi-Fi portal hooks (LittleFS + esp_http_server on ESP32-S3).
    // Default implementations return false so unimplemented hardware platforms never falsely report success.
    virtual bool set_wifi_portal(bool /*on*/) { return false; }
    virtual WifiPortalInfo wifi_portal_info() const { return {}; }
    virtual bool has_pet_store() const { return false; }
    virtual StorageHealth pet_store_health() const {
        return has_pet_store() ? StorageHealth::Ok : StorageHealth::Unmounted;
    }
    virtual bool pet_store_format() { return false; }
    virtual void pet_store_post_ota_confirm() {}
    virtual bool pet_store_usage(size_t& total_bytes, size_t& used_bytes) const {
        total_bytes = 0;
        used_bytes = 0;
        return false;
    }
    virtual size_t pet_store_list(PetPackMeta* /*out_list*/, size_t /*max_count*/) { return 0; }
    // Unbounded directory scan: invokes `visitor(meta, ctx)` for every candidate `.tspr` file
    // until `visitor` returns false or the store ends (prevents corrupt files from starving valid pets).
    using PetScanVisitor = bool (*)(const PetPackMeta& meta, void* ctx);
    virtual void pet_store_scan(PetScanVisitor visitor, void* ctx) {
        if (!visitor) return;
        PetPackMeta buf[32]{};
        const size_t n = pet_store_list(buf, 32);
        for (size_t i = 0; i < n; ++i) {
            if (!visitor(buf[i], ctx)) break;
        }
    }
    virtual bool pet_store_read(const char* /*id*/, uint8_t* /*dst*/, size_t /*max_len*/, size_t& out_len) {
        out_len = 0;
        return false;
    }
    // Low-RAM streaming read API: streams `.tspr` bytes in small chunks (e.g. 2 KiB) so 0-PSRAM boards
    // decode directly into PetPack without allocating a simultaneous 36.9 KiB raw file buffer.
    virtual bool supports_pet_stream_read() const { return false; }
    using PetStreamChunkVisitor = bool (*)(const uint8_t* chunk, size_t len, void* ctx);
    virtual bool pet_store_stream_read(const char* /*id*/, PetStreamChunkVisitor /*visitor*/, void* /*ctx*/) {
        return false;
    }
    virtual bool pet_store_write(const char* /*id*/, const uint8_t* /*src*/, size_t /*len*/) { return false; }
    virtual bool pet_store_delete(const char* /*id*/) { return false; }

    // Optional low-RAM streaming write API (used by WifiPortal to stream 2 KiB chunks directly to `.tmp`).
    virtual bool pet_store_stream_open(const char* /*id*/) { return false; }
    virtual bool pet_store_stream_write(const uint8_t* /*chunk*/, size_t /*len*/) { return false; }
    virtual bool pet_store_stream_read_staged(const char* /*id*/, PetStreamChunkVisitor /*visitor*/, void* /*ctx*/) {
        return false;
    }
    virtual bool pet_store_stream_commit(
        const char* /*id*/,
        bool /*allow_overwrite*/ = true,
        bool* out_exists_conflict = nullptr
    ) {
        if (out_exists_conflict) *out_exists_conflict = false;
        return false;
    }
    virtual void pet_store_stream_abort(const char* /*id*/) {}

    // External `.mfd` food plugin persistence under `/pets/foods/<id>.mfd` (max 2048 B, atomic tmp->rename).
    using FoodScanVisitor = bool (*)(const FoodPackMeta& meta, void* ctx);
    virtual void food_store_scan(FoodScanVisitor /*visitor*/, void* /*ctx*/) {}
    virtual bool food_store_read(const char* /*id*/, uint8_t* /*dst*/, size_t /*max_len*/, size_t& out_len) {
        out_len = 0;
        return false;
    }
    virtual bool food_store_write(
        const char* /*id*/,
        const uint8_t* /*src*/,
        size_t /*len*/,
        bool /*allow_overwrite*/ = true,
        bool* out_exists_conflict = nullptr
    ) {
        if (out_exists_conflict) *out_exists_conflict = false;
        return false;
    }
    virtual bool food_store_delete(const char* /*id*/) { return false; }

    // External `.mgm` mini-game plugin persistence under `/pets/games/<id>.mgm` (max 8192 B, atomic tmp->rename).
    using GameScanVisitor = bool (*)(const GamePackMeta& meta, void* ctx);
    virtual void game_store_scan(GameScanVisitor /*visitor*/, void* /*ctx*/) {}
    virtual bool game_store_read(const char* /*id*/, uint8_t* /*dst*/, size_t /*max_len*/, size_t& out_len) {
        out_len = 0;
        return false;
    }
    virtual bool game_store_write(
        const char* /*id*/,
        const uint8_t* /*src*/,
        size_t /*len*/,
        bool /*allow_overwrite*/ = true,
        bool* out_exists_conflict = nullptr
    ) {
        if (out_exists_conflict) *out_exists_conflict = false;
        return false;
    }
    virtual bool game_store_delete(const char* /*id*/) { return false; }

    // Optional monotonic microsecond clock for MochiVM 15ms wall-clock budget guard.
    // Returns 0 if unavailable (VM falls back to deterministic instruction/draw/pixel budgets).
    virtual uint64_t monotonic_us() const { return 0ULL; }
};

} // namespace tama::hal
