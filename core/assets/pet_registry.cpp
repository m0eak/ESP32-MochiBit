#include "pet_registry.hpp"
#include "mochi_sprites.hpp"
#include "engine/save_backup.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace tama::assets {

namespace {

constexpr size_t TSPR_HEADER_BYTES = 12;
constexpr uint16_t MAX_SPRITE_DIM = 48;
constexpr uint8_t MAX_FRAMES = 16;
constexpr uint8_t MAX_PALETTE = 32;
constexpr size_t MAX_TSPR_BYTES = TSPR_HEADER_BYTES + MAX_PALETTE * 2u + static_cast<size_t>(MAX_FRAMES) * MAX_SPRITE_DIM * MAX_SPRITE_DIM;

inline uint16_t read_u16_le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

} // namespace

std::string sanitize_pet_name(const std::string& raw, const std::string& fallback) {
    std::string out;
    out.reserve(8);
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '-' || c == ' ') {
            out.push_back(static_cast<char>(std::toupper(c)));
            if (out.size() >= 8) break;
        }
    }
    return out.empty() ? fallback : out;
}

std::string normalize_pet_id(const std::string& raw) {
    std::string out;
    out.reserve(std::min<size_t>(raw.size(), 15));
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '_' || c == '-') {
            out.push_back(static_cast<char>(std::tolower(c)));
            if (out.size() >= 15) break;
        }
    }
    return out;
}

bool parse_tspr_pack(
    const std::string& id,
    const std::string& display_name,
    const uint8_t* data,
    size_t len,
    PetPack& out
) {
    if (!data || len < TSPR_HEADER_BYTES || len > MAX_TSPR_BYTES) {
        return false;
    }
    if (std::memcmp(data, "TSPR", 4) != 0) {
        return false;
    }

    const uint16_t w = read_u16_le(data + 4);
    const uint16_t h = read_u16_le(data + 6);
    const uint8_t frame_count = data[8];
    const uint8_t fps = data[9] ? data[9] : 4;
    const uint8_t pal_size = data[10];

    if (w == 0 || h == 0 || w > MAX_SPRITE_DIM || h > MAX_SPRITE_DIM) {
        return false;
    }
    // Community standard: strictly 4 frames (single-stage) or 12 frames (Baby/Child/Adult x 4)
    if (frame_count != 4 && frame_count != 12) {
        return false;
    }
    if (pal_size < 2 || pal_size > MAX_PALETTE) {
        return false;
    }

    const size_t pal_bytes = static_cast<size_t>(pal_size) * sizeof(uint16_t);
    const size_t frame_pixels = static_cast<size_t>(w) * static_cast<size_t>(h);
    const size_t expected_len = TSPR_HEADER_BYTES + pal_bytes + static_cast<size_t>(frame_count) * frame_pixels;
    if (len != expected_len) {
        return false;
    }

    const std::string clean_id = normalize_pet_id(id);
    if (clean_id.empty()) {
        return false;
    }

    PetPack pack{};
    pack.id = clean_id;
    pack.name = sanitize_pet_name(display_name, clean_id);
    pack.width = w;
    pack.height = h;
    pack.fps = fps;
    pack.built_in = false;

    pack.palette_rgb565.resize(pal_size);
    const uint8_t* p_pal = data + TSPR_HEADER_BYTES;
    for (uint8_t i = 0; i < pal_size; ++i) {
        pack.palette_rgb565[i] = read_u16_le(p_pal + static_cast<size_t>(i) * 2u);
    }

    pack.frames.resize(frame_count);
    const uint8_t* p_px = p_pal + pal_bytes;
    for (uint8_t f = 0; f < frame_count; ++f) {
        pack.frames[f].assign(p_px, p_px + frame_pixels);
        bool has_visible_px = false;
        for (uint8_t idx : pack.frames[f]) {
            if (idx >= pal_size) {
                return false;
            }
            if (idx != 0) {
                has_visible_px = true;
            }
        }
        if (!has_visible_px) {
            return false;  // Reject blank/all-transparent frame so pet never vanishes
        }
        p_px += frame_pixels;
    }

    out = std::move(pack);
    return true;
}

