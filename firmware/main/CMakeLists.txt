idf_component_register(
    SRCS
        "main.cpp"
        "board_desc.cpp"
    INCLUDE_DIRS
        "."
    REQUIRES
        mochi_core
        mochi_esp_common
        ${BOARD}
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    MOCHI_BOARD_ID="${MOCHI_BOARD_ID}"
    MOCHI_CHIP_ID=${MOCHI_CHIP_ID}
)
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++17 -Wall -Wextra)
# Force linker to retain .rodata_custom_desc board identity symbol at offset 0x120
target_link_options(${COMPONENT_LIB} INTERFACE "-u" "kMochiBoardDesc")
