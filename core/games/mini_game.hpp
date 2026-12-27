#pragma once
#include "assets/pet_registry.hpp"
#include "audio/chiptune_synth.hpp"
#include "render/dot_blitter.hpp"
#include "render/dot_canvas.hpp"

#include <cstdint>
#include <cstring>
#include <functional>
#include <utility>

namespace tama::games {

inline constexpr uint32_t MAX_GAME_SESSION_MS = 120000u;  // 120 s hard wall-time cap per play session
inline constexpr int GAME_SAFE_TOP_Y = 12;                // y = 0..11 is permanently reserved for host HUD
inline constexpr uint16_t GAME_WIN_PERCENT = 60u;         // Unified >= 60% win threshold for built-in & community games

inline bool is_game_win(uint16_t score, uint16_t max_score) {
    if (score == 0u) return false;
    if (max_score == 0u) return true;
    return static_cast<uint32_t>(score) * 100u >= static_cast<uint32_t>(max_score) * GAME_WIN_PERCENT;
}

struct GameInput {
    bool left = false;       // 3-button NavLeft edge
    bool right = false;      // 3-button NavRight edge
    bool ok = false;         // 3-button NavOk edge (only forwarded if !handles_nav_ok_exit())
    bool touch_down = false; // Logical touch press (only y >= GAME_SAFE_TOP_Y reaches plugins)
    int16_t touch_x = 0;     // 0..79
    int16_t touch_y = 0;     // 12..79
    uint32_t dt_ms = 50;     // Fixed frame step (typically 50 ms)
    uint32_t elapsed_ms = 0; // Total active play time in this session
};

enum class GameStatus : uint8_t {
    Running = 0,
    Finished = 1,
    Aborted = 2,
    Faulted = 3,
};

// Zero-heap fixed-capacity fault reason string (prevents std::string heap alloc / abort() on
// -fno-exceptions 0-PSRAM devices when a VM traps during low memory!).
struct FixedFaultReason {
    char buf[32]{};

    FixedFaultReason() = default;
    FixedFaultReason(const char* s) noexcept { assign(s); }

    void assign(const char* s) noexcept {
        buf[0] = '\0';
        if (!s) return;
        size_t i = 0;
        for (; i + 1u < sizeof(buf) && s[i] != '\0'; ++i) {
            buf[i] = s[i];
        }
        buf[i] = '\0';
    }
    void clear() noexcept { buf[0] = '\0'; }
    bool empty() const noexcept { return buf[0] == '\0'; }
    const char* c_str() const noexcept { return buf; }

    bool operator==(const char* rhs) const noexcept {
        return std::strcmp(buf, rhs ? rhs : "") == 0;
    }
    bool operator!=(const char* rhs) const noexcept { return !(*this == rhs); }
};

struct GameOutcome {
    GameStatus status = GameStatus::Running;
    uint16_t score = 0;
    uint16_t max_score = 100;
    // Built-in GuessLR preserves exact legacy rule (>= 3/5 wins -> play_win(), else no stat change).
    // External plugins use the unified conservative PetState::apply_game_reward(score, max_score).
    bool use_legacy_guess_lr_rule = false;
    FixedFaultReason fault_reason{};

    static GameOutcome running() { return {}; }
    static GameOutcome finished(uint16_t s, uint16_t max_s, bool legacy_guess_lr = false) {
        GameOutcome o{};
        o.status = GameStatus::Finished;
        o.score = s;
        o.max_score = max_s;
        o.use_legacy_guess_lr_rule = legacy_guess_lr;
        return o;
    }
    static GameOutcome aborted() {
        GameOutcome o{};
        o.status = GameStatus::Aborted;
        return o;
    }
    static GameOutcome faulted(const char* reason) noexcept {
        GameOutcome o{};
        o.status = GameStatus::Faulted;
        o.fault_reason.assign(reason);
        return o;
    }
    static GameOutcome faulted(const FixedFaultReason& reason) noexcept {
        GameOutcome o{};
        o.status = GameStatus::Faulted;
        o.fault_reason = reason;
        return o;
    }
};

// Host services exposed to a running mini-game instance.
// Note: Host owns PetState, NVS saves, top-bar HUD, and exit arbitration — plugins NEVER mutate PetState directly.
struct GameHost {
    render::DotCanvas& canvas;
    render::DotBlitter& blitter;
    audio::ChiptuneSynth& synth;
    const assets::PetPack& active_pet;
    uint32_t anim_ms = 0;
    uint64_t (*monotonic_us_fn)(void*) = nullptr;
    void* monotonic_us_ctx = nullptr;

    bool has_monotonic_clock() const { return monotonic_us_fn != nullptr; }
    uint64_t monotonic_us() const {
        return monotonic_us_fn ? monotonic_us_fn(monotonic_us_ctx) : 0ULL;
    }
};

// Base interface implemented by both permanent built-in games (GuessLR) and Phase 3B MochiVM `.mgm` games.
class IMiniGame {
public:
    virtual ~IMiniGame() = default;

    virtual const char* id() const = 0;
    virtual const char* label() const = 0;

    // If true, host intercepts 3-button NavOk as an immediate exit (preserves legacy GuessLR UX).
    // Action games (e.g. jump/catch) return false so NavOk is delivered via GameInput::ok.
    virtual bool handles_nav_ok_exit() const { return false; }

    // If true, host draws the standard bottom HUD bar under y = 66 (legacy GuessLR layout).
    // Full-screen games return false to use y = 12..79 freely.
    virtual bool uses_bottom_hud_bar() const { return false; }

    virtual GameOutcome init(GameHost& host) = 0;
    virtual GameOutcome tick(const GameInput& input, GameHost& host) = 0;
    virtual void render(GameHost& host) const = 0;
};

} // namespace tama::games