void TsprStreamValidator::reset(size_t expected_total_len) {
    expected_total_ = expected_total_len;
    bytes_seen_ = 0;
    std::memset(hdr_, 0, sizeof(hdr_));
    header_parsed_ = false;
    failed_ = (expected_total_len < TSPR_HEADER_BYTES || expected_total_len > MAX_TSPR_BYTES);
    width_ = 0;
    height_ = 0;
    frame_count_ = 0;
    fps_ = 4;
    pal_size_ = 0;
    pixel_start_offset_ = 0;
    frame_pixels_ = 0;
    cur_frame_pos_ = 0;
    cur_frame_visible_ = false;
    completed_frames_ = 0;
    crc_state_ = 0xFFFFFFFFu;
}

bool TsprStreamValidator::validate_header() {
    if (std::memcmp(hdr_, "TSPR", 4) != 0) {
        return false;
    }
    width_ = read_u16_le(hdr_ + 4);
    height_ = read_u16_le(hdr_ + 6);
    frame_count_ = hdr_[8];
    fps_ = hdr_[9] ? hdr_[9] : 4;
    pal_size_ = hdr_[10];

    if (width_ == 0 || height_ == 0 || width_ > MAX_SPRITE_DIM || height_ > MAX_SPRITE_DIM) {
        return false;
    }
    if (frame_count_ != 4 && frame_count_ != 12) {
        return false;
    }
    if (pal_size_ < 2 || pal_size_ > MAX_PALETTE) {
        return false;
    }

    const size_t pal_bytes = static_cast<size_t>(pal_size_) * sizeof(uint16_t);
    frame_pixels_ = static_cast<size_t>(width_) * static_cast<size_t>(height_);
    pixel_start_offset_ = TSPR_HEADER_BYTES + pal_bytes;
    const size_t exact_len = pixel_start_offset_ + static_cast<size_t>(frame_count_) * frame_pixels_;
    if (expected_total_ != exact_len) {
        return false;
    }
    header_parsed_ = true;
    return true;
}

bool TsprStreamValidator::feed(const uint8_t* chunk, size_t len) {
    if (failed_ || (!chunk && len > 0)) {
        failed_ = true;
        return false;
    }
    if (len == 0) return true;
    if (len > expected_total_ - bytes_seen_) {
        failed_ = true;
        return false;
    }

    crc_state_ = msav_detail::crc32_update(crc_state_, chunk, len);

    size_t i = 0;
    while (i < len) {
        if (!header_parsed_) {
            const size_t need = TSPR_HEADER_BYTES - bytes_seen_;
            const size_t take = std::min(need, len - i);
            std::memcpy(hdr_ + bytes_seen_, chunk + i, take);
            bytes_seen_ += take;
            i += take;
            if (bytes_seen_ == TSPR_HEADER_BYTES) {
                if (!validate_header()) {
                    failed_ = true;
                    return false;
                }
            }
            continue;
        }

        if (bytes_seen_ < pixel_start_offset_) {
            const size_t skip = std::min(pixel_start_offset_ - bytes_seen_, len - i);
            bytes_seen_ += skip;
            i += skip;
            continue;
        }

        const uint8_t idx = chunk[i++];
        ++bytes_seen_;
        if (idx >= pal_size_) {
            failed_ = true;
            return false;
        }
        if (idx != 0) {
            cur_frame_visible_ = true;
        }
        ++cur_frame_pos_;
        if (cur_frame_pos_ == frame_pixels_) {
            if (!cur_frame_visible_) {
                failed_ = true;
                return false;
            }
            ++completed_frames_;
            cur_frame_pos_ = 0;
            cur_frame_visible_ = false;
        }
    }
    return true;
}

bool TsprStreamValidator::finish(const std::string& id, const std::string& display_name, PetEntry& out_meta) const {
    if (failed_ || !header_parsed_ || bytes_seen_ != expected_total_ || completed_frames_ != frame_count_) {
        return false;
    }
    const std::string clean_id = normalize_pet_id(id);
    if (clean_id.empty()) {
        return false;
    }
    out_meta = {};
    out_meta.id = clean_id;
    out_meta.name = sanitize_pet_name(display_name, clean_id);
    out_meta.width = width_;
    out_meta.height = height_;
    out_meta.frame_count = frame_count_;
    out_meta.fps = fps_;
    out_meta.built_in = false;
    out_meta.crc32 = ~crc_state_;
    return true;
}

