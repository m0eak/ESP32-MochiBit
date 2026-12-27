#pragma once
#include "games/mini_game.hpp"

#include <cstdint>

namespace tama::games {

// Built-in "Guess Left or Right" (L / R) mini-game extracted from TamagotchiApp.
// Preserves 100% exact 5-round rules, 3-button UX, touch zones, audio cues, and pixel visuals.
class GuessLrGame final : public IMiniGame {
public:
    const char* id() const override { return "guess_lr"; }
    const char* label() const override { return "L / R"; }
    bool handles_nav_ok_exit() const override { return true; }
    bool uses_bottom_hud_bar() const override { return true; }

    GameOutcome init(GameHost& host) override;
    GameOutcome tick(const GameInput& input, GameHost& host) override;
    void render(GameHost& host) const override;

private:
    GameOutcome handle_guess(bool chose_right, GameHost& host);

    uint8_t round_ = 0;
    uint8_t wins_ = 0;
    int8_t feedback_ = 0;       // +1 win, -1 miss, 0 waiting
    uint32_t feedback_ms_ = 0;
    bool pet_flip_ = false;
};

} // namespace tama::games
