#pragma once
#include "assets/food_registry.hpp"
#include "assets/pet_registry.hpp"
#include "audio/chiptune_synth.hpp"
#include "engine/pet_state.hpp"
#include "engine/save_backup.hpp"
#include "engine/save_codec.hpp"
#include "games/game_registry.hpp"
#include "hal/hal_interface.hpp"
#include "render/dot_blitter.hpp"
#include "render/dot_canvas.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace tama {

enum class Scene : uint8_t {
    MainRoom = 0,
    StatsOverlay = 1,
    MiniGame = 2,
    Settings = 3,    // First-boot Time/TZ onboarding & on-device manual settings editor
    WifiSync = 4,    // On-device SoftAP pet upload hotspot mode (AP:MOCHI-AP / 192.168.4.1)
    Graduation = 5,  // Farewell departure ceremony: waits for player tap, walks off & leaves egg
    FoodMenu = 6,    // Paginated 2x2 food selector (Col 0: Meals, Col 1: Snacks)
    GameMenu = 7,    // Paginated 2x2 mini-game selector (shared grid layout, extensible)
};

class TamagotchiApp {
public:
    explicit TamagotchiApp(hal::Platform& platform, bool display_byte_swap = false);

    void init();

    // Advance one frame (e.g. dt_ms = 50 for 20 FPS). Renders and flushes frame.
    void tick(uint32_t dt_ms);

    // Direct programmatic helpers (also handy for tests & headless preview generation)
    void set_theme(render::DisplayTheme theme);
    render::DisplayTheme theme() const { return blitter_.theme(); }
    void cycle_theme();

    // Lifecycle mode (Mode C: manual toggle between Cozy default & Hardcore)
    void set_lifecycle_mode(LifecycleMode mode);
    void toggle_lifecycle_mode();
    LifecycleMode lifecycle_mode() const { return lifecycle_mode_; }
    void set_tz_offset_min(int16_t offset_min);
    int16_t tz_offset_min() const { return tz_offset_min_; }
    void set_volume(uint8_t level, bool play_preview = false);
    void adjust_volume(int delta);
    void cycle_volume();
    uint8_t volume() const { return synth_.volume(); }
    static constexpr uint8_t MIN_BRIGHTNESS = 1;
    static constexpr uint8_t MAX_BRIGHTNESS = 5;
    static constexpr uint8_t DEFAULT_BRIGHTNESS = 4;
    static uint8_t brightness_level_to_percent(uint8_t level);
    void set_brightness(uint8_t level, bool play_preview = false);
    void adjust_brightness(int delta);
    uint8_t brightness() const { return brightness_; }
    uint8_t brightness_percent() const { return brightness_level_to_percent(brightness_); }
    bool setup_done() const { return setup_done_; }
    uint8_t settings_page() const { return settings_page_; }
    static constexpr uint8_t SETTINGS_PAGE_COUNT = 3;
    void open_settings();
    void complete_setup();
    void enter_wifi_portal();
    void exit_wifi_portal();
    bool wifi_portal_on() const { return wifi_portal_on_; }
    uint16_t generation() const { return generation_; }
    uint16_t graduated_count() const { return graduated_count_; }
    uint16_t angel_count() const { return angel_count_; }

    // Interactive Graduation Farewell (waits for player tap -> walks off -> leaves next-gen Egg)
    bool begin_graduation_farewell();
    // Immediate Graduation commit (called at end of farewell walk-off or directly in tests)
    bool graduate_to_new_egg();
    bool adopt_egg_after_angel();

    // Option 3: Hot-install / remove / select / cycle external .tspr pet packs without rebooting
    bool install_pet_tspr(
        const std::string& id,
        const std::string& display_name,
        const uint8_t* data,
        size_t len,
        bool* out_auto_restored = nullptr
    );
    // Pre-validate and reserve catalog storage for a streamed pet BEFORE LittleFS rename().
    bool prepare_persisted_pet_entry(const assets::PetEntry& meta, assets::PetEntry& out_clean) const;
    // Register a pet already validated & committed to persistent storage via streaming upload (zero full-file RAM buffer).
    // When preloaded_pack is provided (pre-decoded from `.tmp` BEFORE rename()), publishes directly with ZERO post-rename read or heap alloc!
    bool register_persisted_pet(
        assets::PetEntry&& prepared_meta,
        bool* out_auto_restored = nullptr,
        assets::PetPack* preloaded_pack = nullptr
    );
    bool register_persisted_pet(
        const assets::PetEntry& meta,
        bool* out_auto_restored = nullptr,
        assets::PetPack* preloaded_pack = nullptr
    );
    bool remove_pet(const std::string& id);
    bool select_pet(const std::string& id);
    void cycle_pet(int delta = 1);
    void on_pet_store_formatted();
    const assets::PetRegistry& pets() const { return pets_; }
    const std::string& desired_species_id() const { return desired_species_id_; }
    bool is_species_missing() const { return desired_species_id_ != pets_.active().id; }

