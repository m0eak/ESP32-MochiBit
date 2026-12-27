#pragma once
#include "mochi_esp_common/board_contract.hpp"
#include "mochi_esp_common/littlefs_pet_store.hpp"
#include "esp_timer.h"

#include <cstddef>
#include <cstdint>

namespace tama::esp32 {

// Reference 4 MiB Flash / PSRAM-less ESP32-S3 board driver:
// - Display: Generic 240x240 ST7789 SPI LCD (exact 3x integer dot-matrix scaling of 80x80)
//            Direct 40-row internal DMA band streaming (19.2 KB RAM, 0 PSRAM required!)
// - Input:   3 active-low GPIO buttons (NavLeft / NavRight / NavOk; long-press NavOk -> NavBack)
// - Storage: Shared NVS dual-slot CRC32 save + LittleFS `/pets` streaming .tspr store
// - Portal:  Full 4-Tab Wi-Fi APSTA + Community Store + Zero-Server Web OTA
class St7789_240_3BtnPlatform final : public BoardPlatform {
public:
    static constexpr int PANEL_W = 240;
    static constexpr int PANEL_H = 240;
    static constexpr int DMA_BAND_ROWS = 40;  // 6 bands * 40 rows = 240 (19.2 KB internal DMA RAM)

    bool init() override;
    bool display_byte_swap() const override { return true; }

    bool last_frame_flushed_cleanly() const override {
        return frame_band_ok_ && bands_flushed_in_frame_ >= (PANEL_H / DMA_BAND_ROWS);
    }

    hal::DisplayGeometry display_geometry() const override { return {PANEL_W, PANEL_H, false, false}; }
    void begin_frame() override;
    bool supports_band_streaming() const override { return true; }
    int band_rows() const override { return DMA_BAND_ROWS; }
    uint16_t* acquire_band_buffer() override;
    void flush_band(int y0, int rows, const uint16_t* band_rgb565) override;
    bool poll_touch(hal::TouchEvent& out) override;
    bool poll_button(hal::ButtonEvent& out) override;
    hal::ImuSample poll_imu() override { return {}; }
    hal::DateTime now() override;
    void set_clock(uint64_t epoch_sec, uint8_t local_hour, uint8_t local_minute, int16_t tz_offset_min) override;
    void set_tz_offset(int16_t tz_offset_min) override { tz_offset_min_ = tz_offset_min; }
    void sync_fallback_epoch(uint64_t min_epoch_sec) override;
    hal::PowerStatus power_status() override { return {100, true}; }
    void push_audio_pcm(const int16_t*, size_t) override {}
    bool storage_read(uint8_t slot, void* dst, size_t len) override;
    bool storage_write(uint8_t slot, const void* src, size_t len) override;
    void set_display_power(bool on) override;
    void set_display_brightness(uint8_t percent) override;