PetRegistry::PetRegistry() {
    // Pre-reserve full catalog capacity at startup so publishing a new pet after LittleFS rename()
    // never triggers std::vector reallocation on -fno-exceptions 0-PSRAM boards.
    entries_.reserve(MAX_TOTAL_PETS);
    PetEntry mochi{};
    mochi.id = "mochi";
    mochi.name = "MOCHI";
    mochi.width = MOCHI_WIDTH;
    mochi.height = MOCHI_HEIGHT;
    mochi.frame_count = MOCHI_FRAME_COUNT;
    mochi.fps = 4;
    mochi.built_in = true;
    entries_.push_back(std::move(mochi));
    active_idx_ = 0;
    load_builtin_mochi();
}

void PetRegistry::load_builtin_mochi() {
    PetPack mochi{};
    mochi.id = "mochi";
    mochi.name = "MOCHI";
    mochi.width = MOCHI_WIDTH;
    mochi.height = MOCHI_HEIGHT;
    mochi.fps = 4;
    mochi.built_in = true;
    mochi.palette_rgb565.assign(MOCHI_PALETTE_RGB565, MOCHI_PALETTE_RGB565 + MOCHI_PALETTE_SIZE);
    mochi.frames.resize(MOCHI_FRAME_COUNT);
    const size_t px_count = static_cast<size_t>(MOCHI_WIDTH) * static_cast<size_t>(MOCHI_HEIGHT);
    for (uint8_t i = 0; i < MOCHI_FRAME_COUNT; ++i) {
        mochi.frames[i].assign(MOCHI_FRAMES[i], MOCHI_FRAMES[i] + px_count);
    }
    active_pack_ = std::move(mochi);
}

bool PetRegistry::activate_index(size_t idx) {
    if (idx >= entries_.size()) {
        return false;
    }
    PetPack decoded{};
    size_t loaded_idx = 0;
    if (!probe_load_by_id(entries_[idx].id, decoded, loaded_idx)) {
        return false;
    }
    commit_loaded(loaded_idx, std::move(decoded));
    return true;
}

