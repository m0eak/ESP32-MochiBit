#pragma once
#include "pet_state.hpp"
#include "save_codec.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace tama {

// Versioned portable save backup container (.msav v1):
//   Header (16 bytes, explicit little-endian):
//     [0..3]   magic[4]            = "MSAV"
//     [4..5]   container_version   = 1
//     [6..7]   flags               = 0 (reserved, must be 0 in v1)
//     [8..11]  payload_len         = byte length of TLV chunks (<= MSAV_MAX_PAYLOAD)
//     [12..15] crc32               = IEEE CRC32 over bytes[0..11] || bytes[16 .. 16 + payload_len)
//   TLV chunks:
//     [0..1]   chunk_type          (bit 15 = required flag; 0x8001 = CORE required chunk)
//     [2..3]   schema_ver          (independent from NVS SAVE_VERSION; CORE v1 = 1)
//     [4..7]   chunk_len
//     [8..]    chunk data (explicit little-endian, zero compiler padding dependence)
//   CORE v1 payload = 68 bytes -> total v1 file = 16 + 8 + 68 = 92 bytes.

inline constexpr char MSAV_MAGIC[4] = {'M', 'S', 'A', 'V'};
inline constexpr uint16_t MSAV_CONTAINER_VERSION = 1;
inline constexpr uint16_t MSAV_CHUNK_REQUIRED_BIT = 0x8000u;
inline constexpr uint16_t MSAV_CHUNK_CORE = 0x8001u;
inline constexpr uint16_t MSAV_CORE_SCHEMA_V1 = 1;
inline constexpr size_t MSAV_HEADER_BYTES = 16;
inline constexpr size_t MSAV_CHUNK_HEADER_BYTES = 8;
inline constexpr size_t MSAV_CORE_V1_BYTES = 68;
inline constexpr size_t MSAV_MAX_PAYLOAD = 4096;
inline constexpr size_t MSAV_MAX_FILE_BYTES = MSAV_HEADER_BYTES + MSAV_MAX_PAYLOAD;
inline constexpr size_t MSAV_V1_TOTAL_BYTES = MSAV_HEADER_BYTES + MSAV_CHUNK_HEADER_BYTES + MSAV_CORE_V1_BYTES;

enum class MsavDecodeStatus : uint8_t {
    Ok = 0,
    BadSize,
    BadMagic,
    UnsupportedVersion,
    BadFlags,
    BadCrc,
    MalformedChunk,
    UnsupportedRequiredChunk,
    DuplicateCore,
    MissingCore,
    InvalidField,
};

struct SaveBackupData {
    uint8_t theme_id = 1;        // 0..2
    uint8_t brightness = 4;      // 1..5
    uint8_t volume = 3;          // 0..4
    uint8_t lifecycle_mode = 0;  // 0..1
    uint8_t setup_done = 1;      // 0..1
    int16_t tz_offset_min = 480; // -720..840
    uint16_t generation = 1;     // >= 1
    uint16_t graduated_count = 0;
    uint16_t angel_count = 0;
    char species_id[16] = "mochi";
    PetState pet{};
    uint32_t exported_at_epoch = 0;
};

