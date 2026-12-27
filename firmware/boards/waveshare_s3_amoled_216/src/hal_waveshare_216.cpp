#include "hal_waveshare_216.hpp"
#include "core/assets/pet_registry.hpp"
#include "core/audio/chiptune_synth.hpp"
#include "core/render/dot_canvas.hpp"
#include "mochi_esp_common/nvs_save_store.hpp"
#include "mochi_esp_common/ota_updater.hpp"

#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "bsp/touch.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sys/time.h>

namespace tama::esp32 {

namespace {

constexpr const char* TAG = "tama_bsp216";

constexpr gpio_num_t PIN_BTN_BOOT = GPIO_NUM_0;
constexpr gpio_num_t PIN_BTN_USER = GPIO_NUM_18;

// Shared board I2C 7-bit addresses (Waveshare ESP32-S3-Touch-AMOLED-2.16 SKU 33969)
constexpr uint16_t ADDR_AXP2101 = 0x34;
constexpr uint16_t ADDR_PCF85063 = 0x51;
constexpr uint16_t ADDR_QMI8658_HI = 0x6B;
constexpr uint16_t ADDR_QMI8658_LO = 0x6A;
constexpr int I2C_XFER_TIMEOUT_MS = 20;

// Audio stream buffer (8 KB = ~250 ms of 16 kHz mono 16-bit PCM)
constexpr size_t AUDIO_STREAM_BYTES = 8192;

bool IRAM_ATTR on_color_trans_done(
    esp_lcd_panel_io_handle_t /*panel_io*/,
    esp_lcd_panel_io_event_data_t* /*edata*/,
    void* user_ctx
) {
    BaseType_t high_task_awoken = pdFALSE;
    auto sem = static_cast<SemaphoreHandle_t>(user_ctx);
    xSemaphoreGiveFromISR(sem, &high_task_awoken);
    return high_task_awoken == pdTRUE;
}

bool i2c_read_regs(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t* dst, size_t len) {
    if (!dev || !dst || len == 0) return false;
    return i2c_master_transmit_receive(dev, &reg, 1, dst, len, I2C_XFER_TIMEOUT_MS) == ESP_OK;
}

bool i2c_write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val) {
    if (!dev) return false;
    const uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(dev, buf, sizeof(buf), I2C_XFER_TIMEOUT_MS) == ESP_OK;
}

bool i2c_write_regs(i2c_master_dev_handle_t dev, uint8_t start_reg, const uint8_t* data, size_t len) {
    if (!dev || !data || len == 0 || len > 16) return false;
    uint8_t buf[17];
    buf[0] = start_reg;
    std::memcpy(buf + 1, data, len);
    return i2c_master_transmit(dev, buf, len + 1, I2C_XFER_TIMEOUT_MS) == ESP_OK;
}

inline uint8_t bcd_to_bin(uint8_t v) {
    return static_cast<uint8_t>((v & 0x0Fu) + ((v >> 4) * 10u));
}

inline uint8_t bin_to_bcd(uint8_t v) {
    return static_cast<uint8_t>(((v / 10u) << 4) | (v % 10u));
}

// Howard Hinnant's civil-from-days / days-from-civil (pure UTC, independent of TZ env!)
int64_t days_from_civil(int y, unsigned m, unsigned d) {
    y -= (m <= 2) ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153u * (m + (m > 2 ? static_cast<unsigned>(-3) : 9u)) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return static_cast<int64_t>(era) * 146097LL + static_cast<int64_t>(doe) - 719468LL;
}

} // namespace