bool PetRegistry::probe_load_by_id(const std::string& id, PetPack& out_pack, size_t& out_idx) const {
    for (size_t i = 0; i < entries_.size(); ++i) {
        const PetEntry& target = entries_[i];
        if (target.id != id) continue;

        if (target.built_in) {
            PetPack mochi{};
            mochi.id = "mochi";
            mochi.name = "MOCHI";
            mochi.width = MOCHI_WIDTH;
            mochi.height = MOCHI_HEIGHT;
            mochi.fps = 4;
            mochi.built_in = true;
            mochi.palette_rgb565.assign(MOCHI_PALETTE_RGB565, MOCHI_PALETTE_RGB565 + MOCHI_PALETTE_SIZE);
            mochi.frames.resize(MOCHI_FRAME_COUNT);
            const size_t px_count = static_cast<size_t>(MOCHI_WIDTH) * static_cast<size_t>(MOCHI_HEIGHT);
            for (uint8_t f = 0; f < MOCHI_FRAME_COUNT; ++f) {
                mochi.frames[f].assign(MOCHI_FRAMES[f], MOCHI_FRAMES[f] + px_count);
            }
            out_pack = std::move(mochi);
            out_idx = i;
            return true;
        }

        PetPack decoded{};
        bool loaded = false;
        auto it = mem_blobs_.find(target.id);
        if (it != mem_blobs_.end()) {
            loaded = parse_tspr_pack(target.id, target.name, it->second.data(), it->second.size(), decoded);
        } else if (stream_loader_) {
            // Decode 2 KiB LittleFS chunks directly into PetPack frames (eliminates 36.9 KiB raw buffer peak!)
            struct StreamDecodeCtx {
                PetPack* out = nullptr;
                uint8_t hdr[12]{};
                size_t hdr_got = 0;
                uint8_t pal_buf[MAX_PALETTE * 2]{};
                size_t pal_need = 0;
                size_t pal_got = 0;
                uint16_t w = 0, h = 0;
                uint8_t frame_count = 0, fps = 4, pal_size = 0;
                size_t frame_pixels = 0;
                uint8_t cur_frame = 0;
                size_t cur_pos = 0;
                bool cur_visible = false;
                bool failed = false;
                bool feed(const uint8_t* chunk, size_t len) {
                    if (failed || (!chunk && len > 0)) return false;
                    size_t i = 0;
                    while (i < len) {
                        if (hdr_got < TSPR_HEADER_BYTES) {
                            const size_t take = std::min(TSPR_HEADER_BYTES - hdr_got, len - i);
                            std::memcpy(hdr + hdr_got, chunk + i, take);
                            hdr_got += take;
                            i += take;
                            if (hdr_got == TSPR_HEADER_BYTES) {
                                if (std::memcmp(hdr, "TSPR", 4) != 0) { failed = true; return false; }
                                w = read_u16_le(hdr + 4);
                                h = read_u16_le(hdr + 6);
                                frame_count = hdr[8];
                                fps = hdr[9] ? hdr[9] : 4;
                                pal_size = hdr[10];
                                if (w == 0 || h == 0 || w > MAX_SPRITE_DIM || h > MAX_SPRITE_DIM ||
                                    (frame_count != 4 && frame_count != 12) ||
                                    pal_size < 2 || pal_size > MAX_PALETTE) {
                                    failed = true;
                                    return false;
                                }
                                pal_need = static_cast<size_t>(pal_size) * 2u;
                                frame_pixels = static_cast<size_t>(w) * static_cast<size_t>(h);
                                out->width = w;
                                out->height = h;
                                out->fps = fps;
                                out->built_in = false;
                                out->palette_rgb565.resize(pal_size);
                                out->frames.resize(frame_count);
                                for (uint8_t f = 0; f < frame_count; ++f) {
                                    out->frames[f].resize(frame_pixels);
                                }
                            }
                        } else if (pal_got < pal_need) {
                            const size_t take = std::min(pal_need - pal_got, len - i);
                            std::memcpy(pal_buf + pal_got, chunk + i, take);
                            pal_got += take;
                            i += take;
                            if (pal_got == pal_need) {
                                for (uint8_t p = 0; p < pal_size; ++p) {
                                    out->palette_rgb565[p] = read_u16_le(pal_buf + static_cast<size_t>(p) * 2u);
                                }
                            }
                        } else {
                            if (cur_frame >= frame_count) { failed = true; return false; }
                            const uint8_t px = chunk[i++];
                            if (px >= pal_size) { failed = true; return false; }
                            if (px != 0u) cur_visible = true;
                            out->frames[cur_frame][cur_pos++] = px;
                            if (cur_pos == frame_pixels) {
                                if (!cur_visible) { failed = true; return false; }
                                cur_pos = 0;
                                cur_visible = false;
                                ++cur_frame;
                            }
                        }
                    }
                    return true;
                }
            };
            StreamDecodeCtx dctx{};
            dctx.out = &decoded;
            const std::string clean_id = normalize_pet_id(target.id);
            decoded.id = clean_id;
            decoded.name = sanitize_pet_name(target.name, clean_id);
            auto cb = [](const uint8_t* ch, size_t n, void* raw_ctx) -> bool {
                return static_cast<StreamDecodeCtx*>(raw_ctx)->feed(ch, n);
            };
            if (!clean_id.empty() && stream_loader_(target.id, +cb, &dctx) &&
                !dctx.failed && dctx.hdr_got == TSPR_HEADER_BYTES &&
                dctx.pal_got == dctx.pal_need && dctx.cur_frame == dctx.frame_count && dctx.cur_pos == 0) {
                loaded = true;
            } else {
                // Release partially decoded frames immediately and NEVER fall back to allocating a
                // 36.9 KiB whole-file buffer on platforms that provide streaming reads!
                decoded = PetPack{};
            }
        } else if (loader_) {
            std::vector<uint8_t> raw;
            if (loader_(target.id, raw) && !raw.empty()) {
                loaded = parse_tspr_pack(target.id, target.name, raw.data(), raw.size(), decoded);
            }
        }
        if (!loaded) return false;
        out_pack = std::move(decoded);
        out_idx = i;
        return true;
    }
    return false;
}

void PetRegistry::commit_loaded(size_t idx, PetPack&& pack) {
    if (idx >= entries_.size()) return;
    active_idx_ = idx;
    active_pack_ = std::move(pack);
}

