#include "pet_state.hpp"

#include <algorithm>

namespace tama {

namespace {

inline uint8_t clamp_u8(int v, int lo = 0, int hi = 100) {
    return static_cast<uint8_t>(std::clamp(v, lo, hi));
}

constexpr uint32_t MAX_CATCHUP_MINUTES = 72 * 60;  // Cap offline catchup at latest 72h
constexpr int MINUTES_PER_DAY = 24 * 60;

} // namespace

PetState PetState::make_new(uint64_t now_epoch, uint32_t inherited_steps) {
    PetState s{};
    s.stage = static_cast<uint8_t>(GrowthStage::Egg);
    s.branch = static_cast<uint8_t>(EvolutionBranch::None);
    s.total_steps = inherited_steps;
    s.last_tick_epoch = now_epoch;
    return s;
}

uint32_t PetState::next_rand() {
    uint32_t x = rng_state ? rng_state : 0x54414D41u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return x;
}

TimeAdvanceResult PetState::advance_time(
    uint64_t now_epoch,
    uint8_t local_hour,
    uint8_t local_minute,
    LifecycleMode mode
) {
    TimeAdvanceResult res{};
    if (last_tick_epoch == 0) {
        last_tick_epoch = now_epoch;
        return res;
    }
    if (now_epoch <= last_tick_epoch) {
        return res;
    }

    const uint64_t delta_sec = now_epoch - last_tick_epoch;
    const uint64_t total_minutes = delta_sec / 60ULL;
    if (total_minutes == 0) {
        return res;
    }

    // Advance cursor all the way to now (preserving sub-minute remainder) so >72h gaps
    // never keep re-billing on subsequent ticks.
    last_tick_epoch += total_minutes * 60ULL;

    if (growth_stage() == GrowthStage::Angel) {
        return res;
    }

    const uint32_t minutes = static_cast<uint32_t>(
        std::min<uint64_t>(total_minutes, MAX_CATCHUP_MINUTES)
    );
    res.minutes_simulated = minutes;

    // Walk backward from current (local_hour, local_minute) so minute boundaries
    // like 21:50 -> 22:20 split day/night accurately to the minute.
    const int now_mod = (static_cast<int>(local_hour % 24) * 60) + static_cast<int>(local_minute % 60);
    const int offset = static_cast<int>(minutes % static_cast<uint32_t>(MINUTES_PER_DAY));
    const int start_mod = (now_mod - offset + MINUTES_PER_DAY) % MINUTES_PER_DAY;

    for (uint32_t m = 0; m < minutes; ++m) {
        const int cur_mod = (start_mod + static_cast<int>(m)) % MINUTES_PER_DAY;
        const int cur_hour = cur_mod / 60;
        const bool is_night = (cur_hour >= 22 || cur_hour < 7);
        const uint8_t prev_poop = poop_count;
        const uint8_t prev_sick = sick;
        const uint8_t prev_hunger = hunger;
        if (step_minute(is_night, mode)) {
            res.became_angel = true;
            break;
        }
        // True 22:00~07:00 DND: hold evolution until daytime (07:00+) so night never wakes/beeps!
        if (!is_night && check_evolution()) {
            res.evolved = true;
        }
        if (!is_night && !sleeping && growth_stage() != GrowthStage::Egg) {
            if ((sick && !prev_sick) ||
                (poop_count >= 2 && poop_count > prev_poop) ||
                (hunger < 25 && prev_hunger >= 25)) {
                res.attention_event = true;
            }
        }
    }
    return res;
}

bool PetState::step_minute(bool is_night_minute, LifecycleMode mode) {
    age_sec += 60;

    if (growth_stage() == GrowthStage::Egg || growth_stage() == GrowthStage::Angel) {
        return false;
    }

    // True 22:00~07:00 Do-Not-Disturb: auto-sleep at 22:00, wake naturally at 07:00.
    // While asleep/night: recover energy gently, NEVER poop, NEVER get sick, NEVER lose health, NEVER trigger alerts!
    if (is_night_minute) {
        sleeping = 1;
        if ((age_sec / 60) % 4 == 0) {
            energy = clamp_u8(energy + 2);
        }
        return false;
    }

    if (sleeping && energy >= 85) {
        sleeping = 0;
    }

    const uint32_t min_tick = age_sec / 60;

    if (sleeping) {
        // Manual daytime nap: recover energy quietly without poop/sickness
        if (min_tick % 4 == 0) {
            energy = clamp_u8(energy + 2);
        }
        return false;
    }

    // Daytime decay curves (balanced for casual pocket play: ~8-10h from full to hungry)
    if (min_tick % 6 == 0) {
        hunger = clamp_u8(hunger - 1);
    }
    if (min_tick % 8 == 0) {
        happiness = clamp_u8(happiness - 1);
    }
    if (min_tick % 10 == 0) {
        energy = clamp_u8(energy - 1);
    }

    // Poop generation every ~90 minutes while awake and fed
    if (min_tick % 90 == 0 && hunger > 25 && poop_count < 4) {
        if ((next_rand() % 100) < 70) {
            ++poop_count;
            hygiene = clamp_u8(hygiene - 15);
        }
    }

    // Uncleaned poop hurts hygiene & can cause sickness
    if (poop_count > 0 && (min_tick % 15 == 0)) {
        hygiene = clamp_u8(hygiene - poop_count * 2);
        if (hygiene < 30 && (next_rand() % 100) < 15) {
            sick = 1;
        }
    }

    // Health impact & care mistakes (Cozy keeps floor=10; Hardcore allows 0 -> Angel)
    const int health_floor = (mode == LifecycleMode::Hardcore) ? 0 : 10;
    if (sick || hunger == 0) {
        if (min_tick % 15 == 0) {
            const int drain = (sick && hunger == 0) ? 3 : 2;
            health = clamp_u8(static_cast<int>(health) - drain, health_floor, 100);
            if (health <= 30 && care_mistakes < 255) {
                ++care_mistakes;
            }
        }
    } else if (hunger > 50 && hygiene > 60 && (min_tick % 20 == 0)) {
        health = clamp_u8(health + 1);
    }

    // Natural old age in Hardcore mode after 10 days (240h)
    if (mode == LifecycleMode::Hardcore && age_sec >= HARDCORE_OLD_SEC && (min_tick % 60 == 0)) {
        health = clamp_u8(static_cast<int>(health) - 2, 0, 100);
    }

    if (mode == LifecycleMode::Hardcore && health == 0) {
        stage = static_cast<uint8_t>(GrowthStage::Angel);
        sleeping = 0;
        sick = 0;
        poop_count = 0;
        return true;
    }
    return false;
}

bool PetState::check_evolution() {
    const auto cur = growth_stage();
    if (cur == GrowthStage::Egg && age_sec >= EGG_HATCH_SEC) {
        stage = static_cast<uint8_t>(GrowthStage::Baby);
        return true;
    }
    if (cur == GrowthStage::Baby && age_sec >= BABY_EVOLVE_SEC) {
        stage = static_cast<uint8_t>(GrowthStage::Child);
        return true;
    }
    if (cur == GrowthStage::Child && age_sec >= CHILD_EVOLVE_SEC) {
        stage = static_cast<uint8_t>(GrowthStage::Adult);
        if (care_mistakes <= 2) {
            branch = static_cast<uint8_t>(EvolutionBranch::Royal);
        } else if (care_mistakes <= 6) {
            branch = static_cast<uint8_t>(EvolutionBranch::Energetic);
        } else {
            branch = static_cast<uint8_t>(EvolutionBranch::Chill);
        }
        return true;
    }
    return false;
}

FeedResult PetState::feed_item(const FoodItem& item) {
    if (growth_stage() == GrowthStage::Egg || growth_stage() == GrowthStage::Angel || sleeping) {
        return FeedResult::RefusedState;
    }
    if (item.category == FoodCategory::Meal) {
        if (hunger >= 100) {
            return FeedResult::RefusedFull;
        }
    } else {
        if (hunger >= 100 && happiness >= 100) {
            return FeedResult::RefusedFull;
        }
    }
    hunger = clamp_u8(hunger + item.hunger_gain);
    happiness = clamp_u8(happiness + item.happy_gain);
    if (item.energy_gain > 0) {
        energy = clamp_u8(energy + item.energy_gain);
    }
    return FeedResult::Accepted;
}

bool PetState::feed() {
    return feed_item(kFoodCatalog[0]) == FeedResult::Accepted;
}

bool PetState::clean() {
    if (growth_stage() == GrowthStage::Egg || growth_stage() == GrowthStage::Angel || sleeping || poop_count == 0) {
        return false;
    }
    poop_count = 0;
    hygiene = 100;
    happiness = clamp_u8(happiness + 8);
    return true;
}

bool PetState::play_win() {
    if (growth_stage() == GrowthStage::Egg || growth_stage() == GrowthStage::Angel || sleeping || energy < 10) {
        return false;
    }
    happiness = clamp_u8(happiness + 18);
    energy = clamp_u8(energy - 8);
    hunger = clamp_u8(hunger - 4);
    return true;
}

bool PetState::apply_game_reward(uint16_t score, uint16_t max_score) {
    if (growth_stage() == GrowthStage::Egg || growth_stage() == GrowthStage::Angel || sleeping || energy < 10) {
        return false;
    }
    if (score == 0u) {
        energy = clamp_u8(static_cast<int>(energy) - 4);
        return true;
    }
    const uint32_t denom = (max_score == 0u) ? 1u : static_cast<uint32_t>(max_score);
    const uint32_t clamped = std::min<uint32_t>(score, denom);
    const uint32_t happy_gain = 4u + (16u * clamped) / denom;  // 4..20
    happiness = clamp_u8(static_cast<int>(happiness) + static_cast<int>(happy_gain));
    energy = clamp_u8(static_cast<int>(energy) - 8);
    hunger = clamp_u8(static_cast<int>(hunger) - 4);
    return true;
}

bool PetState::heal() {
    if (growth_stage() == GrowthStage::Angel) {
        return false;
    }
    if (!sick && health >= 95) {
        return false;
    }
    sick = 0;
    health = clamp_u8(health + 30);
    return true;
}

bool PetState::toggle_sleep() {
    if (growth_stage() == GrowthStage::Egg || growth_stage() == GrowthStage::Angel) {
        return false;
    }
    sleeping = sleeping ? 0 : 1;
    return true;
}

bool PetState::on_shake() {
    if (growth_stage() == GrowthStage::Angel) {
        return false;
    }
    if (growth_stage() == GrowthStage::Egg) {
        age_sec += 60;  // Shaking speeds up hatching!
        check_evolution();
        return true;
    }
    if (sleeping) {
        return false;
    }
    happiness = clamp_u8(happiness + 6);
    return true;
}

bool PetState::add_steps(uint32_t steps) {
    if (steps == 0) {
        return false;
    }
    // Award happiness on cumulative 50-step milestones so small IMU deltas still count!
    const uint32_t prev_tier = total_steps / 50u;
    total_steps += steps;
    const uint32_t next_tier = total_steps / 50u;
    if (!sleeping && growth_stage() != GrowthStage::Egg && growth_stage() != GrowthStage::Angel && next_tier > prev_tier) {
        const uint32_t bonus = std::min<uint32_t>(next_tier - prev_tier, 10u);
        happiness = clamp_u8(happiness + static_cast<int>(bonus));
    }
    return true;
}

uint8_t PetState::mood_hearts() const {
    if (growth_stage() == GrowthStage::Angel) {
        return 0;
    }
    const int avg = (static_cast<int>(hunger) + static_cast<int>(happiness) + static_cast<int>(health)) / 3;
    if (avg >= 80) return 4;
    if (avg >= 60) return 3;
    if (avg >= 35) return 2;
    if (avg >= 15) return 1;
    return 0;
}

bool PetState::needs_attention() const {
    if (growth_stage() == GrowthStage::Angel) return true;
    return sick != 0 || poop_count >= 2 || hunger < 25 || happiness < 25;
}

} // namespace tama