    // Phase 2: Hot-install / remove external .mfd food packs (built-ins rice/drink/meat/cake always kept on page 1)
    bool install_food_mfd(
        const std::string& id,
        const uint8_t* data,
        size_t len,
        bool allow_overwrite = true,
        bool* out_exists_conflict = nullptr
    );
    bool remove_food(const std::string& id);
    const assets::FoodRegistry& foods() const { return foods_; }

    // Phase 3A/3B: Modular mini-game plugin registry (built-in "guess_lr" always kept on page 1)
    const games::GameRegistry& games() const { return games_; }
    games::GameRegistry& games_mut() { return games_; }
    bool install_game_mgm(
        const std::string& id,
        const uint8_t* data,
        size_t len,
        std::string* err = nullptr,
        bool allow_overwrite = true,
        bool* out_exists_conflict = nullptr
    );
    bool remove_game(const std::string& id);

    const PetState& pet() const { return pet_; }
    PetState& pet_mut() { return pet_; }
    Scene scene() const { return scene_; }
    bool is_refusing() const { return refuse_anim_ms_ > 0; }
    bool is_post_game_guard() const { return post_game_guard_ms_ > 0; }
    uint8_t post_game_result() const { return post_game_result_; }
    uint8_t food_page() const { return food_page_; }
    uint8_t game_page() const { return game_page_; }
    uint8_t food_page_count() const { return foods_.page_count(); }
    uint8_t game_page_count() const { return games_.page_count(); }
    const render::DisplayViewport& viewport() const { return viewport_; }
    const render::DotCanvas& canvas() const { return canvas_; }

    bool save_now();
    bool dirty_save() const { return dirty_save_; }
    void set_defer_autosave(bool defer, bool flush_if_dirty = false);
    void set_wifi_portal_active(bool on) { wifi_portal_on_ = on; }
    // Align pet's offline aging cursor after external clock sync (prevents fallback-clock catch-up jumps).
    void rebase_clock_cursor(uint64_t epoch_sec) { pet_.last_tick_epoch = epoch_sec; }

    enum class SaveImportStatus : uint8_t {
        Ok = 0,
        DecodeError,
        StorageError,
    };
    struct SaveImportResult {
        SaveImportStatus status = SaveImportStatus::DecodeError;
        MsavDecodeStatus decode_status = MsavDecodeStatus::Ok;
        bool fallback_species = false;
        char species_id[16]{};          // Active rendered species ("mochi" when fallback)
        char desired_species_id[16]{};  // Preserved save target species (auto-restores on reinstall)
        uint16_t generation = 1;
        uint8_t stage = 0;
    };
    bool export_save_msav(uint8_t* dst, size_t cap, size_t& out_len) const;
    SaveImportResult import_save_backup(const SaveBackupData& parsed);
    SaveImportResult import_save_msav(const uint8_t* data, size_t len);

private:
    void handle_inputs();
    void handle_touch_tap(int lx, int ly);
    void handle_nav_button(hal::ButtonId id);
    void act_open_food_menu();
    void act_feed_food(size_t catalog_idx);
    void act_feed();
    void act_clean_or_heal();
    void act_clean_poop_only();
    void act_open_game_menu();
    void act_launch_game(size_t catalog_idx);
    void act_toggle_sleep();
    void act_room_interact();
    void act_graduation_send();
    void close_active_game();
    void invalidate_game_menu_cache();
    void sync_game_menu_page_cache();
    void tick_active_game(uint32_t dt_ms);
    void settle_game_outcome(const games::GameOutcome& outcome);
    void set_scene(Scene next);
    void update_animation(uint32_t dt_ms);
    void render_scene();
    void draw_hud_top();
    void draw_hud_bottom();
    void draw_main_room();
    void draw_baby_blob(int x, int y, bool mouth_open = false, bool flip_x = false);
    void draw_egg_sprite(int wobble);
    void draw_pet_at_stage(GrowthStage st, uint8_t frame_idx, int bob_y, int x_off, bool baby_mouth_open, int& b_min_x, int& b_max_x, int& b_min_y, int& b_max_y, bool flip_override = false, bool use_flip_override = false);
    void draw_stage_accessory(GrowthStage st, int min_x, int max_x, int min_y, int max_y);
    void draw_food_item(FoodId id, int x, int y, int portions_left, bool show_crumbs, int crumb_t);
    void draw_custom_food_pack(const assets::FoodPack& pack, uint8_t pal_base, int x, int y, int portions_left, bool show_crumbs, int crumb_t);
    void invalidate_food_menu_cache();
    void sync_food_menu_page_cache();
    void draw_onigiri(int x, int y, int portions_left, bool show_crumbs, int crumb_t);
    void draw_clean_flush_wave();
    void clear_ceremonies();
    bool has_active_ceremony() const {
        return evolve_anim_ms_ > 0 || feed_anim_ms_ > 0 || clean_anim_ms_ > 0 || refuse_anim_ms_ > 0 || post_game_guard_ms_ > 0;
    }
    void start_feed_ceremony(FoodId food_id);
    void start_custom_feed_ceremony(assets::FoodPack&& pack);
    void start_refuse_ceremony();
    void start_clean_celebration(uint8_t wiped_poops);
    void start_evolution_ceremony(GrowthStage prev_stage);
    void draw_stats_overlay();
    void draw_settings();
    void draw_wifi_sync();
    void draw_graduation();
    void draw_minigame();
    void draw_grid_menu_chrome(const char* title, uint8_t page, uint8_t page_count, uint8_t focused_nav);
    void draw_food_menu();
    void draw_game_menu();
    void pump_audio(uint32_t dt_ms);