bool Waveshare216Platform::init() {
    // 1. NVS for dual-slot CRC32 save storage (also required by esp_wifi when SoftAP starts)
    if (!nvs_init_or_recover()) {
        return false;
    }

    // 2. Allocate a 40-row internal DMA streaming band (38.4 KB).
    //    DotBlitter streams directly from the 6.4 KB 80x80 DotCanvas into this band
    //    without needing a 460.8 KB PSRAM full framebuffer or per-frame memcpy.
    const size_t band_bytes = static_cast<size_t>(render::PHYS_W) * DMA_BAND_ROWS * sizeof(uint16_t);

    dma_band_ = static_cast<uint16_t*>(heap_caps_calloc(1, band_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    if (!dma_band_) {
        ESP_LOGE(TAG, "DMA band alloc failed (%u bytes)", static_cast<unsigned>(band_bytes));
        return false;
    }

    SemaphoreHandle_t sem = xSemaphoreCreateBinary();
    if (!sem) {
        ESP_LOGE(TAG, "Failed to create DMA sync semaphore");
        return false;
    }
    dma_done_sem_ = sem;

    // 3. Board I2C + CO5300 AMOLED + Touch via official Waveshare BSP v2.0.1/2.0.2
    ESP_ERROR_CHECK(bsp_i2c_init());

    esp_lcd_panel_handle_t panel = nullptr;
    esp_lcd_panel_io_handle_t io = nullptr;
    bsp_display_config_t disp_cfg{};
    disp_cfg.max_transfer_sz = band_bytes;  // Must be non-zero for BSP v2.0.1 SPI LCD bus init
    ESP_ERROR_CHECK(bsp_display_new(&disp_cfg, &panel, &io));

    const esp_lcd_panel_io_callbacks_t cbs = {
        .on_color_trans_done = on_color_trans_done,
    };
    ESP_ERROR_CHECK(esp_lcd_panel_io_register_event_callbacks(io, &cbs, sem));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
    panel_handle_ = panel;
    panel_io_handle_ = io;

    // Waveshare BSP v2.0.1/2.0.2 default display orientation requires swap_xy=1, mirror_y=1
    // so CST9217/CST9220 touch coordinates align with the 480x480 AMOLED framebuffer.
    esp_lcd_touch_handle_t tp = nullptr;
    bsp_display_cfg_t tp_cfg{};
    tp_cfg.touch_flags.swap_xy = 1;
    tp_cfg.touch_flags.mirror_x = 0;
    tp_cfg.touch_flags.mirror_y = 1;
    if (bsp_touch_new(&tp_cfg, &tp) == ESP_OK) {
        touch_handle_ = tp;
    } else {
        ESP_LOGW(TAG, "Touch init failed; continuing with physical buttons");
    }

    // 4. Physical buttons (active-low with internal pull-up)
    gpio_config_t btn_cfg{};
    btn_cfg.pin_bit_mask = (1ULL << PIN_BTN_BOOT) | (1ULL << PIN_BTN_USER);
    btn_cfg.mode = GPIO_MODE_INPUT;
    btn_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&btn_cfg);

    // 5. Optional board peripherals (graceful fallback if any sensor NACKs — never boot-loop!)
    init_i2c_peripherals();
    init_audio_speaker();
    pet_store_.mount();

    ESP_LOGI(TAG, "Waveshare 2.16 AMOLED ready (AXP=%d RTC=%d IMU=%d SPK=%d LFS=%d)",
             axp_dev_ != nullptr, rtc_dev_ != nullptr, imu_dev_ != nullptr,
             spk_codec_ != nullptr, pet_store_.is_mounted());
    return true;
}

bool Waveshare216Platform::init_i2c_peripherals() {
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (!bus) {
        ESP_LOGW(TAG, "bsp_i2c_get_handle() returned null; skipping I2C sensors");
        return false;
    }

    auto attach_dev = [&](uint16_t addr) -> i2c_master_dev_handle_t {
        if (i2c_master_probe(bus, addr, 30) != ESP_OK) {
            return nullptr;
        }
        i2c_device_config_t cfg{};
        cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        cfg.device_address = addr;
        cfg.scl_speed_hz = 400000;
        i2c_master_dev_handle_t h = nullptr;
        if (i2c_master_bus_add_device(bus, &cfg, &h) != ESP_OK) {
            return nullptr;
        }
        return h;
    };

    // --- 1) AXP2101 PMU (0x34): battery % gauge + VBUS charging status ---
    if (auto axp = attach_dev(ADDR_AXP2101)) {
        axp_dev_ = axp;
        // Enable VBAT/VBUS/VSYS ADC channels and explicitly disable TS pin measure (bit 1 = 0)
        // per Waveshare 2.16" official 01_AXP2101 example so charging works without NTC thermistor.
        uint8_t adc_en = 0;
        if (i2c_read_regs(axp, 0x30, &adc_en, 1)) {
            adc_en = static_cast<uint8_t>((adc_en | 0x0Du) & ~0x02u);
            i2c_write_reg(axp, 0x30, adc_en);
        }
        // Enable fuel gauge (reg 0x18 bit 3) and battery detection (reg 0x68 bit 0) per AXP2101 datasheet.
        uint8_t chg_en = 0;
        if (i2c_read_regs(axp, 0x18, &chg_en, 1)) {
            i2c_write_reg(axp, 0x18, static_cast<uint8_t>(chg_en | 0x08u));
        }
        uint8_t bat_det = 0;
        if (i2c_read_regs(axp, 0x68, &bat_det, 1)) {
            i2c_write_reg(axp, 0x68, static_cast<uint8_t>(bat_det | 0x01u));
        }
        // Enable AXP2101 PWRON short-press IRQ (REG 0x41 bit 1 = PKEY_SHORT) and clear any boot-time latch (REG 0x49 W1C).
        uint8_t irq_en1 = 0;
        if (i2c_read_regs(axp, 0x41, &irq_en1, 1)) {
            i2c_write_reg(axp, 0x41, static_cast<uint8_t>(irq_en1 | 0x02u));
        }
        i2c_write_reg(axp, 0x49, 0x02u);
        poll_axp2101_if_due();
        ESP_LOGI(TAG, "AXP2101 PMU online (soc=%u%%, chg=%d)", cached_pwr_.battery_percent, cached_pwr_.charging);
    } else {
        ESP_LOGW(TAG, "AXP2101 (0x34) not found; using fallback battery display");
    }

    // --- 2) PCF85063 Hardware RTC (0x51): persistent UTC calendar clock ---
    if (auto rtc = attach_dev(ADDR_PCF85063)) {
        rtc_dev_ = rtc;
        uint64_t rtc_epoch = 0;
        if (rtc_read_epoch(rtc_epoch)) {
            const uint64_t uptime_sec = static_cast<uint64_t>(esp_timer_get_time() / 1000000LL);
            fallback_epoch_base_ = rtc_epoch;
            fallback_uptime_anchor_sec_ = uptime_sec;
            struct timeval tv{};
            tv.tv_sec = static_cast<time_t>(rtc_epoch);
            tv.tv_usec = 0;
            settimeofday(&tv, nullptr);
            ESP_LOGI(TAG, "PCF85063 RTC synced UTC epoch=%llu", static_cast<unsigned long long>(rtc_epoch));
        } else {
            ESP_LOGW(TAG, "PCF85063 RTC detected but oscillator invalid/unset; waiting for clock sync");
        }
    } else {
        ESP_LOGW(TAG, "PCF85063 (0x51) not found; using software monotonic clock");
    }

    // --- 3) QMI8658 6-axis IMU (0x6B default on 2.16", fallback 0x6A): shake & pedometer ---
    i2c_master_dev_handle_t imu = attach_dev(ADDR_QMI8658_HI);
    if (!imu) {
        imu = attach_dev(ADDR_QMI8658_LO);
    }
    if (imu) {
        uint8_t who = 0;
        if (i2c_read_regs(imu, 0x00, &who, 1) && who == 0x05) {
            // CTRL1 (0x02): ADDR_AI=1 (bit6), BE=0 (little-endian)
            i2c_write_reg(imu, 0x02, 0x40);
            // CTRL2 (0x03): Accel ±8g (010 << 4 = 0x20), ODR = 125 Hz (0x06) -> 4096 LSB/g
            i2c_write_reg(imu, 0x03, 0x26);
            // CTRL5 (0x06): Enable accel low-pass filter (gentle noise rejection)
            i2c_write_reg(imu, 0x06, 0x03);
            // CTRL7 (0x08): Enable Accelerometer only (bit 0 = 1, Gyro off for battery life)
            i2c_write_reg(imu, 0x08, 0x01);
            imu_dev_ = imu;
            ESP_LOGI(TAG, "QMI8658 IMU online (WHO_AM_I=0x%02X, +/-8g @ 125Hz)", who);
        } else {
            ESP_LOGW(TAG, "QMI8658 WHO_AM_I mismatch (0x%02X); disabling IMU", who);
            i2c_master_bus_rm_device(imu);
        }
    } else {
        ESP_LOGW(TAG, "QMI8658 (0x6B/0x6A) not found; shake/pedometer disabled");
    }

    return true;
}

bool Waveshare216Platform::init_audio_speaker() {
    // Initialize I2S at 16 kHz mono 16-bit matching ChiptuneSynth::SAMPLE_RATE
    i2s_std_config_t i2s_16k{};
    i2s_16k.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(audio::ChiptuneSynth::SAMPLE_RATE);
    i2s_16k.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
    i2s_16k.gpio_cfg.mclk = BSP_I2S_MCLK;
    i2s_16k.gpio_cfg.bclk = BSP_I2S_SCLK;
    i2s_16k.gpio_cfg.ws = BSP_I2S_LCLK;
    i2s_16k.gpio_cfg.dout = BSP_I2S_DOUT;
    i2s_16k.gpio_cfg.din = BSP_I2S_DSIN;
    if (bsp_audio_init(&i2s_16k) != ESP_OK) {
        ESP_LOGW(TAG, "bsp_audio_init(16kHz) failed; audio disabled");
        return false;
    }

    esp_codec_dev_handle_t spk = bsp_audio_codec_speaker_init();
    if (!spk) {
        ESP_LOGW(TAG, "bsp_audio_codec_speaker_init() returned null; audio disabled");
        return false;
    }

    esp_codec_dev_sample_info_t fs{};
    fs.bits_per_sample = 16;
    fs.channel = 1;
    fs.sample_rate = audio::ChiptuneSynth::SAMPLE_RATE;
    if (esp_codec_dev_open(spk, &fs) != ESP_OK) {
        ESP_LOGW(TAG, "esp_codec_dev_open() failed; audio disabled");
        return false;
    }
    esp_codec_dev_set_out_vol(spk, 75);

    StreamBufferHandle_t sb = xStreamBufferCreate(AUDIO_STREAM_BYTES, 256);
    if (!sb) {
        ESP_LOGW(TAG, "Failed to allocate audio stream buffer");
        esp_codec_dev_close(spk);
        return false;
    }

    spk_codec_ = spk;
    audio_stream_ = sb;

    if (xTaskCreate(audio_task_entry, "tama_audio", 4096, this, 4, nullptr) != pdPASS) {
        ESP_LOGW(TAG, "Failed to start tama_audio task");
        vStreamBufferDelete(sb);
        audio_stream_ = nullptr;
        esp_codec_dev_close(spk);
        spk_codec_ = nullptr;
        return false;
    }

    ESP_LOGI(TAG, "ES8311 speaker online (16 kHz mono, vol=75)");
    return true;
}

void Waveshare216Platform::audio_task_entry(void* arg) {
    auto* self = static_cast<Waveshare216Platform*>(arg);
    auto sb = static_cast<StreamBufferHandle_t>(self->audio_stream_);
    auto spk = static_cast<esp_codec_dev_handle_t>(self->spk_codec_);
    int16_t buf[256];

    while (true) {
        const size_t got = xStreamBufferReceive(sb, buf, sizeof(buf), portMAX_DELAY);
        if (got >= 2 && spk) {
            // Ensure even byte count (16-bit PCM frames)
            const int write_len = static_cast<int>(got & ~static_cast<size_t>(1u));
            if (write_len > 0) {
                esp_codec_dev_write(spk, buf, write_len);
            }
        }
    }
}

bool Waveshare216Platform::rtc_read_epoch(uint64_t& out_epoch_sec) {
    if (!rtc_dev_) return false;
    auto rtc = static_cast<i2c_master_dev_handle_t>(rtc_dev_);
    uint8_t regs[7]{};
    if (!i2c_read_regs(rtc, 0x04, regs, sizeof(regs))) {
        return false;
    }
    // Bit 7 of VL_seconds (0x04) is OS (Oscillator Stop / integrity lost)
    if ((regs[0] & 0x80u) != 0) {
        return false;
    }
    const int sec = bcd_to_bin(regs[0] & 0x7Fu);
    const int min = bcd_to_bin(regs[1] & 0x7Fu);
    const int hr  = bcd_to_bin(regs[2] & 0x3Fu);
    const int day = bcd_to_bin(regs[3] & 0x3Fu);
    const int mon = bcd_to_bin(regs[5] & 0x1Fu);
    const int yr  = 2000 + bcd_to_bin(regs[6]);
    if (yr < 2024 || yr > 2099 || mon < 1 || mon > 12 || day < 1 || day > 31 ||
        hr > 23 || min > 59 || sec > 59) {
        return false;
    }
    const int64_t days = days_from_civil(yr, static_cast<unsigned>(mon), static_cast<unsigned>(day));
    const int64_t epoch = days * 86400LL + hr * 3600LL + min * 60LL + sec;
    if (epoch < 1700000000LL) return false;
    out_epoch_sec = static_cast<uint64_t>(epoch);
    return true;
}

bool Waveshare216Platform::rtc_write_epoch(uint64_t epoch_sec) {
    if (!rtc_dev_) return false;
    auto rtc = static_cast<i2c_master_dev_handle_t>(rtc_dev_);
    const std::time_t t = static_cast<std::time_t>(epoch_sec);
    std::tm utc{};
    gmtime_r(&t, &utc);
    const int yr = utc.tm_year + 1900;
    if (yr < 2000 || yr > 2099) return false;

    uint8_t regs[7]{};
    regs[0] = bin_to_bcd(static_cast<uint8_t>(utc.tm_sec)) & 0x7Fu;  // Clear OS flag (bit 7 = 0)
    regs[1] = bin_to_bcd(static_cast<uint8_t>(utc.tm_min));
    regs[2] = bin_to_bcd(static_cast<uint8_t>(utc.tm_hour));
    regs[3] = bin_to_bcd(static_cast<uint8_t>(utc.tm_mday));
    regs[4] = static_cast<uint8_t>(utc.tm_wday & 0x07);
    regs[5] = bin_to_bcd(static_cast<uint8_t>(utc.tm_mon + 1));
    regs[6] = bin_to_bcd(static_cast<uint8_t>(yr - 2000));
    return i2c_write_regs(rtc, 0x04, regs, sizeof(regs));
}

void Waveshare216Platform::poll_axp2101_if_due() {
    if (!axp_dev_) return;
    const int64_t now_us = esp_timer_get_time();
    if (last_pwr_poll_us_ != 0 && (now_us - last_pwr_poll_us_) < 5000000LL) {
        return;  // Poll every 5 seconds to keep I2C bus quiet
    }
    last_pwr_poll_us_ = now_us;

    auto axp = static_cast<i2c_master_dev_handle_t>(axp_dev_);
    uint8_t st[2]{};
    uint8_t soc = 0;
    if (!i2c_read_regs(axp, 0x00, st, 2)) {
        return;
    }
    const bool vbus_good = (st[0] & 0x20u) != 0;
    const bool batt_present = (st[0] & 0x08u) != 0;
    // REG 0x01 bits [6:5] == 01b indicates active battery charging current direction
    const bool chip_charging = ((st[1] >> 5) & 0x03u) == 0x01u;

    if (batt_present && i2c_read_regs(axp, 0xA4, &soc, 1)) {
        cached_pwr_.battery_percent = (soc > 100u) ? 100u : soc;
        cached_pwr_.charging = chip_charging;
    } else if (vbus_good) {
        // Running directly on USB-C with no LiPo connected (do not falsely report charging)
        cached_pwr_.battery_percent = 100;
        cached_pwr_.charging = false;
    }
}

void Waveshare216Platform::poll_axp2101_power_key() {
    if (!axp_dev_) return;
    auto axp = static_cast<i2c_master_dev_handle_t>(axp_dev_);
    uint8_t irq_stat1 = 0;
    // REG 0x49 bit 1 (0x02) = PKEY_SHORT (PWRON short press); W1C clears only this latched bit.
    if (i2c_read_regs(axp, 0x49, &irq_stat1, 1) && (irq_stat1 & 0x02u) != 0) {
        i2c_write_reg(axp, 0x49, 0x02u);
        pending_power_btn_ = true;
    }
}

void Waveshare216Platform::sample_qmi8658() {
    if (!imu_dev_) return;
    auto imu = static_cast<i2c_master_dev_handle_t>(imu_dev_);
    uint8_t raw[6]{};
    // AX_L (0x35) .. AZ_H (0x3A), 6 bytes little-endian signed 16-bit @ 4096 LSB/g
    if (!i2c_read_regs(imu, 0x35, raw, sizeof(raw))) {
        return;
    }
    const int16_t ax = static_cast<int16_t>(static_cast<uint16_t>(raw[0]) | (static_cast<uint16_t>(raw[1]) << 8));
    const int16_t ay = static_cast<int16_t>(static_cast<uint16_t>(raw[2]) | (static_cast<uint16_t>(raw[3]) << 8));
    const int16_t az = static_cast<int16_t>(static_cast<uint16_t>(raw[4]) | (static_cast<uint16_t>(raw[5]) << 8));

    constexpr float INV_SCALE = 1.0f / 4096.0f;
    const float gx = static_cast<float>(ax) * INV_SCALE;
    const float gy = static_cast<float>(ay) * INV_SCALE;
    const float gz = static_cast<float>(az) * INV_SCALE;
    const float mag = std::sqrt(gx * gx + gy * gy + gz * gz);
    const int64_t now_us = esp_timer_get_time();

    // 1. Shake detection (> 2.35 g with 450 ms debounce)
    if (mag > 2.35f && (now_us - last_shake_us_) >= 450000LL) {
        last_shake_us_ = now_us;
        pending_imu_.shook = true;
    }

    // 2. Simple low-power walking step peak detector (1.20g..2.25g with 320 ms cadence floor)
    if (mag < 1.05f) {
        step_armed_ = true;
    } else if (step_armed_ && mag > 1.22f && mag < 2.25f && (now_us - last_step_us_) >= 320000LL) {
        step_armed_ = false;
        last_step_us_ = now_us;
        ++pending_imu_.step_delta;
    }
}

void Waveshare216Platform::begin_frame() {
    has_pending_touch_ = false;
    frame_band_ok_ = true;
    bands_flushed_in_frame_ = 0;
    poll_axp2101_if_due();
    poll_axp2101_power_key();
    sample_qmi8658();

    if (!touch_handle_) return;

    auto tp = static_cast<esp_lcd_touch_handle_t>(touch_handle_);
    // Sample I2C touch ONCE per frame. On I2C read error, keep `prev_touch_down_`
    // unchanged so transient bus errors never fabricate phantom Up/Down taps.
    if (esp_lcd_touch_read_data(tp) != ESP_OK) {
        return;
    }

    esp_lcd_touch_point_data_t pt{};
    uint8_t count = 0;
    const bool pressed = (esp_lcd_touch_get_data(tp, &pt, &count, 1) == ESP_OK) && count > 0;

    if (pressed && !prev_touch_down_) {
        prev_touch_down_ = true;
        pending_touch_ = {hal::TouchKind::Down, static_cast<int16_t>(pt.x), static_cast<int16_t>(pt.y)};
        has_pending_touch_ = true;
    } else if (!pressed && prev_touch_down_) {
        prev_touch_down_ = false;
        pending_touch_ = {hal::TouchKind::Up, 0, 0};
        has_pending_touch_ = true;
    }
}

uint16_t* Waveshare216Platform::acquire_band_buffer() {
    if (!panel_handle_ || !dma_band_ || !dma_done_sem_) {
        frame_band_ok_ = false;
        return nullptr;
    }

    // If a previous DMA band timed out, wait for its completion before reusing dma_band_.
    if (dma_busy_) {
        auto sem = static_cast<SemaphoreHandle_t>(dma_done_sem_);
        if (xSemaphoreTake(sem, pdMS_TO_TICKS(100)) != pdTRUE) {
            frame_band_ok_ = false;
            ESP_LOGW(TAG, "Previous DMA transfer still in flight; skipping frame");
            return nullptr;
        }
        dma_busy_ = false;
    }
    return dma_band_;
}

void Waveshare216Platform::flush_band(int y0, int rows, const uint16_t* band_rgb565) {
    if (!panel_handle_ || !dma_done_sem_ || !band_rgb565 || rows <= 0) {
        frame_band_ok_ = false;
        return;
    }

    auto panel = static_cast<esp_lcd_panel_handle_t>(panel_handle_);
    auto sem = static_cast<SemaphoreHandle_t>(dma_done_sem_);

    // CO5300 requires even-aligned horizontal/vertical draw coordinates.
    // Every 40-row band [0, y0) .. [480, y0 + rows) satisfies even alignment cleanly.
    dma_busy_ = true;
    const esp_err_t err = esp_lcd_panel_draw_bitmap(panel, 0, y0, render::PHYS_W, y0 + rows, band_rgb565);
    if (err != ESP_OK) {
        dma_busy_ = false;
        frame_band_ok_ = false;
        ESP_LOGW(TAG, "esp_lcd_panel_draw_bitmap band y=%d failed: %s", y0, esp_err_to_name(err));
        return;
    }
    if (xSemaphoreTake(sem, pdMS_TO_TICKS(100)) != pdTRUE) {
        frame_band_ok_ = false;
        ESP_LOGW(TAG, "DMA transfer timeout at band y=%d; pausing until completion", y0);
        return;
    }
    dma_busy_ = false;
    ++bands_flushed_in_frame_;
}

bool Waveshare216Platform::poll_touch(hal::TouchEvent& out) {
    if (!has_pending_touch_) {
        return false;
    }
    out = pending_touch_;
    has_pending_touch_ = false;
    return true;
}

bool Waveshare216Platform::poll_button(hal::ButtonEvent& out) {
    if (pending_power_btn_) {
        pending_power_btn_ = false;
        out = {hal::ButtonId::Power, true};
        return true;
    }
    const bool user_down = (gpio_get_level(PIN_BTN_USER) == 0);
    if (user_down != prev_user_btn_) {
        prev_user_btn_ = user_down;
        out = {hal::ButtonId::User, user_down};
        return true;
    }
    const bool boot_down = (gpio_get_level(PIN_BTN_BOOT) == 0);
    if (boot_down != prev_boot_btn_) {
        prev_boot_btn_ = boot_down;
        out = {hal::ButtonId::Boot, boot_down};
        return true;
    }
    return false;
}

hal::ImuSample Waveshare216Platform::poll_imu() {
    const hal::ImuSample out = pending_imu_;
    pending_imu_ = {};
    return out;
}

void Waveshare216Platform::set_clock(
    uint64_t epoch_sec,
    uint8_t /*local_hour*/,
    uint8_t /*local_minute*/,
    int16_t tz_offset_min
) {
    const uint64_t uptime_sec = static_cast<uint64_t>(esp_timer_get_time() / 1000000LL);
    fallback_epoch_base_ = epoch_sec;
    fallback_uptime_anchor_sec_ = uptime_sec;
    tz_offset_min_ = tz_offset_min;

    struct timeval tv{};
    tv.tv_sec = static_cast<time_t>(epoch_sec);
    tv.tv_usec = 0;
    settimeofday(&tv, nullptr);

    if (tama::esp32::is_ota_pending_verify()) {
        // Defer persistent PCF85063 hardware RTC mutation until latched OTA boot state becomes Normal!
        has_pending_rtc_write_ = true;
        pending_rtc_epoch_ = epoch_sec;
        pending_rtc_anchor_sec_ = uptime_sec;
        ESP_LOGI(TAG, "Deferred PCF85063 RTC write during pending/unknown OTA boot state");
        return;
    }
    has_pending_rtc_write_ = false;
    if (rtc_dev_ && !rtc_write_epoch(epoch_sec)) {
        ESP_LOGW(TAG, "Failed to persist UTC epoch to PCF85063 RTC");
    }
}

void Waveshare216Platform::pet_store_post_ota_confirm() {
    // Caller (mochi_app_main) holds app_mutex while calling mark_ota_boot_confirmed() + this hook,
    // strictly serializing deferred PCF85063 flush against set_clock() from /api/time and Settings.
    if (has_pending_rtc_write_ && !tama::esp32::is_ota_pending_verify()) {
        const uint64_t uptime_sec = static_cast<uint64_t>(esp_timer_get_time() / 1000000LL);
        const uint64_t elapsed = (uptime_sec >= pending_rtc_anchor_sec_)
            ? (uptime_sec - pending_rtc_anchor_sec_)
            : 0ULL;
        const uint64_t flush_epoch = pending_rtc_epoch_ + elapsed;
        has_pending_rtc_write_ = false;
        if (rtc_dev_ && !rtc_write_epoch(flush_epoch)) {
            ESP_LOGW(TAG, "Failed to flush deferred UTC epoch to PCF85063 RTC after OTA confirm");
        }
    }
    pet_store_.post_ota_confirm_maintenance();
}

void Waveshare216Platform::sync_fallback_epoch(uint64_t min_epoch_sec) {
    // If PCF85063 / NTP hasn't synced wall time yet on cold boot, continue forward
    // from the loaded save timestamp + monotonic uptime so pet aging never stalls.
    const uint64_t uptime_sec = static_cast<uint64_t>(esp_timer_get_time() / 1000000LL);
    if (min_epoch_sec > fallback_epoch_base_) {
        fallback_epoch_base_ = min_epoch_sec;
        fallback_uptime_anchor_sec_ = uptime_sec;
    }
}

hal::DateTime Waveshare216Platform::now() {
    std::time_t t = std::time(nullptr);
    if (t < 1700000000) {
        const uint64_t uptime_sec = static_cast<uint64_t>(esp_timer_get_time() / 1000000LL);
        const uint64_t elapsed = (uptime_sec >= fallback_uptime_anchor_sec_)
            ? (uptime_sec - fallback_uptime_anchor_sec_)
            : 0ULL;
        t = static_cast<std::time_t>(fallback_epoch_base_ + elapsed);
    }
    const std::time_t local_t = t + static_cast<std::time_t>(tz_offset_min_) * 60;
    std::tm lt{};
    gmtime_r(&local_t, &lt);
    return {
        static_cast<uint64_t>(t),
        static_cast<uint8_t>(lt.tm_hour),
        static_cast<uint8_t>(lt.tm_min),
    };
}

hal::PowerStatus Waveshare216Platform::power_status() {
    return cached_pwr_;
}

void Waveshare216Platform::push_audio_pcm(const int16_t* samples, size_t count) {
    if (!audio_stream_ || !samples || count == 0) return;
    auto sb = static_cast<StreamBufferHandle_t>(audio_stream_);
    // Non-blocking send so main 20 FPS loop never stalls even if audio buffer fills
    xStreamBufferSend(sb, samples, count * sizeof(int16_t), 0);
}

void Waveshare216Platform::set_audio_volume(uint8_t percent) {
    if (!spk_codec_) return;
    auto spk = static_cast<esp_codec_dev_handle_t>(spk_codec_);
    if (percent == 0) {
        esp_codec_dev_set_out_mute(spk, true);
        esp_codec_dev_set_out_vol(spk, 0);
        return;
    }
    // Perceptual ES8311 DAC volume curve: 25%->58 (quiet), 50%->68, 75%->78 (default), 100%->92 (loud, zero clipping)
    int dac_vol = 78;
    if (percent <= 25) dac_vol = 58;
    else if (percent <= 50) dac_vol = 68;
    else if (percent <= 75) dac_vol = 78;
    else dac_vol = 92;
    esp_codec_dev_set_out_mute(spk, false);
    esp_codec_dev_set_out_vol(spk, dac_vol);
}

bool Waveshare216Platform::storage_read(uint8_t slot, void* dst, size_t len) {
    return nvs_storage_read(slot, dst, len);
}

bool Waveshare216Platform::storage_write(uint8_t slot, const void* src, size_t len) {
    return nvs_storage_write(slot, src, len);
}

void Waveshare216Platform::set_display_power(bool on) {
    display_on_ = on;
    if (!panel_handle_) return;
    if (dma_busy_ && dma_done_sem_) {
        if (xSemaphoreTake(static_cast<SemaphoreHandle_t>(dma_done_sem_), pdMS_TO_TICKS(50)) == pdTRUE) {
            dma_busy_ = false;
        }
    }
    auto panel = static_cast<esp_lcd_panel_handle_t>(panel_handle_);
    esp_lcd_panel_disp_on_off(panel, on);
    if (on) {
        bsp_display_brightness_set(static_cast<int>(brightness_pct_));
    }
}

void Waveshare216Platform::set_display_brightness(uint8_t percent) {
    if (percent < 1u) percent = 1u;
    if (percent > 100u) percent = 100u;
    brightness_pct_ = percent;
    if (!panel_handle_ || !display_on_) return;
    if (dma_busy_ && dma_done_sem_) {
        if (xSemaphoreTake(static_cast<SemaphoreHandle_t>(dma_done_sem_), pdMS_TO_TICKS(50)) != pdTRUE) {
            return;
        }
        dma_busy_ = false;
    }
    bsp_display_brightness_set(static_cast<int>(brightness_pct_));
}

BoardPlatform& get_board_platform() {
    static Waveshare216Platform instance;
    return instance;
}

} // namespace tama::esp32
