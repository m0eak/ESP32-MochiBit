#include "games/guess_lr_game.hpp"

namespace tama::games {

namespace {
constexpr int kBottomBarY = 66;
} // namespace

GameOutcome GuessLrGame::init(GameHost&) {
    round_ = 0;
    wins_ = 0;
    feedback_ = 0;
    feedback_ms_ = 0;
    pet_flip_ = false;
    return GameOutcome::running();
}

GameOutcome GuessLrGame::handle_guess(bool chose_right, GameHost& host) {
    const bool pet_right = ((host.anim_ms / 13u + round_) & 1u) != 0;
    pet_flip_ = pet_right;
    if (chose_right == pet_right) {
        ++wins_;
        feedback_ = 1;
        host.synth.play(audio::SfxId::Happy);
    } else {
        feedback_ = -1;
        host.synth.play(audio::SfxId::Alert);
    }
    feedback_ms_ = 700u;
    ++round_;
    if (round_ >= 5u) {
        return GameOutcome::finished(wins_, 5u, /*legacy_guess_lr=*/true);
    }
    return GameOutcome::running();
}

GameOutcome GuessLrGame::tick(const GameInput& input, GameHost& host) {
    if (feedback_ms_ > 0) {
        feedback_ms_ = (feedback_ms_ > input.dt_ms) ? (feedback_ms_ - input.dt_ms) : 0u;
        if (feedback_ms_ == 0u) {
            feedback_ = 0;
        }
    }

    if (input.touch_down) {
        if (input.touch_y >= kBottomBarY) {
            return GameOutcome::aborted();
        }
        return handle_guess(input.touch_x >= render::LOGICAL_W / 2, host);
    }
    if (input.left) {
        return handle_guess(false, host);
    }
    if (input.right) {
        return handle_guess(true, host);
    }
    return GameOutcome::running();
}

void GuessLrGame::render(GameHost& host) const {
    host.canvas.draw_text(16, 16, "L OR R ?", render::pal::ACCENT_GOLD);

    const uint8_t frame = (feedback_ > 0) ? 1u : 0u;
    host.canvas.draw_sprite(
        24, 27,
        host.active_pet.frame_data(frame),
        host.active_pet.width, host.active_pet.height,
        render::pal::SPRITE_BASE,
        pet_flip_
    );

    if (feedback_ > 0) {
        host.canvas.draw_text(28, 57, "NICE!", render::pal::ACCENT_MINT);
    } else if (feedback_ < 0) {
        host.canvas.draw_text(28, 57, "MISS!", render::pal::ACCENT_RED);
    } else {
        host.canvas.draw_text(8, 57, "< L", render::pal::ACCENT_CYAN);
        host.canvas.draw_text(54, 57, "R >", render::pal::ACCENT_PINK);
    }
}

} // namespace tama::games