bool PetRegistry::register_tspr(
    const std::string& id,
    const std::string& display_name,
    const uint8_t* data,
    size_t len,
    bool backed_by_store
) {
    PetPack pack{};
    if (!parse_tspr_pack(id, display_name, data, len, pack)) {
        return false;
    }

    PetEntry meta{};
    meta.id = pack.id;
    meta.name = pack.name;
    meta.width = pack.width;
    meta.height = pack.height;
    meta.frame_count = static_cast<uint8_t>(pack.frames.size());
    meta.fps = pack.fps;
    meta.built_in = false;
    meta.crc32 = ~msav_detail::crc32_update(0xFFFFFFFFu, data, len);

    if (backed_by_store) {
        mem_blobs_.erase(pack.id);
    } else {
        mem_blobs_[pack.id].assign(data, data + len);
    }

    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].id == meta.id) {
            meta.built_in = entries_[i].built_in;
            entries_[i] = std::move(meta);
            if (i == active_idx_) {
                pack.built_in = entries_[i].built_in;
                active_pack_ = std::move(pack);
            }
            return true;
        }
    }
    entries_.push_back(std::move(meta));
    return true;
}

bool PetRegistry::decode_tspr_from_stream(
    const std::string& id,
    const std::string& display_name,
    bool (*read_fn)(void* read_ctx, StreamChunkVisitor vis, void* vis_ctx),
    void* read_ctx,
    PetPack& out_pack
) {
    out_pack = PetPack{};
    if (!read_fn) return false;
    const std::string clean_id = normalize_pet_id(id);
    if (clean_id.empty()) return false;

    struct StreamDecodeCtx {
        PetPack* out = nullptr;
        uint8_t hdr[TSPR_HEADER_BYTES]{};
        size_t hdr_got = 0;
        uint8_t pal_buf[MAX_PALETTE * 2u]{};
        size_t pal_need = 0;
        size_t pal_got = 0;
        uint16_t width = 0;
        uint16_t height = 0;
        uint8_t frame_count = 0;
        uint8_t pal_size = 0;
        size_t frame_pixels = 0;
        uint8_t cur_frame = 0;
        size_t cur_pos = 0;
        bool cur_visible = false;
        bool failed = false;

        bool feed(const uint8_t* chunk, size_t len) {
            if (failed) return false;
            size_t i = 0;
            while (i < len) {
                if (hdr_got < TSPR_HEADER_BYTES) {
                    const size_t take = std::min(TSPR_HEADER_BYTES - hdr_got, len - i);
                    std::memcpy(hdr + hdr_got, chunk + i, take);
                    hdr_got += take;
                    i += take;
                    if (hdr_got == TSPR_HEADER_BYTES) {
                        if (std::memcmp(hdr, "TSPR", 4) != 0) { failed = true; return false; }
                        width = read_u16_le(hdr + 4);
                        height = read_u16_le(hdr + 6);
                        frame_count = hdr[8];
                        const uint8_t fps = hdr[9] ? hdr[9] : 4;
                        pal_size = hdr[10];
                        if (width == 0 || height == 0 || width > MAX_SPRITE_DIM || height > MAX_SPRITE_DIM) { failed = true; return false; }
                        if (frame_count != 4 && frame_count != 12) { failed = true; return false; }
                        if (pal_size < 2 || pal_size > MAX_PALETTE) { failed = true; return false; }
                        pal_need = static_cast<size_t>(pal_size) * 2u;
                        frame_pixels = static_cast<size_t>(width) * height;
                        out->width = width;
                        out->height = height;
                        out->fps = fps;
                        out->built_in = false;
                        out->palette_rgb565.resize(pal_size);
                        out->frames.resize(frame_count);
                        for (uint8_t f = 0; f < frame_count; ++f) {
                            out->frames[f].resize(frame_pixels);
                        }
                    }
                } else if (pal_got < pal_need) {
                    const size_t take = std::min(pal_need - pal_got, len - i);
                    std::memcpy(pal_buf + pal_got, chunk + i, take);
                    pal_got += take;
                    i += take;
                    if (pal_got == pal_need) {
                        for (uint8_t p = 0; p < pal_size; ++p) {
                            out->palette_rgb565[p] = read_u16_le(pal_buf + static_cast<size_t>(p) * 2u);
                        }
                    }
                } else {
                    if (cur_frame >= frame_count) { failed = true; return false; }
                    const uint8_t px = chunk[i++];
                    if (px >= pal_size) { failed = true; return false; }
                    if (px != 0u) cur_visible = true;
                    out->frames[cur_frame][cur_pos++] = px;
                    if (cur_pos == frame_pixels) {
                        if (!cur_visible) { failed = true; return false; }
                        cur_pos = 0;
                        cur_visible = false;
                        ++cur_frame;
                    }
                }
            }
            return true;
        }
    };

    PetPack decoded{};
    decoded.id = clean_id;
    decoded.name = sanitize_pet_name(display_name, clean_id);
    StreamDecodeCtx dctx{};
    dctx.out = &decoded;
    auto cb = [](const uint8_t* ch, size_t n, void* raw_ctx) -> bool {
        return static_cast<StreamDecodeCtx*>(raw_ctx)->feed(ch, n);
    };
    if (read_fn(read_ctx, +cb, &dctx) &&
        !dctx.failed && dctx.hdr_got == TSPR_HEADER_BYTES &&
        dctx.pal_got == dctx.pal_need && dctx.cur_frame == dctx.frame_count && dctx.cur_pos == 0) {
        out_pack = std::move(decoded);
        return true;
    }
    out_pack = PetPack{};
    return false;
}

