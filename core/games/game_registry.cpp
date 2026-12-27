#include "games/game_registry.hpp"
#include "games/guess_lr_game.hpp"
#include "engine/save_backup.hpp"

#include <utility>

namespace tama::games {

bool is_strict_game_id(const std::string& id) {
    if (id.empty() || id.size() > 15u) return false;
    for (unsigned char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

bool is_reserved_game_id(const std::string& id) {
    return id == "guess_lr";
}

bool is_valid_game_label(const std::string& label) {
    if (label.empty() || label.size() > 5u) return false;
    bool has_non_space = false;
    for (unsigned char c : label) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '/' || c == '-';
        if (!ok) return false;
        if (c != ' ') has_non_space = true;
    }
    return has_non_space;
}

GameRegistry::GameRegistry() {
    entries_.reserve(1u + MAX_EXTERNAL_GAMES);
    init_builtins();
}

void GameRegistry::init_builtins() {
    entries_.clear();
    entries_.reserve(1u + MAX_EXTERNAL_GAMES);
    factories_.clear();
    mem_mgm_blobs_.clear();

    GameEntry lr{};
    lr.id = "guess_lr";
    lr.label = "L / R";
    lr.built_in = true;
    lr.is_mgm = false;
    lr.enabled = true;
    lr.faulted = false;
    entries_.push_back(std::move(lr));
    factories_["guess_lr"] = []() -> std::unique_ptr<IMiniGame> {
        return std::make_unique<GuessLrGame>();
    };
}

bool GameRegistry::register_external(const std::string& id, const std::string& label, FactoryFn factory) {
    if (!is_strict_game_id(id) || is_reserved_game_id(id) || !is_valid_game_label(label) || !factory) {
        return false;
    }
    for (auto& e : entries_) {
        if (e.id == id) {
            if (e.built_in) return false;
            e.label = label;
            e.is_mgm = false;
            e.enabled = true;
            e.faulted = false;
            e.fault_reason.clear();
            e.icon_w = 0;
            e.icon_h = 0;
            e.sprite_count = 0;
            e.code_size = 0;
            e.crc32 = 0;
            mem_mgm_blobs_.erase(id);
            factories_[id] = std::move(factory);
            return true;
        }
    }
    if (external_count() >= MAX_EXTERNAL_GAMES) {
        return false;
    }
    GameEntry e{};
    e.id = id;
    e.label = label;
    e.built_in = false;
    e.is_mgm = false;
    e.enabled = true;
    e.faulted = false;
    entries_.push_back(std::move(e));
    factories_[id] = std::move(factory);
    return true;
}

bool GameRegistry::prepare_register_mgm(
    const std::string& id,
    const uint8_t* data,
    size_t len,
    GameEntry& out_entry,
    std::string* err
) const {
    MgmMeta meta{};
    if (!parse_mgm_meta_and_icon(id, data, len, meta, nullptr, nullptr, err)) {
        return false;
    }
    bool replacing = false;
    for (const auto& e : entries_) {
        if (e.id == id) {
            if (e.built_in) {
                if (err) *err = "built-in game cannot be overwritten";
                return false;
            }
            replacing = true;
            break;
        }
    }
    if (!replacing && external_count() >= MAX_EXTERNAL_GAMES) {
        if (err) *err = "game catalog full (max 16 external games)";
        return false;
    }

    out_entry = GameEntry{};
    out_entry.id = id;
    out_entry.label = std::move(meta.label);
    out_entry.built_in = false;
    out_entry.is_mgm = true;
    out_entry.enabled = true;
    out_entry.faulted = false;
    out_entry.icon_w = meta.icon_w;
    out_entry.icon_h = meta.icon_h;
    out_entry.sprite_count = meta.sprite_count;
    out_entry.code_size = meta.code_size;
    out_entry.crc32 = ~msav_detail::crc32_update(0xFFFFFFFFu, data, len);
    return true;
}

void GameRegistry::commit_register_mgm(
    GameEntry&& entry,
    const uint8_t* data,
    size_t len,
    bool backed_by_store
) {
    const std::string id = entry.id;
    factories_.erase(id);
    if (backed_by_store) {
        mem_mgm_blobs_.erase(id);
    } else if (data && len > 0) {
        mem_mgm_blobs_[id].assign(data, data + len);
    }

    for (auto& e : entries_) {
        if (e.id == id) {
            e = std::move(entry);
            return;
        }
    }
    entries_.push_back(std::move(entry));
}

bool GameRegistry::register_mgm(
    const std::string& id,
    const uint8_t* data,
    size_t len,
    bool backed_by_store,
    std::string* err
) {
    GameEntry entry{};
    if (!prepare_register_mgm(id, data, len, entry, err)) {
        return false;
    }
    commit_register_mgm(std::move(entry), data, len, backed_by_store);
    return true;
}

bool GameRegistry::remove_by_id(const std::string& id) {
    if (is_reserved_game_id(id)) return false;
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->id == id) {
            if (it->built_in) return false;
            entries_.erase(it);
            factories_.erase(id);
            mem_mgm_blobs_.erase(id);
            return true;
        }
    }
    return false;
}

