idf_component_register(
    SRCS
        "src/hal_waveshare_216.cpp"
    INCLUDE_DIRS
        "src"
    REQUIRES
        mochi_core
        mochi_esp_common
        driver
        esp_lcd
        esp_timer
        waveshare__esp32_s3_touch_amoled_2_16
)

target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++17 -Wall -Wextra)
