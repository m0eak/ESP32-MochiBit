#include "mochi_esp_common/board_contract.hpp"
#include "mochi_esp_common/mochi_app_main.hpp"

#ifndef MOCHI_BOARD_ID
#error "MOCHI_BOARD_ID must be defined by selected board.cmake"
#endif
#ifndef MOCHI_CHIP_ID
#error "MOCHI_CHIP_ID must be defined by selected board.cmake"
#endif

extern "C" void app_main(void) {
    tama::esp32::run_mochi_app_main(
        tama::esp32::get_board_platform(),
        MOCHI_BOARD_ID,
        static_cast<uint16_t>(MOCHI_CHIP_ID)
    );
}
