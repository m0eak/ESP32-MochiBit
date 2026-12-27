#pragma once
#include "engine/pet_state.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace tama::assets {

inline constexpr size_t MFD_HEADER_BYTES = 24u;
inline constexpr size_t MFD_MAX_CONTAINER_BYTES = 2048u;
inline constexpr size_t MFD_V1_MAX_VALID_BYTES = 24u + 2u * 16u + 3u * 16u * 16u;  // 824 B
inline constexpr size_t MAX_EXTERNAL_FOODS = 32u;

// Lightweight metadata kept in RAM for every built-in or external food plugin (~64 B/entry).
// Pixel frames for external `.mfd` foods are loaded on demand into short-lived snapshots.
struct FoodEntry {
    std::string id;          // Stable slug: built-ins {"rice","drink","meat","cake"}, external [a-z0-9_-]{1,15}
    std::string label;       // 1..5 uppercase ASCII [A-Z0-9 /-]
    FoodCategory category = FoodCategory::Meal;
    uint8_t hunger_gain = 0;
    uint8_t happy_gain = 0;
    uint8_t energy_gain = 0;
    uint8_t width = 12;
    uint8_t height = 12;
    uint8_t frame_count = 1;
    bool built_in = false;
    FoodId builtin_id = FoodId::Onigiri;
    uint32_t crc32 = 0;  // Whole-file IEEE 802.3 CRC32 (0 for built-in ROM foods)

    FoodItem to_food_item() const {
        return FoodItem{builtin_id, label.c_str(), category, hunger_gain, happy_gain, energy_gain};
    }
};

// Decoded runtime food sprite snapshot (1..3 frames, 8..16 px, 2..16 RGB565 colors; <= 824 B).
struct FoodPack {
    FoodEntry meta{};
    std::vector<uint16_t> palette_rgb565;        // Index 0 = transparent
    std::vector<std::vector<uint8_t>> frames;    // 1..3 frames of width*height indexed pixels

    bool valid() const {
        return !frames.empty() && !palette_rgb565.empty() && meta.width >= 8 && meta.height >= 8;
    }

    const uint8_t* frame_data(uint8_t idx) const {
        if (frames.empty()) return nullptr;
        return frames[idx % frames.size()].data();
    }
};

// Strict food slug validation ([a-z0-9_-]{1,15}) and built-in reservation check.
bool is_strict_food_id(const std::string& id);
bool is_reserved_food_id(const std::string& id);

// Parse & strictly validate a binary `.mfd` v1 food pack (header, bounds, label, IEEE CRC32, exact length, pixels).
bool parse_mfd_pack(const std::string& id, const uint8_t* data, size_t len, FoodPack& out);

// Encode a FoodPack into canonical `.mfd` v1 bytes (used by unit tests & tooling parity checks).
bool encode_mfd_pack(const FoodPack& pack, std::vector<uint8_t>& out);

// Dynamic food plugin catalog:
//   - Slots 0..3 are permanent ROM built-ins ("rice", "drink", "meat", "cake"), non-deletable.
//   - External `.mfd` foods append at indices 4..35 (pages 2..N), backed by LittleFS `/pets/foods/*.mfd`.
//   - Stateless wrt NVS/.msav saves: adding/removing foods never corrupts save records.
class FoodRegistry {
public:
    using LoaderFn = std::function<bool(const std::string& id, std::vector<uint8_t>& out_mfd)>;

    FoodRegistry();

    void set_loader(LoaderFn loader) { loader_ = std::move(loader); }

    bool register_mfd(const std::string& id, const uint8_t* data, size_t len, bool backed_by_store = false);
    bool register_backed_entry(const FoodEntry& entry);
    bool remove_by_id(const std::string& id);
    void clear_external_entries();

    // Load an external food's pixel/palette snapshot on demand (returns false for built-ins or missing/corrupt files).
    bool load_pack(const std::string& id, FoodPack& out_pack) const;

    const FoodEntry* find_by_id(const std::string& id) const;
    const FoodEntry* at(size_t index) const;
    size_t count() const { return entries_.size(); }
    size_t external_count() const { return entries_.size() > 4u ? (entries_.size() - 4u) : 0u; }
    uint8_t page_count() const { return static_cast<uint8_t>((entries_.size() + 3u) / 4u); }
    const std::vector<FoodEntry>& entries() const { return entries_; }
    size_t in_memory_blob_count() const { return mem_blobs_.size(); }

private:
    void init_builtins();

    std::vector<FoodEntry> entries_;
    LoaderFn loader_{};
    std::unordered_map<std::string, std::vector<uint8_t>> mem_blobs_;
};

} // namespace tama::assets
