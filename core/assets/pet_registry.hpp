#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace tama::assets {

// Lightweight metadata kept in RAM for every installed pet (~64 bytes/entry).
// Pixel frames are ONLY loaded on demand for the single currently active pet!
struct PetEntry {
    std::string id;       // Stable slug stored in NVS save (e.g. "mochi", "poyo")
    std::string name;     // Short uppercase HUD label (<= 8 chars)
    uint16_t width = 32;
    uint16_t height = 32;
    uint8_t frame_count = 4;
    uint8_t fps = 4;
    bool built_in = false;
    uint32_t crc32 = 0;  // Whole-file IEEE 802.3 CRC32 (0 for built-in ROM mochi)
};

// Decoded runtime sprite pack (held in RAM ONLY for the single active pet).
struct PetPack {
    std::string id;                              // Stable slug stored in NVS save (e.g. "mochi", "poyo")
    std::string name;                            // Short uppercase HUD label (<= 8 chars recommended)
    uint16_t width = 32;
    uint16_t height = 32;
    uint8_t fps = 4;
    bool built_in = false;
    std::vector<uint16_t> palette_rgb565;        // Index 0 is transparent
    std::vector<std::vector<uint8_t>> frames;    // Convention: [0]=Idle, [1]=Happy, [2]=Eat, [3]=Sleep

    const uint8_t* frame_data(uint8_t anim_idx) const {
        if (frames.empty()) return nullptr;
        return frames[anim_idx % frames.size()].data();
    }
};

// Canonical lowercase slug [a-z0-9_-], max 15 chars, shared across registry & LittleFS store.
std::string normalize_pet_id(const std::string& raw);
std::string sanitize_pet_name(const std::string& raw, const std::string& fallback);

// Parse binary .tspr exported by tools/asset_pipeline.py:
//   Header (12 bytes): magic[4]="TSPR", u16 width, u16 height, u8 frame_count, u8 fps, u8 palette_size, u8 reserved
//   Palette: palette_size * u16 (little-endian RGB565)
//   Frames:  frame_count * width * height * u8 (indexed pixels, 0 = transparent)
bool parse_tspr_pack(
    const std::string& id,
    const std::string& display_name,
    const uint8_t* data,
    size_t len,
    PetPack& out
);

// Zero-allocation streaming validator for .tspr uploads (validates 2 KiB HTTP chunks on the fly
// without buffering the entire 36 KiB file in RAM on PSRAM-less boards).
class TsprStreamValidator {
public:
    void reset(size_t expected_total_len);
    bool feed(const uint8_t* chunk, size_t len);
    bool finish(const std::string& id, const std::string& display_name, PetEntry& out_meta) const;
    bool failed() const { return failed_; }

private:
    bool validate_header();

    size_t expected_total_ = 0;
    size_t bytes_seen_ = 0;
    uint8_t hdr_[12]{};
    bool header_parsed_ = false;
    bool failed_ = false;

    uint16_t width_ = 0;
    uint16_t height_ = 0;
    uint8_t frame_count_ = 0;
    uint8_t fps_ = 4;
    uint8_t pal_size_ = 0;
    size_t pixel_start_offset_ = 0;
    size_t frame_pixels_ = 0;

    size_t cur_frame_pos_ = 0;
    bool cur_frame_visible_ = false;
    uint8_t completed_frames_ = 0;
    uint32_t crc_state_ = 0xFFFFFFFFu;
};

// Dynamic multi-pet catalog with on-demand active pet loading (zero inactive pixel buffers in RAM
// when backed by LittleFS / TF pet store). Always contains built-in "mochi" as guaranteed fallback.
class PetRegistry {
public:
    static constexpr size_t MAX_TOTAL_PETS = 33u;  // 1 built-in "mochi" + 32 external pets
    using LoaderFn = std::function<bool(const std::string& id, std::vector<uint8_t>& out_tspr)>;
    using StreamChunkVisitor = bool (*)(const uint8_t* chunk, size_t len, void* ctx);
    using StreamLoaderFn = std::function<bool(const std::string& id, StreamChunkVisitor visitor, void* ctx)>;

    PetRegistry();

    // Bind on-demand backing store loaders (stream_loader avoids allocating a 36.9 KiB raw file buffer).
    void set_loader(LoaderFn loader) { loader_ = std::move(loader); }
    void set_stream_loader(StreamLoaderFn loader) { stream_loader_ = std::move(loader); }

    // Hot-install or replace a pet pack from an in-memory .tspr buffer.
    // Set backed_by_store=true when persisted to LittleFS so inactive raw bytes are NOT kept in RAM.
    bool register_tspr(
        const std::string& id,
        const std::string& display_name,
        const uint8_t* data,
        size_t len,
        bool backed_by_store = false
    );

    // Register metadata for a pet already validated and persisted in the backing store
    // (consumes 0 pixel RAM until selected as active).
    bool register_backed_entry(const PetEntry& entry);

    // Pre-validate, normalize, and verify reserved catalog capacity BEFORE LittleFS rename().
    // Guarantees subsequent publish_preloaded_entry() performs ZERO heap allocations!
    bool prepare_catalog_entry(const PetEntry& raw_entry, PetEntry& out_clean) const;

    // Zero-I/O, zero-heap atomic publish of a pre-prepared pet entry whose PetPack was pre-decoded
    // from `.tmp` BEFORE rename().
    bool publish_preloaded_entry(PetEntry&& prepared_entry, PetPack&& preloaded_pack, bool activate_now);
    bool publish_preloaded_entry(const PetEntry& entry, PetPack&& preloaded_pack, bool activate_now);

    // Test-only fault injection for verifying catalog-prepare failure BEFORE rename().
    static void set_catalog_prepare_fail_for_test(bool fail);

    // Low-RAM streaming decoder helper (used by both on-demand load_by_id and pre-rename `.tmp` staging).
    static bool decode_tspr_from_stream(
        const std::string& id,
        const std::string& display_name,
        bool (*read_fn)(void* read_ctx, StreamChunkVisitor vis, void* vis_ctx),
        void* read_ctx,
        PetPack& out_pack
    );

    bool remove_by_id(const std::string& id);
    void clear_external_entries();
    bool select_by_id(const std::string& id);
    // Read-only preload for atomic commit-before-mutate flows (does not mutate active pet).
    bool probe_load_by_id(const std::string& id, PetPack& out_pack, size_t& out_idx) const;
    // Zero-I/O publish of a pack previously returned by probe_load_by_id().
    void commit_loaded(size_t idx, PetPack&& pack);
    // Randomly switch to a different installed species (used when leaving a next-gen egg).
    bool select_random_other(uint64_t seed);
    void cycle_next();
    void cycle_prev();

    const PetPack& active() const { return active_pack_; }
    size_t active_index() const { return active_idx_; }
    size_t count() const { return entries_.size(); }
    const std::vector<PetEntry>& entries() const { return entries_; }
    // Diagnostic helper for unit tests confirming 0 inactive blobs held when backed by storage.
    size_t in_memory_blob_count() const { return mem_blobs_.size(); }

private:
    void load_builtin_mochi();
    bool activate_index(size_t idx);

    std::vector<PetEntry> entries_;
    size_t active_idx_ = 0;
    PetPack active_pack_{};
    LoaderFn loader_{};
    StreamLoaderFn stream_loader_{};
    // Used ONLY for store-less platforms (PC unit tests / web sim) when register_tspr(..., false) is called.
    std::unordered_map<std::string, std::vector<uint8_t>> mem_blobs_;
};

} // namespace tama::assets
