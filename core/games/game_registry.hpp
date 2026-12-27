#pragma once
#include "games/mini_game.hpp"
#include "games/mochi_vm.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace tama::games {

inline constexpr size_t MAX_EXTERNAL_GAMES = 16u;

struct GameEntry {
    std::string id;           // Built-in "guess_lr" or external [a-z0-9_-]{1,15}
    std::string label;        // 1..5 uppercase ASCII [A-Z0-9 /-]
    bool built_in = false;
    bool is_mgm = false;      // True for MochiVM `.mgm` bytecode plugins
    bool enabled = true;
    bool faulted = false;     // Runtime circuit-breaker: set if plugin traps; cleared on reboot or reinstall
    FixedFaultReason fault_reason{};
    uint8_t icon_w = 0;
    uint8_t icon_h = 0;
    uint8_t sprite_count = 0;
    uint16_t code_size = 0;
    uint32_t crc32 = 0;  // Whole-file IEEE 802.3 CRC32 (0 for built-in/native games)
};

bool is_strict_game_id(const std::string& id);
bool is_reserved_game_id(const std::string& id);
bool is_valid_game_label(const std::string& label);

// Dynamic mini-game plugin registry:
//   - Slot 0 is always permanent ROM built-in "guess_lr" ("L / R"), non-deletable.
//   - Up to MAX_EXTERNAL_GAMES (16) external plugins can be registered (native factories in tests,
//     or MochiVM `.mgm` bytecode plugins loaded on demand from LittleFS `/pets/games/*.mgm`).
//   - Stateless wrt NVS/.msav saves: adding/removing/faulting games never affects save compatibility.
class GameRegistry {
public:
    using FactoryFn = std::function<std::unique_ptr<IMiniGame>()>;
    using LoaderFn = std::function<bool(const std::string& id, MgmRawBuffer& out_mgm)>;

    GameRegistry();

    void set_loader(LoaderFn loader) { loader_ = std::move(loader); }

    bool register_external(const std::string& id, const std::string& label, FactoryFn factory);
    bool prepare_register_mgm(const std::string& id, const uint8_t* data, size_t len, GameEntry& out_entry, std::string* err = nullptr) const;
    void commit_register_mgm(GameEntry&& entry, const uint8_t* data, size_t len, bool backed_by_store);
    bool register_mgm(const std::string& id, const uint8_t* data, size_t len, bool backed_by_store = false, std::string* err = nullptr);
    bool remove_by_id(const std::string& id);
    void clear_external_entries();

    // Runtime circuit-breaker management (zero-heap fixed fault reason!)
    bool mark_faulted(const std::string& id, const char* reason);
    bool mark_faulted(const std::string& id, const FixedFaultReason& reason) {
        return mark_faulted(id, reason.c_str());
    }
    bool clear_fault(const std::string& id);

    // Instantiate a playable game (returns nullptr if unknown, disabled, faulted, or store read fails).
    std::unique_ptr<IMiniGame> create_instance(const std::string& id, uint32_t rng_seed = 0x54414D41u) const;

    // On-demand zero-heap icon loader for GameMenu rendering (only for is_mgm entries).
    bool load_mgm_icon(
        const std::string& id,
        MgmMeta& out_meta,
        uint16_t out_palette[MGM_MAX_PALETTE],
        uint8_t& out_palette_size,
        uint8_t out_icon[MGM_MAX_ICON_DIM * MGM_MAX_ICON_DIM]
    ) const;

    const GameEntry* find_by_id(const std::string& id) const;
    const GameEntry* at(size_t index) const;
    size_t count() const { return entries_.size(); }
    size_t external_count() const { return entries_.size() > 1u ? (entries_.size() - 1u) : 0u; }
    uint8_t page_count() const { return static_cast<uint8_t>((entries_.size() + 3u) / 4u); }
    const std::vector<GameEntry>& entries() const { return entries_; }
    size_t in_memory_blob_count() const { return mem_mgm_blobs_.size(); }

private:
    void init_builtins();
    bool load_mgm_bytes(const std::string& id, MgmRawBuffer& out) const;

    std::vector<GameEntry> entries_;
    LoaderFn loader_{};
    std::unordered_map<std::string, FactoryFn> factories_;
    std::unordered_map<std::string, std::vector<uint8_t>> mem_mgm_blobs_;
};

} // namespace tama::games
