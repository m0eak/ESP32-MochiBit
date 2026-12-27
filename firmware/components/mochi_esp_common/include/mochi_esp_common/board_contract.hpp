#pragma once
#include "hal/hal_interface.hpp"

#include <functional>

namespace tama::esp32 {

// Common base contract implemented by every ESP32 board driver under `firmware/boards/<board>/`.
// `mochi_esp_common` runs the shared app loop, Wi-Fi portal, and Web OTA strictly through this
// interface so board BSP dependencies stay 100% isolated inside each board directory.
class BoardPlatform : public hal::Platform {
public:
    virtual bool init() = 0;

    // SPI/QSPI RGB565 panels typically expect big-endian byte-swapped pixels.
    virtual bool display_byte_swap() const { return true; }

    // Must return true ONLY after the most recent frame flushed every DMA band without error/timeout.
    // Used by `run_mochi_app_main()` to gate `esp_ota_mark_app_valid_cancel_rollback()`.
    virtual bool last_frame_flushed_cleanly() const = 0;

    void set_portal_callback(std::function<bool(bool)> cb) { portal_cb_ = std::move(cb); }
    void set_portal_info_callback(std::function<hal::WifiPortalInfo()> cb) { portal_info_cb_ = std::move(cb); }

    bool set_wifi_portal(bool on) override {
        return portal_cb_ ? portal_cb_(on) : false;
    }

    hal::WifiPortalInfo wifi_portal_info() const override {
        return portal_info_cb_ ? portal_info_cb_() : hal::WifiPortalInfo{};
    }

protected:
    std::function<bool(bool)> portal_cb_{};
    std::function<hal::WifiPortalInfo()> portal_info_cb_{};
};

// Board factory symbol implemented by the single board component selected via `-DBOARD=<slug>`.
BoardPlatform& get_board_platform();

} // namespace tama::esp32
