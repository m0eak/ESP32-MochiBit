#include "food_registry.hpp"
#include "engine/save_backup.hpp"

#include <algorithm>
#include <cstring>

namespace tama::assets {

namespace {

constexpr uint8_t MFD_VERSION_1 = 1u;
constexpr uint8_t MAX_HUNGER_GAIN = 40u;
constexpr uint8_t MAX_HAPPY_GAIN = 25u;
constexpr uint8_t MAX_ENERGY_GAIN = 15u;
constexpr uint8_t MIN_FOOD_DIM = 8u;
constexpr uint8_t MAX_FOOD_DIM = 16u;
constexpr uint8_t MIN_FOOD_FRAMES = 1u;
constexpr uint8_t MAX_FOOD_FRAMES = 3u;
constexpr uint8_t MIN_FOOD_PAL = 2u;
constexpr uint8_t MAX_FOOD_PAL = 16u;

inline uint16_t get_u16_le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t get_u32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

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

uint32_t compute_mfd_crc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    crc = msav_detail::crc32_update(crc, data, 20u);
    if (len > MFD_HEADER_BYTES) {
        crc = msav_detail::crc32_update(crc, data + MFD_HEADER_BYTES, len - MFD_HEADER_BYTES);
    }
    return ~crc;
}

bool validate_mfd_label(const uint8_t raw[6], std::string& out_label) {
    out_label.clear();
    if (raw[5] != 0u) return false;  // Byte 19 MUST be NUL
    bool seen_nul = false;
    bool has_non_space = false;
    for (size_t i = 0; i < 6u; ++i) {
        const uint8_t b = raw[i];
        if (b == 0u) {
            seen_nul = true;
            continue;
        }
        if (seen_nul) return false;  // Strict zero-padded tail required
        const bool ok = (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') || b == ' ' || b == '/' || b == '-';
        if (!ok) return false;
        if (b != ' ') has_non_space = true;
        out_label.push_back(static_cast<char>(b));
    }
    return !out_label.empty() && out_label.size() <= 5u && has_non_space;
}

} // namespace

bool is_strict_food_id(const std::string& id) {
    if (id.empty() || id.size() > 15u) return false;
    for (unsigned char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

bool is_reserved_food_id(const std::string& id) {
    return id == "rice" || id == "drink" || id == "meat" || id == "cake";
}

bool parse_mfd_pack(const std::string& id, const uint8_t* data, size_t len, FoodPack& out) {
    if (!is_strict_food_id(id) || is_reserved_food_id(id)) {
        return false;
    }
    if (!data || len < MFD_HEADER_BYTES || len > MFD_MAX_CONTAINER_BYTES) {
        return false;
    }
    if (std::memcmp(data, "MFD1", 4u) != 0) {
        return false;
    }
    const uint8_t version = data[4];
    const uint8_t category = data[5];
    const uint8_t hunger_gain = data[6];
    const uint8_t happy_gain = data[7];
    const uint8_t energy_gain = data[8];
    const uint8_t width = data[9];
    const uint8_t height = data[10];
    const uint8_t frame_count = data[11];
    const uint8_t palette_size = data[12];
    const uint8_t flags = data[13];

    if (version != MFD_VERSION_1) return false;
    if (category > 1u) return false;
    if (hunger_gain > MAX_HUNGER_GAIN || happy_gain > MAX_HAPPY_GAIN || energy_gain > MAX_ENERGY_GAIN) return false;
    if (static_cast<unsigned>(hunger_gain) + happy_gain + energy_gain == 0u) return false;
    if (width < MIN_FOOD_DIM || width > MAX_FOOD_DIM || height < MIN_FOOD_DIM || height > MAX_FOOD_DIM) return false;
    if (frame_count < MIN_FOOD_FRAMES || frame_count > MAX_FOOD_FRAMES) return false;
    if (palette_size < MIN_FOOD_PAL || palette_size > MAX_FOOD_PAL) return false;
    if (flags != 0u) return false;

    std::string label;
    if (!validate_mfd_label(data + 14u, label)) {
        return false;
    }

    const size_t pal_bytes = static_cast<size_t>(palette_size) * 2u;
    const size_t frame_pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
    const size_t expected_len = MFD_HEADER_BYTES + pal_bytes + static_cast<size_t>(frame_count) * frame_pixels;
    if (len != expected_len || expected_len > MFD_V1_MAX_VALID_BYTES) {
        return false;
    }

    const uint32_t stored_crc = get_u32_le(data + 20u);
    const uint32_t actual_crc = compute_mfd_crc32(data, len);
    if (stored_crc != actual_crc) {
        return false;
    }

    FoodPack pack{};
    pack.meta.id = id;
    pack.meta.label = std::move(label);
    pack.meta.crc32 = ~msav_detail::crc32_update(0xFFFFFFFFu, data, len);
    pack.meta.category = (category == 1u) ? FoodCategory::Snack : FoodCategory::Meal;
    pack.meta.hunger_gain = hunger_gain;
    pack.meta.happy_gain = happy_gain;
    pack.meta.energy_gain = energy_gain;
    pack.meta.width = width;
    pack.meta.height = height;
    pack.meta.frame_count = frame_count;
    pack.meta.built_in = false;
    pack.meta.builtin_id = FoodId::Onigiri;

    pack.palette_rgb565.resize(palette_size);
    const uint8_t* p_pal = data + MFD_HEADER_BYTES;
    for (uint8_t i = 0; i < palette_size; ++i) {
        pack.palette_rgb565[i] = get_u16_le(p_pal + static_cast<size_t>(i) * 2u);
    }

    pack.frames.resize(frame_count);
    const uint8_t* p_px = p_pal + pal_bytes;
    for (uint8_t f = 0; f < frame_count; ++f) {
        pack.frames[f].assign(p_px, p_px + frame_pixels);
        bool has_visible = false;
        for (uint8_t px : pack.frames[f]) {
            if (px >= palette_size) return false;
            if (px != 0u) has_visible = true;
        }
        if (!has_visible) return false;
        p_px += frame_pixels;
    }

    out = std::move(pack);
    return true;
}

bool encode_mfd_pack(const FoodPack& pack, std::vector<uint8_t>& out) {
    out.clear();
    if (!is_strict_food_id(pack.meta.id) || is_reserved_food_id(pack.meta.id)) return false;
    if (pack.meta.label.empty() || pack.meta.label.size() > 5u) return false;
    if (pack.meta.width < MIN_FOOD_DIM || pack.meta.width > MAX_FOOD_DIM ||
        pack.meta.height < MIN_FOOD_DIM || pack.meta.height > MAX_FOOD_DIM) return false;
    if (pack.frames.size() < MIN_FOOD_FRAMES || pack.frames.size() > MAX_FOOD_FRAMES) return false;
    if (pack.palette_rgb565.size() < MIN_FOOD_PAL || pack.palette_rgb565.size() > MAX_FOOD_PAL) return false;

    const size_t frame_pixels = static_cast<size_t>(pack.meta.width) * static_cast<size_t>(pack.meta.height);
    for (const auto& f : pack.frames) {
        if (f.size() != frame_pixels) return false;
    }

    const size_t pal_bytes = pack.palette_rgb565.size() * 2u;
    const size_t total = MFD_HEADER_BYTES + pal_bytes + pack.frames.size() * frame_pixels;
    std::vector<uint8_t> buf(total, 0u);
    std::memcpy(buf.data(), "MFD1", 4u);
    buf[4] = MFD_VERSION_1;
    buf[5] = static_cast<uint8_t>(pack.meta.category);
    buf[6] = pack.meta.hunger_gain;
    buf[7] = pack.meta.happy_gain;
    buf[8] = pack.meta.energy_gain;
    buf[9] = pack.meta.width;
    buf[10] = pack.meta.height;
    buf[11] = static_cast<uint8_t>(pack.frames.size());
    buf[12] = static_cast<uint8_t>(pack.palette_rgb565.size());
    buf[13] = 0u;
    std::memcpy(buf.data() + 14u, pack.meta.label.data(), pack.meta.label.size());

    uint8_t* p = buf.data() + MFD_HEADER_BYTES;
    for (uint16_t c : pack.palette_rgb565) {
        put_u16_le(p, c);
        p += 2;
    }
    for (const auto& f : pack.frames) {
        std::memcpy(p, f.data(), frame_pixels);
        p += frame_pixels;
    }

    const uint32_t crc = compute_mfd_crc32(buf.data(), buf.size());
    put_u32_le(buf.data() + 20u, crc);

    // Self-check against strict parser
    FoodPack verify{};
    if (!parse_mfd_pack(pack.meta.id, buf.data(), buf.size(), verify)) {
        return false;
    }
    out = std::move(buf);
    return true;
}

FoodRegistry::FoodRegistry() {
    init_builtins();
}

void FoodRegistry::init_builtins() {
    entries_.clear();
    static constexpr const char* kBuiltinSlugs[4] = {"rice", "drink", "meat", "cake"};
    for (size_t i = 0; i < kFoodCatalogCount && i < 4u; ++i) {
        const FoodItem& src = kFoodCatalog[i];
        FoodEntry e{};
        e.id = kBuiltinSlugs[i];
        e.label = src.label;
        e.category = src.category;
        e.hunger_gain = src.hunger_gain;
        e.happy_gain = src.happy_gain;
        e.energy_gain = src.energy_gain;
        e.width = 9;
        e.height = 8;
        e.frame_count = 3;
        e.built_in = true;
        e.builtin_id = src.id;
        entries_.push_back(std::move(e));
    }
}

bool FoodRegistry::register_mfd(const std::string& id, const uint8_t* data, size_t len, bool backed_by_store) {
    FoodPack pack{};
    if (!parse_mfd_pack(id, data, len, pack)) {
        return false;
    }
    bool replacing = false;
    for (const auto& e : entries_) {
        if (e.id == id) {
            if (e.built_in) return false;
            replacing = true;
            break;
        }
    }
    if (!replacing && external_count() >= MAX_EXTERNAL_FOODS) {
        return false;
    }
    if (backed_by_store) {
        mem_blobs_.erase(id);
    } else {
        mem_blobs_[id].assign(data, data + len);
    }
    for (auto& e : entries_) {
        if (e.id == id) {
            e = std::move(pack.meta);
            return true;
        }
    }
    entries_.push_back(std::move(pack.meta));
    return true;
}

bool FoodRegistry::register_backed_entry(const FoodEntry& entry) {
    if (!is_strict_food_id(entry.id) || is_reserved_food_id(entry.id) || entry.built_in) {
        return false;
    }
    if (entry.label.empty() || entry.label.size() > 5u) return false;
    if (entry.width < MIN_FOOD_DIM || entry.width > MAX_FOOD_DIM ||
        entry.height < MIN_FOOD_DIM || entry.height > MAX_FOOD_DIM) return false;
    if (entry.frame_count < MIN_FOOD_FRAMES || entry.frame_count > MAX_FOOD_FRAMES) return false;

    bool replacing = false;
    for (const auto& e : entries_) {
        if (e.id == entry.id) {
            if (e.built_in) return false;
            replacing = true;
            break;
        }
    }
    if (!replacing && external_count() >= MAX_EXTERNAL_FOODS) {
        return false;
    }

    mem_blobs_.erase(entry.id);
    for (auto& e : entries_) {
        if (e.id == entry.id) {
            e = entry;
            e.built_in = false;
            return true;
        }
    }
    FoodEntry clean = entry;
    clean.built_in = false;
    entries_.push_back(std::move(clean));
    return true;
}

bool FoodRegistry::remove_by_id(const std::string& id) {
    if (!is_strict_food_id(id) || is_reserved_food_id(id)) {
        return false;
    }
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].id == id) {
            if (entries_[i].built_in) return false;
            entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
            mem_blobs_.erase(id);
            return true;
        }
    }
    return false;
}

void FoodRegistry::clear_external_entries() {
    entries_.erase(
        std::remove_if(entries_.begin(), entries_.end(), [](const FoodEntry& e) { return !e.built_in; }),
        entries_.end()
    );
    mem_blobs_.clear();
}

bool FoodRegistry::load_pack(const std::string& id, FoodPack& out_pack) const {
    const FoodEntry* entry = find_by_id(id);
    if (!entry || entry->built_in) {
        return false;
    }
    auto it = mem_blobs_.find(id);
    if (it != mem_blobs_.end()) {
        return parse_mfd_pack(id, it->second.data(), it->second.size(), out_pack);
    }
    if (loader_) {
        std::vector<uint8_t> raw;
        if (loader_(id, raw) && !raw.empty()) {
            return parse_mfd_pack(id, raw.data(), raw.size(), out_pack);
        }
    }
    return false;
}

const FoodEntry* FoodRegistry::find_by_id(const std::string& id) const {
    for (const auto& e : entries_) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

const FoodEntry* FoodRegistry::at(size_t index) const {
    if (index >= entries_.size()) return nullptr;
    return &entries_[index];
}

} // namespace tama::assets