    bool has_pet_store() const override { return pet_store_.is_mounted(); }
    hal::StorageHealth pet_store_health() const override { return pet_store_.health(); }
    bool pet_store_format() override { return pet_store_.format_and_remount(); }
    void pet_store_post_ota_confirm() override { pet_store_.post_ota_confirm_maintenance(); }
    bool pet_store_usage(size_t& total_bytes, size_t& used_bytes) const override {
        return pet_store_.usage(total_bytes, used_bytes);
    }
    size_t pet_store_list(hal::PetPackMeta* out_list, size_t max_count) override {
        return pet_store_.list(out_list, max_count);
    }
    void pet_store_scan(hal::Platform::PetScanVisitor visitor, void* ctx) override {
        pet_store_.scan(visitor, ctx);
    }
    bool pet_store_read(const char* id, uint8_t* dst, size_t max_len, size_t& out_len) override {
        return pet_store_.read(id, dst, max_len, out_len);
    }
    bool supports_pet_stream_read() const override { return true; }
    bool pet_store_stream_read(const char* id, hal::Platform::PetStreamChunkVisitor visitor, void* ctx) override {
        return pet_store_.stream_read(id, visitor, ctx);
    }
    bool pet_store_write(const char* id, const uint8_t* src, size_t len) override {
        return pet_store_.write(id, src, len);
    }
    bool pet_store_delete(const char* id) override {
        return pet_store_.remove(id);
    }
    bool pet_store_stream_open(const char* id) override {
        return pet_store_.stream_open(id);
    }
    bool pet_store_stream_write(const uint8_t* chunk, size_t len) override {
        return pet_store_.stream_write(chunk, len);
    }
    bool pet_store_stream_read_staged(const char* id, hal::Platform::PetStreamChunkVisitor visitor, void* ctx) override {
        return pet_store_.stream_read_staged(id, visitor, ctx);
    }
    bool pet_store_stream_commit(const char* id, bool allow_overwrite = true, bool* out_exists_conflict = nullptr) override {
        return pet_store_.stream_commit(id, allow_overwrite, out_exists_conflict);
    }
    void pet_store_stream_abort(const char* id) override {
        pet_store_.stream_abort(id);
    }
    void food_store_scan(hal::Platform::FoodScanVisitor visitor, void* ctx) override {
        pet_store_.scan_foods(visitor, ctx);
    }
    bool food_store_read(const char* id, uint8_t* dst, size_t max_len, size_t& out_len) override {
        return pet_store_.read_food(id, dst, max_len, out_len);
    }
    bool food_store_write(
        const char* id,
        const uint8_t* src,
        size_t len,
        bool allow_overwrite = true,
        bool* out_exists_conflict = nullptr
    ) override {
        return pet_store_.write_food(id, src, len, allow_overwrite, out_exists_conflict);
    }
    bool food_store_delete(const char* id) override {
        return pet_store_.remove_food(id);
    }
    void game_store_scan(hal::Platform::GameScanVisitor visitor, void* ctx) override {
        pet_store_.scan_games(visitor, ctx);
    }
    bool game_store_read(const char* id, uint8_t* dst, size_t max_len, size_t& out_len) override {
        return pet_store_.read_game(id, dst, max_len, out_len);
    }
    bool game_store_write(
        const char* id,
        const uint8_t* src,
        size_t len,
        bool allow_overwrite = true,
        bool* out_exists_conflict = nullptr
    ) override {
        return pet_store_.write_game(id, src, len, allow_overwrite, out_exists_conflict);
    }
    bool game_store_delete(const char* id) override {
        return pet_store_.remove_game(id);
    }
    uint64_t monotonic_us() const override {
        const int64_t t = esp_timer_get_time();
        return t > 0 ? static_cast<uint64_t>(t) : 0ULL;
    }

private:
    uint16_t* dma_band_ = nullptr;
    void* panel_handle_ = nullptr;     // esp_lcd_panel_handle_t
    void* panel_io_handle_ = nullptr;  // esp_lcd_panel_io_handle_t
    void* dma_done_sem_ = nullptr;     // SemaphoreHandle_t
    bool dma_busy_ = false;
    bool frame_band_ok_ = false;
    int bands_flushed_in_frame_ = 0;
    bool bl_pwm_ready_ = false;
    bool display_on_ = true;
    uint8_t brightness_pct_ = 75;

    LittleFsPetStore pet_store_{};

    // 3-button state (active-low with pull-up + long-press NavOk -> NavBack)
    bool prev_left_ = false;
    bool prev_right_ = false;
    bool prev_ok_ = false;
    bool ok_long_fired_ = false;
    int64_t ok_down_us_ = 0;
    hal::ButtonEvent btn_queue_[4]{};
    uint8_t btn_q_head_ = 0;
    uint8_t btn_q_tail_ = 0;

    int16_t tz_offset_min_ = 480;
    uint64_t fallback_epoch_base_ = 1765980000ULL;
    uint64_t fallback_uptime_anchor_sec_ = 0;
};

} // namespace tama::esp32
