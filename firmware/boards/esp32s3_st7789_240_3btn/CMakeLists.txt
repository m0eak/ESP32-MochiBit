idf_component_register(
    SRCS
        "src/hal_st7789_240.cpp"
    INCLUDE_DIRS
        "src"
    REQUIRES
        mochi_core
        mochi_esp_common
        driver
        esp_lcd
        esp_timer
)

target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++17 -Wall -Wextra)
