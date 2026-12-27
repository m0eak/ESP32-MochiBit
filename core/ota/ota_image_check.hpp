#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace tama::ota {

// ESP-IDF v5.x application image fixed layout offsets:
//   0x000..0x017 (24B): esp_image_header_t (magic=0xE9 at 0x00, chip_id uint16 LE at 0x0C)
//   0x018..0x01F  (8B): esp_image_segment_header_t (load_addr at 0x18, data_len uint32 LE at 0x1C)
//   0x020..0x11F (256B): esp_app_desc_t (magic_word=0xABCD5432 at 0x20, version[32] at 0x30)
//   0x120..0x147 (40B): .rodata_custom_desc -> MochiBoardDesc (magic="MOCH", format_ver=1, board_id)
constexpr uint8_t ESP_IMG_MAGIC = 0xE9u;
constexpr uint32_t ESP_APP_DESC_MAGIC = 0xABCD5432u;
constexpr uint32_t MOCHI_BOARD_DESC_MAGIC = 0x4D4F4348u;  // "MOCH" (little-endian 0x48 0x43 0x4F 0x4D)
constexpr uint16_t MOCHI_BOARD_DESC_FORMAT_VER = 1u;

constexpr size_t OFFSET_CHIP_ID = 0x0Cu;
constexpr size_t OFFSET_SEG0_LEN = 0x1Cu;
constexpr size_t OFFSET_APP_DESC = 0x20u;
constexpr size_t ESP_APP_DESC_SIZE = 256u;
constexpr size_t OFFSET_BOARD_DESC = OFFSET_APP_DESC + ESP_APP_DESC_SIZE;  // 0x120

struct MochiBoardDesc {
    uint32_t magic;       // MOCHI_BOARD_DESC_MAGIC
    uint16_t format_ver;  // MOCHI_BOARD_DESC_FORMAT_VER (1)
    uint16_t reserved;    // 0
    char board_id[32];    // NUL-terminated ASCII slug, e.g. "waveshare_s3_amoled_216"
};

static_assert(sizeof(MochiBoardDesc) == 40, "MochiBoardDesc must remain 40 bytes");

constexpr size_t MIN_OTA_PROBE_BYTES = OFFSET_BOARD_DESC + sizeof(MochiBoardDesc);  // 0x148 (328 bytes)

inline uint16_t read_u16_le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t read_u32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

