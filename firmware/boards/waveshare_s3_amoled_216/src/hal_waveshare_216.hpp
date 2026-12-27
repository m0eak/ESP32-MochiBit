#pragma once
#include "mochi_esp_common/board_contract.hpp"
#include "mochi_esp_common/littlefs_pet_store.hpp"
#include "esp_timer.h"

#include <cstddef>
#include <cstdint>

namespace tama::esp32 {

// Complete hardware platform adapter for Waveshare ESP32-S3-Touch-AMOLED-2.16 (SKU 33969).
// Uses official BSP `waveshare/esp32_s3_touch_amoled_2_16` (^2.0.1):
// - Display: CO5300 480x480 QSPI AMOLED (direct 40-row even internal DMA band streaming, 0 PSRAM FB)
// - Touch:   CST9217/CST9220 over shared board I2C (swap_xy=1, mirror_y=1)
// - PMU:     AXP2101 (I2C 0x34) real battery SOC & VBUS charging state
// - RTC:     PCF85063 (I2C 0x51) hardware UTC calendar clock across power cycles
// - IMU:     QMI8658 (I2C 0x6B/0x6A) shake detection & pedometer step counter
// - Audio:   ES8311 I2S speaker via bsp_audio_codec_speaker_init() + non-blocking stream task
// - Storage: Shared NVS dual-slot CRC32 save + LittleFS `/pets` streaming .tspr pet pack store
class Waveshare216Platform final : public BoardPlatform {
public:
    static constexpr int DMA_BAND_ROWS = 40;  // Even, divides 480 into 12 clean bands (38.4 KB internal DMA)

    bool init() override;
    bool display_byte_swap() const override { return true; }

    // Returns true only when the most recent frame flushed all 12 DMA bands without error/timeout.
    bool last_frame_flushed_cleanly() const override {
        return frame_band_ok_ && bands_flushed_in_frame_ >= (480 / DMA_BAND_ROWS);
    }

    hal::DisplayGeometry display_geometry() const override { return {480, 480, false, true}; }
    void begin_frame() override;
    bool supports_band_streaming() const override { return true; }
    int band_rows() const override { return DMA_BAND_ROWS; }
    uint16_t* acquire_band_buffer() override;
    void flush_band(int y0, int rows, const uint16_t* band_rgb565) override;
    bool poll_touch(hal::TouchEvent& out) override;
    bool poll_button(hal::ButtonEvent& out) override;
    hal::ImuSample poll_imu() override;
    hal::DateTime now() override;
    void set_clock(uint64_t epoch_sec, uint8_t local_hour, uint8_t local_minute, int16_t tz_offset_min) override;
    void set_tz_offset(int16_t tz_offset_min) override { tz_offset_min_ = tz_offset_min; }
    void sync_fallback_epoch(uint64_t min_epoch_sec) override;
    hal::PowerStatus power_status() override;
    void push_audio_pcm(const int16_t* samples, size_t count) override;
    void set_audio_volume(uint8_t percent) override;
    bool storage_read(uint8_t slot, void* dst, size_t len) override;
    bool storage_write(uint8_t slot, const void* src, size_t len) override;
    void set_display_power(bool on) override;
    void set_display_brightness(uint8_t percent) override;

    // Shared LittleFS `/pets` store (including 2 KiB streaming writes)
    bool has_pet_store() const override { return pet_store_.is_mounted(); }
    hal::StorageHealth pet_store_health() const override { return pet_store_.health(); }
    bool pet_store_format() override { return pet_store_.format_and_remount(); }
    void pet_store_post_ota_confirm() override;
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
    bool init_i2c_peripherals();
    bool init_audio_speaker();

    bool rtc_read_epoch(uint64_t& out_epoch_sec);
    bool rtc_write_epoch(uint64_t epoch_sec);
    void poll_axp2101_if_due();
    void poll_axp2101_power_key();
    void sample_qmi8658();

    static void audio_task_entry(void* arg);

    // Display & Touch handles (direct 40-row internal DMA band, zero full-frame PSRAM allocation)
    uint16_t* dma_band_ = nullptr;
    void* panel_handle_ = nullptr;     // esp_lcd_panel_handle_t
    void* panel_io_handle_ = nullptr;  // esp_lcd_panel_io_handle_t
    void* touch_handle_ = nullptr;     // esp_lcd_touch_handle_t
    void* dma_done_sem_ = nullptr;     // SemaphoreHandle_t
    bool dma_busy_ = false;            // Prevents overwriting dma_band_ after a DMA wait timeout
    bool frame_band_ok_ = false;
    int bands_flushed_in_frame_ = 0;
    bool display_on_ = true;
    uint8_t brightness_pct_ = 75;

    // Shared I2C peripheral handles (driver/i2c_master.h)
    void* axp_dev_ = nullptr;          // i2c_master_dev_handle_t (AXP2101 0x34)
    void* rtc_dev_ = nullptr;          // i2c_master_dev_handle_t (PCF85063 0x51)
    void* imu_dev_ = nullptr;          // i2c_master_dev_handle_t (QMI8658 0x6B/0x6A)

    // ES8311 Speaker + non-blocking PCM stream buffer
    void* spk_codec_ = nullptr;        // esp_codec_dev_handle_t
    void* audio_stream_ = nullptr;     // StreamBufferHandle_t

    LittleFsPetStore pet_store_{};

    // Input & sensor runtime state
    bool prev_touch_down_ = false;
    bool has_pending_touch_ = false;
    hal::TouchEvent pending_touch_{};

    bool prev_user_btn_ = false;
    bool prev_boot_btn_ = false;
    bool pending_power_btn_ = false;

    hal::ImuSample pending_imu_{};
    int64_t last_shake_us_ = 0;
    int64_t last_step_us_ = 0;
    bool step_armed_ = true;

    hal::PowerStatus cached_pwr_{85, false};
    int64_t last_pwr_poll_us_ = 0;

    int16_t tz_offset_min_ = 480;
    uint64_t fallback_epoch_base_ = 1765980000ULL;
    uint64_t fallback_uptime_anchor_sec_ = 0;
    // Deferred PCF85063 hardware RTC write while OTA boot state is PendingVerify or Unknown
    bool has_pending_rtc_write_ = false;
    uint64_t pending_rtc_epoch_ = 0;
    uint64_t pending_rtc_anchor_sec_ = 0;
};

} // namespace tama::esp32
