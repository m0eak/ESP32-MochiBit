#include "core/ota/ota_image_check.hpp"

#ifndef MOCHI_BOARD_ID
#error "MOCHI_BOARD_ID must be defined by selected board.cmake"
#endif

// Placed in `.rodata_custom_desc` immediately after `esp_app_desc_t` (file offset 0x120)
// and kept via linker `-u kMochiBoardDesc` so both OTA pre-erase verification and release
// packaging scripts can read the exact board identity directly from any *_app.bin file.
extern "C" __attribute__((section(".rodata_custom_desc"), used))
const tama::ota::MochiBoardDesc kMochiBoardDesc = {
    tama::ota::MOCHI_BOARD_DESC_MAGIC,
    tama::ota::MOCHI_BOARD_DESC_FORMAT_VER,
    0,
    MOCHI_BOARD_ID,
};