// Strict pre-erase validation of an incoming ESP-IDF app .bin prefix.
// Rejects merged 0x0 full.bin images, wrong chip targets, corrupt/truncated files,
// missing .rodata_custom_desc descriptors, and mismatched board_id images.
inline bool validate_ota_image_prefix(
    const uint8_t* prefix,
    size_t prefix_len,
    size_t total_len,
    size_t max_slot_bytes,
    uint16_t expected_chip_id,
    const char* expected_board_id,
    const char** out_err = nullptr
) {
    auto fail = [&](const char* msg) {
        if (out_err) *out_err = msg;
        return false;
    };

    if (!prefix || !expected_board_id || expected_board_id[0] == '\0') {
        return fail("internal invalid validator args");
    }
    if (total_len < MIN_OTA_PROBE_BYTES) {
        return fail("firmware image too small");
    }
    if (max_slot_bytes == 0 || total_len > max_slot_bytes) {
        return fail("firmware exceeds target OTA partition size");
    }
    if (prefix_len < MIN_OTA_PROBE_BYTES) {
        return fail("incomplete image header");
    }

    // 1. ESP image magic (0xE9) & chip_id
    if (prefix[0] != ESP_IMG_MAGIC) {
        return fail("not an ESP firmware image (bad magic)");
    }
    const uint16_t chip_id = read_u16_le(prefix + OFFSET_CHIP_ID);
    if (chip_id != expected_chip_id) {
        return fail("firmware chip target mismatch");
    }

    // 2. First segment must cover both esp_app_desc_t and MochiBoardDesc AND fit within declared image length
    const uint32_t seg0_len = read_u32_le(prefix + OFFSET_SEG0_LEN);
    if (seg0_len < ESP_APP_DESC_SIZE + sizeof(MochiBoardDesc)) {
        return fail("invalid first segment (is this full.bin?)");
    }
    if (seg0_len > total_len - OFFSET_APP_DESC) {
        return fail("truncated firmware image (segment 0 exceeds file size)");
    }

    // 3. esp_app_desc_t magic_word at 0x20 (reliably rejects merged 0x0 full.bin!)
    const uint32_t app_magic = read_u32_le(prefix + OFFSET_APP_DESC);
    if (app_magic != ESP_APP_DESC_MAGIC) {
        return fail("missing app descriptor (do not upload 0x0 full.bin; use *_app.bin)");
    }

    // 4. MochiBoardDesc at 0x120 (.rodata_custom_desc)
    const uint8_t* bd = prefix + OFFSET_BOARD_DESC;
    const uint32_t bd_magic = read_u32_le(bd + 0);
    const uint16_t bd_ver = read_u16_le(bd + 4);
    if (bd_magic != MOCHI_BOARD_DESC_MAGIC || bd_ver != MOCHI_BOARD_DESC_FORMAT_VER) {
        return fail("missing or incompatible MochiBit board descriptor");
    }

    const char* img_board = reinterpret_cast<const char*>(bd + 8);
    // Ensure board_id inside image is NUL-terminated within 32 bytes
    bool has_nul = false;
    for (size_t i = 0; i < 32; ++i) {
        if (img_board[i] == '\0') {
            has_nul = true;
            break;
        }
    }
    if (!has_nul) {
        return fail("malformed board_id in image");
    }
    if (std::strcmp(img_board, expected_board_id) != 0) {
        return fail("firmware is for a different board model");
    }

    if (out_err) *out_err = nullptr;
    return true;
}

inline bool is_valid_sha256_hex(const char* s) {
    if (!s) return false;
    for (size_t i = 0; i < 64; ++i) {
        const char c = s[i];
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!hex) return false;
    }
    return s[64] == '\0';
}

// Parse raw URL query string (without leading '?') for optional `sha256=<64-hex>`.
// Returns true if query has no `sha256` key (has_sha=false) OR has exactly one valid
// `sha256=<64-hex>` parameter (has_sha=true, out_sha filled).
// Returns false on malformed/bare/empty/truncated/duplicate `sha256` parameters so
// callers return HTTP 400 instead of silently downgrading to unverified upload.
inline bool parse_ota_sha256_query(const char* query, char out_sha[65], bool& has_sha) {
    has_sha = false;
    if (out_sha) out_sha[0] = '\0';
    if (!query || query[0] == '\0') return true;

    const char* p = query;
    while (*p != '\0') {
        const char* amp = std::strchr(p, '&');
        const size_t tok_len = amp ? static_cast<size_t>(amp - p) : std::strlen(p);
        if (tok_len > 0) {
            const char* eq = static_cast<const char*>(std::memchr(p, '=', tok_len));
            const size_t key_len = eq ? static_cast<size_t>(eq - p) : tok_len;
            if (key_len == 6 && std::memcmp(p, "sha256", 6) == 0) {
                if (!eq || has_sha) {
                    return false;  // bare `?sha256` (missing '=') or duplicate parameter
                }
                const char* val = eq + 1;
                const size_t val_len = tok_len - key_len - 1;
                if (val_len != 64) {
                    return false;
                }
                char tmp[65]{};
                std::memcpy(tmp, val, 64);
                tmp[64] = '\0';
                if (!is_valid_sha256_hex(tmp)) {
                    return false;
                }
                if (out_sha) std::memcpy(out_sha, tmp, 65);
                has_sha = true;
            }
        }
        if (!amp) break;
        p = amp + 1;
    }
    return true;
}

} // namespace tama::ota
