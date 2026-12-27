#include "hal_st7789_240.hpp"

#include "mochi_esp_common/nvs_save_store.hpp"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <ctime>
#include <sys/time.h>

namespace tama::esp32 {

namespace {

constexpr const char* TAG = "mochi_st7789";

// Default ESP32-S3 SPI2 + ST7789 240x240 + 3-button wiring (override via board CMake definitions)
#ifndef MOCHI_PIN_LCD_SCLK
#define MOCHI_PIN_LCD_SCLK GPIO_NUM_12
#endif
#ifndef MOCHI_PIN_LCD_MOSI
#define MOCHI_PIN_LCD_MOSI GPIO_NUM_11
#endif
#ifndef MOCHI_PIN_LCD_CS
#define MOCHI_PIN_LCD_CS GPIO_NUM_10
#endif
#ifndef MOCHI_PIN_LCD_DC
#define MOCHI_PIN_LCD_DC GPIO_NUM_9
#endif
#ifndef MOCHI_PIN_LCD_RST
#define MOCHI_PIN_LCD_RST GPIO_NUM_14
#endif
#ifndef MOCHI_PIN_LCD_BL
#define MOCHI_PIN_LCD_BL GPIO_NUM_13
#endif
#ifndef MOCHI_PIN_BTN_LEFT
#define MOCHI_PIN_BTN_LEFT GPIO_NUM_4
#endif
#ifndef MOCHI_PIN_BTN_OK
#define MOCHI_PIN_BTN_OK GPIO_NUM_5
#endif
#ifndef MOCHI_PIN_BTN_RIGHT
#define MOCHI_PIN_BTN_RIGHT GPIO_NUM_6
#endif

constexpr int64_t OK_LONG_PRESS_US = 700000LL;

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

} // namespace

bool St7789_240_3BtnPlatform::init() {
    if (!nvs_init_or_recover()) {
        return false;
    }

    // 1. Allocate 40-row internal DMA streaming band (240 * 40 * 2 = 19.2 KB, zero PSRAM needed!)
    const size_t band_bytes = static_cast<size_t>(PANEL_W) * DMA_BAND_ROWS * sizeof(uint16_t);
    dma_band_ = static_cast<uint16_t*>(heap_caps_calloc(1, band_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    if (!dma_band_) {
        ESP_LOGE(TAG, "Failed to allocate %u-byte internal DMA band", static_cast<unsigned>(band_bytes));
        return false;
    }

    SemaphoreHandle_t done_sem = xSemaphoreCreateBinary();
    if (!done_sem) {
        ESP_LOGE(TAG, "Failed to create DMA sync semaphore");
        return false;
    }
    dma_done_sem_ = done_sem;

    // 2. Backlight LEDC PWM (5 kHz, 8-bit) with safe GPIO fallback if LEDC config fails
    ledc_timer_config_t bl_timer{};
    bl_timer.speed_mode = LEDC_LOW_SPEED_MODE;
    bl_timer.duty_resolution = LEDC_TIMER_8_BIT;
    bl_timer.timer_num = LEDC_TIMER_0;
    bl_timer.freq_hz = 5000;
    bl_timer.clk_cfg = LEDC_AUTO_CLK;
    ledc_channel_config_t bl_chan{};
    bl_chan.gpio_num = MOCHI_PIN_LCD_BL;
    bl_chan.speed_mode = LEDC_LOW_SPEED_MODE;
    bl_chan.channel = LEDC_CHANNEL_0;
    bl_chan.intr_type = LEDC_INTR_DISABLE;
    bl_chan.timer_sel = LEDC_TIMER_0;
    bl_chan.duty = static_cast<uint32_t>((static_cast<uint32_t>(brightness_pct_) * 255u + 50u) / 100u);
    bl_chan.hpoint = 0;
    if (ledc_timer_config(&bl_timer) == ESP_OK && ledc_channel_config(&bl_chan) == ESP_OK) {
        bl_pwm_ready_ = true;
    } else {
        gpio_config_t bl_cfg{};
        bl_cfg.pin_bit_mask = (1ULL << MOCHI_PIN_LCD_BL);
        bl_cfg.mode = GPIO_MODE_OUTPUT;
        gpio_config(&bl_cfg);
        gpio_set_level(MOCHI_PIN_LCD_BL, 1);
    }

    // 3. SPI2 bus + ST7789 LCD panel (ESP-IDF built-in esp_lcd driver, zero third-party BSP deps)
    spi_bus_config_t bus_cfg{};
    bus_cfg.sclk_io_num = MOCHI_PIN_LCD_SCLK;
    bus_cfg.mosi_io_num = MOCHI_PIN_LCD_MOSI;
    bus_cfg.miso_io_num = -1;
    bus_cfg.quadwp_io_num = -1;
    bus_cfg.quadhd_io_num = -1;
    bus_cfg.max_transfer_sz = static_cast<int>(band_bytes);
    if (spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO) != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_initialize failed");
        return false;
    }

    esp_lcd_panel_io_handle_t io_handle = nullptr;
    esp_lcd_panel_io_spi_config_t io_cfg{};
    io_cfg.cs_gpio_num = MOCHI_PIN_LCD_CS;
    io_cfg.dc_gpio_num = MOCHI_PIN_LCD_DC;
    io_cfg.spi_mode = 0;
    io_cfg.pclk_hz = 40 * 1000 * 1000;
    io_cfg.trans_queue_depth = 2;
    io_cfg.lcd_cmd_bits = 8;
    io_cfg.lcd_param_bits = 8;
    io_cfg.on_color_trans_done = on_color_trans_done;
    io_cfg.user_ctx = done_sem;
    if (esp_lcd_new_panel_io_spi(SPI2_HOST, &io_cfg, &io_handle) != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_new_panel_io_spi failed");
        return false;
    }
    panel_io_handle_ = io_handle;

    esp_lcd_panel_handle_t panel_handle = nullptr;
    esp_lcd_panel_dev_config_t panel_cfg{};
    panel_cfg.reset_gpio_num = MOCHI_PIN_LCD_RST;
    panel_cfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panel_cfg.bits_per_pixel = 16;
    if (esp_lcd_new_panel_st7789(io_handle, &panel_cfg, &panel_handle) != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_new_panel_st7789 failed");
        return false;
    }
    panel_handle_ = panel_handle;

    if (esp_lcd_panel_reset(panel_handle) != ESP_OK ||
        esp_lcd_panel_init(panel_handle) != ESP_OK ||
        esp_lcd_panel_invert_color(panel_handle, true) != ESP_OK ||
        esp_lcd_panel_disp_on_off(panel_handle, true) != ESP_OK) {
        ESP_LOGE(TAG, "ST7789 panel init sequence failed");
        return false;
    }

    // 4. Three active-low physical navigation buttons (NavLeft / NavOk / NavRight)
    gpio_config_t btn_cfg{};
    btn_cfg.pin_bit_mask = (1ULL << MOCHI_PIN_BTN_LEFT) | (1ULL << MOCHI_PIN_BTN_OK) | (1ULL << MOCHI_PIN_BTN_RIGHT);
    btn_cfg.mode = GPIO_MODE_INPUT;
    btn_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    btn_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    btn_cfg.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&btn_cfg);

    // 5. Mount shared LittleFS `/pets` partition (896 KiB on 4 MiB flash)
    const bool lfs_ok = pet_store_.mount();

    ESP_LOGI(TAG, "ST7789 240x240 3-btn board ready (PSRAM=0, DMA=%uB, LFS=%d)",
             static_cast<unsigned>(band_bytes), lfs_ok ? 1 : 0);
    return true;
}

void St7789_240_3BtnPlatform::begin_frame() {
    frame_band_ok_ = true;
    bands_flushed_in_frame_ = 0;

    const auto push_btn = [this](hal::ButtonId id) {
        const uint8_t next_tail = static_cast<uint8_t>((btn_q_tail_ + 1u) & 3u);
        if (next_tail != btn_q_head_) {
            btn_queue_[btn_q_tail_] = {id, true};
            btn_q_tail_ = next_tail;
        }
    };

    const bool left_down = (gpio_get_level(MOCHI_PIN_BTN_LEFT) == 0);
    const bool right_down = (gpio_get_level(MOCHI_PIN_BTN_RIGHT) == 0);
    const bool ok_down = (gpio_get_level(MOCHI_PIN_BTN_OK) == 0);
    const int64_t now_us = esp_timer_get_time();

    if (left_down && !prev_left_) push_btn(hal::ButtonId::NavLeft);
    if (right_down && !prev_right_) push_btn(hal::ButtonId::NavRight);

    // NavOk short press = confirm; holding NavOk >= 700ms = NavBack (4th-button emulation)
    if (ok_down && !prev_ok_) {
        ok_down_us_ = now_us;
        ok_long_fired_ = false;
    } else if (ok_down && prev_ok_ && !ok_long_fired_ && (now_us - ok_down_us_) >= OK_LONG_PRESS_US) {
        ok_long_fired_ = true;
        push_btn(hal::ButtonId::NavBack);
    } else if (!ok_down && prev_ok_ && !ok_long_fired_) {
        push_btn(hal::ButtonId::NavOk);
    }

    prev_left_ = left_down;
    prev_right_ = right_down;
    prev_ok_ = ok_down;
}

uint16_t* St7789_240_3BtnPlatform::acquire_band_buffer() {
    if (!dma_band_ || !dma_done_sem_) return nullptr;
    if (dma_busy_) {
        auto sem = static_cast<SemaphoreHandle_t>(dma_done_sem_);
        if (xSemaphoreTake(sem, 0) == pdTRUE) {
            dma_busy_ = false;
        } else {
            return nullptr;
        }
    }
    return dma_band_;
}

void St7789_240_3BtnPlatform::flush_band(int y0, int rows, const uint16_t* band_rgb565) {
    if (!panel_handle_ || !dma_done_sem_ || !band_rgb565 || rows <= 0 || rows > DMA_BAND_ROWS) {
        frame_band_ok_ = false;
        return;
    }
    auto panel = static_cast<esp_lcd_panel_handle_t>(panel_handle_);
    auto sem = static_cast<SemaphoreHandle_t>(dma_done_sem_);
    xSemaphoreTake(sem, 0);
    dma_busy_ = true;
    const esp_err_t err = esp_lcd_panel_draw_bitmap(panel, 0, y0, PANEL_W, y0 + rows, band_rgb565);
    if (err != ESP_OK) {
        dma_busy_ = false;
        frame_band_ok_ = false;
        ESP_LOGW(TAG, "draw_bitmap failed at y=%d: %s", y0, esp_err_to_name(err));
        return;
    }
    if (xSemaphoreTake(sem, pdMS_TO_TICKS(100)) == pdTRUE) {
        dma_busy_ = false;
        ++bands_flushed_in_frame_;
    } else {
        frame_band_ok_ = false;
        ESP_LOGW(TAG, "DMA wait timeout at y=%d", y0);
    }
}

bool St7789_240_3BtnPlatform::poll_touch(hal::TouchEvent&) {
    return false;  // Touch-less 3-button board
}

bool St7789_240_3BtnPlatform::poll_button(hal::ButtonEvent& out) {
    if (btn_q_head_ == btn_q_tail_) return false;
    out = btn_queue_[btn_q_head_];
    btn_q_head_ = static_cast<uint8_t>((btn_q_head_ + 1u) & 3u);
    return true;
}

void St7789_240_3BtnPlatform::set_clock(
    uint64_t epoch_sec,
    uint8_t /*local_hour*/,
    uint8_t /*local_minute*/,
    int16_t tz_offset_min
) {
    tz_offset_min_ = tz_offset_min;
    struct timeval tv{};
    tv.tv_sec = static_cast<time_t>(epoch_sec);
    tv.tv_usec = 0;
    settimeofday(&tv, nullptr);
}

void St7789_240_3BtnPlatform::sync_fallback_epoch(uint64_t min_epoch_sec) {
    const uint64_t uptime_sec = static_cast<uint64_t>(esp_timer_get_time() / 1000000LL);
    if (min_epoch_sec > fallback_epoch_base_) {
        fallback_epoch_base_ = min_epoch_sec;
        fallback_uptime_anchor_sec_ = uptime_sec;
    }
}

hal::DateTime St7789_240_3BtnPlatform::now() {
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

bool St7789_240_3BtnPlatform::storage_read(uint8_t slot, void* dst, size_t len) {
    return nvs_storage_read(slot, dst, len);
}

bool St7789_240_3BtnPlatform::storage_write(uint8_t slot, const void* src, size_t len) {
    return nvs_storage_write(slot, src, len);
}

void St7789_240_3BtnPlatform::set_display_power(bool on) {
    display_on_ = on;
    if (bl_pwm_ready_) {
        const uint32_t duty = on
            ? static_cast<uint32_t>((static_cast<uint32_t>(brightness_pct_) * 255u + 50u) / 100u)
            : 0u;
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, on && duty == 0u ? 1u : duty);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    } else {
        gpio_set_level(MOCHI_PIN_LCD_BL, on ? 1 : 0);
    }
    if (panel_handle_) {
        esp_lcd_panel_disp_on_off(static_cast<esp_lcd_panel_handle_t>(panel_handle_), on);
    }
}

void St7789_240_3BtnPlatform::set_display_brightness(uint8_t percent) {
    if (percent < 1u) percent = 1u;
    if (percent > 100u) percent = 100u;
    brightness_pct_ = percent;
    if (!bl_pwm_ready_ || !display_on_) return;
    uint32_t duty = static_cast<uint32_t>((static_cast<uint32_t>(brightness_pct_) * 255u + 50u) / 100u);
    if (duty == 0u) duty = 1u;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

BoardPlatform& get_board_platform() {
    static St7789_240_3BtnPlatform instance;
    return instance;
}

} // namespace tama::esp32