namespace {
bool g_pet_catalog_prepare_fail_for_test = false;
}

void PetRegistry::set_catalog_prepare_fail_for_test(bool fail) {
    g_pet_catalog_prepare_fail_for_test = fail;
}

bool PetRegistry::prepare_catalog_entry(const PetEntry& raw_entry, PetEntry& out_clean) const {
    if (g_pet_catalog_prepare_fail_for_test) {
        return false;
    }
    const std::string clean_id = normalize_pet_id(raw_entry.id);
    if (clean_id.empty() || clean_id == "mochi") {
        return false;
    }
    if (raw_entry.width == 0 || raw_entry.height == 0 ||
        raw_entry.width > MAX_SPRITE_DIM || raw_entry.height > MAX_SPRITE_DIM) {
        return false;
    }
    if (raw_entry.frame_count != 4 && raw_entry.frame_count != 12) {
        return false;
    }
    bool replacing = false;
    for (const auto& e : entries_) {
        if (e.id == clean_id) {
            replacing = true;
            break;
        }
    }
    if (!replacing && (entries_.size() >= MAX_TOTAL_PETS || entries_.size() >= entries_.capacity())) {
        return false;
    }

    PetEntry clean{};
    clean.id = clean_id;
    clean.name = sanitize_pet_name(raw_entry.name, clean_id);
    clean.width = raw_entry.width;
    clean.height = raw_entry.height;
    clean.frame_count = raw_entry.frame_count;
    clean.fps = raw_entry.fps;
    clean.built_in = false;
    clean.crc32 = raw_entry.crc32;
    out_clean = std::move(clean);
    return true;
}

bool PetRegistry::publish_preloaded_entry(PetEntry&& prepared_entry, PetPack&& preloaded_pack, bool activate_now) {
    if (prepared_entry.id.empty() || prepared_entry.id == "mochi" || prepared_entry.built_in) {
        return false;
    }
    if (prepared_entry.width == 0 || prepared_entry.height == 0 ||
        prepared_entry.width > MAX_SPRITE_DIM || prepared_entry.height > MAX_SPRITE_DIM) {
        return false;
    }
    if (prepared_entry.frame_count != 4 && prepared_entry.frame_count != 12) {
        return false;
    }
    if (preloaded_pack.frames.empty()) {
        return false;
    }
    // Zero-allocation post-commit publish: rely on pre-reserved entries_ capacity and noexcept moves!
    mem_blobs_.erase(prepared_entry.id);
    preloaded_pack.built_in = false;

    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].id == prepared_entry.id) {
            entries_[i] = std::move(prepared_entry);
            if (activate_now || i == active_idx_) {
                active_idx_ = i;
                active_pack_ = std::move(preloaded_pack);
            }
            return true;
        }
    }
    if (entries_.size() >= MAX_TOTAL_PETS || entries_.size() >= entries_.capacity()) {
        return false;
    }
    const size_t new_idx = entries_.size();
    entries_.push_back(std::move(prepared_entry));
    if (activate_now) {
        active_idx_ = new_idx;
        active_pack_ = std::move(preloaded_pack);
    }
    return true;
}