    hal::Platform& platform_;
    bool byte_swap_;

    PetState pet_{};
    assets::PetRegistry pets_{};
    assets::FoodRegistry foods_{};
    games::GameRegistry games_{};
    render::DotCanvas canvas_{};
    render::DotBlitter blitter_{};
    render::DisplayViewport viewport_{};
    audio::ChiptuneSynth synth_{};

    Scene scene_ = Scene::MainRoom;
    bool nav_active_ = false;        // True once any Nav* button is used; hidden cleanly on touch
    uint8_t nav_index_ = 0;          // Current focus item index inside active scene
    bool settings_editing_ = false;  // True when editing BRT/VOL/HR/MN/TZ via NavLeft/NavRight in Settings
    uint8_t settings_page_ = 0;      // 0=SYS (brightness/volume/AP), 1=TIME (HR/MN/TZ/Save), 2=GAME (mode/future)
    bool time_edit_dirty_ = false;   // Tracks unsaved time edits on Settings TIME page
    uint8_t brightness_ = DEFAULT_BRIGHTNESS;  // 1..5 perceptual display brightness level
    uint32_t anim_ms_ = 0;
    uint32_t action_timer_ms_ = 0;

    // 3-phase Evolution Ceremony (4600ms total):
    //   Phase 1 (0..1100ms):   "Di-Di-Di" 3 short alert beeps + old form shaking
    //   Phase 2 (1100..2900ms): Accelerating old <-> flash <-> new morph + morph arpeggio
    //   Phase 3 (2900..4600ms): New form reveal + grand fanfare + celebratory hops
    static constexpr uint32_t EVOLVE_TOTAL_MS  = 4600;
    static constexpr uint32_t EVOLVE_ALERT_MS  = 1100;
    static constexpr uint32_t EVOLVE_MORPH_MS  = 2900;
    uint32_t evolve_anim_ms_ = 0;
    uint8_t evolve_phase_triggered_ = 0;  // 1=alert, 2=morph, 3=fanfare
    GrowthStage evolve_prev_stage_ = GrowthStage::Egg;

    // 3-bite Onigiri Eating Ceremony (2850ms total):
    //   0..350ms:     Onigiri drops onto floor in front of pet
    //   350..2150ms:  3 bites x 600ms (0..260ms wide-open mouth leaning in, 260..600ms chomp + food shrinks 1/3 + crumbs)
    //   2150..2850ms: Food gone -> satisfied happy hop + happy finish chirp!
    static constexpr uint32_t FEED_TOTAL_MS      = 2850;
    static constexpr uint32_t FEED_DROP_MS       = 350;
    static constexpr uint32_t FEED_BITE_PERIOD   = 600;
    static constexpr uint32_t FEED_BITES_END_MS  = 2150;
    uint32_t feed_anim_ms_ = 0;
    uint8_t feed_sound_step_ = 0;  // 1..3 = bites chomped, 4 = happy finish played
    FoodId feeding_food_id_ = FoodId::Onigiri;
    bool feeding_is_custom_ = false;
    assets::FoodPack feeding_custom_pack_{};
    assets::FoodPack food_menu_cache_[4]{};
    bool food_menu_cache_valid_[4]{};
    uint8_t food_menu_cache_page_ = 0xFFu;
    uint32_t food_catalog_ver_ = 0;
    uint32_t food_menu_cache_ver_ = 0xFFFFFFFFu;