namespace msav_detail {

inline void put_u16_le(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void put_u32_le(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void put_u64_le(uint8_t* p, uint64_t v) {
    put_u32_le(p, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
    put_u32_le(p + 4, static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFULL));
}

inline uint16_t get_u16_le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t get_u32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t get_u64_le(const uint8_t* p) {
    return static_cast<uint64_t>(get_u32_le(p)) |
           (static_cast<uint64_t>(get_u32_le(p + 4)) << 32);
}

inline uint32_t crc32_update(uint32_t crc, const uint8_t* bytes, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        crc ^= bytes[i];
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return crc;
}

inline uint32_t compute_msav_crc32(const uint8_t* hdr_first_12, const uint8_t* payload, size_t payload_len) {
    uint32_t crc = 0xFFFFFFFFu;
    crc = crc32_update(crc, hdr_first_12, 12);
    crc = crc32_update(crc, payload, payload_len);
    return ~crc;
}

inline bool is_valid_species_id(const char (&raw)[16]) {
    size_t len = 0;
    while (len < 16 && raw[len] != '\0') {
        const char c = raw[len];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
        ++len;
    }
    if (len == 0 || len >= 16) return false;  // Must be 1..15 chars and NUL-terminated
    for (size_t i = len; i < 16; ++i) {
        if (raw[i] != '\0') return false;  // Require clean zero tail padding
    }
    return true;
}

inline bool validate_backup_fields(const SaveBackupData& d) {
    if (d.theme_id > 2u) return false;
    if (d.brightness < 1u || d.brightness > 5u) return false;
    if (d.volume > 4u) return false;
    if (d.lifecycle_mode > 1u) return false;
    if (d.setup_done > 1u) return false;
    if (d.tz_offset_min < -720 || d.tz_offset_min > 840) return false;
    if (d.generation < 1u) return false;
    if (!is_valid_species_id(d.species_id)) return false;

    if (d.pet.hunger > 100u || d.pet.happiness > 100u || d.pet.hygiene > 100u ||
        d.pet.energy > 100u || d.pet.health > 100u) {
        return false;
    }
    if (d.pet.poop_count > 4u) return false;
    if (d.pet.stage > static_cast<uint8_t>(GrowthStage::Angel)) return false;
    if (d.pet.sleeping > 1u || d.pet.sick > 1u) return false;
    if (d.pet.branch > static_cast<uint8_t>(EvolutionBranch::Chill)) return false;
    return true;
}

} // namespace msav_detail

inline bool encode_save_msav(const SaveBackupData& data, uint8_t* dst, size_t cap, size_t& out_len) {
    out_len = 0;
    if (!dst || cap < MSAV_V1_TOTAL_BYTES) {
        return false;
    }
    if (!msav_detail::validate_backup_fields(data)) {
        return false;
    }

    const uint32_t payload_len = static_cast<uint32_t>(MSAV_CHUNK_HEADER_BYTES + MSAV_CORE_V1_BYTES);

    // 1. File header [0..11]
    std::memcpy(dst, MSAV_MAGIC, 4);
    msav_detail::put_u16_le(dst + 4, MSAV_CONTAINER_VERSION);
    msav_detail::put_u16_le(dst + 6, 0u);
    msav_detail::put_u32_le(dst + 8, payload_len);

    // 2. CORE TLV chunk header [16..23]
    uint8_t* const payload = dst + MSAV_HEADER_BYTES;
    msav_detail::put_u16_le(payload + 0, MSAV_CHUNK_CORE);
    msav_detail::put_u16_le(payload + 2, MSAV_CORE_SCHEMA_V1);
    msav_detail::put_u32_le(payload + 4, static_cast<uint32_t>(MSAV_CORE_V1_BYTES));

    // 3. CORE v1 body [24..91] (68 bytes, explicit little-endian)
    uint8_t* const body = payload + MSAV_CHUNK_HEADER_BYTES;
    std::memset(body, 0, MSAV_CORE_V1_BYTES);
    body[0] = data.theme_id;
    body[1] = data.brightness;
    body[2] = data.volume;
    body[3] = data.lifecycle_mode;
    body[4] = data.setup_done;
    body[5] = 0u;  // reserved0
    msav_detail::put_u16_le(body + 6, static_cast<uint16_t>(data.tz_offset_min));
    msav_detail::put_u16_le(body + 8, data.generation);
    msav_detail::put_u16_le(body + 10, data.graduated_count);
    msav_detail::put_u16_le(body + 12, data.angel_count);
    std::memcpy(body + 14, data.species_id, 16);
    body[30] = data.pet.hunger;
    body[31] = data.pet.happiness;
    body[32] = data.pet.hygiene;
    body[33] = data.pet.energy;
    body[34] = data.pet.health;
    body[35] = data.pet.poop_count;
    body[36] = data.pet.stage;
    body[37] = data.pet.sleeping;
    body[38] = data.pet.sick;
    body[39] = data.pet.care_mistakes;
    body[40] = data.pet.branch;
    // body[41..43] reserved1 = 0
    msav_detail::put_u32_le(body + 44, data.pet.age_sec);
    msav_detail::put_u32_le(body + 48, data.pet.total_steps);
    msav_detail::put_u64_le(body + 52, data.pet.last_tick_epoch);
    msav_detail::put_u32_le(body + 60, data.pet.rng_state ? data.pet.rng_state : SAVE_MAGIC);
    msav_detail::put_u32_le(body + 64, data.exported_at_epoch);

    // 4. Whole-file CRC32 over bytes[0..11] || bytes[16..16+payload_len)
    const uint32_t crc = msav_detail::compute_msav_crc32(dst, payload, payload_len);
    msav_detail::put_u32_le(dst + 12, crc);

    out_len = MSAV_V1_TOTAL_BYTES;
    return true;
}

inline MsavDecodeStatus decode_save_msav(const uint8_t* src, size_t len, SaveBackupData& out) {
    if (!src || len < MSAV_HEADER_BYTES || len > MSAV_MAX_FILE_BYTES) {
        return MsavDecodeStatus::BadSize;
    }
    if (std::memcmp(src, MSAV_MAGIC, 4) != 0) {
        return MsavDecodeStatus::BadMagic;
    }
    const uint16_t container_ver = msav_detail::get_u16_le(src + 4);
    if (container_ver != MSAV_CONTAINER_VERSION) {
        return MsavDecodeStatus::UnsupportedVersion;
    }
    const uint16_t flags = msav_detail::get_u16_le(src + 6);
    if (flags != 0u) {
        return MsavDecodeStatus::BadFlags;
    }
    const uint32_t payload_len = msav_detail::get_u32_le(src + 8);
    if (payload_len > MSAV_MAX_PAYLOAD || static_cast<size_t>(payload_len) != len - MSAV_HEADER_BYTES) {
        return MsavDecodeStatus::BadSize;
    }
    const uint32_t stored_crc = msav_detail::get_u32_le(src + 12);
    const uint8_t* const payload = src + MSAV_HEADER_BYTES;
    const uint32_t actual_crc = msav_detail::compute_msav_crc32(src, payload, payload_len);
    if (stored_crc != actual_crc) {
        return MsavDecodeStatus::BadCrc;
    }

    bool found_core = false;
    SaveBackupData parsed{};
    size_t off = 0;
    while (off < payload_len) {
        if (payload_len - off < MSAV_CHUNK_HEADER_BYTES) {
            return MsavDecodeStatus::MalformedChunk;
        }
        const uint16_t chunk_type = msav_detail::get_u16_le(payload + off + 0);
        const uint16_t schema_ver = msav_detail::get_u16_le(payload + off + 2);
        const uint32_t chunk_len = msav_detail::get_u32_le(payload + off + 4);
        off += MSAV_CHUNK_HEADER_BYTES;
        if (chunk_len > payload_len - off) {
            return MsavDecodeStatus::MalformedChunk;
        }
        const uint8_t* const cdata = payload + off;
        off += chunk_len;

        if (chunk_type == MSAV_CHUNK_CORE) {
            if (found_core) {
                return MsavDecodeStatus::DuplicateCore;
            }
            if (schema_ver != MSAV_CORE_SCHEMA_V1) {
                return MsavDecodeStatus::UnsupportedRequiredChunk;
            }
            if (chunk_len != MSAV_CORE_V1_BYTES) {
                return MsavDecodeStatus::MalformedChunk;
            }
            if (cdata[5] != 0u || cdata[41] != 0u || cdata[42] != 0u || cdata[43] != 0u) {
                return MsavDecodeStatus::InvalidField;
            }

            parsed.theme_id = cdata[0];
            parsed.brightness = cdata[1];
            parsed.volume = cdata[2];
            parsed.lifecycle_mode = cdata[3];
            parsed.setup_done = cdata[4];
            parsed.tz_offset_min = static_cast<int16_t>(msav_detail::get_u16_le(cdata + 6));
            parsed.generation = msav_detail::get_u16_le(cdata + 8);
            parsed.graduated_count = msav_detail::get_u16_le(cdata + 10);
            parsed.angel_count = msav_detail::get_u16_le(cdata + 12);
            std::memcpy(parsed.species_id, cdata + 14, 16);

            parsed.pet = PetState{};
            parsed.pet.hunger = cdata[30];
            parsed.pet.happiness = cdata[31];
            parsed.pet.hygiene = cdata[32];
            parsed.pet.energy = cdata[33];
            parsed.pet.health = cdata[34];
            parsed.pet.poop_count = cdata[35];
            parsed.pet.stage = cdata[36];
            parsed.pet.sleeping = cdata[37];
            parsed.pet.sick = cdata[38];
            parsed.pet.care_mistakes = cdata[39];
            parsed.pet.branch = cdata[40];
            parsed.pet.pad = 0;
            parsed.pet.age_sec = msav_detail::get_u32_le(cdata + 44);
            parsed.pet.total_steps = msav_detail::get_u32_le(cdata + 48);
            parsed.pet.last_tick_epoch = msav_detail::get_u64_le(cdata + 52);
            const uint32_t rng = msav_detail::get_u32_le(cdata + 60);
            parsed.pet.rng_state = rng ? rng : SAVE_MAGIC;
            parsed.exported_at_epoch = msav_detail::get_u32_le(cdata + 64);

            if (!msav_detail::validate_backup_fields(parsed)) {
                return MsavDecodeStatus::InvalidField;
            }
            found_core = true;
        } else if ((chunk_type & MSAV_CHUNK_REQUIRED_BIT) != 0u) {
            return MsavDecodeStatus::UnsupportedRequiredChunk;
        } else {
            // Optional future extension chunk: safely skip in v1 reader.
        }
    }

    if (!found_core) {
        return MsavDecodeStatus::MissingCore;
    }
    out = parsed;
    return MsavDecodeStatus::Ok;
}

} // namespace tama
