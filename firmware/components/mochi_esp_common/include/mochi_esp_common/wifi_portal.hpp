#pragma once

#include "core/app.hpp"
#include "hal/hal_interface.hpp"
#include "mochi_esp_common/ota_updater.hpp"

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_pm.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace tama::esp32 {

// On-device Wi-Fi management portal (APSTA when home Wi-Fi is saved in NVS, WPA2-PSK SoftAP
// "MOCHI-AP" @ 192.168.4.1 otherwise) + esp_http_server with unified PIN entry authentication,
// 128-bit session tokens, Host/Origin checks, local/community pet store, save backup, and Web OTA.
// Turned on ONLY when user opens Watch Settings -> WIFI AP>, and fully shut down on EXIT AP
// so Wi-Fi consumes zero standby battery during normal virtual pet operation.
class WifiPortal {
public:
    static constexpr size_t MAX_SESSION_TOKENS = 4;
    static constexpr size_t MAX_PORTAL_URI_HANDLERS = 24;

    WifiPortal(
        TamagotchiApp& app,
        hal::Platform& platform,
        SemaphoreHandle_t app_mutex,
        OtaUpdater* ota = nullptr
    );
    ~WifiPortal();

    bool set_enabled(bool on);
    void revoke_session();
    bool is_running() const;
    hal::WifiPortalInfo status_info() const;
    void resume_deferred_sta_reconnect();

private:
    bool start();
    void stop();
    uint32_t current_session_gen() const;
    bool is_session_gen_active(uint32_t gen) const;
    bool load_wifi_creds(std::string& ssid, std::string& pass) const;
    bool save_wifi_creds(const std::string& ssid, const std::string& pass);
    bool clear_wifi_creds();
    bool apply_sta_config_and_connect(const std::string& ssid, const std::string& pass, uint32_t expected_gen = 0);

    static void wifi_event_handler(void* arg, esp_event_base_t base, int32_t id, void* data);

    static esp_err_t handle_index(httpd_req_t* req);
    static esp_err_t handle_get_info(httpd_req_t* req);
    static esp_err_t handle_post_auth_unlock(httpd_req_t* req);
    static esp_err_t handle_get_auth_status(httpd_req_t* req);
    static esp_err_t handle_post_storage_format(httpd_req_t* req);
    static esp_err_t handle_get_pets(httpd_req_t* req);
    static esp_err_t handle_put_pet(httpd_req_t* req);
    static esp_err_t handle_post_pet(httpd_req_t* req);
    static esp_err_t handle_delete_pet(httpd_req_t* req);
    static esp_err_t handle_get_foods(httpd_req_t* req);
    static esp_err_t handle_put_food(httpd_req_t* req);
    static esp_err_t handle_delete_food(httpd_req_t* req);
    static esp_err_t handle_get_games(httpd_req_t* req);
    static esp_err_t handle_put_game(httpd_req_t* req);
    static esp_err_t handle_delete_game(httpd_req_t* req);
    static esp_err_t handle_post_time(httpd_req_t* req);
    static esp_err_t handle_get_wifi(httpd_req_t* req);
    static esp_err_t handle_scan_wifi(httpd_req_t* req);
    static esp_err_t handle_post_wifi(httpd_req_t* req);
    static esp_err_t handle_delete_wifi(httpd_req_t* req);
    static esp_err_t handle_get_save(httpd_req_t* req);
    static esp_err_t handle_post_save(httpd_req_t* req);
    static esp_err_t handle_post_ota(httpd_req_t* req);

    static bool verify_host_and_origin(WifiPortal* self, httpd_req_t* req);
    static bool verify_session_token(WifiPortal* self, httpd_req_t* req, uint32_t* out_gen = nullptr);
    static bool reject_if_ota_busy(WifiPortal* self, httpd_req_t* req, bool close_sock);
    static bool reject_nonempty_body(httpd_req_t* req);

    TamagotchiApp& app_;
    hal::Platform& platform_;
    SemaphoreHandle_t app_mutex_ = nullptr;
    OtaUpdater* ota_ = nullptr;

    httpd_handle_t server_ = nullptr;
    SemaphoreHandle_t wifi_op_mutex_ = nullptr;  // Serializes STA driver transitions across HTTP & event tasks
    esp_event_handler_instance_t wifi_ev_inst_ = nullptr;
    esp_event_handler_instance_t ip_ev_inst_ = nullptr;
    bool netif_ready_ = false;
    bool running_ = false;
#ifdef CONFIG_PM_ENABLE
    esp_pm_lock_handle_t pm_no_sleep_lock_ = nullptr;
    esp_pm_lock_handle_t pm_cpu_max_lock_ = nullptr;
    bool pm_no_sleep_held_ = false;
    bool pm_cpu_max_held_ = false;
#endif

    mutable portMUX_TYPE state_mux_ = portMUX_INITIALIZER_UNLOCKED;
    uint32_t portal_session_gen_ = 0;
    bool sta_desired_ = false;
    bool sta_suppress_disconnect_ = false;
    bool sta_reconnect_deferred_ = false;
    bool sta_connected_ = false;
    bool sta_connecting_ = false;
    int sta_retries_ = 0;
    size_t saved_ssid_len_ = 0;
    char saved_ssid_[33]{};
    char sta_ip_[16]{};
    char ota_pin_[5]{};
    char ap_pass_[16]{};  // "MOCHI<4-digit-PIN>" WPA2-PSK SoftAP password
    uint8_t ota_pin_failures_ = 0;
    char session_tokens_[MAX_SESSION_TOKENS][33]{};
    size_t token_write_idx_ = 0;
};

} // namespace tama::esp32