    // Head-shake refusal ceremony (1120ms = 7x 160ms horizontal flip shakes, zero extra .tspr frames!)
    static constexpr uint32_t REFUSE_TOTAL_MS    = 1120;
    uint32_t refuse_anim_ms_ = 0;

    // Post-minigame settlement reaction & anti-misclick guard (blocks furious leftover taps hitting SLEEP/FEED)
    static constexpr uint32_t POST_GAME_WIN_GUARD_MS  = 2000;
    static constexpr uint32_t POST_GAME_LOSE_GUARD_MS = 1400;
    uint32_t post_game_guard_ms_ = 0;
    uint8_t post_game_result_ = 0;  // 0 = none, 1 = win (>=60%), 2 = lose (<60%)

    // Paginated 2x2 grid menu pages (extensible beyond 4 foods / 4 mini-games)
    uint8_t food_page_ = 0;
    uint8_t game_page_ = 0;

    // 2-phase Clean Ceremony (2820ms total):
    //   Phase 1 (0..900ms):     Water flush wave sweeps poops away (soft flush SFX only)
    //   Pause   (900..1020ms):  Brief 120ms breath
    //   Phase 2 (1020..2820ms): Cheerful melody starts HERE + 3x 600ms joyful jumps!
    static constexpr uint32_t CLEAN_TOTAL_MS      = 2820;
    static constexpr uint32_t CLEAN_FLUSH_MS      = 900;
    static constexpr uint32_t CLEAN_CHEER_START   = 1020;
    uint32_t clean_anim_ms_ = 0;
    bool clean_cheer_triggered_ = false;
    uint8_t clean_wiped_poops_ = 0;
    static constexpr uint32_t GRAD_DEPART_MS = 3400;
    uint8_t grad_phase_ = 0;         // 0=waiting for player tap, 1=walking off & leaving egg
    uint32_t grad_anim_ms_ = 0;
    bool grad_noticed_ = false;      // Daytime one-shot chime when can_graduate() first becomes true
    PetActionAnim active_anim_ = PetActionAnim::Idle;

    // Wandering state in logical coordinates
    int pet_x_ = 24;
    int pet_dir_ = 1;
    bool pet_flip_ = false;
    uint32_t wander_ms_ = 0;

    // Active mini-game plugin runtime session (host-managed; torn down on every scene exit)
    std::unique_ptr<games::IMiniGame> active_game_;
    std::string active_game_id_;
    uint32_t active_game_elapsed_ms_ = 0;
    bool active_game_settled_ = false;
    bool active_game_just_started_ = false;
    games::GameInput pending_game_input_{};

    // 4-slot zero-heap on-demand icon cache for GameMenu (cleared/invalidated whenever a game plays or catalog mutates)
    struct GameMenuIconSlot {
        bool valid = false;
        uint8_t width = 0;
        uint8_t height = 0;
        uint8_t pixels[games::MGM_MAX_ICON_DIM * games::MGM_MAX_ICON_DIM]{};
    };
    GameMenuIconSlot game_menu_icon_cache_[4]{};
    uint8_t game_menu_cache_page_ = 0xFFu;
    uint32_t game_catalog_ver_ = 0;
    uint32_t game_menu_cache_ver_ = 0xFFFFFFFFu;

    // Save & power management
    LifecycleMode lifecycle_mode_ = LifecycleMode::Cozy;  // Mode A default!
    int16_t tz_offset_min_ = 480;                         // Default UTC+8 (Beijing), synced via SoftAP/NTP or manual Settings
    bool setup_done_ = false;
    bool wifi_portal_on_ = false;
    uint32_t wifi_rx_flash_ms_ = 0;
    bool wifi_flash_is_delete_ = false;
    uint8_t edit_hour_ = 12;
    uint8_t edit_minute_ = 0;
    int16_t edit_tz_min_ = 480;
    uint16_t generation_ = 1;
    uint16_t graduated_count_ = 0;
    uint16_t angel_count_ = 0;
    uint32_t save_seq_ = 0;
    uint8_t active_save_slot_ = 0;
    std::string desired_species_id_ = "mochi";
    bool dirty_save_ = false;
    bool defer_autosave_ = false;
    uint32_t autosave_ms_ = 0;
    uint32_t idle_screen_ms_ = 0;
    uint32_t night_sleep_delay_ms_ = 0;  // Auto-tucks awake pet to sleep 5s after hatch/idle during 22:00~07:00
    uint64_t last_alert_epoch_ = 0;      // 15-min cooldown for daytime attention auto-wake
    bool display_on_ = true;
    static constexpr uint32_t NIGHT_AUTO_SLEEP_MS = 5000;
    static constexpr uint32_t SCREEN_TIMEOUT_MS = 45000;
    static constexpr uint64_t ALERT_COOLDOWN_SEC = 15 * 60;
};

} // namespace tama