void GameRegistry::clear_external_entries() {
    init_builtins();
}

bool GameRegistry::mark_faulted(const std::string& id, const char* reason) {
    for (auto& e : entries_) {
        if (e.id == id) {
            if (e.built_in) return false;  // Built-in fallback game is never permanently locked out
            e.faulted = true;
            e.fault_reason.assign((reason && reason[0] != '\0') ? reason : "runtime fault");
            return true;
        }
    }
    return false;
}

bool GameRegistry::clear_fault(const std::string& id) {
    for (auto& e : entries_) {
        if (e.id == id) {
            e.faulted = false;
            e.fault_reason.clear();
            return true;
        }
    }
    return false;
}

bool GameRegistry::load_mgm_bytes(const std::string& id, MgmRawBuffer& out) const {
    out.reset();
    auto it = mem_mgm_blobs_.find(id);
    if (it != mem_mgm_blobs_.end()) {
        return out.copy_from(it->second.data(), it->second.size());
    }
    if (loader_) {
        return loader_(id, out) && static_cast<bool>(out);
    }
    return false;
}

std::unique_ptr<IMiniGame> GameRegistry::create_instance(const std::string& id, uint32_t rng_seed) const {
    const GameEntry* entry = find_by_id(id);
    if (!entry || !entry->enabled || entry->faulted) {
        return nullptr;
    }
    if (entry->is_mgm) {
        MgmRawBuffer raw{};
        if (!load_mgm_bytes(id, raw)) return nullptr;
        return MochiVmGame::create_from_raw(id, std::move(raw), rng_seed);
    }
    auto it = factories_.find(id);
    if (it == factories_.end() || !it->second) {
        return nullptr;
    }
    return it->second();
}

bool GameRegistry::load_mgm_icon(
    const std::string& id,
    MgmMeta& out_meta,
    uint16_t out_palette[MGM_MAX_PALETTE],
    uint8_t& out_palette_size,
    uint8_t out_icon[MGM_MAX_ICON_DIM * MGM_MAX_ICON_DIM]
) const {
    out_palette_size = 0;
    const GameEntry* entry = find_by_id(id);
    if (!entry || !entry->is_mgm) return false;
    MgmRawBuffer raw{};
    if (!load_mgm_bytes(id, raw)) return false;
    return parse_mgm_meta_and_icon_fixed(
        id, raw.data.get(), raw.size, out_meta, out_palette, out_palette_size, out_icon
    );
}

const GameEntry* GameRegistry::find_by_id(const std::string& id) const {
    for (const auto& e : entries_) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

const GameEntry* GameRegistry::at(size_t index) const {
    if (index >= entries_.size()) return nullptr;
    return &entries_[index];
}

} // namespace tama::games
