#pragma once
#include "mochi_esp_common/board_contract.hpp"

#include <cstdint>

namespace tama::esp32 {

// Shared ESP-IDF entry loop (platform init + rollback guard + OTA pause/resume + PortalStopping mutex).
void run_mochi_app_main(BoardPlatform& platform, const char* board_id, uint16_t chip_id);

} // namespace tama::esp32
