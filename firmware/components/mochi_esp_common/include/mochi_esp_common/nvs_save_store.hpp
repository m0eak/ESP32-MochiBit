#pragma once
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace tama::esp32 {

// Shared leaf mutex serializing firmware NVS accesses against nvs_flash_deinit/init reconciliation.
std::mutex& nvs_io_mutex();

// Shared NVS helpers preserving v1.0/v1.1 namespace ("tamagotchi") and keys ("slot0"/"slot1"/"tz_min").
bool nvs_init_or_recover();
bool nvs_storage_read(uint8_t slot, void* dst, size_t len);
bool nvs_storage_write(uint8_t slot, const void* src, size_t len);
int16_t nvs_load_tz_offset_min(int16_t default_min = 480);
void nvs_save_tz_offset_min(int16_t tz_offset_min);

} // namespace tama::esp32
