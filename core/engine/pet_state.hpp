#pragma once
#include <cstddef>
#include <cstdint>

namespace tama {

enum class LifecycleMode : uint8_t {
    Cozy = 0,      // Mode A (default): never dies (health floor 10), unlocks happy Graduation -> next-gen Egg
    Hardcore = 1,  // Mode B: classic permadeath / old-age Angel ascension -> tap to adopt next-gen Egg
};

enum class GrowthStage : uint8_t {
    Egg = 0,
    Baby = 1,
    Child = 2,
    Adult = 3,
    Angel = 4,     // Hardcore mode memorial state after passing away (tap to hatch next generation)
};

enum class EvolutionBranch : uint8_t {
    None = 0,
    Royal = 1,     // care_mistakes <= 2 (Golden Crown)
    Energetic = 2, // care_mistakes 3..6 (Cyan Star)
    Chill = 3,     // care_mistakes >= 7 (Pink Shades)
};

enum class PetActionAnim : uint8_t {
    Idle = 0,
    Happy = 1,
    Eat = 2,
    Sleep = 3,
    Refuse = 4,
};

enum class FoodCategory : uint8_t {
    Meal = 0,   // Main dish (left column): refused with head-shake when hunger >= 100
    Snack = 1,  // Dessert/drink (right column): boosts mood; refused when hunger >= 100 && happiness >= 100
};

enum class FoodId : uint8_t {
    Onigiri = 0,    // Rice ball (Meal)
    Drumstick = 1,  // Roasted drumstick (Meal)
    Drink = 2,      // Sweet drink (Snack)
    Cake = 3,       // Strawberry shortcake (Snack)
};

struct FoodItem {
    FoodId id;
    const char* label;  // <= 5 uppercase ASCII chars for 2x2 grid card
    FoodCategory category;
    uint8_t hunger_gain;
    uint8_t happy_gain;
    uint8_t energy_gain;
};

enum class FeedResult : uint8_t {
    Accepted = 0,
    RefusedFull,   // Awake pet is full -> trigger horizontal head-shake refusal!
    RefusedState,  // Egg / Angel / Sleeping -> cannot feed
};

enum class GameId : uint8_t {
    GuessLR = 0,   // Built-in 5-round Left/Right guessing game
};

struct GameItem {
    GameId id;
    const char* label;  // <= 5 uppercase ASCII chars
    bool enabled;
};

// Built-in food catalog ordered in 2x2 visual slots per page (slot 0=TL, 1=TR, 2=BL, 3=BR):
//   Col 0 (Left)  = Meals:  RICE (Onigiri), MEAT (Drumstick)
//   Col 1 (Right) = Snacks: DRINK,          CAKE
// Adding items beyond 4 automatically activates page 2/N in FoodMenu!
inline constexpr FoodItem kFoodCatalog[] = {
    {FoodId::Onigiri,   "RICE",  FoodCategory::Meal,  22,  4, 0},
    {FoodId::Drink,     "DRINK", FoodCategory::Snack,  6, 14, 6},
    {FoodId::Drumstick, "MEAT",  FoodCategory::Meal,  34,  6, 0},
    {FoodId::Cake,      "CAKE",  FoodCategory::Snack, 10, 20, 0},
};
inline constexpr size_t kFoodCatalogCount = sizeof(kFoodCatalog) / sizeof(kFoodCatalog[0]);

// Built-in mini-game catalog (same 2x2 paginated grid architecture; add entries to expand).
inline constexpr GameItem kGameCatalog[] = {
    {GameId::GuessLR, "L / R", true},
};
inline constexpr size_t kGameCatalogCount = sizeof(kGameCatalog) / sizeof(kGameCatalog[0]);

struct TimeAdvanceResult {
    uint32_t minutes_simulated = 0;
    bool evolved = false;
    bool became_angel = false;
    bool attention_event = false;  // Daytime poop/sickness/low-hunger alert (never fires during 22:00-07:00 DND!)
};

struct PetState {
    uint8_t hunger = 80;       // 0..100 (100 = full)
    uint8_t happiness = 80;    // 0..100 (100 = joyful)
    uint8_t hygiene = 100;     // 0..100 (100 = sparkling clean)
    uint8_t energy = 85;       // 0..100 (100 = well rested)
    uint8_t health = 100;      // 0..100
    uint8_t poop_count = 0;    // 0..4
    uint8_t stage = static_cast<uint8_t>(GrowthStage::Egg);
    uint8_t sleeping = 0;      // 0 = awake, 1 = asleep
    uint8_t sick = 0;          // 0 = healthy, 1 = sick
    uint8_t care_mistakes = 0; // influences Child -> Adult evolution branch
    uint8_t branch = static_cast<uint8_t>(EvolutionBranch::None);
    uint8_t pad = 0;

    uint32_t age_sec = 0;
    uint32_t total_steps = 0;
    uint64_t last_tick_epoch = 0;
    uint32_t rng_state = 0x54414D41u;

    // Lifecycle thresholds (in seconds)
    static constexpr uint32_t EGG_HATCH_SEC      = 5u * 60u;
    static constexpr uint32_t BABY_EVOLVE_SEC    = 12u * 3600u;
    static constexpr uint32_t CHILD_EVOLVE_SEC   = 48u * 3600u;
    static constexpr uint32_t GRADUATE_READY_SEC = 120u * 3600u; // 5 days (3 days as Adult) -> Cozy graduation ready
    static constexpr uint32_t HARDCORE_OLD_SEC   = 240u * 3600u; // 10 days -> natural old-age decline in Hardcore

    // New pets start as an Egg (shake 5x or wait 5 minutes to hatch).
    static PetState make_new(uint64_t now_epoch, uint32_t inherited_steps = 0);

    // Advance simulation across real RTC elapsed time (handles offline sleep, >72h gaps, & Cozy/Hardcore mode).
    TimeAdvanceResult advance_time(
        uint64_t now_epoch,
        uint8_t local_hour,
        uint8_t local_minute = 0,
        LifecycleMode mode = LifecycleMode::Cozy
    );

    // Care interactions (return true if state changed meaningfully)
    FeedResult feed_item(const FoodItem& item);
    bool feed();
    bool clean();
    bool play_win();
    bool apply_game_reward(uint16_t score, uint16_t max_score);
    bool heal();
    bool toggle_sleep();
    bool on_shake();
    bool add_steps(uint32_t steps);

    // Lifecycle queries
    GrowthStage growth_stage() const { return static_cast<GrowthStage>(stage); }
    EvolutionBranch evolution_branch() const { return static_cast<EvolutionBranch>(branch); }
    bool is_angel() const { return growth_stage() == GrowthStage::Angel; }
    bool can_graduate() const {
        return growth_stage() == GrowthStage::Adult && age_sec >= GRADUATE_READY_SEC && !sick;
    }

    uint8_t mood_hearts() const;  // 0..4 HUD hearts
    bool needs_attention() const;

private:
    bool step_minute(bool is_night_minute, LifecycleMode mode);
    bool check_evolution();
    uint32_t next_rand();
};

} // namespace tama
