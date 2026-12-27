#pragma once
#include "pet_state.hpp"

#include <cstddef>
#include <cstdint>

namespace tama {

constexpr uint32_t SAVE_MAGIC = 0x54414D41u;  // "TAMA"
constexpr uint16_t SAVE_VERSION = 5;

struct SaveRecord {
    uint32_t magic = SAVE_MAGIC;
    uint16_t version = SAVE_VERSION;
    uint8_t theme_id = 1;        // Low nibble: 0=RetroLCD, 1=AmoledGlow, 2=ColorGrid; high nibble: 0=default Lv4(75%), 1..5=brightness Lv1..Lv5
    uint8_t muted = 0;           // Backwards-compatible audio volume encoding: 0=Lv3(75%), 1=Lv0(Mute), 2=Lv1, 3=Lv2, 4=Lv3, 5=Lv4(100%)
    uint8_t lifecycle_mode = 0;  // 0=Cozy (Mode A default), 1=Hardcore (Mode B)
    uint8_t setup_done = 0;      // 0 = first-boot time/TZ onboarding pending, 1 = completed
    int16_t tz_offset_min = 480; // Local timezone offset in minutes from UTC (default +480 = UTC+8 Beijing)
    uint16_t generation = 1;     // Generation counter (increments on graduation or new egg after Angel)
    uint16_t graduated_count = 0;
    uint16_t angel_count = 0;
    uint32_t seq = 0;
    char species_id[16] = "mochi";  // Stable pet pack id (never breaks when packs are added/reordered)
    PetState pet{};
    uint32_t crc32 = 0;
};

inline uint32_t compute_crc32(const void* data, size_t len) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= bytes[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

inline void finalize_save_record(SaveRecord& rec) {
    rec.magic = SAVE_MAGIC;
    rec.version = SAVE_VERSION;
    rec.crc32 = 0;
    rec.crc32 = compute_crc32(&rec, offsetof(SaveRecord, crc32));
}

inline bool validate_save_record(const SaveRecord& rec) {
    if (rec.magic != SAVE_MAGIC || rec.version != SAVE_VERSION) {
        return false;
    }
    const uint32_t expected = compute_crc32(&rec, offsetof(SaveRecord, crc32));
    return rec.crc32 == expected;
}

// Pick the newest valid slot out of two alternating NVS/SD slots (power-loss safe).
// Returns 0 or 1 for valid slot index, or -1 if neither slot is valid.
inline int select_latest_save_slot(const SaveRecord& slot0, bool has0, const SaveRecord& slot1, bool has1) {
    const bool ok0 = has0 && validate_save_record(slot0);
    const bool ok1 = has1 && validate_save_record(slot1);
    if (ok0 && ok1) {
        // Modulo-2^32 signed difference handles UINT32_MAX -> 0 wrap cleanly.
        return (static_cast<int32_t>(slot1.seq - slot0.seq) > 0) ? 1 : 0;
    }
    if (ok0) return 0;
    if (ok1) return 1;
    return -1;
}

// Backwards-compatible 5-level volume encoding in SaveRecord::muted (zero struct layout change!):
// Legacy saves: 0 -> Lv3 (75% default), 1 -> Lv0 (Muted). New levels: 2->Lv1, 3->Lv2, 0/4->Lv3, 5->Lv4.
inline uint8_t encode_volume_to_muted_byte(uint8_t level) {
    if (level == 0) return 1;
    if (level == 1) return 2;
    if (level == 2) return 3;
    if (level == 3) return 0;
    return 5;
}

inline uint8_t decode_volume_from_muted_byte(uint8_t raw) {
    if (raw == 1) return 0;
    if (raw == 2) return 1;
    if (raw == 3) return 2;
    if (raw == 0 || raw == 4) return 3;
    return 4;
}

// Backwards-compatible 5-level brightness encoding in SaveRecord::theme_id high nibble (zero struct layout change!):
// Legacy saves have high nibble == 0 -> decoded as default Lv4 (75%). Values 1..5 map to Lv1..Lv5.
inline uint8_t encode_theme_and_brightness(uint8_t theme_id, uint8_t brightness_level) {
    const uint8_t t = static_cast<uint8_t>(theme_id % 3u);
    const uint8_t b = (brightness_level < 1u) ? 1u : (brightness_level > 5u ? 5u : brightness_level);
    return static_cast<uint8_t>(t | (b << 4));
}

inline uint8_t decode_theme_from_byte(uint8_t raw) {
    return static_cast<uint8_t>((raw & 0x0Fu) % 3u);
}

inline uint8_t decode_brightness_from_byte(uint8_t raw) {
    const uint8_t hi = static_cast<uint8_t>((raw >> 4) & 0x0Fu);
    return (hi >= 1u && hi <= 5u) ? hi : 4u;
}

} // namespace tama