bool PetRegistry::publish_preloaded_entry(const PetEntry& entry, PetPack&& preloaded_pack, bool activate_now) {
    PetEntry clean{};
    if (!prepare_catalog_entry(entry, clean)) {
        return false;
    }
    preloaded_pack.id = clean.id;
    preloaded_pack.name = clean.name;
    preloaded_pack.built_in = false;
    return publish_preloaded_entry(std::move(clean), std::move(preloaded_pack), activate_now);
}

bool PetRegistry::register_backed_entry(const PetEntry& entry) {
    const std::string clean_id = normalize_pet_id(entry.id);
    if (clean_id.empty() || clean_id == "mochi") {
        return false;
    }
    if (entry.width == 0 || entry.height == 0 || entry.width > MAX_SPRITE_DIM || entry.height > MAX_SPRITE_DIM) {
        return false;
    }
    if (entry.frame_count != 4 && entry.frame_count != 12) {
        return false;
    }

    PetEntry clean = entry;
    clean.id = clean_id;
    clean.name = sanitize_pet_name(entry.name, clean_id);
    clean.built_in = false;
    mem_blobs_.erase(clean_id);

    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].id == clean_id) {
            entries_[i] = std::move(clean);
            if (i == active_idx_) {
                if (!activate_index(i)) {
                    activate_index(0);
                    return false;
                }
            }
            return true;
        }
    }
    entries_.push_back(std::move(clean));
    return true;
}

void PetRegistry::clear_external_entries() {
    entries_.erase(
        std::remove_if(entries_.begin(), entries_.end(), [](const PetEntry& e) { return !e.built_in; }),
        entries_.end()
    );
    mem_blobs_.clear();
    active_idx_ = 0;
    load_builtin_mochi();
}

bool PetRegistry::remove_by_id(const std::string& id) {
    const std::string clean_id = normalize_pet_id(id);
    if (clean_id.empty()) {
        return false;
    }
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].id == clean_id) {
            if (entries_[i].built_in) {
                return false;
            }
            const std::string cur_id = entries_[active_idx_].id;
            const bool removing_active = (i == active_idx_);
            entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
            mem_blobs_.erase(clean_id);
            if (removing_active) {
                activate_index(0);
            } else {
                // Keep active_idx_ pointing to the same still-loaded pack without re-reading flash
                for (size_t j = 0; j < entries_.size(); ++j) {
                    if (entries_[j].id == cur_id) {
                        active_idx_ = j;
                        break;
                    }
                }
            }
            return true;
        }
    }
    return false;
}

bool PetRegistry::select_by_id(const std::string& id) {
    const std::string clean_id = normalize_pet_id(id);
    if (clean_id.empty()) {
        return false;
    }
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].id == clean_id) {
            if (i == active_idx_ && active_pack_.id == clean_id) {
                return true;
            }
            return activate_index(i);
        }
    }
    return false;
}

bool PetRegistry::select_random_other(uint64_t seed) {
    if (entries_.size() <= 1) {
        return false;
    }
    // SplitMix64 mixing so consecutive graduations spread cleanly across installed packs
    uint64_t z = seed + 0x9E3779B97F4A7C15ULL;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    z = z ^ (z >> 31);

    const size_t others = entries_.size() - 1u;
    size_t start = static_cast<size_t>(z % others);
    if (start >= active_idx_) {
        ++start;
    }
    // Try candidates circularly (skipping active_idx_) in case a backing file went corrupt
    for (size_t attempt = 0; attempt < entries_.size(); ++attempt) {
        const size_t cand = (start + attempt) % entries_.size();
        if (cand == active_idx_) continue;
        if (activate_index(cand)) {
            return true;
        }
    }
    return false;
}

void PetRegistry::cycle_next() {
    if (entries_.size() <= 1) return;
    for (size_t step = 1; step <= entries_.size(); ++step) {
        const size_t cand = (active_idx_ + step) % entries_.size();
        if (activate_index(cand)) return;
    }
    activate_index(0);
}

void PetRegistry::cycle_prev() {
    if (entries_.size() <= 1) return;
    for (size_t step = 1; step <= entries_.size(); ++step) {
        const size_t cand = (active_idx_ + entries_.size() - step) % entries_.size();
        if (activate_index(cand)) return;
    }
    activate_index(0);
}

} // namespace tama::assets
