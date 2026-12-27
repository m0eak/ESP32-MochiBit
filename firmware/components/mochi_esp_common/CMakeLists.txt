idf_component_register(
    SRCS
        "src/nvs_save_store.cpp"
        "src/littlefs_pet_store.cpp"
        "src/ota_updater.cpp"
        "src/wifi_portal.cpp"
        "src/mochi_app_main.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        mochi_core
        nvs_flash
        esp_timer
        esp_wifi
        esp_pm
        esp_netif
        esp_event
        esp_http_server
        esp_partition
        app_update
        bootloader_support
        mbedtls
        joltwallet__littlefs
)

target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++17 -Wall -Wextra)
