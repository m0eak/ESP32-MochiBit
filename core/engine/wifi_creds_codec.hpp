#pragma once

#include "core/engine/save_backup.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace tama {

// Single-record atomic versioned NVS blob for home Wi-Fi credentials.
// Prevents split-brain (new SSID + old password) if power is lost or a second nvs_set_str() fails.
#pragma pack(push, 1)
struct WifiCredsBlobV1 {
    uint32_t magic;       // 0x31464957 ("WIF1" LE)
    uint8_t version;      // 1
    uint8_t ssid_len;     // 1..32
    uint8_t pass_len;     // 0 or 8..64
    uint8_t reserved;     // 0
    char ssid[32];
    char pass[64];
    uint32_t crc32;       // IEEE CRC32 over bytes [0 .. offsetof(crc32))
};
#pragma pack(pop)

static_assert(sizeof(WifiCredsBlobV1) == 108, "WifiCredsBlobV1 layout must stay fixed at 108 bytes");

inline constexpr uint32_t WIFI_CREDS_MAGIC_V1 = 0x31464957u;
inline constexpr uint8_t WIFI_CREDS_VERSION_1 = 1u;

inline bool encode_wifi_creds_v1(const std::string& ssid, const std::string& pass, WifiCredsBlobV1& out) {
    if (ssid.empty() || ssid.size() > 32u || pass.size() > 64u) {
        return false;
    }
    if (!pass.empty() && pass.size() < 8u) {
        return false;
    }
    std::memset(&out, 0, sizeof(out));
    out.magic = WIFI_CREDS_MAGIC_V1;
    out.version = WIFI_CREDS_VERSION_1;
    out.ssid_len = static_cast<uint8_t>(ssid.size());
    out.pass_len = static_cast<uint8_t>(pass.size());
    std::memcpy(out.ssid, ssid.data(), out.ssid_len);
    if (out.pass_len > 0) {
        std::memcpy(out.pass, pass.data(), out.pass_len);
    }
    const size_t crc_len = offsetof(WifiCredsBlobV1, crc32);
    out.crc32 = ~msav_detail::crc32_update(0xFFFFFFFFu, reinterpret_cast<const uint8_t*>(&out), crc_len);
    return true;
}

inline bool decode_wifi_creds_v1(const uint8_t* raw, size_t len, std::string& out_ssid, std::string& out_pass) {
    out_ssid.clear();
    out_pass.clear();
    if (!raw || len != sizeof(WifiCredsBlobV1)) {
        return false;
    }
    WifiCredsBlobV1 blob{};
    std::memcpy(&blob, raw, sizeof(blob));
    if (blob.magic != WIFI_CREDS_MAGIC_V1 || blob.version != WIFI_CREDS_VERSION_1 || blob.reserved != 0u) {
        return false;
    }
    if (blob.ssid_len == 0u || blob.ssid_len > 32u || blob.pass_len > 64u) {
        return false;
    }
    if (blob.pass_len > 0u && blob.pass_len < 8u) {
        return false;
    }
    const size_t crc_len = offsetof(WifiCredsBlobV1, crc32);
    const uint32_t expected_crc = ~msav_detail::crc32_update(0xFFFFFFFFu, raw, crc_len);
    if (blob.crc32 != expected_crc) {
        return false;
    }
    out_ssid.assign(blob.ssid, blob.ssid_len);
    out_pass.assign(blob.pass, blob.pass_len);
    return true;
}

} // namespace tama
