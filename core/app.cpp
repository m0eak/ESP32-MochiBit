#include "app.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace tama {

namespace {

// 7x6 tiny HUD icons (MSB-first per row)
constexpr uint8_t kIconHeart[6]  = {0x6C, 0xFE, 0xFE, 0x7C, 0x38, 0x10};
constexpr uint8_t kIconFood[7]   = {0x10, 0x38, 0x7C, 0xFE, 0xFE, 0x7C, 0x00}; // Onigiri
constexpr uint8_t kIconClean[7]  = {0x18, 0x24, 0x42, 0x7E, 0xFF, 0x7E, 0x3C}; // Droplet/Bath
constexpr uint8_t kIconSyringe[7]= {0x02, 0x05, 0x1A, 0x34, 0x68, 0x40, 0x80}; // Syringe/Medicine (sick)
constexpr uint8_t kIconGame[7]   = {0x00, 0x7E, 0xFF, 0xD7, 0xFF, 0xC3, 0x00}; // Gamepad
constexpr uint8_t kIconSleep[7]  = {0x1C, 0x38, 0x70, 0x70, 0x78, 0x3E, 0x1C}; // Moon
constexpr uint8_t kIconTheme[7]  = {0x38, 0x44, 0x92, 0xAA, 0x92, 0x44, 0x38}; // Palette/Sun
constexpr uint8_t kIconPoopA[6]  = {0x30, 0x3C, 0x7E, 0x7E, 0xFF, 0x7E}; // Gentle left-sway tip
constexpr uint8_t kIconPoopB[6]  = {0x0C, 0x3C, 0x7E, 0x7E, 0xFF, 0x7E}; // Gentle right-sway tip
constexpr uint8_t kIconSpark[5]  = {0x20, 0x20, 0xF8, 0x20, 0x20};

constexpr int BOTTOM_BAR_Y = 66;
constexpr int TOP_BAR_H = 12;

} // namespace

TamagotchiApp::TamagotchiApp(hal::Platform& platform, bool display_byte_swap)
    : platform_(platform), byte_swap_(display_byte_swap) {}

void TamagotchiApp::init() {
    const hal::DisplayGeometry geom = platform_.display_geometry();
    viewport_ = render::compute_viewport(geom.width, geom.height, geom.round_screen, geom.even_align);

    // Bind on-demand loaders unconditionally (checks has_pet_store() dynamically so storage
    // formatted later via portal recovery works immediately without rebooting).
    // Select EITHER streaming OR buffered pet loader by platform capability so a failed streaming
    // read on 0-PSRAM boards can NEVER fall back to allocating a 36.9 KiB whole-file buffer.
    if (platform_.supports_pet_stream_read()) {
        pets_.set_stream_loader([this](const std::string& id, assets::PetRegistry::StreamChunkVisitor visitor, void* ctx) -> bool {
            if (!platform_.has_pet_store()) return false;
            return platform_.pet_store_stream_read(id.c_str(), visitor, ctx);
        });
    } else {
        pets_.set_loader([this](const std::string& id, std::vector<uint8_t>& out_tspr) -> bool {
            if (!platform_.has_pet_store()) return false;
            constexpr size_t MAX_PACK_READ = 36940;
            out_tspr.resize(MAX_PACK_READ);
            size_t actual_len = 0;
            if (!platform_.pet_store_read(id.c_str(), out_tspr.data(), out_tspr.size(), actual_len) ||
                actual_len == 0) {
                out_tspr.clear();
                return false;
            }
            out_tspr.resize(actual_len);
            return true;
        });
    }
    foods_.set_loader([this](const std::string& id, std::vector<uint8_t>& out_mfd) -> bool {
        if (!platform_.has_pet_store()) return false;
        out_mfd.resize(assets::MFD_MAX_CONTAINER_BYTES);
        size_t actual_len = 0;
        if (!platform_.food_store_read(id.c_str(), out_mfd.data(), out_mfd.size(), actual_len) ||
            actual_len < assets::MFD_HEADER_BYTES) {
            out_mfd.clear();
            return false;
        }
        out_mfd.resize(actual_len);
        return true;
    });
    games_.set_loader([this](const std::string& id, games::MgmRawBuffer& out_mgm) -> bool {
        if (!platform_.has_pet_store()) return false;
        if (!out_mgm.allocate(games::MGM_MAX_BYTES)) return false;
        size_t actual_len = 0;
        if (!platform_.game_store_read(id.c_str(), out_mgm.data.get(), out_mgm.size, actual_len) ||
            actual_len < games::MGM_HEADER_BYTES || actual_len > games::MGM_MAX_BYTES) {
            out_mgm.reset();
            return false;
        }
        out_mgm.size = actual_len;
        return true;
    });

    // Index up to 32 VALID persisted external .tspr pet packs (metadata ONLY in RAM; frames load on demand!)
    // Uses 2 KiB streaming validation on platforms with supports_pet_stream_read() (zero 36.9 KiB boot peak!),
    // or a fallible nothrow buffer otherwise.
    {
        struct ScanCtx {
            TamagotchiApp* self;
            std::unique_ptr<uint8_t[], games::MallocByteDeleter> pack_buf;
            size_t registered = 0;
        };
        std::unique_ptr<uint8_t[], games::MallocByteDeleter> buf;
        if (!platform_.supports_pet_stream_read()) {
            buf.reset(static_cast<uint8_t*>(std::malloc(36940)));
        }
        if (platform_.supports_pet_stream_read() || buf) {
            ScanCtx ctx{this, std::move(buf), 0};
            platform_.pet_store_scan([](const hal::PetPackMeta& meta, void* raw_ctx) -> bool {
                constexpr size_t MAX_EXTERNAL_PETS = 32;
                auto* c = static_cast<ScanCtx*>(raw_ctx);
                if (c->registered >= MAX_EXTERNAL_PETS) {
                    return false;
                }
                char sid_buf[sizeof(meta.id) + 1]{};
                std::memcpy(sid_buf, meta.id, sizeof(meta.id));
                const std::string clean_id = assets::normalize_pet_id(sid_buf);
                if (clean_id.empty() || clean_id == "mochi") {
                    return true;
                }
                char sname_buf[sizeof(meta.name) + 1]{};
                std::memcpy(sname_buf, meta.name, sizeof(meta.name));
                const std::string display = (sname_buf[0] != '\0') ? std::string(sname_buf) : clean_id;

                if (c->self->platform_.supports_pet_stream_read()) {
                    assets::TsprStreamValidator val{};
                    val.reset(meta.size);
                    auto feed_cb = [](const uint8_t* ch, size_t n, void* vctx) -> bool {
                        return static_cast<assets::TsprStreamValidator*>(vctx)->feed(ch, n);
                    };
                    assets::PetEntry entry{};
                    if (c->self->platform_.pet_store_stream_read(sid_buf, +feed_cb, &val) &&
                        val.finish(clean_id, display, entry)) {
                        if (c->self->pets_.register_backed_entry(entry)) {
                            ++c->registered;
                        }
                    }
                } else {
                    size_t actual_len = 0;
                    if (c->self->platform_.pet_store_read(sid_buf, c->pack_buf.get(), 36940, actual_len) &&
                        actual_len > 0) {
                        assets::TsprStreamValidator val{};
                        val.reset(actual_len);
                        assets::PetEntry entry{};
                        if (val.feed(c->pack_buf.get(), actual_len) && val.finish(clean_id, display, entry)) {
                            const bool ok = c->self->platform_.has_pet_store()
                                ? c->self->pets_.register_backed_entry(entry)
                                : c->self->pets_.register_tspr(clean_id, display, c->pack_buf.get(), actual_len, false);
                            if (ok) {
                                ++c->registered;
                            }
                        }
                    }
                }
                return c->registered < MAX_EXTERNAL_PETS;
            }, &ctx);
        }
    }

    // Index up to 32 valid external `.mfd` food packs from `/pets/foods/*.mfd` (metadata ONLY in RAM!)
    {
        struct FoodScanCtx {
            TamagotchiApp* self;
            std::unique_ptr<uint8_t[], games::MallocByteDeleter> buf;
            size_t registered = 0;
        };
        std::unique_ptr<uint8_t[], games::MallocByteDeleter> fbuf(
            static_cast<uint8_t*>(std::malloc(assets::MFD_MAX_CONTAINER_BYTES))
        );
        if (fbuf) {
            FoodScanCtx fctx{this, std::move(fbuf), 0};
            platform_.food_store_scan([](const hal::FoodPackMeta& meta, void* raw_ctx) -> bool {
                auto* c = static_cast<FoodScanCtx*>(raw_ctx);
                if (c->registered >= assets::MAX_EXTERNAL_FOODS) {
                    return false;
                }
                char sid_buf[sizeof(meta.id) + 1]{};
                std::memcpy(sid_buf, meta.id, sizeof(meta.id));
                const std::string fid(sid_buf);
                if (!assets::is_strict_food_id(fid) || assets::is_reserved_food_id(fid)) {
                    return true;
                }
                size_t actual_len = 0;
                if (c->self->platform_.food_store_read(sid_buf, c->buf.get(), assets::MFD_MAX_CONTAINER_BYTES, actual_len) &&
                    actual_len >= assets::MFD_HEADER_BYTES) {
                    assets::FoodPack parsed{};
                    if (assets::parse_mfd_pack(fid, c->buf.get(), actual_len, parsed)) {
                        const bool ok = c->self->platform_.has_pet_store()
                            ? c->self->foods_.register_backed_entry(parsed.meta)
                            : c->self->foods_.register_mfd(fid, c->buf.get(), actual_len, false);
                        if (ok) {
                            ++c->registered;
                        }
                    }
                }
                return c->registered < assets::MAX_EXTERNAL_FOODS;
            }, &fctx);
        }
        ++food_catalog_ver_;
        invalidate_food_menu_cache();
    }

    // Boot-safe scan of `/pets/games/*.mgm`: validates static header/CRC/bytecode ONLY (ZERO execution on boot!).
    // Uses fallible MgmRawBuffer so low-memory boots skip external games cleanly instead of aborting.
    {
        struct GameScanCtx {
            TamagotchiApp* self;
            games::MgmRawBuffer buf;
            size_t registered = 0;
        };
        games::MgmRawBuffer gbuf{};
        if (gbuf.allocate(games::MGM_MAX_BYTES)) {
            GameScanCtx gctx{this, std::move(gbuf), 0};
            platform_.game_store_scan([](const hal::GamePackMeta& meta, void* raw_ctx) -> bool {
                auto* c = static_cast<GameScanCtx*>(raw_ctx);
                if (c->registered >= games::MAX_EXTERNAL_GAMES) {
                    return false;
                }
                char sid_buf[sizeof(meta.id) + 1]{};
                std::memcpy(sid_buf, meta.id, sizeof(meta.id));
                const std::string gid(sid_buf);
                if (!games::is_strict_game_id(gid) || games::is_reserved_game_id(gid)) {
                    return true;
                }
                size_t actual_len = 0;
                if (c->self->platform_.game_store_read(sid_buf, c->buf.data.get(), c->buf.size, actual_len) &&
                    actual_len >= games::MGM_HEADER_BYTES) {
                    const bool backed = c->self->platform_.has_pet_store();
                    if (c->self->games_.register_mgm(gid, c->buf.data.get(), actual_len, backed)) {
                        ++c->registered;
                    }
                }
                return c->registered < games::MAX_EXTERNAL_GAMES;
            }, &gctx);
        }
        ++game_catalog_ver_;
        invalidate_game_menu_cache();
    }

    SaveRecord slot0{}, slot1{};
    const bool has0 = platform_.storage_read(0, &slot0, sizeof(slot0));
    const bool has1 = platform_.storage_read(1, &slot1, sizeof(slot1));
    const int best = select_latest_save_slot(slot0, has0, slot1, has1);

    const hal::DateTime dt = platform_.now();
    render::DisplayTheme theme = render::DisplayTheme::AmoledGlow;

    if (best >= 0) {
        const SaveRecord& rec = (best == 0) ? slot0 : slot1;
        pet_ = rec.pet;
        save_seq_ = rec.seq;
        active_save_slot_ = static_cast<uint8_t>(best);
        theme = static_cast<render::DisplayTheme>(decode_theme_from_byte(rec.theme_id));
        brightness_ = decode_brightness_from_byte(rec.theme_id);
        synth_.set_volume(decode_volume_from_muted_byte(rec.muted));
        lifecycle_mode_ = (rec.lifecycle_mode == 1) ? LifecycleMode::Hardcore : LifecycleMode::Cozy;
        setup_done_ = (rec.setup_done != 0);
        tz_offset_min_ = rec.tz_offset_min;
        platform_.set_tz_offset(tz_offset_min_);
        generation_ = rec.generation ? rec.generation : 1;
        graduated_count_ = rec.graduated_count;
        angel_count_ = rec.angel_count;
        // Restore desired species with strict slug validation; if pack is absent, render built-in
        // "mochi" fallback WITHOUT overwriting desired_species_id_ so later reinstalls auto-restore!
        desired_species_id_ = msav_detail::is_valid_species_id(rec.species_id)
            ? std::string(rec.species_id)
            : std::string("mochi");
        if (!pets_.select_by_id(desired_species_id_)) {
            pets_.select_by_id("mochi");
        }
        // Ensure platforms without a valid RTC continue forward from the saved timestamp.
        platform_.sync_fallback_epoch(pet_.last_tick_epoch);
        const hal::DateTime synced_dt = platform_.now();
        const auto prev_stage = pet_.growth_stage();
        const auto adv = pet_.advance_time(synced_dt.epoch_sec, synced_dt.hour, synced_dt.minute, lifecycle_mode_);
        if (adv.minutes_simulated > 0) {
            dirty_save_ = true;
        }
        if (adv.became_angel) {
            ++angel_count_;
            synth_.play(audio::SfxId::Alert);
            dirty_save_ = true;
        } else if (adv.evolved) {
            start_evolution_ceremony(prev_stage);
        }
    } else {
        pet_ = PetState::make_new(dt.epoch_sec);
        desired_species_id_ = "mochi";
        pets_.select_by_id("mochi");
        setup_done_ = false;
        edit_hour_ = dt.hour % 24;
        edit_minute_ = dt.minute % 60;
        edit_tz_min_ = tz_offset_min_;
        scene_ = Scene::Settings;  // First-boot Time & Timezone onboarding!
        dirty_save_ = true;
    }

    if (!setup_done_) {
        edit_hour_ = dt.hour % 24;
        edit_minute_ = dt.minute % 60;
        edit_tz_min_ = tz_offset_min_;
        scene_ = Scene::Settings;
    }

    set_theme(theme);
    platform_.set_audio_volume(synth_.volume_percent());
    platform_.set_display_brightness(brightness_percent());
    platform_.set_display_power(true);
    display_on_ = true;
    if (dirty_save_ && !defer_autosave_) {
        save_now();
    }
}

void TamagotchiApp::set_theme(render::DisplayTheme theme) {
    const auto& pack = pets_.active();
    blitter_.configure(
        theme,
        pack.palette_rgb565.data(),
        static_cast<uint8_t>(pack.palette_rgb565.size()),
        byte_swap_
    );
}

void TamagotchiApp::cycle_theme() {
    uint8_t next = (static_cast<uint8_t>(blitter_.theme()) + 1u) % 3u;
    set_theme(static_cast<render::DisplayTheme>(next));
    synth_.play(audio::SfxId::Beep);
    dirty_save_ = true;
}

void TamagotchiApp::set_lifecycle_mode(LifecycleMode mode) {
    if (lifecycle_mode_ == mode) return;
    lifecycle_mode_ = mode;
    synth_.play(audio::SfxId::Beep);
    dirty_save_ = true;
}

void TamagotchiApp::toggle_lifecycle_mode() {
    lifecycle_mode_ = (lifecycle_mode_ == LifecycleMode::Cozy)
        ? LifecycleMode::Hardcore
        : LifecycleMode::Cozy;
    synth_.play(audio::SfxId::Beep);
    dirty_save_ = true;
}

void TamagotchiApp::set_tz_offset_min(int16_t offset_min) {
    if (offset_min < -720) offset_min = -720;
    if (offset_min > 840) offset_min = 840;
    tz_offset_min_ = offset_min;
    platform_.set_tz_offset(tz_offset_min_);
    dirty_save_ = true;
}

void TamagotchiApp::set_volume(uint8_t level, bool play_preview) {
    if (level > audio::ChiptuneSynth::MAX_VOLUME) {
        level = audio::ChiptuneSynth::MAX_VOLUME;
    }
    synth_.set_volume(level);
    platform_.set_audio_volume(synth_.volume_percent());
    if (play_preview && level > 0) {
        synth_.play(audio::SfxId::Beep);
    }
    dirty_save_ = true;
}

void TamagotchiApp::adjust_volume(int delta) {
    const int cur = static_cast<int>(synth_.volume());
    int next = cur + delta;
    if (next < 0) next = 0;
    if (next > static_cast<int>(audio::ChiptuneSynth::MAX_VOLUME)) {
        next = static_cast<int>(audio::ChiptuneSynth::MAX_VOLUME);
    }
    if (next != cur) {
        set_volume(static_cast<uint8_t>(next), true);
    }
}

void TamagotchiApp::cycle_volume() {
    const uint8_t next = static_cast<uint8_t>((synth_.volume() + 1u) % (audio::ChiptuneSynth::MAX_VOLUME + 1u));
    set_volume(next, true);
}

uint8_t TamagotchiApp::brightness_level_to_percent(uint8_t level) {
    static constexpr uint8_t kPct[5] = {12u, 28u, 50u, 75u, 100u};
    if (level < MIN_BRIGHTNESS) level = MIN_BRIGHTNESS;
    if (level > MAX_BRIGHTNESS) level = MAX_BRIGHTNESS;
    return kPct[level - 1u];
}

void TamagotchiApp::set_brightness(uint8_t level, bool play_preview) {
    if (level < MIN_BRIGHTNESS) level = MIN_BRIGHTNESS;
    if (level > MAX_BRIGHTNESS) level = MAX_BRIGHTNESS;
    brightness_ = level;
    platform_.set_display_brightness(brightness_percent());
    if (play_preview) {
        synth_.play(audio::SfxId::Beep);
    }
    dirty_save_ = true;
}

void TamagotchiApp::adjust_brightness(int delta) {
    const int cur = static_cast<int>(brightness_);
    int next = cur + delta;
    if (next < static_cast<int>(MIN_BRIGHTNESS)) next = static_cast<int>(MIN_BRIGHTNESS);
    if (next > static_cast<int>(MAX_BRIGHTNESS)) next = static_cast<int>(MAX_BRIGHTNESS);
    if (next != cur) {
        set_brightness(static_cast<uint8_t>(next), true);
    }
}

void TamagotchiApp::open_settings() {
    const hal::DateTime dt = platform_.now();
    edit_hour_ = dt.hour % 24;
    edit_minute_ = dt.minute % 60;
    edit_tz_min_ = tz_offset_min_;
    settings_page_ = 0;
    time_edit_dirty_ = false;
    set_scene(Scene::Settings);
    synth_.play(audio::SfxId::Beep);
}

void TamagotchiApp::enter_wifi_portal() {
    if (!wifi_portal_on_) {
        wifi_portal_on_ = platform_.set_wifi_portal(true);
    }
    set_scene(Scene::WifiSync);
    idle_screen_ms_ = 0;
    synth_.play(wifi_portal_on_ ? audio::SfxId::Beep : audio::SfxId::Alert);
}

void TamagotchiApp::exit_wifi_portal() {
    if (wifi_portal_on_) {
        platform_.set_wifi_portal(false);
        wifi_portal_on_ = false;
    }
    wifi_rx_flash_ms_ = 0;
    set_scene(Scene::MainRoom);
    synth_.play(audio::SfxId::Beep);
}

void TamagotchiApp::complete_setup() {
    const hal::DateTime cur = platform_.now();
    const int cur_min = static_cast<int>(cur.hour % 24) * 60 + static_cast<int>(cur.minute % 60);
    const int new_min = static_cast<int>(edit_hour_ % 24) * 60 + static_cast<int>(edit_minute_ % 60);
    // Deduct timezone offset change (new_tz - old_tz) so changing UTC+8 -> UTC+9 while keeping 12:00
    // adjusts UTC epoch by -1h and displays exactly 12:00 under the new timezone!
    const int tz_delta_min = static_cast<int>(edit_tz_min_) - static_cast<int>(tz_offset_min_);
    const int diff_sec = ((new_min - cur_min) - tz_delta_min) * 60;
    const uint64_t new_epoch = (diff_sec >= 0)
        ? (cur.epoch_sec + static_cast<uint64_t>(diff_sec))
        : (cur.epoch_sec > static_cast<uint64_t>(-diff_sec) ? (cur.epoch_sec - static_cast<uint64_t>(-diff_sec)) : cur.epoch_sec);

    tz_offset_min_ = edit_tz_min_;
    setup_done_ = true;
    time_edit_dirty_ = false;
    platform_.set_clock(new_epoch, edit_hour_ % 24, edit_minute_ % 60, tz_offset_min_);
    // Anchor growth cursor to the effective clock after set_clock() so platforms with a read-only
    // or fallback clock never push last_tick_epoch ahead of platform_.now() and stall aging.
    const hal::DateTime applied = platform_.now();
    pet_.last_tick_epoch = applied.epoch_sec;
    if (pet_.growth_stage() != GrowthStage::Egg && !pet_.is_angel()) {
        const bool is_night = (applied.hour >= 22 || applied.hour < 7);
        pet_.sleeping = is_night ? 1 : 0;
    }
    set_scene(Scene::MainRoom);
    synth_.play(audio::SfxId::Happy);
    dirty_save_ = true;
    if (!defer_autosave_) {
        save_now();
    }
}

bool TamagotchiApp::begin_graduation_farewell() {
    if (!pet_.can_graduate() || pet_.sleeping || evolve_anim_ms_ > 0) {
        synth_.play(audio::SfxId::Alert);
        return false;
    }
    clear_ceremonies();
    set_scene(Scene::Graduation);
    grad_phase_ = 0;
    grad_anim_ms_ = 0;
    idle_screen_ms_ = 0;
    if (!display_on_) {
        display_on_ = true;
        platform_.set_display_power(true);
    }
    synth_.play(audio::SfxId::Happy);
    return true;
}

bool TamagotchiApp::graduate_to_new_egg() {
    if (!pet_.can_graduate()) {
        return false;
    }
    ++graduated_count_;
    ++generation_;
    const hal::DateTime dt = platform_.now();
    const uint64_t seed = dt.epoch_sec ^ (static_cast<uint64_t>(anim_ms_) << 17)
        ^ (static_cast<uint64_t>(generation_) * 0x9E3779B97F4A7C15ULL)
        ^ pet_.total_steps;
    if (pets_.select_random_other(seed)) {
        set_theme(blitter_.theme());
    }
    desired_species_id_ = pets_.active().id;
    pet_ = PetState::make_new(dt.epoch_sec, pet_.total_steps);
    clear_ceremonies();
    set_scene(Scene::MainRoom);
    grad_phase_ = 0;
    grad_anim_ms_ = 0;
    grad_noticed_ = false;
    active_anim_ = PetActionAnim::Idle;
    action_timer_ms_ = 0;
    synth_.play(audio::SfxId::Evolve);
    dirty_save_ = true;
    save_now();
    return true;
}

bool TamagotchiApp::adopt_egg_after_angel() {
    if (!pet_.is_angel()) {
        return false;
    }
    ++generation_;
    const hal::DateTime dt = platform_.now();
    const uint64_t seed = dt.epoch_sec ^ (static_cast<uint64_t>(anim_ms_) << 17)
        ^ (static_cast<uint64_t>(generation_) * 0xBF58476D1CE4E5B9ULL)
        ^ pet_.total_steps;
    if (pets_.select_random_other(seed)) {
        set_theme(blitter_.theme());
    }
    desired_species_id_ = pets_.active().id;
    pet_ = PetState::make_new(dt.epoch_sec, pet_.total_steps);
    clear_ceremonies();
    set_scene(Scene::MainRoom);
    active_anim_ = PetActionAnim::Idle;
    action_timer_ms_ = 0;
    synth_.play(audio::SfxId::Happy);
    dirty_save_ = true;
    save_now();
    return true;
}

bool TamagotchiApp::install_pet_tspr(
    const std::string& id,
    const std::string& display_name,
    const uint8_t* data,
    size_t len,
    bool* out_auto_restored
) {
    if (out_auto_restored) *out_auto_restored = false;
    // Canonicalize ID first so registry, built-in protection, and LittleFS keys never diverge.
    const std::string clean_id = assets::normalize_pet_id(id);
    if (clean_id.empty()) {
        return false;
    }
    const std::string eff_id = (clean_id == "mochi") ? std::string("mochi_ext") : clean_id;
    const std::string eff_name = (clean_id == "mochi") ? std::string("MOCHI2") : display_name;

    // Validate binary pack BEFORE touching LittleFS or runtime registry
    assets::PetPack validated{};
    if (!assets::parse_tspr_pack(eff_id, eff_name, data, len, validated)) {
        return false;
    }
    // Enforce consistent runtime/storage cap (32 external pets + built-in mochi = 33 total)
    bool replacing_existing = false;
    for (const auto& p : pets_.entries()) {
        if (p.id == eff_id) {
            replacing_existing = true;
            break;
        }
    }
    if (!replacing_existing && pets_.count() >= 33) {
        return false;
    }
    // Persist to LittleFS FIRST when platform has a pet store; refuse to report success if write fails
    const bool backed = platform_.has_pet_store();
    if (backed && !platform_.pet_store_write(eff_id.c_str(), data, len)) {
        return false;
    }
    if (!pets_.register_tspr(eff_id, eff_name, data, len, backed)) {
        return false;
    }
    if (is_species_missing() && eff_id == desired_species_id_) {
        if (pets_.select_by_id(eff_id)) {
            set_theme(blitter_.theme());
            if (out_auto_restored) *out_auto_restored = true;
        }
    } else if (pets_.active().id == eff_id) {
        set_theme(blitter_.theme());
    }
    if (wifi_portal_on_) {
        wifi_flash_is_delete_ = false;
        wifi_rx_flash_ms_ = 2000;
        synth_.play(audio::SfxId::Happy);
    }
    return true;
}

bool TamagotchiApp::prepare_persisted_pet_entry(const assets::PetEntry& meta, assets::PetEntry& out_clean) const {
    if (!platform_.has_pet_store()) {
        return false;
    }
    return pets_.prepare_catalog_entry(meta, out_clean);
}

bool TamagotchiApp::register_persisted_pet(
    assets::PetEntry&& prepared_meta,
    bool* out_auto_restored,
    assets::PetPack* preloaded_pack
) {
    if (out_auto_restored) *out_auto_restored = false;
    if (!platform_.has_pet_store()) {
        return false;
    }
    if (prepared_meta.id.empty() || prepared_meta.id == "mochi" || prepared_meta.built_in) {
        return false;
    }
    const bool will_auto_restore = (is_species_missing() && prepared_meta.id == desired_species_id_);
    const bool is_active = (pets_.active().id == prepared_meta.id);
    if (preloaded_pack && !preloaded_pack->frames.empty()) {
        if (!pets_.publish_preloaded_entry(std::move(prepared_meta), std::move(*preloaded_pack), will_auto_restore)) {
            return false;
        }
        if (will_auto_restore || is_active) {
            set_theme(blitter_.theme());
            if (will_auto_restore && out_auto_restored) *out_auto_restored = true;
        }
    } else {
        const std::string target_id = prepared_meta.id;
        if (!pets_.register_backed_entry(prepared_meta)) {
            return false;
        }
        if (will_auto_restore) {
            if (pets_.select_by_id(target_id)) {
                set_theme(blitter_.theme());
                if (out_auto_restored) *out_auto_restored = true;
            }
        } else if (is_active) {
            set_theme(blitter_.theme());
        }
    }
    if (wifi_portal_on_) {
        wifi_flash_is_delete_ = false;
        wifi_rx_flash_ms_ = 2000;
        synth_.play(audio::SfxId::Happy);
    }
    return true;
}

bool TamagotchiApp::register_persisted_pet(
    const assets::PetEntry& meta,
    bool* out_auto_restored,
    assets::PetPack* preloaded_pack
) {
    assets::PetEntry prepared{};
    if (!prepare_persisted_pet_entry(meta, prepared)) {
        if (out_auto_restored) *out_auto_restored = false;
        return false;
    }
    if (preloaded_pack && !preloaded_pack->frames.empty()) {
        preloaded_pack->id = prepared.id;
        preloaded_pack->name = prepared.name;
        preloaded_pack->built_in = false;
    }
    return register_persisted_pet(std::move(prepared), out_auto_restored, preloaded_pack);
}

bool TamagotchiApp::remove_pet(const std::string& id) {
    const std::string clean_id = assets::normalize_pet_id(id);
    if (clean_id.empty() || clean_id == "mochi") {
        return false;  // Built-in fallback cannot be deleted
    }
    if (!platform_.has_pet_store() && platform_.pet_store_health() != hal::StorageHealth::Unmounted) {
        return false;  // Refuse deletion while LittleFS is in degraded/error state
    }
    bool exists = false;
    for (const auto& p : pets_.entries()) {
        if (p.id == clean_id && !p.built_in) {
            exists = true;
            break;
        }
    }
    if (!exists) {
        return false;
    }
    const bool clearing_desired = (clean_id == desired_species_id_ || clean_id == pets_.active().id);
    const std::string prev_desired = desired_species_id_;
    if (clearing_desired) {
        // Commit fallback "mochi" to NVS BEFORE unlinking from LittleFS so power loss never tears state.
        desired_species_id_ = "mochi";
        if (!save_now()) {
            desired_species_id_ = prev_desired;
            return false;
        }
    }
    if (platform_.has_pet_store() && !platform_.pet_store_delete(clean_id.c_str())) {
        if (clearing_desired) {
            desired_species_id_ = prev_desired;
            save_now();
        }
        return false;
    }
    if (!pets_.remove_by_id(clean_id)) {
        if (clearing_desired) {
            desired_species_id_ = prev_desired;
            save_now();
        }
        return false;
    }
    set_theme(blitter_.theme());
    if (wifi_portal_on_) {
        wifi_flash_is_delete_ = true;
        wifi_rx_flash_ms_ = 2000;
        synth_.play(audio::SfxId::Beep);
    }
    return true;
}

bool TamagotchiApp::select_pet(const std::string& id) {
    if (!pets_.select_by_id(id)) {
        return false;
    }
    desired_species_id_ = pets_.active().id;
    set_theme(blitter_.theme());
    synth_.play(audio::SfxId::Happy);
    dirty_save_ = true;
    return true;
}

void TamagotchiApp::cycle_pet(int delta) {
    if (pets_.count() <= 1) {
        synth_.play(audio::SfxId::Beep);
        return;
    }
    if (delta < 0) {
        pets_.cycle_prev();
    } else {
        pets_.cycle_next();
    }
    desired_species_id_ = pets_.active().id;
    set_theme(blitter_.theme());
    synth_.play(audio::SfxId::Happy);
    dirty_save_ = true;
}

void TamagotchiApp::on_pet_store_formatted() {
    pets_.clear_external_entries();
    foods_.clear_external_entries();
    if (scene_ == Scene::MiniGame && !games::is_reserved_game_id(active_game_id_)) {
        set_scene(Scene::MainRoom);
    }
    games_.clear_external_entries();
    ++food_catalog_ver_;
    invalidate_food_menu_cache();
    ++game_catalog_ver_;
    invalidate_game_menu_cache();
    food_page_ = 0;
    game_page_ = 0;
    set_theme(blitter_.theme());
}

bool TamagotchiApp::install_game_mgm(
    const std::string& id,
    const uint8_t* data,
    size_t len,
    std::string* err,
    bool allow_overwrite,
    bool* out_exists_conflict
) {
    if (out_exists_conflict) *out_exists_conflict = false;
    games::GameEntry prepared{};
    if (!games_.prepare_register_mgm(id, data, len, prepared, err)) {
        return false;
    }
    if (!allow_overwrite && games_.find_by_id(id) != nullptr) {
        if (out_exists_conflict) *out_exists_conflict = true;
        if (err) *err = "game already exists";
        return false;
    }
    const bool backed = platform_.has_pet_store();
    if (backed) {
        if (!platform_.game_store_write(id.c_str(), data, len, allow_overwrite, out_exists_conflict)) {
            if (err) {
                *err = (out_exists_conflict && *out_exists_conflict)
                    ? "game already exists on disk"
                    : "failed to write game to LittleFS";
            }
            return false;
        }
    }
    // Persistence succeeded; now commit into pre-reserved catalog and close old running session if replaced.
    games_.commit_register_mgm(std::move(prepared), data, len, backed);
    if (scene_ == Scene::MiniGame && active_game_id_ == id) {
        set_scene(Scene::MainRoom);
    }
    ++game_catalog_ver_;
    invalidate_game_menu_cache();
    return true;
}

bool TamagotchiApp::remove_game(const std::string& id) {
    if (games::is_reserved_game_id(id)) return false;
    if (!games_.find_by_id(id)) return false;
    if (platform_.has_pet_store()) {
        if (!platform_.game_store_delete(id.c_str())) {
            return false;
        }
    }
    // Persistence succeeded; now close running session and remove catalog entry.
    if (scene_ == Scene::MiniGame && active_game_id_ == id) {
        set_scene(Scene::MainRoom);
    }
    if (!games_.remove_by_id(id)) return false;
    ++game_catalog_ver_;
    invalidate_game_menu_cache();
    const uint8_t pages = game_page_count();
    if (game_page_ >= pages) {
        game_page_ = (pages > 0) ? static_cast<uint8_t>(pages - 1u) : 0u;
    }
    return true;
}

bool TamagotchiApp::install_food_mfd(
    const std::string& id,
    const uint8_t* data,
    size_t len,
    bool allow_overwrite,
    bool* out_exists_conflict
) {
    if (out_exists_conflict) *out_exists_conflict = false;
    assets::FoodPack validated{};
    if (!assets::parse_mfd_pack(id, data, len, validated)) {
        return false;
    }
    const bool replacing = (foods_.find_by_id(id) != nullptr);
    if (replacing && !allow_overwrite) {
        if (out_exists_conflict) *out_exists_conflict = true;
        return false;
    }
    if (!replacing && foods_.external_count() >= assets::MAX_EXTERNAL_FOODS) {
        return false;
    }
    const bool backed = platform_.has_pet_store();
    if (!backed && platform_.pet_store_health() != hal::StorageHealth::Unmounted) {
        return false;
    }
    if (backed && !platform_.food_store_write(id.c_str(), data, len, allow_overwrite, out_exists_conflict)) {
        return false;
    }
    const bool ok = backed
        ? foods_.register_backed_entry(validated.meta)
        : foods_.register_mfd(id, data, len, false);
    if (!ok) {
        return false;
    }
    ++food_catalog_ver_;
    invalidate_food_menu_cache();
    if (wifi_portal_on_) {
        synth_.play(audio::SfxId::Happy);
    }
    return true;
}

bool TamagotchiApp::remove_food(const std::string& id) {
    if (!assets::is_strict_food_id(id) || assets::is_reserved_food_id(id)) {
        return false;
    }
    if (!platform_.has_pet_store() && platform_.pet_store_health() != hal::StorageHealth::Unmounted) {
        return false;
    }
    const assets::FoodEntry* entry = foods_.find_by_id(id);
    if (!entry || entry->built_in) {
        return false;
    }
    if (platform_.has_pet_store() && !platform_.food_store_delete(id.c_str())) {
        return false;
    }
    if (!foods_.remove_by_id(id)) {
        return false;
    }
    ++food_catalog_ver_;
    invalidate_food_menu_cache();
    const uint8_t pages = food_page_count();
    if (food_page_ >= pages) {
        food_page_ = pages > 0 ? static_cast<uint8_t>(pages - 1u) : 0u;
    }
    if (wifi_portal_on_) {
        synth_.play(audio::SfxId::Beep);
    }
    return true;
}

void TamagotchiApp::invalidate_food_menu_cache() {
    for (int i = 0; i < 4; ++i) {
        food_menu_cache_valid_[i] = false;
        food_menu_cache_[i] = {};
    }
    food_menu_cache_page_ = 0xFFu;
    food_menu_cache_ver_ = 0xFFFFFFFFu;
}

void TamagotchiApp::sync_food_menu_page_cache() {
    if (food_menu_cache_page_ == food_page_ && food_menu_cache_ver_ == food_catalog_ver_) {
        return;
    }
    for (uint8_t slot = 0; slot < 4u; ++slot) {
        const size_t idx = static_cast<size_t>(food_page_) * 4u + slot;
        const assets::FoodEntry* entry = foods_.at(idx);
        const uint8_t pal_base = render::pal::food_pal_base(slot);
        if (entry && !entry->built_in && foods_.load_pack(entry->id, food_menu_cache_[slot])) {
            food_menu_cache_valid_[slot] = true;
            blitter_.set_sub_palette(
                pal_base,
                food_menu_cache_[slot].palette_rgb565.data(),
                static_cast<uint8_t>(food_menu_cache_[slot].palette_rgb565.size())
            );
        } else {
            food_menu_cache_valid_[slot] = false;
            food_menu_cache_[slot] = {};
            blitter_.clear_sub_palette(pal_base, 16u);
        }
    }
    food_menu_cache_page_ = food_page_;
    food_menu_cache_ver_ = food_catalog_ver_;
}

void TamagotchiApp::set_defer_autosave(bool defer, bool flush_if_dirty) {
    defer_autosave_ = defer;
    if (!defer_autosave_ && flush_if_dirty && dirty_save_) {
        save_now();
    }
}

bool TamagotchiApp::save_now() {
    if (defer_autosave_) {
        dirty_save_ = true;
        return false;
    }
    SaveRecord rec{};
    const uint32_t next_seq = save_seq_ + 1u;
    rec.seq = next_seq;
    rec.theme_id = encode_theme_and_brightness(static_cast<uint8_t>(blitter_.theme()), brightness_);
    rec.muted = encode_volume_to_muted_byte(synth_.volume());
    rec.lifecycle_mode = static_cast<uint8_t>(lifecycle_mode_);
    rec.setup_done = setup_done_ ? 1 : 0;
    rec.tz_offset_min = tz_offset_min_;
    rec.generation = generation_;
    rec.graduated_count = graduated_count_;
    rec.angel_count = angel_count_;
    std::memset(rec.species_id, 0, sizeof(rec.species_id));
    std::strncpy(rec.species_id, desired_species_id_.c_str(), sizeof(rec.species_id) - 1);
    rec.pet = pet_;
    finalize_save_record(rec);

    const uint8_t next_slot = active_save_slot_ ^ 1u;
    if (platform_.storage_write(next_slot, &rec, sizeof(rec))) {
        save_seq_ = next_seq;
        active_save_slot_ = next_slot;
        dirty_save_ = false;
        return true;
    }
    return false;
}

bool TamagotchiApp::export_save_msav(uint8_t* dst, size_t cap, size_t& out_len) const {
    SaveBackupData data{};
    data.theme_id = static_cast<uint8_t>(blitter_.theme());
    data.brightness = brightness_;
    data.volume = synth_.volume();
    data.lifecycle_mode = static_cast<uint8_t>(lifecycle_mode_);
    data.setup_done = setup_done_ ? 1u : 0u;
    data.tz_offset_min = tz_offset_min_;
    data.generation = generation_ ? generation_ : 1u;
    data.graduated_count = graduated_count_;
    data.angel_count = angel_count_;
    std::memset(data.species_id, 0, sizeof(data.species_id));
    std::strncpy(data.species_id, desired_species_id_.c_str(), sizeof(data.species_id) - 1);
    data.pet = pet_;
    const hal::DateTime dt = platform_.now();
    data.exported_at_epoch = static_cast<uint32_t>(dt.epoch_sec & 0xFFFFFFFFULL);
    return encode_save_msav(data, dst, cap, out_len);
}

TamagotchiApp::SaveImportResult TamagotchiApp::import_save_backup(const SaveBackupData& parsed) {
    SaveImportResult res{};
    res.decode_status = MsavDecodeStatus::Ok;
    if (!msav_detail::validate_backup_fields(parsed)) {
        res.status = SaveImportStatus::DecodeError;
        res.decode_status = MsavDecodeStatus::InvalidField;
        return res;
    }

    // 1. Preload target species read-only BEFORE touching NVS or live memory (fallback to built-in "mochi").
    assets::PetPack candidate_pack{};
    size_t candidate_idx = 0;
    bool fallback = false;
    if (!pets_.probe_load_by_id(parsed.species_id, candidate_pack, candidate_idx)) {
        fallback = true;
        if (!pets_.probe_load_by_id("mochi", candidate_pack, candidate_idx)) {
            res.status = SaveImportStatus::StorageError;
            return res;
        }
    }

    // 2. Rebase offline clock cursor to current device UTC and compute sleep state using IMPORTED timezone!
    const hal::DateTime cur_dt = platform_.now();
    PetState candidate_pet = parsed.pet;
    candidate_pet.last_tick_epoch = cur_dt.epoch_sec;
    candidate_pet.pad = 0;
    if (candidate_pet.rng_state == 0u) {
        candidate_pet.rng_state = SAVE_MAGIC;
    }
    if (candidate_pet.growth_stage() != GrowthStage::Egg && !candidate_pet.is_angel()) {
        const int64_t local_sec = static_cast<int64_t>(cur_dt.epoch_sec) +
                                  static_cast<int64_t>(parsed.tz_offset_min) * 60LL;
        int64_t local_hour = (local_sec / 3600LL) % 24LL;
        if (local_hour < 0) local_hour += 24LL;
        candidate_pet.sleeping = (local_hour >= 22 || local_hour < 7) ? 1u : 0u;
    } else {
        candidate_pet.sleeping = 0u;
    }

    // 3. Commit-Before-Mutate: construct complete SaveRecord from candidate & persist to NVS first!
    // Preserve parsed.species_id in NVS even when rendering "mochi" fallback so later reinstall auto-restores.
    SaveRecord rec{};
    const uint32_t next_seq = save_seq_ + 1u;
    rec.seq = next_seq;
    rec.theme_id = encode_theme_and_brightness(parsed.theme_id, parsed.brightness);
    rec.muted = encode_volume_to_muted_byte(parsed.volume);
    rec.lifecycle_mode = parsed.lifecycle_mode;
    rec.setup_done = 1u;
    rec.tz_offset_min = parsed.tz_offset_min;
    rec.generation = parsed.generation;
    rec.graduated_count = parsed.graduated_count;
    rec.angel_count = parsed.angel_count;
    std::memset(rec.species_id, 0, sizeof(rec.species_id));
    std::strncpy(rec.species_id, parsed.species_id, sizeof(rec.species_id) - 1);
    rec.pet = candidate_pet;
    finalize_save_record(rec);

    const uint8_t next_slot = active_save_slot_ ^ 1u;
    if (!platform_.storage_write(next_slot, &rec, sizeof(rec))) {
        res.status = SaveImportStatus::StorageError;
        return res;
    }

    // 4. Persistence succeeded -> publish atomically to live memory & hardware (keep current scene_ intact!).
    save_seq_ = next_seq;
    active_save_slot_ = next_slot;
    dirty_save_ = false;
    pet_ = candidate_pet;
    desired_species_id_ = parsed.species_id;
    lifecycle_mode_ = (parsed.lifecycle_mode == 1u) ? LifecycleMode::Hardcore : LifecycleMode::Cozy;
    setup_done_ = true;
    tz_offset_min_ = parsed.tz_offset_min;
    generation_ = parsed.generation;
    graduated_count_ = parsed.graduated_count;
    angel_count_ = parsed.angel_count;
    brightness_ = parsed.brightness;
    synth_.set_volume(parsed.volume);
    pets_.commit_loaded(candidate_idx, std::move(candidate_pack));
    set_theme(static_cast<render::DisplayTheme>(parsed.theme_id));
    clear_ceremonies();
    grad_phase_ = 0;
    grad_anim_ms_ = 0;
    grad_noticed_ = pet_.can_graduate();
    night_sleep_delay_ms_ = 0;
    action_timer_ms_ = 0;
    time_edit_dirty_ = false;

    platform_.set_audio_volume(synth_.volume_percent());
    platform_.set_display_brightness(brightness_percent());
    platform_.set_tz_offset(tz_offset_min_);

    res.status = SaveImportStatus::Ok;
    res.fallback_species = fallback;
    std::memset(res.species_id, 0, sizeof(res.species_id));
    std::strncpy(res.species_id, pets_.active().id.c_str(), sizeof(res.species_id) - 1);
    std::memset(res.desired_species_id, 0, sizeof(res.desired_species_id));
    std::strncpy(res.desired_species_id, desired_species_id_.c_str(), sizeof(res.desired_species_id) - 1);
    res.generation = generation_;
    res.stage = pet_.stage;
    return res;
}

TamagotchiApp::SaveImportResult TamagotchiApp::import_save_msav(const uint8_t* data, size_t len) {
    SaveBackupData parsed{};
    const MsavDecodeStatus st = decode_save_msav(data, len, parsed);
    if (st != MsavDecodeStatus::Ok) {
        SaveImportResult res{};
        res.status = SaveImportStatus::DecodeError;
        res.decode_status = st;
        return res;
    }
    return import_save_backup(parsed);
}

void TamagotchiApp::tick(uint32_t dt_ms) {
    platform_.begin_frame();
    handle_inputs();

    const hal::DateTime dt = platform_.now();
    const bool is_dnd_night = (dt.hour >= 22 || dt.hour < 7);
    const auto prev_stage = pet_.growth_stage();
    // Freeze minute-tick simulation during the final 3.4s graduation departure walk-off so the pet
    // never poops, falls sick, or falls asleep halfway off the stage.
    const bool departing = (scene_ == Scene::Graduation && grad_phase_ == 1);
    const auto adv = departing
        ? TimeAdvanceResult{}
        : pet_.advance_time(dt.epoch_sec, dt.hour, dt.minute, lifecycle_mode_);
    if (adv.minutes_simulated > 0) {
        dirty_save_ = true;
    }
    if (adv.became_angel) {
        ++angel_count_;
        clear_ceremonies();
        grad_phase_ = 0;
        grad_anim_ms_ = 0;
        if (wifi_portal_on_) {
            platform_.set_wifi_portal(false);
            wifi_portal_on_ = false;
        }
        set_scene(Scene::MainRoom);
        dirty_save_ = true;
        if (!is_dnd_night) {
            idle_screen_ms_ = 0;
            if (!display_on_) {
                display_on_ = true;
                platform_.set_display_power(true);
            }
            synth_.play(audio::SfxId::Alert);
        }
    } else if (adv.evolved && !is_dnd_night) {
        start_evolution_ceremony(prev_stage);
    } else if (pet_.can_graduate() && !grad_noticed_ && !is_dnd_night) {
        // Daytime one-shot notification when Adult hits 120h graduation milestone
        grad_noticed_ = true;
        idle_screen_ms_ = 0;
        if (!display_on_) {
            display_on_ = true;
            platform_.set_display_power(true);
        }
        synth_.play(audio::SfxId::Happy);
    } else if (adv.attention_event && !is_dnd_night) {
        // Daytime smart event auto-wake with 15-min cooldown (never wakes during 22:00~07:00 DND!)
        if (last_alert_epoch_ == 0 || dt.epoch_sec >= last_alert_epoch_ + ALERT_COOLDOWN_SEC) {
            last_alert_epoch_ = dt.epoch_sec;
            idle_screen_ms_ = 0;
            if (!display_on_) {
                display_on_ = true;
                platform_.set_display_power(true);
            }
            synth_.play(audio::SfxId::Alert);
        }
    }

    // Scene state-consistency guards: exit menus/games/waiting-farewell cleanly if pet fell asleep,
    // became sick (lost graduation eligibility), or changed lifecycle stage in the background.
    if (scene_ == Scene::Graduation && grad_phase_ == 0 && (!pet_.can_graduate() || pet_.sleeping)) {
        set_scene(Scene::MainRoom);
    } else if ((scene_ == Scene::FoodMenu || scene_ == Scene::GameMenu || scene_ == Scene::MiniGame) &&
               (pet_.sleeping || pet_.is_angel() || pet_.growth_stage() == GrowthStage::Egg)) {
        set_scene(Scene::MainRoom);
    }

    // AMOLED 45s auto-sleep protection runs BEFORE update_animation() so a MiniGame cannot settle
    // rewards/penalties on the exact expiry frame! (Keep screen awake during SoftAP or Graduation walk-off.)
    if (!wifi_portal_on_ && !(scene_ == Scene::Graduation && grad_phase_ == 1)) {
        idle_screen_ms_ += dt_ms;
        if (display_on_ && idle_screen_ms_ >= SCREEN_TIMEOUT_MS) {
            if (scene_ == Scene::MiniGame) {
                set_scene(Scene::MainRoom);
            }
            display_on_ = false;
            platform_.set_display_power(false);
        }
    }

    update_animation(dt_ms);

    // Night bedtime rule (22:00 ~ 07:00): if an already-hatched pet is awake in MainRoom
    // (e.g. freshly hatched at 22:00+ or briefly woken up), auto-sleep after 5 seconds once
    // hatching/eating/cleaning/refusal ceremonies finish.
    const bool busy_ceremony = (evolve_anim_ms_ > 0 || feed_anim_ms_ > 0 || clean_anim_ms_ > 0 || refuse_anim_ms_ > 0 || post_game_guard_ms_ > 0);
    if (is_dnd_night &&
        scene_ == Scene::MainRoom &&
        !busy_ceremony &&
        !pet_.sleeping &&
        pet_.growth_stage() != GrowthStage::Egg &&
        !pet_.is_angel()) {
        night_sleep_delay_ms_ += dt_ms;
        if (night_sleep_delay_ms_ >= NIGHT_AUTO_SLEEP_MS) {
            night_sleep_delay_ms_ = 0;
            pet_.sleeping = 1;
            active_anim_ = PetActionAnim::Sleep;
            action_timer_ms_ = 0;
            dirty_save_ = true;
        }
    } else {
        night_sleep_delay_ms_ = 0;
    }

    // Periodic auto-save (every 60s if dirty, deferred while OTA image is PENDING_VERIFY)
    autosave_ms_ += dt_ms;
    if (dirty_save_ && !defer_autosave_ && autosave_ms_ >= 60000) {
        autosave_ms_ = 0;
        save_now();
    }

    if (display_on_) {
        render_scene();
        if (platform_.supports_band_streaming()) {
            const int bh = std::max(1, platform_.band_rows());
            for (int y = 0; y < viewport_.phys_h; y += bh) {
                const int rows = std::min(bh, viewport_.phys_h - y);
                uint16_t* band = platform_.acquire_band_buffer();
                if (!band) {
                    break;  // Previous DMA transfer still busy; skip cleanly without corrupting buffer
                }
                blitter_.blit_band(canvas_, viewport_, y, rows, band);
                platform_.flush_band(y, rows, band);
            }
        } else {
            uint16_t* fb = platform_.framebuffer();
            if (fb) {
                blitter_.blit(canvas_, fb, viewport_);
                platform_.present_frame(fb, viewport_.phys_w, viewport_.phys_h);
            }
        }
    }

    pump_audio(dt_ms);
}

void TamagotchiApp::invalidate_game_menu_cache() {
    game_menu_cache_page_ = 0xFFu;
    game_menu_cache_ver_ = 0xFFFFFFFFu;
    for (auto& s : game_menu_icon_cache_) {
        s.valid = false;
        s.width = 0;
        s.height = 0;
    }
}

void TamagotchiApp::sync_game_menu_page_cache() {
    if (game_menu_cache_page_ == game_page_ && game_menu_cache_ver_ == game_catalog_ver_) {
        return;
    }
    game_menu_cache_page_ = game_page_;
    game_menu_cache_ver_ = game_catalog_ver_;
    for (uint8_t slot = 0; slot < 4u; ++slot) {
        game_menu_icon_cache_[slot].valid = false;
        game_menu_icon_cache_[slot].width = 0;
        game_menu_icon_cache_[slot].height = 0;
        const size_t idx = static_cast<size_t>(game_page_) * 4u + slot;
        const games::GameEntry* entry = games_.at(idx);
        if (!entry || !entry->is_mgm || entry->faulted) {
            blitter_.clear_sub_palette(render::pal::game_pal_base(slot), 16u);
            continue;
        }
        games::MgmMeta meta{};
        uint16_t pal[games::MGM_MAX_PALETTE]{};
        uint8_t pal_size = 0;
        if (games_.load_mgm_icon(entry->id, meta, pal, pal_size, game_menu_icon_cache_[slot].pixels)) {
            const uint8_t pal_cnt = std::min<uint8_t>(pal_size, 16u);
            blitter_.set_sub_palette(render::pal::game_pal_base(slot), pal, pal_cnt);
            game_menu_icon_cache_[slot].valid = true;
            game_menu_icon_cache_[slot].width = meta.icon_w;
            game_menu_icon_cache_[slot].height = meta.icon_h;
        } else {
            blitter_.clear_sub_palette(render::pal::game_pal_base(slot), 16u);
        }
    }
}

void TamagotchiApp::close_active_game() {
    if (active_game_ || !active_game_id_.empty()) {
        active_game_.reset();
        active_game_id_.clear();
        active_game_elapsed_ms_ = 0;
        active_game_settled_ = false;
        active_game_just_started_ = false;
        pending_game_input_ = {};
        blitter_.clear_sub_palette(render::pal::GAME_PAL_BASE, 128u);
        invalidate_game_menu_cache();
    }
}

void TamagotchiApp::set_scene(Scene next) {
    if (next != Scene::MiniGame && (scene_ == Scene::MiniGame || active_game_ || !active_game_id_.empty())) {
        close_active_game();
    }
    scene_ = next;
    nav_index_ = 0;
    settings_editing_ = false;
}

void TamagotchiApp::act_open_food_menu() {
    if (evolve_anim_ms_ > 0 || pet_.growth_stage() == GrowthStage::Egg || pet_.is_angel() || pet_.sleeping) {
        synth_.play(audio::SfxId::Alert);
        return;
    }
    const uint8_t pages = food_page_count();
    if (food_page_ >= pages) food_page_ = 0;
    set_scene(Scene::FoodMenu);
    synth_.play(audio::SfxId::Beep);
}

void TamagotchiApp::act_feed_food(size_t catalog_idx) {
    const assets::FoodEntry* entry = foods_.at(catalog_idx);
    if (!entry) {
        synth_.play(audio::SfxId::Beep);
        return;
    }
    // Load-Before-Mutate: for external `.mfd` foods, load & verify pixel snapshot BEFORE touching PetState!
    assets::FoodPack custom_pack{};
    if (!entry->built_in) {
        if (!foods_.load_pack(entry->id, custom_pack)) {
            set_scene(Scene::MainRoom);
            synth_.play(audio::SfxId::Alert);
            return;
        }
    }
    const FeedResult res = pet_.feed_item(entry->to_food_item());
    set_scene(Scene::MainRoom);
    if (res == FeedResult::Accepted) {
        if (!entry->built_in) {
            start_custom_feed_ceremony(std::move(custom_pack));
        } else {
            start_feed_ceremony(entry->builtin_id);
        }
        dirty_save_ = true;
    } else if (res == FeedResult::RefusedFull) {
        start_refuse_ceremony();
    } else {
        synth_.play(audio::SfxId::Alert);
    }
}

void TamagotchiApp::act_feed() {
    act_feed_food(0);
}

void TamagotchiApp::act_clean_or_heal() {
    if (evolve_anim_ms_ > 0) {
        synth_.play(audio::SfxId::Alert);
        return;
    }
    if (pet_.sick) {
        pet_.heal();
        clear_ceremonies();
        active_anim_ = PetActionAnim::Happy;
        action_timer_ms_ = 1500;
        synth_.play(audio::SfxId::Clean);
        dirty_save_ = true;
    } else {
        act_clean_poop_only();
    }
}

void TamagotchiApp::act_clean_poop_only() {
    if (evolve_anim_ms_ > 0) {
        synth_.play(audio::SfxId::Alert);
        return;
    }
    const uint8_t poops_before = pet_.poop_count;
    if (pet_.clean()) {
        start_clean_celebration(poops_before);
        dirty_save_ = true;
    } else {
        synth_.play(pet_.sleeping ? audio::SfxId::Alert : audio::SfxId::Beep);
    }
}

void TamagotchiApp::act_open_game_menu() {
    if (evolve_anim_ms_ > 0 || pet_.growth_stage() == GrowthStage::Egg || pet_.is_angel() || pet_.sleeping || pet_.energy < 10) {
        synth_.play(audio::SfxId::Alert);
        return;
    }
    const uint8_t pages = game_page_count();
    if (game_page_ >= pages) game_page_ = 0;
    set_scene(Scene::GameMenu);
    synth_.play(audio::SfxId::Beep);
}

void TamagotchiApp::act_launch_game(size_t catalog_idx) {
    const games::GameEntry* entry = games_.at(catalog_idx);
    if (!entry || !entry->enabled) {
        synth_.play(audio::SfxId::Beep);
        return;
    }
    if (entry->faulted) {
        synth_.play(audio::SfxId::Alert);
        return;
    }
    if (evolve_anim_ms_ > 0 || pet_.growth_stage() == GrowthStage::Egg || pet_.is_angel() || pet_.sleeping || pet_.energy < 10) {
        if (scene_ == Scene::GameMenu) {
            set_scene(Scene::MainRoom);
        }
        synth_.play(audio::SfxId::Alert);
        return;
    }
    const uint32_t seed = static_cast<uint32_t>(platform_.now().epoch_sec ^ anim_ms_ ^ 0x54414D41u);
    std::unique_ptr<games::IMiniGame> inst = games_.create_instance(entry->id, seed ? seed : 0x54414D41u);
    if (!inst) {
        if (scene_ == Scene::GameMenu) {
            set_scene(Scene::MainRoom);
        }
        synth_.play(audio::SfxId::Alert);
        return;
    }
    close_active_game();
    active_game_ = std::move(inst);
    active_game_id_ = entry->id;
    active_game_elapsed_ms_ = 0;
    active_game_settled_ = false;
    active_game_just_started_ = true;
    pending_game_input_ = {};
    auto mono_fn = [](void* ctx) -> uint64_t {
        return static_cast<const hal::Platform*>(ctx)->monotonic_us();
    };
    games::GameHost host{canvas_, blitter_, synth_, pets_.active(), anim_ms_, mono_fn, &platform_};
    const games::GameOutcome init_out = active_game_->init(host);
    if (init_out.status != games::GameStatus::Running) {
        settle_game_outcome(init_out);
        return;
    }
    set_scene(Scene::MiniGame);
    synth_.play(audio::SfxId::Beep);
}

void TamagotchiApp::act_toggle_sleep() {
    if (evolve_anim_ms_ > 0) {
        synth_.play(audio::SfxId::Alert);
        return;
    }
    if (pet_.toggle_sleep()) {
        clear_ceremonies();
        active_anim_ = pet_.sleeping ? PetActionAnim::Sleep : PetActionAnim::Idle;
        action_timer_ms_ = 0;
        synth_.play(audio::SfxId::Beep);
        dirty_save_ = true;
    } else {
        synth_.play(audio::SfxId::Alert);
    }
}

void TamagotchiApp::act_room_interact() {
    if (has_active_ceremony()) {
        return;
    }
    if (pet_.is_angel()) {
        adopt_egg_after_angel();
        return;
    }
    if (pet_.can_graduate() && !pet_.sleeping) {
        begin_graduation_farewell();
        return;
    }
    if (pet_.growth_stage() == GrowthStage::Egg) {
        const auto prev_stage = pet_.growth_stage();
        pet_.on_shake();
        if (pet_.growth_stage() != prev_stage) {
            start_evolution_ceremony(prev_stage);
        } else {
            synth_.play(audio::SfxId::Beep);
        }
        dirty_save_ = true;
    } else if (!pet_.sleeping) {
        pet_.on_shake();
        active_anim_ = PetActionAnim::Happy;
        action_timer_ms_ = 1600;
        synth_.play(audio::SfxId::Happy);
        dirty_save_ = true;
    } else {
        synth_.play(audio::SfxId::Alert);
    }
}

void TamagotchiApp::settle_game_outcome(const games::GameOutcome& outcome) {
    if (active_game_settled_) {
        set_scene(Scene::MainRoom);
        return;
    }
    active_game_settled_ = true;

    if (outcome.status == games::GameStatus::Faulted) {
        games_.mark_faulted(active_game_id_, outcome.fault_reason);
        set_scene(Scene::MainRoom);
        synth_.play(audio::SfxId::Alert);
        return;
    }
    if (outcome.status == games::GameStatus::Aborted) {
        set_scene(Scene::MainRoom);
        synth_.play(audio::SfxId::Beep);
        return;
    }
    if (outcome.status == games::GameStatus::Finished) {
        const bool won = games::is_game_win(outcome.score, outcome.max_score);
        if (outcome.use_legacy_guess_lr_rule) {
            if (won && pet_.play_win()) {
                dirty_save_ = true;
            }
        } else {
            if (pet_.apply_game_reward(outcome.score, outcome.max_score)) {
                dirty_save_ = true;
            }
        }
        set_scene(Scene::MainRoom);
        if (won) {
            active_anim_ = PetActionAnim::Happy;
            action_timer_ms_ = POST_GAME_WIN_GUARD_MS;
            post_game_guard_ms_ = POST_GAME_WIN_GUARD_MS;
            post_game_result_ = 1u;
            synth_.play(audio::SfxId::Happy);
        } else {
            active_anim_ = PetActionAnim::Idle;
            action_timer_ms_ = 0;
            post_game_guard_ms_ = POST_GAME_LOSE_GUARD_MS;
            post_game_result_ = 2u;
            synth_.play(audio::SfxId::Alert);
        }
    }
}

void TamagotchiApp::tick_active_game(uint32_t dt_ms) {
    if (scene_ != Scene::MiniGame) return;
    if (!active_game_) {
        set_scene(Scene::MainRoom);
        return;
    }
    if (active_game_just_started_) {
        active_game_just_started_ = false;
        pending_game_input_ = {};
        return;
    }

    active_game_elapsed_ms_ += dt_ms;
    if (active_game_elapsed_ms_ >= games::MAX_GAME_SESSION_MS) {
        // Hard 120s session cap: exit safely with zero stat mutation
        set_scene(Scene::MainRoom);
        synth_.play(audio::SfxId::Alert);
        return;
    }

    games::GameInput in = pending_game_input_;
    pending_game_input_ = {};
    in.dt_ms = dt_ms;
    in.elapsed_ms = active_game_elapsed_ms_;

    auto mono_fn = [](void* ctx) -> uint64_t {
        return static_cast<const hal::Platform*>(ctx)->monotonic_us();
    };
    games::GameHost host{canvas_, blitter_, synth_, pets_.active(), anim_ms_, mono_fn, &platform_};
    const games::GameOutcome out = active_game_->tick(in, host);
    if (out.status != games::GameStatus::Running) {
        settle_game_outcome(out);
    }
}

void TamagotchiApp::act_graduation_send() {
    if (scene_ != Scene::Graduation || grad_phase_ != 0) return;
    if (!pet_.can_graduate() || pet_.sleeping) {
        set_scene(Scene::MainRoom);
        synth_.play(audio::SfxId::Alert);
        return;
    }
    grad_phase_ = 1;
    grad_anim_ms_ = GRAD_DEPART_MS;
    idle_screen_ms_ = 0;
    synth_.play(audio::SfxId::EvolveFanfare);
}

void TamagotchiApp::handle_nav_button(hal::ButtonId id) {
    if (scene_ == Scene::MainRoom && post_game_guard_ms_ > 0) {
        return;
    }
    nav_active_ = true;

    if (scene_ == Scene::Graduation) {
        if (grad_phase_ == 0) {
            if (id == hal::ButtonId::NavOk) {
                act_graduation_send();
            } else if (id == hal::ButtonId::NavBack || id == hal::ButtonId::NavLeft) {
                set_scene(Scene::MainRoom);
                synth_.play(audio::SfxId::Beep);
            }
        }
        return;
    }

    if (scene_ == Scene::WifiSync) {
        if (id == hal::ButtonId::NavOk || id == hal::ButtonId::NavBack) {
            exit_wifi_portal();
        }
        return;
    }

    if (scene_ == Scene::FoodMenu || scene_ == Scene::GameMenu) {
        constexpr uint8_t item_count = 7u;  // 0..3 = 2x2 grid slots, 4 = <, 5 = BACK, 6 = >
        const bool is_food = (scene_ == Scene::FoodMenu);
        uint8_t& page = is_food ? food_page_ : game_page_;
        const uint8_t pages = is_food ? food_page_count() : game_page_count();
        if (page >= pages) page = 0;

        auto is_nav_slot_valid = [&](uint8_t nav_i) -> bool {
            if (nav_i >= 4u) return true;  // Footer buttons <, BACK, > are always focusable
            const size_t idx = static_cast<size_t>(page) * 4u + nav_i;
            if (is_food) return foods_.at(idx) != nullptr;
            const games::GameEntry* ge = games_.at(idx);
            return ge != nullptr && ge->enabled && !ge->faulted;
        };

        if (nav_index_ >= item_count || !is_nav_slot_valid(nav_index_)) {
            nav_index_ = 0;
            if (!is_nav_slot_valid(nav_index_)) nav_index_ = 5u;
        }

        if (id == hal::ButtonId::NavLeft) {
            for (uint8_t step = 0; step < item_count; ++step) {
                nav_index_ = static_cast<uint8_t>((nav_index_ + item_count - 1u) % item_count);
                if (is_nav_slot_valid(nav_index_)) break;
            }
            synth_.play(audio::SfxId::Beep);
        } else if (id == hal::ButtonId::NavRight) {
            for (uint8_t step = 0; step < item_count; ++step) {
                nav_index_ = static_cast<uint8_t>((nav_index_ + 1u) % item_count);
                if (is_nav_slot_valid(nav_index_)) break;
            }
            synth_.play(audio::SfxId::Beep);
        } else if (id == hal::ButtonId::NavBack) {
            set_scene(Scene::MainRoom);
            synth_.play(audio::SfxId::Beep);
        } else if (id == hal::ButtonId::NavOk) {
            if (nav_index_ < 4u) {
                const size_t idx = static_cast<size_t>(page) * 4u + nav_index_;
                if (is_food) act_feed_food(idx);
                else act_launch_game(idx);
            } else if (nav_index_ == 4u) {
                if (pages > 1u) page = static_cast<uint8_t>((page + pages - 1u) % pages);
                synth_.play(audio::SfxId::Beep);
            } else if (nav_index_ == 5u) {
                set_scene(Scene::MainRoom);
                synth_.play(audio::SfxId::Beep);
            } else if (nav_index_ == 6u) {
                if (pages > 1u) page = static_cast<uint8_t>((page + 1u) % pages);
                synth_.play(audio::SfxId::Beep);
            }
        }
        return;
    }

    if (scene_ == Scene::MiniGame) {
        // Host always arbitrates escape/exit BEFORE dispatching to any game plugin
        if (id == hal::ButtonId::NavBack ||
            (id == hal::ButtonId::NavOk && (!active_game_ || active_game_->handles_nav_ok_exit()))) {
            set_scene(Scene::MainRoom);
            synth_.play(audio::SfxId::Beep);
            return;
        }
        if (id == hal::ButtonId::NavLeft) {
            pending_game_input_.left = true;
        } else if (id == hal::ButtonId::NavRight) {
            pending_game_input_.right = true;
        } else if (id == hal::ButtonId::NavOk) {
            pending_game_input_.ok = true;
        }
        return;
    }

    if (scene_ == Scene::Settings) {
        if (!setup_done_) {
            // First-boot onboarding: 0:HR, 1:MN, 2:TZ, 3:START!
            constexpr uint8_t item_count = 4u;
            if (nav_index_ >= item_count) nav_index_ = 0;

            if (settings_editing_) {
                if (id == hal::ButtonId::NavOk || id == hal::ButtonId::NavBack) {
                    settings_editing_ = false;
                    synth_.play(audio::SfxId::Beep);
                    return;
                }
                const int dir = (id == hal::ButtonId::NavLeft) ? -1 : 1;
                if (nav_index_ == 0) {
                    edit_hour_ = static_cast<uint8_t>((static_cast<int>(edit_hour_) + dir + 24) % 24);
                } else if (nav_index_ == 1) {
                    edit_minute_ = static_cast<uint8_t>((static_cast<int>(edit_minute_) + dir + 60) % 60);
                } else if (nav_index_ == 2) {
                    int next_tz = static_cast<int>(edit_tz_min_) + dir * 60;
                    if (next_tz < -720) next_tz = 840;
                    if (next_tz > 840) next_tz = -720;
                    edit_tz_min_ = static_cast<int16_t>(next_tz);
                }
                synth_.play(audio::SfxId::Beep);
                return;
            }

            if (id == hal::ButtonId::NavLeft) {
                nav_index_ = static_cast<uint8_t>((nav_index_ + item_count - 1u) % item_count);
                synth_.play(audio::SfxId::Beep);
            } else if (id == hal::ButtonId::NavRight) {
                nav_index_ = static_cast<uint8_t>((nav_index_ + 1u) % item_count);
                synth_.play(audio::SfxId::Beep);
            } else if (id == hal::ButtonId::NavOk) {
                if (nav_index_ <= 2u) {
                    settings_editing_ = true;
                    synth_.play(audio::SfxId::Beep);
                } else {
                    complete_setup();
                }
            }
            return;
        }

        // Paged Settings (setup_done_):
        //   Page 0 (SYS):  0:BRT, 1:VOL, 2:WIFI AP>, 3:<, 4:BACK, 5:>
        //   Page 1 (TIME): 0:HR,  1:MN,  2:TZ, 3:SAVE TIME, 4:<, 5:BACK, 6:>
        //   Page 2 (GAME): 0:MODE, 1:<, 2:BACK, 3:>
        if (settings_page_ >= SETTINGS_PAGE_COUNT) settings_page_ = 0;
        const uint8_t content_count = (settings_page_ == 0u) ? 3u : ((settings_page_ == 1u) ? 4u : 1u);
        const uint8_t item_count = static_cast<uint8_t>(content_count + 3u);
        if (nav_index_ >= item_count) nav_index_ = 0;

        auto switch_settings_page = [this](int delta) {
            settings_page_ = static_cast<uint8_t>(
                (static_cast<int>(settings_page_) + delta + SETTINGS_PAGE_COUNT) % SETTINGS_PAGE_COUNT
            );
            settings_editing_ = false;
            nav_index_ = 0;
            if (settings_page_ == 1u && !time_edit_dirty_) {
                const hal::DateTime dt = platform_.now();
                edit_hour_ = dt.hour % 24;
                edit_minute_ = dt.minute % 60;
                edit_tz_min_ = tz_offset_min_;
            }
            synth_.play(audio::SfxId::Beep);
        };

        if (settings_editing_) {
            if (id == hal::ButtonId::NavOk || id == hal::ButtonId::NavBack) {
                settings_editing_ = false;
                synth_.play(audio::SfxId::Beep);
                return;
            }
            const int dir = (id == hal::ButtonId::NavLeft) ? -1 : 1;
            if (settings_page_ == 0u) {
                if (nav_index_ == 0u) {
                    adjust_brightness(dir);
                } else if (nav_index_ == 1u) {
                    adjust_volume(dir);
                }
            } else if (settings_page_ == 1u) {
                if (nav_index_ == 0u) {
                    edit_hour_ = static_cast<uint8_t>((static_cast<int>(edit_hour_) + dir + 24) % 24);
                    time_edit_dirty_ = true;
                    synth_.play(audio::SfxId::Beep);
                } else if (nav_index_ == 1u) {
                    edit_minute_ = static_cast<uint8_t>((static_cast<int>(edit_minute_) + dir + 60) % 60);
                    time_edit_dirty_ = true;
                    synth_.play(audio::SfxId::Beep);
                } else if (nav_index_ == 2u) {
                    int next_tz = static_cast<int>(edit_tz_min_) + dir * 60;
                    if (next_tz < -720) next_tz = 840;
                    if (next_tz > 840) next_tz = -720;
                    edit_tz_min_ = static_cast<int16_t>(next_tz);
                    time_edit_dirty_ = true;
                    synth_.play(audio::SfxId::Beep);
                }
            }
            return;
        }

        if (id == hal::ButtonId::NavLeft) {
            nav_index_ = static_cast<uint8_t>((nav_index_ + item_count - 1u) % item_count);
            synth_.play(audio::SfxId::Beep);
        } else if (id == hal::ButtonId::NavRight) {
            nav_index_ = static_cast<uint8_t>((nav_index_ + 1u) % item_count);
            synth_.play(audio::SfxId::Beep);
        } else if (id == hal::ButtonId::NavBack) {
            time_edit_dirty_ = false;
            set_scene(Scene::MainRoom);
            synth_.play(audio::SfxId::Beep);
        } else if (id == hal::ButtonId::NavOk) {
            if (nav_index_ == content_count) {
                switch_settings_page(-1);
            } else if (nav_index_ == content_count + 1u) {
                time_edit_dirty_ = false;
                set_scene(Scene::MainRoom);
                synth_.play(audio::SfxId::Beep);
            } else if (nav_index_ == content_count + 2u) {
                switch_settings_page(1);
            } else if (settings_page_ == 0u) {
                if (nav_index_ <= 1u) {
                    settings_editing_ = true;
                    synth_.play(audio::SfxId::Beep);
                } else {
                    enter_wifi_portal();
                }
            } else if (settings_page_ == 1u) {
                if (nav_index_ <= 2u) {
                    settings_editing_ = true;
                    synth_.play(audio::SfxId::Beep);
                } else if (time_edit_dirty_) {
                    complete_setup();
                }
            } else if (settings_page_ == 2u) {
                toggle_lifecycle_mode();
            }
        }
        return;
    }

    if (scene_ == Scene::StatsOverlay) {
        // Items: 0:SET>, [prev/next pet if >1], last:BACK (COZY/HARD lives in Settings->GAME; graduation triggers on MainRoom TRIP!)
        enum class StatsItem : uint8_t { Settings, PrevPet, NextPet, Back };
        StatsItem items[4];
        uint8_t count = 0;
        items[count++] = StatsItem::Settings;
        if (pets_.count() > 1) {
            items[count++] = StatsItem::PrevPet;
            items[count++] = StatsItem::NextPet;
        }
        items[count++] = StatsItem::Back;
        if (nav_index_ >= count) nav_index_ = 0;

        if (id == hal::ButtonId::NavLeft) {
            nav_index_ = static_cast<uint8_t>((nav_index_ + count - 1u) % count);
            synth_.play(audio::SfxId::Beep);
        } else if (id == hal::ButtonId::NavRight) {
            nav_index_ = static_cast<uint8_t>((nav_index_ + 1u) % count);
            synth_.play(audio::SfxId::Beep);
        } else if (id == hal::ButtonId::NavBack) {
            set_scene(Scene::MainRoom);
            synth_.play(audio::SfxId::Beep);
        } else if (id == hal::ButtonId::NavOk) {
            switch (items[nav_index_]) {
                case StatsItem::Settings: open_settings(); break;
                case StatsItem::PrevPet:  cycle_pet(-1); break;
                case StatsItem::NextPet:  cycle_pet(1); break;
                case StatsItem::Back:     set_scene(Scene::MainRoom); synth_.play(audio::SfxId::Beep); break;
            }
        }
        return;
    }

    // MainRoom: 0..4=Bottom 5 slots, 5=Room Interact (Egg/Pet/Angel/TRIP!), 6=Stats, [7=CleanPoop when sick+poop]
    const bool extra_poop = (pet_.sick && pet_.poop_count > 0 && !pet_.sleeping);
    const uint8_t count = extra_poop ? 8u : 7u;
    if (nav_index_ >= count) nav_index_ = 0;

    if (id == hal::ButtonId::NavLeft) {
        nav_index_ = static_cast<uint8_t>((nav_index_ + count - 1u) % count);
        synth_.play(audio::SfxId::Beep);
    } else if (id == hal::ButtonId::NavRight) {
        nav_index_ = static_cast<uint8_t>((nav_index_ + 1u) % count);
        synth_.play(audio::SfxId::Beep);
    } else if (id == hal::ButtonId::NavBack) {
        set_scene(Scene::StatsOverlay);
        synth_.play(audio::SfxId::Beep);
    } else if (id == hal::ButtonId::NavOk) {
        switch (nav_index_) {
            case 0: act_open_food_menu(); break;
            case 1: act_clean_or_heal(); break;
            case 2: act_open_game_menu(); break;
            case 3: act_toggle_sleep(); break;
            case 4: cycle_theme(); break;
            case 5: act_room_interact(); break;
            case 6: set_scene(Scene::StatsOverlay); synth_.play(audio::SfxId::Beep); break;
            case 7: act_clean_poop_only(); break;
            default: break;
        }
    }
}

void TamagotchiApp::handle_inputs() {
    hal::TouchEvent te{};
    while (platform_.poll_touch(te)) {
        if (te.kind == hal::TouchKind::Down) {
            idle_screen_ms_ = 0;
            if (!display_on_) {
                display_on_ = true;
                platform_.set_display_power(true);
                return;  // First tap wakes the AMOLED cleanly without accidental click
            }
            int lx = 0, ly = 0;
            if (!viewport_.map_touch(te.x, te.y, lx, ly)) {
                continue;  // Ignore letterbox taps outside the active 80x80 viewport
            }
            nav_active_ = false;
            settings_editing_ = false;
            handle_touch_tap(lx, ly);
        }
    }

    hal::ButtonEvent be{};
    while (platform_.poll_button(be)) {
        if (be.pressed) {
            idle_screen_ms_ = 0;
            if (!display_on_) {
                display_on_ = true;
                platform_.set_display_power(true);
                continue;
            }
            if (be.id == hal::ButtonId::Power) {
                if (!wifi_portal_on_ && !(scene_ == Scene::Graduation && grad_phase_ == 1)) {
                    if (scene_ == Scene::MiniGame) {
                        set_scene(Scene::MainRoom);
                    }
                    display_on_ = false;
                    platform_.set_display_power(false);
                } else {
                    synth_.play(audio::SfxId::Alert);
                }
            } else if (be.id == hal::ButtonId::User) {
                if (scene_ == Scene::MainRoom && post_game_guard_ms_ > 0) {
                    continue;
                }
                cycle_theme();
            } else if (be.id == hal::ButtonId::Boot) {
                if (scene_ == Scene::MainRoom && post_game_guard_ms_ > 0) {
                    continue;
                }
                if (scene_ == Scene::WifiSync) {
                    exit_wifi_portal();
                } else if (scene_ == Scene::Graduation && grad_phase_ == 1) {
                    // Do not interrupt active walk-off departure
                } else if (scene_ == Scene::FoodMenu || scene_ == Scene::GameMenu || scene_ == Scene::MiniGame) {
                    set_scene(Scene::MainRoom);
                    synth_.play(audio::SfxId::Beep);
                } else if (scene_ == Scene::Settings) {
                    if (setup_done_) {
                        time_edit_dirty_ = false;
                        set_scene(Scene::MainRoom);
                        synth_.play(audio::SfxId::Beep);
                    }
                } else {
                    set_scene(scene_ == Scene::StatsOverlay ? Scene::MainRoom : Scene::StatsOverlay);
                    synth_.play(audio::SfxId::Beep);
                }
            } else if (be.id == hal::ButtonId::NavLeft ||
                       be.id == hal::ButtonId::NavRight ||
                       be.id == hal::ButtonId::NavOk ||
                       be.id == hal::ButtonId::NavBack) {
                handle_nav_button(be.id);
            }
        }
    }

    const hal::ImuSample imu = platform_.poll_imu();
    if (imu.step_delta > 0) {
        pet_.add_steps(imu.step_delta);
        dirty_save_ = true;
    }
    if (imu.shook) {
        idle_screen_ms_ = 0;
        if (!display_on_) {
            display_on_ = true;
            platform_.set_display_power(true);
        }
        // Only shake-hatch / shake-pet in MainRoom when no ceremony is playing
        if (scene_ == Scene::MainRoom && !has_active_ceremony()) {
            const auto prev_stage = pet_.growth_stage();
            if (pet_.on_shake()) {
                if (pet_.growth_stage() != prev_stage) {
                    start_evolution_ceremony(prev_stage);
                } else {
                    active_anim_ = PetActionAnim::Happy;
                    action_timer_ms_ = 1600;
                    synth_.play(audio::SfxId::Happy);
                }
                dirty_save_ = true;
            }
        }
    }
}

void TamagotchiApp::handle_touch_tap(int lx, int ly) {
    if (scene_ == Scene::Graduation) {
        if (grad_phase_ == 0) {
            if (ly >= TOP_BAR_H && ly < BOTTOM_BAR_Y) {
                act_graduation_send();
            } else if (ly >= BOTTOM_BAR_Y) {
                set_scene(Scene::MainRoom);
                synth_.play(audio::SfxId::Beep);
            }
        }
        return;
    }

    if (scene_ == Scene::WifiSync) {
        // Bottom button exits SoftAP & shuts down Wi-Fi to save battery
        if (ly >= 60) {
            exit_wifi_portal();
        }
        return;
    }

    if (scene_ == Scene::Settings) {
        if (!setup_done_) {
            // First-boot onboarding: spacious HR / MN (+/-1) / TZ rows + dedicated START! bottom button
            if (lx >= 4 && lx <= 75) {
                if (ly >= 22 && ly <= 32) {
                    edit_hour_ = static_cast<uint8_t>((edit_hour_ + (lx < 40 ? 23 : 1)) % 24);
                    synth_.play(audio::SfxId::Beep);
                    return;
                }
                if (ly >= 35 && ly <= 45) {
                    edit_minute_ = static_cast<uint8_t>((edit_minute_ + (lx < 40 ? 59 : 1)) % 60);
                    synth_.play(audio::SfxId::Beep);
                    return;
                }
                if (ly >= 48 && ly <= 58) {
                    int next_tz = static_cast<int>(edit_tz_min_) + (lx < 40 ? -60 : 60);
                    if (next_tz < -720) next_tz = 840;
                    if (next_tz > 840) next_tz = -720;
                    edit_tz_min_ = static_cast<int16_t>(next_tz);
                    synth_.play(audio::SfxId::Beep);
                    return;
                }
            }
            if (ly >= 66 && lx >= 12 && lx <= 67) {
                complete_setup();
            }
            return;
        }

        // Top bar tap -> safely exit back to MainRoom (same as FoodMenu/GameMenu)
        if (ly < TOP_BAR_H) {
            time_edit_dirty_ = false;
            set_scene(Scene::MainRoom);
            synth_.play(audio::SfxId::Beep);
            return;
        }

        // Bottom chrome bar: [<] (x=4..21), [BACK] (x=25..54), [>] (x=58..75), y=67..77 (gaps are dead zones)
        if (ly >= 67 && ly <= 77) {
            if (lx >= 4 && lx <= 21) {
                settings_page_ = static_cast<uint8_t>((settings_page_ + SETTINGS_PAGE_COUNT - 1u) % SETTINGS_PAGE_COUNT);
                nav_index_ = 0;
                settings_editing_ = false;
                if (settings_page_ == 1u && !time_edit_dirty_) {
                    const hal::DateTime dt = platform_.now();
                    edit_hour_ = dt.hour % 24;
                    edit_minute_ = dt.minute % 60;
                    edit_tz_min_ = tz_offset_min_;
                }
                synth_.play(audio::SfxId::Beep);
            } else if (lx >= 58 && lx <= 75) {
                settings_page_ = static_cast<uint8_t>((settings_page_ + 1u) % SETTINGS_PAGE_COUNT);
                nav_index_ = 0;
                settings_editing_ = false;
                if (settings_page_ == 1u && !time_edit_dirty_) {
                    const hal::DateTime dt = platform_.now();
                    edit_hour_ = dt.hour % 24;
                    edit_minute_ = dt.minute % 60;
                    edit_tz_min_ = tz_offset_min_;
                }
                synth_.play(audio::SfxId::Beep);
            } else if (lx >= 25 && lx <= 54) {
                time_edit_dirty_ = false;
                set_scene(Scene::MainRoom);
                synth_.play(audio::SfxId::Beep);
            }
            return;
        }

        if (settings_page_ == 0u) {
            // Page 1 (SYS): Row 0 = BRT (y=22..33), Row 1 = VOL (y=36..47), Row 2 = WIFI AP> (y=50..61)
            if (lx >= 4 && lx <= 75) {
                if (ly >= 22 && ly <= 33) {
                    adjust_brightness(lx < 40 ? -1 : 1);
                } else if (ly >= 36 && ly <= 47) {
                    adjust_volume(lx < 40 ? -1 : 1);
                } else if (ly >= 50 && ly <= 61) {
                    enter_wifi_portal();
                }
            }
            return;
        }

        if (settings_page_ == 1u) {
            // Page 2 (TIME): HR (y=22..31), MN +/-1 (y=33..42), TZ (y=44..53), SAVE TIME (y=55..64)
            if (lx >= 4 && lx <= 75) {
                if (ly >= 22 && ly <= 31) {
                    edit_hour_ = static_cast<uint8_t>((edit_hour_ + (lx < 40 ? 23 : 1)) % 24);
                    time_edit_dirty_ = true;
                    synth_.play(audio::SfxId::Beep);
                    return;
                }
                if (ly >= 33 && ly <= 42) {
                    edit_minute_ = static_cast<uint8_t>((edit_minute_ + (lx < 40 ? 59 : 1)) % 60);
                    time_edit_dirty_ = true;
                    synth_.play(audio::SfxId::Beep);
                    return;
                }
                if (ly >= 44 && ly <= 53) {
                    int next_tz = static_cast<int>(edit_tz_min_) + (lx < 40 ? -60 : 60);
                    if (next_tz < -720) next_tz = 840;
                    if (next_tz > 840) next_tz = -720;
                    edit_tz_min_ = static_cast<int16_t>(next_tz);
                    time_edit_dirty_ = true;
                    synth_.play(audio::SfxId::Beep);
                    return;
                }
            }
            if (ly >= 55 && ly <= 64 && lx >= 10 && lx <= 69) {
                if (time_edit_dirty_) {
                    complete_setup();
                }
            }
            return;
        }

        if (settings_page_ == 2u) {
            // Page 3 (GAME): Row 0 = COZY/HARD mode toggle (y=23..35)
            if (lx >= 4 && lx <= 75 && ly >= 23 && ly <= 35) {
                toggle_lifecycle_mode();
            }
            return;
        }
        return;
    }

    if (scene_ == Scene::StatsOverlay) {
        // Tap top clock bar again from StatsOverlay -> open manual Settings!
        if (ly < TOP_BAR_H) {
            open_settings();
            return;
        }
        // Row y=47..55: Left is read-only generation/age info; right is always SET>
        if (ly >= 47 && ly <= 55 && lx >= 44) {
            open_settings();
            return;
        }
        // Bottom strip y=56..65 acts as on-device multi-pet switcher (< PET 1/N >)
        if (ly >= 56 && ly < BOTTOM_BAR_Y && pets_.count() > 1) {
            cycle_pet(lx < render::LOGICAL_W / 2 ? -1 : 1);
            return;
        }
        set_scene(Scene::MainRoom);
        synth_.play(audio::SfxId::Beep);
        return;
    }

    if (scene_ == Scene::FoodMenu || scene_ == Scene::GameMenu) {
        const bool is_food = (scene_ == Scene::FoodMenu);
        uint8_t& page = is_food ? food_page_ : game_page_;
        const uint8_t pages = is_food ? food_page_count() : game_page_count();

        if (ly < TOP_BAR_H) {
            set_scene(Scene::MainRoom);
            synth_.play(audio::SfxId::Beep);
            return;
        }
        if (ly >= 65) {
            if (lx < 23) {
                if (pages > 1u) page = static_cast<uint8_t>((page + pages - 1u) % pages);
                synth_.play(audio::SfxId::Beep);
            } else if (lx > 56) {
                if (pages > 1u) page = static_cast<uint8_t>((page + 1u) % pages);
                synth_.play(audio::SfxId::Beep);
            } else {
                set_scene(Scene::MainRoom);
                synth_.play(audio::SfxId::Beep);
            }
            return;
        }
        if (ly >= 22 && ly <= 63) {
            const size_t col = (lx >= 40) ? 1u : 0u;
            const size_t row = (ly >= 43) ? 1u : 0u;
            const size_t idx = static_cast<size_t>(page) * 4u + row * 2u + col;
            if (is_food) act_feed_food(idx);
            else act_launch_game(idx);
        }
        return;
    }

    if (scene_ == Scene::MiniGame) {
        // Host ALWAYS reserves top HUD bar (y = 0..11) for guaranteed player exit
        if (ly < TOP_BAR_H) {
            set_scene(Scene::MainRoom);
            synth_.play(audio::SfxId::Beep);
            return;
        }
        pending_game_input_.touch_down = true;
        pending_game_input_.touch_x = static_cast<int16_t>(lx);
        pending_game_input_.touch_y = static_cast<int16_t>(ly);
        return;
    }

    // MainRoom: Ignore accidental taps during post-minigame celebration / reaction guard
    if (post_game_guard_ms_ > 0) {
        return;
    }

    // MainRoom: Top bar tap -> Stats overlay
    if (ly < TOP_BAR_H) {
        set_scene(Scene::StatsOverlay);
        synth_.play(audio::SfxId::Beep);
        return;
    }

    // MainRoom: Bottom 5 touch slots (each 16 logical pixels wide)
    if (ly >= BOTTOM_BAR_Y) {
        const int slot = lx / 16;
        switch (slot) {
            case 0: act_open_food_menu(); break;
            case 1: act_clean_or_heal(); break;
            case 2: act_open_game_menu(); break;
            case 3: act_toggle_sleep(); break;
            case 4: cycle_theme(); break;
            default: break;
        }
        return;
    }

    // Center room tap: Angel -> adopt next-gen Egg; TRIP! banner -> Graduation farewell; direct poop tap -> pure clean; Egg -> hatch; Pet -> pet!
    if (pet_.is_angel()) {
        adopt_egg_after_angel();
        return;
    }
    if (evolve_anim_ms_ > 0) {
        return;
    }
    if (pet_.can_graduate() && !pet_.sleeping && !has_active_ceremony() && ly >= TOP_BAR_H && ly <= 23) {
        begin_graduation_farewell();
        return;
    }
    if (pet_.poop_count > 0 && lx >= 58 && ly >= 20 && ly < BOTTOM_BAR_Y) {
        act_clean_poop_only();
        return;
    }
    if (pet_.growth_stage() == GrowthStage::Egg) {
        const auto prev_stage = pet_.growth_stage();
        pet_.on_shake();
        if (pet_.growth_stage() != prev_stage) {
            start_evolution_ceremony(prev_stage);
        } else {
            synth_.play(audio::SfxId::Beep);
        }
        dirty_save_ = true;
    } else if (!pet_.sleeping && !has_active_ceremony()) {
        pet_.on_shake();
        active_anim_ = PetActionAnim::Happy;
        action_timer_ms_ = 1600;
        synth_.play(audio::SfxId::Happy);
        dirty_save_ = true;
    }
}

void TamagotchiApp::clear_ceremonies() {
    feed_anim_ms_ = 0;
    feed_sound_step_ = 0;
    feeding_is_custom_ = false;
    refuse_anim_ms_ = 0;
    post_game_guard_ms_ = 0;
    post_game_result_ = 0;
    clean_anim_ms_ = 0;
    clean_wiped_poops_ = 0;
    clean_cheer_triggered_ = false;
    evolve_anim_ms_ = 0;
    evolve_phase_triggered_ = 0;
}

void TamagotchiApp::start_feed_ceremony(FoodId food_id) {
    feeding_is_custom_ = false;
    feeding_food_id_ = food_id;
    refuse_anim_ms_ = 0;
    clean_anim_ms_ = 0;
    clean_wiped_poops_ = 0;
    clean_cheer_triggered_ = false;
    feed_anim_ms_ = FEED_TOTAL_MS;
    feed_sound_step_ = 0;
    active_anim_ = PetActionAnim::Eat;
    action_timer_ms_ = FEED_TOTAL_MS;
    synth_.play(audio::SfxId::Beep);
}

void TamagotchiApp::start_custom_feed_ceremony(assets::FoodPack&& pack) {
    feeding_is_custom_ = true;
    feeding_custom_pack_ = std::move(pack);
    food_menu_cache_page_ = 0xFFu;  // Slot 0 sub-palette (64..79) is reused by feeding; refresh on next FoodMenu!
    blitter_.set_sub_palette(
        render::pal::food_pal_base(0),
        feeding_custom_pack_.palette_rgb565.data(),
        static_cast<uint8_t>(feeding_custom_pack_.palette_rgb565.size())
    );
    refuse_anim_ms_ = 0;
    clean_anim_ms_ = 0;
    clean_wiped_poops_ = 0;
    clean_cheer_triggered_ = false;
    feed_anim_ms_ = FEED_TOTAL_MS;
    feed_sound_step_ = 0;
    active_anim_ = PetActionAnim::Eat;
    action_timer_ms_ = FEED_TOTAL_MS;
    synth_.play(audio::SfxId::Beep);
}

void TamagotchiApp::start_refuse_ceremony() {
    feed_anim_ms_ = 0;
    feed_sound_step_ = 0;
    clean_anim_ms_ = 0;
    clean_wiped_poops_ = 0;
    clean_cheer_triggered_ = false;
    refuse_anim_ms_ = REFUSE_TOTAL_MS;
    active_anim_ = PetActionAnim::Refuse;
    action_timer_ms_ = REFUSE_TOTAL_MS;
    synth_.play(audio::SfxId::Refuse);
}

void TamagotchiApp::start_clean_celebration(uint8_t wiped_poops) {
    feed_anim_ms_ = 0;
    feed_sound_step_ = 0;
    refuse_anim_ms_ = 0;
    clean_wiped_poops_ = wiped_poops;
    clean_anim_ms_ = CLEAN_TOTAL_MS;
    clean_cheer_triggered_ = false;
    active_anim_ = PetActionAnim::Idle;
    action_timer_ms_ = CLEAN_TOTAL_MS;
    // Phase 1: gentle water-flush sound ONLY; cheer melody fires AFTER flush completes!
    synth_.play(audio::SfxId::Flush);
}

void TamagotchiApp::start_evolution_ceremony(GrowthStage prev_stage) {
    feed_anim_ms_ = 0;
    feed_sound_step_ = 0;
    refuse_anim_ms_ = 0;
    clean_anim_ms_ = 0;
    clean_wiped_poops_ = 0;
    clean_cheer_triggered_ = false;
    evolve_prev_stage_ = prev_stage;
    evolve_anim_ms_ = EVOLVE_TOTAL_MS;
    evolve_phase_triggered_ = 1;
    if (wifi_portal_on_) {
        platform_.set_wifi_portal(false);
        wifi_portal_on_ = false;
    }
    set_scene(Scene::MainRoom);
    idle_screen_ms_ = 0;
    if (!display_on_) {
        display_on_ = true;
        platform_.set_display_power(true);
    }
    // Phase 1: Classic "Di - Di - Di" 3 short alert beeps!
    synth_.play(audio::SfxId::EvolveAlert);
}

void TamagotchiApp::update_animation(uint32_t dt_ms) {
    anim_ms_ += dt_ms;
    if (action_timer_ms_ > 0) {
        action_timer_ms_ = (action_timer_ms_ > dt_ms) ? (action_timer_ms_ - dt_ms) : 0;
        if (action_timer_ms_ == 0) {
            active_anim_ = PetActionAnim::Idle;
        }
    }
    if (refuse_anim_ms_ > 0) {
        refuse_anim_ms_ = (refuse_anim_ms_ > dt_ms) ? (refuse_anim_ms_ - dt_ms) : 0;
    }
    if (post_game_guard_ms_ > 0) {
        post_game_guard_ms_ = (post_game_guard_ms_ > dt_ms) ? (post_game_guard_ms_ - dt_ms) : 0;
        if (post_game_guard_ms_ == 0) {
            post_game_result_ = 0;
        }
    }
    if (feed_anim_ms_ > 0) {
        feed_anim_ms_ = (feed_anim_ms_ > dt_ms) ? (feed_anim_ms_ - dt_ms) : 0;
        const uint32_t elapsed = FEED_TOTAL_MS - feed_anim_ms_;
        for (uint8_t bite = 0; bite < 3; ++bite) {
            const uint32_t chomp_t = FEED_DROP_MS + bite * FEED_BITE_PERIOD + 260u;
            if (feed_sound_step_ <= bite && elapsed >= chomp_t) {
                feed_sound_step_ = static_cast<uint8_t>(bite + 1u);
                synth_.play(audio::SfxId::Feed);
            }
        }
        if (feed_sound_step_ < 4 && elapsed >= FEED_BITES_END_MS) {
            feed_sound_step_ = 4;
            active_anim_ = PetActionAnim::Happy;
            synth_.play(audio::SfxId::Happy);
        }
        if (feed_anim_ms_ == 0) {
            feed_sound_step_ = 0;
        }
    }
    if (clean_anim_ms_ > 0) {
        clean_anim_ms_ = (clean_anim_ms_ > dt_ms) ? (clean_anim_ms_ - dt_ms) : 0;
        const uint32_t elapsed = CLEAN_TOTAL_MS - clean_anim_ms_;
        // Trigger joyful 3-jump celebration music RIGHT AFTER the flush wave completes!
        if (!clean_cheer_triggered_ && elapsed >= CLEAN_CHEER_START) {
            clean_cheer_triggered_ = true;
            active_anim_ = PetActionAnim::Happy;
            synth_.play(audio::SfxId::CleanCheer);
        }
        if (clean_anim_ms_ == 0) {
            clean_wiped_poops_ = 0;
            clean_cheer_triggered_ = false;
        }
    }
    if (wifi_rx_flash_ms_ > 0) {
        wifi_rx_flash_ms_ = (wifi_rx_flash_ms_ > dt_ms) ? (wifi_rx_flash_ms_ - dt_ms) : 0;
    }
    if (evolve_anim_ms_ > 0) {
        evolve_anim_ms_ = (evolve_anim_ms_ > dt_ms) ? (evolve_anim_ms_ - dt_ms) : 0;
        const uint32_t elapsed = EVOLVE_TOTAL_MS - evolve_anim_ms_;
        if (evolve_phase_triggered_ < 2 && elapsed >= EVOLVE_ALERT_MS) {
            evolve_phase_triggered_ = 2;
            synth_.play(audio::SfxId::EvolveMorph);
        } else if (evolve_phase_triggered_ < 3 && elapsed >= EVOLVE_MORPH_MS) {
            evolve_phase_triggered_ = 3;
            active_anim_ = PetActionAnim::Happy;
            action_timer_ms_ = EVOLVE_TOTAL_MS - EVOLVE_MORPH_MS;
            synth_.play(audio::SfxId::EvolveFanfare);
        }
        if (evolve_anim_ms_ == 0) {
            evolve_phase_triggered_ = 0;
        }
    }

    if (scene_ == Scene::Graduation && grad_phase_ == 1 && grad_anim_ms_ > 0) {
        grad_anim_ms_ = (grad_anim_ms_ > dt_ms) ? (grad_anim_ms_ - dt_ms) : 0;
        if (grad_anim_ms_ == 0) {
            if (!graduate_to_new_egg()) {
                // Pet lost graduation eligibility mid-walkoff (e.g. became sick);
                // cleanly return to MainRoom so player is never stuck in Graduation.
                grad_phase_ = 0;
                set_scene(Scene::MainRoom);
                synth_.play(audio::SfxId::Alert);
            }
        }
    }

    if (scene_ == Scene::MiniGame && display_on_) {
        tick_active_game(dt_ms);
    }

    // Gentle wandering when awake, idle, and not in a ceremony
    if (!pet_.sleeping && active_anim_ == PetActionAnim::Idle &&
        refuse_anim_ms_ == 0 && post_game_guard_ms_ == 0 && feed_anim_ms_ == 0 && clean_anim_ms_ == 0 && evolve_anim_ms_ == 0 && scene_ == Scene::MainRoom) {
        wander_ms_ += dt_ms;
        if (wander_ms_ >= 450) {
            wander_ms_ = 0;
            pet_x_ += pet_dir_ * 2;
            if (pet_x_ <= 10) {
                pet_x_ = 10;
                pet_dir_ = 1;
            } else if (pet_x_ >= 26) {
                pet_x_ = 26;
                pet_dir_ = -1;
            }
            pet_flip_ = (pet_dir_ < 0);
        }
    }
}

void TamagotchiApp::render_scene() {
    canvas_.clear(render::pal::BG);
    if (scene_ != Scene::MiniGame) {
        draw_hud_top();
    }

    switch (scene_) {
        case Scene::MainRoom: {
            const uint8_t main_count = (pet_.sick && pet_.poop_count > 0 && !pet_.sleeping) ? 8u : 7u;
            if (nav_index_ >= main_count) nav_index_ = 0;
            draw_main_room();
            // 3-button focus cursor for Room/Egg/Angel (5), Stats (6), and Poop column (7)
            // Drawn after draw_main_room() so Egg & Angel states never skip focus visibility.
            if (nav_active_ && evolve_anim_ms_ == 0) {
                if (nav_index_ == 5) {
                    canvas_.draw_rect(14, 24, 46, 36, render::pal::ACCENT_GOLD);
                } else if (nav_index_ == 6) {
                    canvas_.draw_rect(2, 1, 32, 10, render::pal::ACCENT_GOLD);
                } else if (nav_index_ == 7) {
                    canvas_.draw_rect(65, 24, 12, 36, render::pal::ACCENT_GOLD);
                }
            }
            break;
        }
        case Scene::StatsOverlay: draw_stats_overlay(); break;
        case Scene::MiniGame:
            draw_minigame();
            // Enforce host top-bar sovereignty (y = 0..11): wipe & redraw HUD over any plugin pixels
            canvas_.fill_rect(0, 0, render::LOGICAL_W, TOP_BAR_H, render::pal::BG);
            draw_hud_top();
            break;
        case Scene::Settings:     draw_settings(); break;
        case Scene::WifiSync:     draw_wifi_sync(); break;
        case Scene::Graduation:   draw_graduation(); break;
        case Scene::FoodMenu:     draw_food_menu(); break;
        case Scene::GameMenu:     draw_game_menu(); break;
    }

    const bool draw_bottom =
        scene_ != Scene::FoodMenu && scene_ != Scene::GameMenu &&
        scene_ != Scene::Settings && scene_ != Scene::WifiSync &&
        (scene_ != Scene::MiniGame || (active_game_ && active_game_->uses_bottom_hud_bar()));
    if (draw_bottom) {
        draw_hud_bottom();
    }
}

void TamagotchiApp::draw_hud_top() {
    const hal::DateTime dt = platform_.now();
    const hal::PowerStatus pwr = platform_.power_status();

    char clock_str[8];
    std::snprintf(clock_str, sizeof(clock_str), "%02u:%02u", dt.hour % 24, dt.minute % 60);
    canvas_.draw_text(4, 3, clock_str, render::pal::ACCENT_CYAN);

    // Mini battery icon
    const int bx = 35;
    canvas_.draw_rect(bx, 3, 11, 7, render::pal::UI_FG);
    canvas_.fill_rect(bx + 11, 5, 1, 3, render::pal::UI_FG);
    const int bars = (pwr.battery_percent + 12) / 15;  // 0..7 px fill
    if (bars > 0) {
        uint8_t col = pwr.charging ? render::pal::ACCENT_MINT
                    : (pwr.battery_percent < 20 ? render::pal::ACCENT_RED : render::pal::ACCENT_GOLD);
        canvas_.fill_rect(bx + 2, 5, (bars > 7 ? 7 : bars), 3, col);
    }

    // 4 Mood hearts on top right (symmetrical 4-dot right margin for 2.16" corner clearance)
    const uint8_t hearts = pet_.mood_hearts();
    for (int i = 0; i < 4; ++i) {
        const uint8_t col = (i < hearts) ? render::pal::ACCENT_PINK : render::pal::UI_DIM;
        canvas_.draw_icon_1bit(49 + i * 7, 3, kIconHeart, 7, 6, col);
    }

    // Dotted separator line
    canvas_.draw_hline(4, 12, render::LOGICAL_W - 8, render::pal::UI_DIM, 2);
}

void TamagotchiApp::draw_egg_sprite(int wobble) {
    constexpr int floor_y = 61;
    const int ex = 32 + wobble;
    const int ey = floor_y - 20;
    canvas_.fill_rect(ex + 4, ey + 0, 8, 2, render::pal::UI_FG);
    canvas_.fill_rect(ex + 2, ey + 2, 12, 3, render::pal::UI_FG);
    canvas_.fill_rect(ex + 1, ey + 5, 14, 9, render::pal::UI_FG);
    canvas_.fill_rect(ex + 2, ey + 14, 12, 3, render::pal::UI_FG);
    canvas_.fill_rect(ex + 4, ey + 17, 8, 1, render::pal::UI_FG);
    canvas_.fill_rect(ex + 4, ey + 6, 3, 3, render::pal::ACCENT_MINT);
    canvas_.fill_rect(ex + 10, ey + 10, 3, 3, render::pal::ACCENT_PINK);
    canvas_.fill_rect(ex + 6, ey + 13, 2, 2, render::pal::ACCENT_GOLD);
}

void TamagotchiApp::draw_pet_at_stage(
    GrowthStage st, uint8_t frame_idx, int bob_y, int x_off, bool baby_mouth_open,
    int& b_min_x, int& b_max_x, int& b_min_y, int& b_max_y,
    bool flip_override, bool use_flip_override
) {
    constexpr int floor_y = 61;
    if (st == GrowthStage::Egg) {
        const int wb = ((anim_ms_ / 120) & 1u) ? -1 : 1;
        draw_egg_sprite(wb);
        b_min_x = 32 + wb; b_max_x = 47 + wb; b_min_y = floor_y - 20; b_max_y = floor_y - 2;
        return;
    }

    const bool eff_flip = use_flip_override ? flip_override : pet_flip_;
    const auto& pack = pets_.active();
    const bool has_full_3stage = (pack.frames.size() >= 12);
    const uint8_t stage_frame_idx = has_full_3stage
        ? static_cast<uint8_t>((st == GrowthStage::Baby ? 0u : (st == GrowthStage::Child ? 4u : 8u)) + (frame_idx % 4u))
        : frame_idx;
    const uint8_t* frame_ptr = pack.frame_data(stage_frame_idx);
    const int base_x = pet_x_ + x_off;
    int pet_y = floor_y - static_cast<int>(pack.height) + bob_y;
    b_min_x = base_x; b_max_x = base_x + pack.width - 1;
    b_min_y = pet_y; b_max_y = pet_y + pack.height - 1;

    if (!has_full_3stage && st == GrowthStage::Baby) {
        const int bx = base_x + 9;
        const int by = floor_y - 12 + bob_y;
        draw_baby_blob(bx, by, baby_mouth_open, eff_flip);
        b_min_x = bx; b_max_x = bx + 13; b_min_y = by; b_max_y = by + 11;
    } else if (!has_full_3stage && st == GrowthStage::Child) {
        const int cw = std::max(1, (pack.width * 72) / 100);
        const int ch = std::max(1, (pack.height * 72) / 100);
        const int cx = base_x + (pack.width - cw) / 2;
        const int cy = floor_y - ch + bob_y;
        canvas_.draw_sprite_scaled(cx, cy, frame_ptr, pack.width, pack.height, cw, ch, render::pal::SPRITE_BASE, eff_flip);
        int sx0 = pack.width, sx1 = 0, sy0 = pack.height, sy1 = 0;
        for (int sy = 0; sy < pack.height; ++sy) {
            for (int sx = 0; sx < pack.width; ++sx) {
                if (frame_ptr[sy * pack.width + sx] != 0) {
                    if (sx < sx0) sx0 = sx;
                    if (sx > sx1) sx1 = sx;
                    if (sy < sy0) sy0 = sy;
                    if (sy > sy1) sy1 = sy;
                }
            }
        }
        b_min_x = cx + (sx0 * cw) / pack.width;
        b_max_x = cx + (sx1 * cw) / pack.width;
        b_min_y = cy + (sy0 * ch) / pack.height;
        b_max_y = cy + (sy1 * ch) / pack.height;
    } else {
        canvas_.draw_sprite(base_x, pet_y, frame_ptr, pack.width, pack.height, render::pal::SPRITE_BASE, eff_flip);
        int sx0 = pack.width, sx1 = 0, sy0 = pack.height, sy1 = 0;
        for (int sy = 0; sy < pack.height; ++sy) {
            for (int sx = 0; sx < pack.width; ++sx) {
                if (frame_ptr[sy * pack.width + sx] != 0) {
                    if (sx < sx0) sx0 = sx;
                    if (sx > sx1) sx1 = sx;
                    if (sy < sy0) sy0 = sy;
                    if (sy > sy1) sy1 = sy;
                }
            }
        }
        if (sx0 <= sx1) {
            b_min_x = base_x + sx0;
            b_max_x = base_x + sx1;
            b_min_y = pet_y + sy0;
            b_max_y = pet_y + sy1;
        }
    }
    // Peaceful floating "Z" when sleeping; hide distracting stage star/cross badges while asleep
    if (pet_.sleeping) {
        const int zp = static_cast<int>((anim_ms_ / 650u) % 3u);
        canvas_.draw_text(b_max_x - 2, b_min_y - 7 - zp, "Z", render::pal::ACCENT_CYAN);
    } else {
        draw_stage_accessory(st, b_min_x, b_max_x, b_min_y, b_max_y);
    }
}

void TamagotchiApp::draw_main_room() {
    // Minimal dotted floor line (leaves top/corners open for AMOLED burn-in safety)
    constexpr int floor_y = 61;
    canvas_.draw_hline(6, floor_y, render::LOGICAL_W - 12, render::pal::FLOOR, 2);

    // 3-phase Evolution Ceremony takes over MainRoom for dramatic pacing!
    if (evolve_anim_ms_ > 0) {
        const uint32_t elapsed = EVOLVE_TOTAL_MS - evolve_anim_ms_;
        int b_min_x = 24, b_max_x = 55, b_min_y = 28, b_max_y = 60;

        if (elapsed < EVOLVE_ALERT_MS) {
            // Phase 1: "Di - Di - Di" alert! Old form vibrates with pulsing golden "!"
            const uint32_t beat = elapsed % 360u;
            const bool beep_on = (beat < 130u);
            draw_pet_at_stage(evolve_prev_stage_, 0, beep_on ? -1 : 0, 0, false, b_min_x, b_max_x, b_min_y, b_max_y);
            canvas_.draw_text(10, 15, "EVOLVING..", render::pal::ACCENT_GOLD);
            if (beep_on) {
                canvas_.draw_text(b_max_x + 4, b_min_y - 2, "!", render::pal::ACCENT_GOLD);
                canvas_.draw_icon_1bit(b_min_x - 8, b_min_y, kIconSpark, 5, 5, render::pal::ACCENT_CYAN);
            }
        } else if (elapsed < EVOLVE_MORPH_MS) {
            // Phase 2: Accelerating flash between old form <-> bright star burst <-> new form!
            const uint32_t m_el = elapsed - EVOLVE_ALERT_MS;
            const uint32_t period = (m_el < 900u) ? 180u : 95u;
            const uint32_t step = (m_el / period) % 3u;
            if (step == 0) {
                draw_pet_at_stage(evolve_prev_stage_, 0, 0, 0, false, b_min_x, b_max_x, b_min_y, b_max_y);
            } else if (step == 1) {
                canvas_.fill_rect(31, 33, 18, 18, render::pal::UI_FG);
                canvas_.fill_rect(28, 36, 24, 12, render::pal::ACCENT_GOLD);
                canvas_.fill_rect(34, 30, 12, 24, render::pal::ACCENT_CYAN);
            } else {
                draw_pet_at_stage(pet_.growth_stage(), 1, -2, 0, false, b_min_x, b_max_x, b_min_y, b_max_y);
            }
            const int r = (m_el < 900u) ? 20 : 14;
            const int ph = static_cast<int>((m_el / 120u) & 3u);
            canvas_.draw_icon_1bit(38 - r + ph * 2, 26 + ph, kIconSpark, 5, 5, render::pal::ACCENT_GOLD);
            canvas_.draw_icon_1bit(38 + r - ph * 2, 48 - ph, kIconSpark, 5, 5, render::pal::ACCENT_CYAN);
            canvas_.draw_icon_1bit(38 - r + ph, 48 - ph * 2, kIconSpark, 5, 5, render::pal::ACCENT_PINK);
            canvas_.draw_icon_1bit(38 + r - ph, 26 + ph * 2, kIconSpark, 5, 5, render::pal::ACCENT_MINT);
        } else {
            // Phase 3: Triumphant reveal with new form hopping joyfully + grand fanfare!
            const uint32_t f_el = elapsed - EVOLVE_MORPH_MS;
            const int hop = ((f_el / 240u) & 1u) ? -5 : 0;
            draw_pet_at_stage(pet_.growth_stage(), 1, hop, 0, false, b_min_x, b_max_x, b_min_y, b_max_y);
            const char* label = (pet_.growth_stage() == GrowthStage::Adult) ? "EVO>ADULT!"
                              : (pet_.growth_stage() == GrowthStage::Child) ? "EVO>CHILD!"
                              : "EVO>BABY!";
            canvas_.draw_text(10, 15, label, render::pal::ACCENT_GOLD);
            canvas_.draw_icon_1bit(b_min_x - 9, b_min_y - 2, kIconSpark, 5, 5, render::pal::ACCENT_GOLD);
            canvas_.draw_icon_1bit(b_max_x + 4, b_min_y - 2, kIconSpark, 5, 5, render::pal::ACCENT_CYAN);
        }
        return;
    }

    // Angel memorial visual (Hardcore mode after passing away)
    if (pet_.is_angel()) {
        const int float_y = ((anim_ms_ / 450) & 1u) ? -2 : 0;
        const int cx = 40;
        const int cy = 34 + float_y;
        canvas_.draw_hline(cx - 5, cy - 10, 11, render::pal::ACCENT_GOLD);
        canvas_.draw_hline(cx - 4, cy - 9, 9, render::pal::ACCENT_GOLD);
        canvas_.fill_rect(cx - 12, cy - 3, 5, 3, render::pal::ACCENT_CYAN);
        canvas_.fill_rect(cx - 10, cy, 4, 2, render::pal::ACCENT_CYAN);
        canvas_.fill_rect(cx + 8, cy - 3, 5, 3, render::pal::ACCENT_CYAN);
        canvas_.fill_rect(cx + 7, cy, 4, 2, render::pal::ACCENT_CYAN);
        canvas_.fill_rect(cx - 5, cy - 5, 11, 10, render::pal::UI_FG);
        canvas_.fill_rect(cx - 4, cy - 6, 9, 12, render::pal::UI_FG);
        canvas_.set_pixel(cx - 2, cy - 1, render::pal::BG);
        canvas_.set_pixel(cx + 2, cy - 1, render::pal::BG);
        canvas_.draw_text(6, 51, "BYE! TAP EGG", render::pal::ACCENT_GOLD);
        return;
    }

    // Egg stage visual: cute wobbling spotted pixel egg before hatching
    if (pet_.growth_stage() == GrowthStage::Egg) {
        const int wobble = ((anim_ms_ / 350) % 4 == 1) ? -1 : (((anim_ms_ / 350) % 4 == 3) ? 1 : 0);
        draw_egg_sprite(wobble);
        canvas_.draw_text(14, 18, "SHAKE EGG!", render::pal::ACCENT_GOLD);
        return;
    }

    // Choose sprite frame & vertical hop based on pet state
    uint8_t frame_idx = 0;  // IDLE
    int bob_y = 0;
    int lean_x = 0;
    bool baby_mouth_open = false;
    bool triple_jump_peak = false;
    bool feed_happy_finish = false;
    bool use_flip_override = false;
    bool flip_override = pet_flip_;

    if (clean_anim_ms_ > 0) {
        const uint32_t elapsed = CLEAN_TOTAL_MS - clean_anim_ms_;
        if (elapsed < CLEAN_CHEER_START) {
            frame_idx = 0;
            bob_y = 0;
        } else {
            frame_idx = 1;  // HAPPY
            const uint32_t phase = (elapsed - CLEAN_CHEER_START) % 600u;
            if (phase < 90u) {
                bob_y = 1;
            } else if (phase < 300u) {
                bob_y = -6;
                triple_jump_peak = true;
            } else if (phase < 430u) {
                bob_y = -3;
            } else {
                bob_y = 0;
            }
        }
    } else if (refuse_anim_ms_ > 0) {
        // Head-shake refusal: horizontal mirror flip + gentle +/-2px shake on IDLE (0 new .tspr frames!)
        const uint32_t elapsed = REFUSE_TOTAL_MS - refuse_anim_ms_;
        const uint32_t step = elapsed / 160u;
        const bool alt = ((step & 1u) != 0);
        frame_idx = 0;
        bob_y = 0;
        lean_x = alt ? -2 : 2;
        use_flip_override = true;
        flip_override = alt ? !pet_flip_ : pet_flip_;
    } else if (feed_anim_ms_ > 0) {
        const uint32_t elapsed = FEED_TOTAL_MS - feed_anim_ms_;
        const int face_dir = pet_flip_ ? -1 : 1;
        if (elapsed < FEED_DROP_MS) {
            frame_idx = 0;
            bob_y = 0;
        } else if (elapsed < FEED_BITES_END_MS) {
            const uint32_t phase = (elapsed - FEED_DROP_MS) % FEED_BITE_PERIOD;
            if (phase < 260u) {
                frame_idx = 2;  // WIDE OPEN MOUTH ("啊呜!")
                lean_x = face_dir;
                bob_y = -1;
                baby_mouth_open = true;
            } else {
                frame_idx = 0;  // Chomp & chew!
                lean_x = 0;
                bob_y = (phase < 380u) ? 1 : 0;
            }
        } else {
            frame_idx = 1;
            const uint32_t f_el = elapsed - FEED_BITES_END_MS;
            bob_y = (f_el < 320u) ? -4 : 0;
            feed_happy_finish = (f_el < 450u);
        }
    } else if (post_game_guard_ms_ > 0 && post_game_result_ == 2u) {
        // Gentle disappointed head-shake on <60% mini-game loss
        const uint32_t elapsed = POST_GAME_LOSE_GUARD_MS - post_game_guard_ms_;
        const bool alt = (((elapsed / 180u) & 1u) != 0);
        frame_idx = 0;
        bob_y = 0;
        lean_x = alt ? -2 : 2;
        use_flip_override = true;
        flip_override = alt ? !pet_flip_ : pet_flip_;
    } else if (pet_.sleeping) {
        frame_idx = 3;
    } else if (active_anim_ == PetActionAnim::Happy) {
        frame_idx = 1;
        bob_y = ((anim_ms_ / 240) & 1u) ? -4 : 0;
    } else {
        frame_idx = 0;
        bob_y = ((anim_ms_ / 650) & 1u) ? -1 : 0;
    }

    int b_min_x = pet_x_, b_max_x = pet_x_ + 31, b_min_y = 29, b_max_y = 60;
    draw_pet_at_stage(
        pet_.growth_stage(), frame_idx, bob_y, lean_x, baby_mouth_open,
        b_min_x, b_max_x, b_min_y, b_max_y, flip_override, use_flip_override
    );

    if (refuse_anim_ms_ > 0) {
        canvas_.draw_text(26, 15, "FULL!", render::pal::ACCENT_RED);
        const int xx = (b_max_x + 9 < render::LOGICAL_W - 2) ? (b_max_x + 3) : (b_min_x - 8);
        const int xy = std::max(16, b_min_y - 2);
        canvas_.draw_text(xx, xy, "X", render::pal::ACCENT_RED);
    } else if (post_game_guard_ms_ > 0 && post_game_result_ == 1u) {
        canvas_.draw_text(28, 15, "WIN!", render::pal::ACCENT_MINT);
        canvas_.draw_icon_1bit(b_min_x - 8, b_min_y - 2, kIconSpark, 5, 5, render::pal::ACCENT_GOLD);
        canvas_.draw_icon_1bit(b_max_x + 3, b_min_y - 2, kIconHeart, 7, 6, render::pal::ACCENT_PINK);
    } else if (post_game_guard_ms_ > 0 && post_game_result_ == 2u) {
        canvas_.draw_text(28, 15, "TRY!", render::pal::ACCENT_GOLD);
    }

    if (feed_anim_ms_ > 0) {
        const uint32_t elapsed = FEED_TOTAL_MS - feed_anim_ms_;
        const bool custom_ok = feeding_is_custom_ && feeding_custom_pack_.valid();
        const int fw = custom_ok ? static_cast<int>(feeding_custom_pack_.meta.width) : 9;
        const int fh = custom_ok ? static_cast<int>(feeding_custom_pack_.meta.height) : 9;
        int food_x = pet_flip_ ? (b_min_x - fw - 4) : (b_max_x + 4);
        if (food_x < 4) food_x = std::min(b_max_x + 4, render::LOGICAL_W - fw - 4);
        if (food_x > render::LOGICAL_W - fw - 4) food_x = std::max(4, b_min_x - fw - 4);

        if (elapsed < FEED_DROP_MS) {
            const int target_y = floor_y - fh;
            const int food_y = 22 + static_cast<int>((elapsed * static_cast<uint32_t>(std::max(0, target_y - 22))) / FEED_DROP_MS);
            if (custom_ok) {
                draw_custom_food_pack(feeding_custom_pack_, render::pal::food_pal_base(0), food_x, food_y, 3, false, 0);
            } else {
                draw_food_item(feeding_food_id_, food_x, food_y, 3, false, 0);
            }
        } else if (elapsed < FEED_BITES_END_MS) {
            const uint32_t bite_idx = (elapsed - FEED_DROP_MS) / FEED_BITE_PERIOD;
            const uint32_t phase = (elapsed - FEED_DROP_MS) % FEED_BITE_PERIOD;
            const bool chomped = (phase >= 260u);
            const int portions = 3 - static_cast<int>(bite_idx) - (chomped ? 1 : 0);
            const bool show_crumbs = chomped && (phase < 460u);
            const int crumb_t = show_crumbs ? static_cast<int>((phase - 260u) / 50u) : 0;
            if (custom_ok) {
                draw_custom_food_pack(feeding_custom_pack_, render::pal::food_pal_base(0), food_x, floor_y - fh, portions, show_crumbs, crumb_t);
            } else {
                draw_food_item(feeding_food_id_, food_x, floor_y - 9, portions, show_crumbs, crumb_t);
            }
        }
    }

    if (feed_happy_finish) {
        canvas_.draw_icon_1bit(b_min_x - 8, b_min_y - 2, kIconSpark, 5, 5, render::pal::ACCENT_GOLD);
        canvas_.draw_icon_1bit(b_max_x + 3, b_min_y - 2, kIconHeart, 7, 6, render::pal::ACCENT_PINK);
    }

    // Floating ambient sparkles when joyful
    if (!pet_.sleeping && clean_anim_ms_ == 0 && refuse_anim_ms_ == 0 && pet_.mood_hearts() >= 3) {
        const int phase = static_cast<int>((anim_ms_ / 420) % 3);
        canvas_.draw_icon_1bit(b_min_x - 8, b_min_y + 4 - phase, kIconSpark, 5, 5, render::pal::ACCENT_GOLD);
        canvas_.draw_icon_1bit(b_max_x + 4, b_min_y + 8 + phase, kIconSpark, 5, 5, render::pal::ACCENT_CYAN);
    }

    // Poops stacked vertically along right margin (x=67) with gentle synchronized wiggle-dance!
    if (clean_anim_ms_ > 0 && (CLEAN_TOTAL_MS - clean_anim_ms_) < CLEAN_FLUSH_MS) {
        draw_clean_flush_wave();
    } else if (clean_anim_ms_ == 0 && pet_.poop_count > 0) {
        const bool sway = ((anim_ms_ / 550u) & 1u) != 0;
        const uint8_t* poop_bmp = sway ? kIconPoopB : kIconPoopA;
        const int px = 67 + (sway ? 1 : 0);
        const uint8_t count = (pet_.poop_count < 4) ? pet_.poop_count : 4;
        for (uint8_t i = 0; i < count; ++i) {
            const int py = floor_y - 7 - static_cast<int>(i) * 9;
            canvas_.draw_icon_1bit(px, py, poop_bmp, 8, 6, render::pal::POOP_BROWN);
        }
        // Subtle rising stink dots dancing gently above the top poop
        const int top_y = floor_y - 7 - static_cast<int>(count - 1u) * 9;
        canvas_.set_pixel(69 + (sway ? 1 : 0), top_y - 2, render::pal::UI_DIM);
        canvas_.set_pixel(72 - (sway ? 1 : 0), top_y - 3, render::pal::UI_DIM);
    }

    // Pop joyful pink hearts at the peak of each of the 3 clean celebration jumps!
    if (triple_jump_peak) {
        canvas_.draw_icon_1bit(b_min_x - 9, b_min_y - 3, kIconHeart, 7, 6, render::pal::ACCENT_PINK);
        canvas_.draw_icon_1bit(b_max_x + 3, b_min_y - 3, kIconHeart, 7, 6, render::pal::ACCENT_PINK);
    }

    // Sick / attention indicator (top-right, clear of vertical poop stack)
    if (pet_.sick) {
        canvas_.draw_text(68, 15, "!", render::pal::ACCENT_RED);
    } else if (pet_.can_graduate() && !pet_.sleeping && feed_anim_ms_ == 0 && clean_anim_ms_ == 0 && refuse_anim_ms_ == 0 && post_game_guard_ms_ == 0) {
        // Pulsing TRIP! banner so player clearly knows the adult pet is ready to depart
        const bool blink = ((anim_ms_ / 550u) & 1u) != 0;
        canvas_.draw_rect(20, 14, 40, 9, blink ? render::pal::ACCENT_GOLD : render::pal::ACCENT_MINT);
        canvas_.draw_text(25, 15, "TRIP!", blink ? render::pal::ACCENT_GOLD : render::pal::ACCENT_MINT);
    }
}

void TamagotchiApp::draw_clean_flush_wave() {
    // Unhurried 900ms vertical water wave sweeping right -> left wiping vertical poops away
    const uint32_t elapsed = CLEAN_TOTAL_MS - clean_anim_ms_;
    const int wave_x = 76 - static_cast<int>((elapsed * 72u) / CLEAN_FLUSH_MS);

    if (67 < wave_x - 2) {
        const uint8_t count = (clean_wiped_poops_ < 4) ? clean_wiped_poops_ : 4;
        for (uint8_t i = 0; i < count; ++i) {
            const int py = 61 - 7 - static_cast<int>(i) * 9;
            canvas_.draw_icon_1bit(67, py, kIconPoopA, 8, 6, render::pal::POOP_BROWN);
        }
    }

    for (int y = 16; y <= 60; ++y) {
        const int wobble = ((y / 4 + static_cast<int>(elapsed / 75u)) & 1) ? 1 : 0;
        canvas_.fill_rect(wave_x + wobble, y, 2, 1, render::pal::ACCENT_CYAN);
        if ((y % 3) == 0) {
            canvas_.set_pixel(wave_x + 3 + wobble, y, render::pal::UI_FG);
        }
        if ((y % 7) == 0) {
            canvas_.fill_rect(wave_x + 5, y, 2, 2, render::pal::ACCENT_CYAN);
        }
    }
}

void TamagotchiApp::draw_custom_food_pack(
    const assets::FoodPack& pack,
    uint8_t pal_base,
    int x,
    int y,
    int portions_left,
    bool show_crumbs,
    int crumb_t
) {
    if (!pack.valid()) return;
    const int w = static_cast<int>(pack.meta.width);
    const int h = static_cast<int>(pack.meta.height);
    const size_t fc = pack.frames.size();

    if (portions_left > 0) {
        uint8_t frame_idx = 0;
        int clip_w = w;
        if (portions_left >= 3) {
            frame_idx = 0;
            clip_w = w;
        } else if (portions_left == 2) {
            if (fc == 1u) {
                frame_idx = 0;
                clip_w = std::max(1, (w * 2 + 2) / 3);
            } else {
                frame_idx = 1;
                clip_w = w;
            }
        } else {
            if (fc == 1u) {
                frame_idx = 0;
                clip_w = std::max(1, (w + 2) / 3);
            } else if (fc == 2u) {
                frame_idx = 1;
                clip_w = std::max(1, (w + 1) / 2);
            } else {
                frame_idx = 2;
                clip_w = w;
            }
        }
        canvas_.draw_sprite_clipped_w(x, y, pack.frame_data(frame_idx), w, h, clip_w, pal_base);
    }

    if (show_crumbs) {
        canvas_.set_pixel(x + w / 2 - 2 - crumb_t, y + 1 - (crumb_t % 2), render::pal::UI_FG);
        canvas_.set_pixel(x + w / 2 + 2 + crumb_t, y + 3 - crumb_t / 2, render::pal::ACCENT_GOLD);
    }
}

void TamagotchiApp::draw_food_item(FoodId id, int x, int y, int portions_left, bool show_crumbs, int crumb_t) {
    if (id == FoodId::Onigiri) {
        draw_onigiri(x, y, portions_left, show_crumbs, crumb_t);
        return;
    }

    if (id == FoodId::Drumstick) {
        // Roasted chicken drumstick (9x8): warm brown meat on left, white bone sticking right
        if (portions_left >= 3) {
            canvas_.fill_rect(x + 1, y + 1, 4, 1, render::pal::POOP_BROWN);
            canvas_.fill_rect(x + 0, y + 2, 6, 4, render::pal::POOP_BROWN);
            canvas_.fill_rect(x + 1, y + 6, 4, 1, render::pal::POOP_BROWN);
            canvas_.fill_rect(x + 1, y + 2, 2, 2, render::pal::ACCENT_GOLD);
            canvas_.fill_rect(x + 6, y + 3, 2, 2, render::pal::UI_FG);
            canvas_.set_pixel(x + 8, y + 2, render::pal::UI_FG);
            canvas_.set_pixel(x + 8, y + 5, render::pal::UI_FG);
        } else if (portions_left == 2) {
            canvas_.fill_rect(x + 2, y + 2, 4, 4, render::pal::POOP_BROWN);
            canvas_.set_pixel(x + 3, y + 3, render::pal::ACCENT_GOLD);
            canvas_.fill_rect(x + 6, y + 3, 2, 2, render::pal::UI_FG);
            canvas_.set_pixel(x + 8, y + 2, render::pal::UI_FG);
            canvas_.set_pixel(x + 8, y + 5, render::pal::UI_FG);
        } else if (portions_left == 1) {
            canvas_.fill_rect(x + 4, y + 3, 4, 2, render::pal::UI_FG);
            canvas_.set_pixel(x + 8, y + 2, render::pal::UI_FG);
            canvas_.set_pixel(x + 8, y + 5, render::pal::UI_FG);
        }
    } else if (id == FoodId::Drink) {
        // Sweet iced drink cup (9x8): cyan cup, pink straw, mint/gold drink dropping per sip
        if (portions_left >= 1) {
            // Straw
            canvas_.set_pixel(x + 6, y + 0, render::pal::ACCENT_PINK);
            canvas_.set_pixel(x + 5, y + 1, render::pal::ACCENT_PINK);
            canvas_.set_pixel(x + 5, y + 2, render::pal::ACCENT_PINK);
            // Cup rim & walls
            canvas_.draw_hline(x + 1, y + 2, 7, render::pal::ACCENT_CYAN);
            canvas_.fill_rect(x + 2, y + 3, 1, 5, render::pal::ACCENT_CYAN);
            canvas_.fill_rect(x + 6, y + 3, 1, 5, render::pal::ACCENT_CYAN);
            canvas_.draw_hline(x + 2, y + 7, 5, render::pal::ACCENT_CYAN);
            // Liquid level
            if (portions_left >= 3) {
                canvas_.fill_rect(x + 3, y + 3, 3, 4, render::pal::ACCENT_MINT);
                canvas_.set_pixel(x + 4, y + 4, render::pal::UI_FG);
            } else if (portions_left == 2) {
                canvas_.fill_rect(x + 3, y + 5, 3, 2, render::pal::ACCENT_MINT);
            } else {
                canvas_.fill_rect(x + 3, y + 6, 3, 1, render::pal::ACCENT_GOLD);
            }
        }
    } else if (id == FoodId::Cake) {
        // Strawberry shortcake slice (9x8): red berry, pink icing, cream sponge
        if (portions_left >= 3) {
            canvas_.fill_rect(x + 3, y + 0, 3, 2, render::pal::ACCENT_RED);
            canvas_.set_pixel(x + 4, y + 0, render::pal::ACCENT_MINT);
            canvas_.fill_rect(x + 1, y + 2, 7, 2, render::pal::ACCENT_PINK);
            canvas_.fill_rect(x + 0, y + 4, 9, 4, render::pal::UI_FG);
            canvas_.draw_hline(x + 0, y + 6, 9, render::pal::ACCENT_GOLD);
        } else if (portions_left == 2) {
            canvas_.fill_rect(x + 2, y + 3, 6, 2, render::pal::ACCENT_PINK);
            canvas_.fill_rect(x + 1, y + 5, 7, 3, render::pal::UI_FG);
            canvas_.draw_hline(x + 1, y + 6, 7, render::pal::ACCENT_GOLD);
        } else if (portions_left == 1) {
            canvas_.fill_rect(x + 2, y + 5, 5, 3, render::pal::UI_FG);
            canvas_.draw_hline(x + 2, y + 6, 5, render::pal::ACCENT_PINK);
        }
    }

    if (show_crumbs) {
        canvas_.set_pixel(x + 1 - crumb_t, y + 2 - crumb_t, render::pal::ACCENT_GOLD);
        canvas_.set_pixel(x + 7 + crumb_t, y + 1 - crumb_t, render::pal::UI_FG);
        canvas_.set_pixel(x + 4, y - crumb_t, render::pal::ACCENT_PINK);
    }
}

void TamagotchiApp::draw_onigiri(int x, int y, int portions_left, bool show_crumbs, int crumb_t) {
    if (portions_left >= 3) {
        canvas_.fill_rect(x + 3, y + 0, 3, 1, render::pal::UI_FG);
        canvas_.fill_rect(x + 2, y + 1, 5, 2, render::pal::UI_FG);
        canvas_.fill_rect(x + 1, y + 3, 7, 2, render::pal::UI_FG);
        canvas_.fill_rect(x + 0, y + 5, 9, 3, render::pal::UI_FG);
        canvas_.fill_rect(x + 2, y + 5, 5, 3, render::pal::FLOOR);
        canvas_.set_pixel(x + 4, y + 2, render::pal::ACCENT_GOLD);
    } else if (portions_left == 2) {
        canvas_.fill_rect(x + 1, y + 3, 7, 2, render::pal::UI_FG);
        canvas_.fill_rect(x + 0, y + 5, 9, 3, render::pal::UI_FG);
        canvas_.fill_rect(x + 2, y + 5, 5, 3, render::pal::FLOOR);
    } else if (portions_left == 1) {
        canvas_.fill_rect(x + 2, y + 5, 5, 3, render::pal::UI_FG);
        canvas_.fill_rect(x + 3, y + 6, 3, 2, render::pal::FLOOR);
    }
    if (show_crumbs) {
        canvas_.set_pixel(x + 1 - crumb_t, y + 2 - crumb_t, render::pal::ACCENT_GOLD);
        canvas_.set_pixel(x + 7 + crumb_t, y + 1 - crumb_t, render::pal::UI_FG);
        canvas_.set_pixel(x + 4, y - crumb_t, render::pal::ACCENT_PINK);
    }
}

void TamagotchiApp::draw_baby_blob(int x, int y, bool mouth_open, bool flip_x) {
    // Pick the brightest sprite palette color so baby Mochi is bright cream, Poyo is bright mint, Rex is coral!
    uint8_t body = render::pal::UI_FG;
    uint8_t best_luma = 0;
    const auto& pal565 = pets_.active().palette_rgb565;
    for (size_t i = 1; i < pal565.size(); ++i) {
        const uint8_t lum = render::luma_rgb565(pal565[i]);
        if (lum > best_luma) {
            best_luma = lum;
            body = static_cast<uint8_t>(render::pal::SPRITE_BASE + i);
        }
    }
    const uint8_t hi = render::pal::ACCENT_MINT;
    canvas_.fill_rect(x + 3, y + 1, 8, 2, body);
    canvas_.fill_rect(x + 1, y + 3, 12, 7, body);
    canvas_.fill_rect(x + 2, y + 10, 10, 2, body);
    canvas_.fill_rect(x + 2, y, 2, 2, hi);
    canvas_.fill_rect(x + 10, y, 2, 2, hi);
    const int face_dx = flip_x ? -1 : 0;
    if (pet_.sleeping) {
        canvas_.draw_hline(x + 3, y + 6, 3, render::pal::BG);
        canvas_.draw_hline(x + 8, y + 6, 3, render::pal::BG);
        canvas_.draw_text(x + 14, y - 3, "Z", render::pal::ACCENT_CYAN);
    } else {
        canvas_.fill_rect(x + 3 + face_dx, y + 5, 2, 2, render::pal::BG);
        canvas_.fill_rect(x + 9 + face_dx, y + 5, 2, 2, render::pal::BG);
        canvas_.fill_rect(x + 2 + face_dx, y + 8, 2, 1, render::pal::ACCENT_PINK);
        canvas_.fill_rect(x + 10 + face_dx, y + 8, 2, 1, render::pal::ACCENT_PINK);
        if (mouth_open) {
            canvas_.fill_rect(x + 5 + face_dx, y + 7, 4, 4, render::pal::BG);
            canvas_.fill_rect(x + 6 + face_dx, y + 8, 2, 2, render::pal::ACCENT_PINK);
        }
    }
}

void TamagotchiApp::draw_stage_accessory(GrowthStage st, int min_x, int max_x, int min_y, int max_y) {
    const int cx = (min_x + max_x) / 2;
    const int mid_y = (min_y + max_y) / 2;
    const int wing_flap = ((anim_ms_ / 280) & 1u) ? -1 : 0;

    if (st == GrowthStage::Baby) {
        // Tiny mint sprout right on top of Baby's head
        canvas_.fill_rect(cx, min_y - 2, 1, 2, render::pal::ACCENT_MINT);
        canvas_.fill_rect(cx - 2, min_y - 3, 2, 2, render::pal::ACCENT_MINT);
        canvas_.fill_rect(cx + 1, min_y - 3, 2, 2, render::pal::ACCENT_MINT);
    } else if (st == GrowthStage::Child) {
        // Cute compact cyan bow/ribbon right above Child's head (no hospital-like "+" cross!)
        canvas_.fill_rect(cx - 3, min_y - 4, 2, 3, render::pal::ACCENT_CYAN);
        canvas_.fill_rect(cx + 2, min_y - 4, 2, 3, render::pal::ACCENT_CYAN);
        canvas_.fill_rect(cx - 1, min_y - 3, 3, 1, render::pal::ACCENT_GOLD);
    } else if (st == GrowthStage::Adult) {
        // Adult gets unmistakable seated headgear + animated flanking wings/aura!
        if (pet_.evolution_branch() == EvolutionBranch::Royal || pet_.can_graduate()) {
            // Jeweled Golden Crown seated directly on head
            canvas_.fill_rect(cx - 5, min_y - 3, 11, 3, render::pal::ACCENT_GOLD);
            canvas_.fill_rect(cx - 5, min_y - 5, 2, 2, render::pal::ACCENT_GOLD);
            canvas_.fill_rect(cx - 1, min_y - 6, 3, 3, render::pal::ACCENT_GOLD);
            canvas_.fill_rect(cx + 4, min_y - 5, 2, 2, render::pal::ACCENT_GOLD);
            canvas_.set_pixel(cx, min_y - 2, render::pal::ACCENT_PINK);
            // Animated royal pixel angel wings flanking body
            canvas_.fill_rect(min_x - 6, mid_y - 3 + wing_flap, 5, 3, render::pal::ACCENT_GOLD);
            canvas_.fill_rect(min_x - 4, mid_y + wing_flap, 4, 2, render::pal::UI_FG);
            canvas_.fill_rect(max_x + 2, mid_y - 3 + wing_flap, 5, 3, render::pal::ACCENT_GOLD);
            canvas_.fill_rect(max_x + 1, mid_y + wing_flap, 4, 2, render::pal::UI_FG);
        } else if (pet_.evolution_branch() == EvolutionBranch::Chill) {
            // Big Pink Ribbon Bow on head + floating pink heart wings
            canvas_.fill_rect(cx - 5, min_y - 4, 4, 3, render::pal::ACCENT_PINK);
            canvas_.fill_rect(cx + 2, min_y - 4, 4, 3, render::pal::ACCENT_PINK);
            canvas_.fill_rect(cx - 1, min_y - 3, 3, 2, render::pal::ACCENT_GOLD);
            canvas_.draw_icon_1bit(min_x - 8, mid_y - 2 + wing_flap, kIconHeart, 7, 6, render::pal::ACCENT_PINK);
            canvas_.draw_icon_1bit(max_x + 2, mid_y - 2 - wing_flap, kIconHeart, 7, 6, render::pal::ACCENT_PINK);
        } else {
            // Energetic: Twin Cyan Cyber-Wings + Star Crown
            canvas_.draw_icon_1bit(cx - 2, min_y - 6, kIconSpark, 5, 5, render::pal::ACCENT_GOLD);
            canvas_.fill_rect(min_x - 6, mid_y - 4 + wing_flap, 5, 3, render::pal::ACCENT_CYAN);
            canvas_.fill_rect(min_x - 5, mid_y - 1 + wing_flap, 4, 2, render::pal::ACCENT_MINT);
            canvas_.fill_rect(max_x + 2, mid_y - 4 + wing_flap, 5, 3, render::pal::ACCENT_CYAN);
            canvas_.fill_rect(max_x + 2, mid_y - 1 + wing_flap, 4, 2, render::pal::ACCENT_MINT);
        }
    }
}

void TamagotchiApp::draw_stats_overlay() {
    auto draw_bar = [this](int y, const char* label, uint8_t value, uint8_t color) {
        canvas_.draw_text(4, y, label, render::pal::UI_FG);
        canvas_.draw_rect(32, y, 42, 7, render::pal::UI_DIM);
        const int fill = static_cast<int>(value) * 38 / 100;
        if (fill > 0) {
            canvas_.fill_rect(34, y + 2, fill, 3, color);
        }
    };

    draw_bar(15, "FOOD", pet_.hunger, render::pal::ACCENT_GOLD);
    draw_bar(23, "MOOD", pet_.happiness, render::pal::ACCENT_PINK);
    draw_bar(31, "CLN ", pet_.hygiene, render::pal::ACCENT_CYAN);
    draw_bar(39, "ENRG", pet_.energy, render::pal::ACCENT_MINT);

    // Read-only generation & age summary on left + fixed SET> entry on right
    char age_str[16];
    const unsigned age_hours = static_cast<unsigned>((pet_.age_sec / 3600u) % 1000u);
    std::snprintf(age_str, sizeof(age_str), "G%u %uH", static_cast<unsigned>(generation_ % 100u), age_hours);
    canvas_.draw_text(4, 48, age_str, render::pal::ACCENT_MINT);
    canvas_.draw_text(50, 48, "SET>", render::pal::ACCENT_CYAN);

    char info[20];
    if (pets_.count() > 1) {
        std::snprintf(
            info, sizeof(info), "<%.6s %u/%u>",
            pets_.active().name.c_str(),
            static_cast<unsigned>(pets_.active_index() + 1u),
            static_cast<unsigned>(pets_.count())
        );
        canvas_.draw_text(4, 57, info, render::pal::ACCENT_CYAN);
    } else {
        std::snprintf(info, sizeof(info), "STP:%u", static_cast<unsigned>(pet_.total_steps % 99999u));
        canvas_.draw_text(4, 57, info, render::pal::UI_DIM);
    }

    // 3-button focus cursor in StatsOverlay (0:SET>, [prev/next pet if >1], last:BACK)
    if (nav_active_) {
        uint8_t idx = 0;
        const bool multi = pets_.count() > 1;
        if (nav_index_ == idx++) {
            canvas_.draw_rect(48, 46, 28, 10, render::pal::ACCENT_GOLD);     // SET>
        } else if (multi && nav_index_ == idx++) {
            canvas_.draw_rect(2, 55, 36, 10, render::pal::ACCENT_GOLD);      // Prev pet
        } else if (multi && nav_index_ == idx++) {
            canvas_.draw_rect(40, 55, 38, 10, render::pal::ACCENT_GOLD);     // Next pet
        } else {
            canvas_.draw_text(52, 57, "BACK", render::pal::ACCENT_GOLD);     // Back
        }
    }
}

void TamagotchiApp::draw_settings() {
    char buf[20];
    const uint8_t focus_col = settings_editing_ ? render::pal::ACCENT_PINK : render::pal::ACCENT_GOLD;

    if (!setup_done_) {
        // First-boot onboarding: spacious HR / MN (+/-1) / TZ + dedicated START! button
        canvas_.draw_text(4, 14, "SETUP", render::pal::ACCENT_GOLD);
        canvas_.draw_text(59, 14, "1/1", render::pal::UI_DIM);

        const uint8_t b0 = (nav_active_ && nav_index_ == 0u) ? focus_col : render::pal::UI_DIM;
        canvas_.draw_rect(4, 22, 72, 11, b0);
        std::snprintf(buf, sizeof(buf), "HR   <%02u>", static_cast<unsigned>(edit_hour_ % 24));
        canvas_.draw_text(13, 24, buf, render::pal::ACCENT_CYAN);

        const uint8_t b1 = (nav_active_ && nav_index_ == 1u) ? focus_col : render::pal::UI_DIM;
        canvas_.draw_rect(4, 35, 72, 11, b1);
        std::snprintf(buf, sizeof(buf), "MN   <%02u>", static_cast<unsigned>(edit_minute_ % 60));
        canvas_.draw_text(13, 37, buf, render::pal::ACCENT_CYAN);

        const uint8_t b2 = (nav_active_ && nav_index_ == 2u) ? focus_col : render::pal::UI_DIM;
        canvas_.draw_rect(4, 48, 72, 11, b2);
        const int tz_h = edit_tz_min_ / 60;
        std::snprintf(buf, sizeof(buf), "TZ  <%+03d>", tz_h);
        canvas_.draw_text(13, 50, buf, render::pal::ACCENT_GOLD);

        canvas_.draw_hline(4, 64, render::LOGICAL_W - 8, render::pal::UI_DIM, 2);
        const uint8_t b3 = (nav_active_ && nav_index_ == 3u) ? focus_col : render::pal::ACCENT_MINT;
        canvas_.draw_rect(12, 66, 56, 12, b3);
        canvas_.draw_text(22, 69, "START!", b3);
        return;
    }

    if (settings_page_ >= SETTINGS_PAGE_COUNT) settings_page_ = 0;
    const uint8_t content_count = (settings_page_ == 0u) ? 3u : ((settings_page_ == 1u) ? 4u : 1u);
    uint8_t chrome_focus = 0xFFu;
    if (nav_active_ && nav_index_ >= content_count) {
        chrome_focus = static_cast<uint8_t>(4u + (nav_index_ - content_count));
    }

    static constexpr const char* kTitles[SETTINGS_PAGE_COUNT] = {"SYS", "TIME", "GAME"};
    draw_grid_menu_chrome(kTitles[settings_page_], settings_page_, SETTINGS_PAGE_COUNT, chrome_focus);

    if (settings_page_ == 0u) {
        // Page 1 (SYS): Brightness (5 bars), Volume (4 bars), Wi-Fi AP button
        const uint8_t b0 = (nav_active_ && nav_index_ == 0u) ? focus_col : render::pal::UI_DIM;
        canvas_.draw_rect(4, 22, 72, 12, b0);
        canvas_.draw_text(7, 25, "BRT", render::pal::ACCENT_GOLD);
        canvas_.draw_text(27, 25, "-", brightness_ > MIN_BRIGHTNESS ? render::pal::UI_FG : render::pal::UI_DIM);
        for (uint8_t i = 0; i < MAX_BRIGHTNESS; ++i) {
            const int bx = 35 + static_cast<int>(i) * 6;
            const bool lit = (i + 1u) <= brightness_;
            if (lit) {
                canvas_.fill_rect(bx, 25, 4, 6, render::pal::ACCENT_GOLD);
            } else {
                canvas_.draw_rect(bx, 25, 4, 6, render::pal::UI_DIM);
            }
        }
        canvas_.draw_text(67, 25, "+", brightness_ < MAX_BRIGHTNESS ? render::pal::UI_FG : render::pal::UI_DIM);

        const uint8_t vol = synth_.volume();
        static constexpr uint8_t kVolCols[5] = {
            render::pal::UI_DIM,
            render::pal::ACCENT_CYAN,
            render::pal::ACCENT_MINT,
            render::pal::ACCENT_GOLD,
            render::pal::ACCENT_PINK,
        };
        const uint8_t vcol = kVolCols[vol <= 4u ? vol : 3u];
        const uint8_t b1 = (nav_active_ && nav_index_ == 1u) ? focus_col : render::pal::UI_DIM;
        canvas_.draw_rect(4, 36, 72, 12, b1);
        canvas_.draw_text(7, 39, "VOL", vcol);
        canvas_.draw_text(27, 39, "-", vol > 0u ? render::pal::UI_FG : render::pal::UI_DIM);
        for (uint8_t i = 0; i < audio::ChiptuneSynth::MAX_VOLUME; ++i) {
            const int vx = 36 + static_cast<int>(i) * 7;
            const bool lit = (i + 1u) <= vol;
            if (lit) {
                canvas_.fill_rect(vx, 39, 5, 6, vcol);
            } else {
                canvas_.draw_rect(vx, 39, 5, 6, render::pal::UI_DIM);
            }
        }
        canvas_.draw_text(67, 39, "+", vol < audio::ChiptuneSynth::MAX_VOLUME ? render::pal::UI_FG : render::pal::UI_DIM);

        const uint8_t b2 = (nav_active_ && nav_index_ == 2u) ? focus_col : render::pal::ACCENT_CYAN;
        canvas_.draw_rect(4, 50, 72, 12, b2);
        canvas_.draw_text(13, 53, "WIFI AP >", b2);
        return;
    }

    if (settings_page_ == 1u) {
        // Page 2 (TIME): HR / MN (+/-1) / TZ + explicit SAVE TIME apply button
        const uint8_t b0 = (nav_active_ && nav_index_ == 0u) ? focus_col : render::pal::UI_DIM;
        canvas_.draw_rect(4, 22, 72, 10, b0);
        std::snprintf(buf, sizeof(buf), "HR   <%02u>", static_cast<unsigned>(edit_hour_ % 24));
        canvas_.draw_text(13, 24, buf, render::pal::ACCENT_CYAN);

        const uint8_t b1 = (nav_active_ && nav_index_ == 1u) ? focus_col : render::pal::UI_DIM;
        canvas_.draw_rect(4, 33, 72, 10, b1);
        std::snprintf(buf, sizeof(buf), "MN   <%02u>", static_cast<unsigned>(edit_minute_ % 60));
        canvas_.draw_text(13, 35, buf, render::pal::ACCENT_CYAN);

        const uint8_t b2 = (nav_active_ && nav_index_ == 2u) ? focus_col : render::pal::UI_DIM;
        canvas_.draw_rect(4, 44, 72, 10, b2);
        const int tz_h = edit_tz_min_ / 60;
        std::snprintf(buf, sizeof(buf), "TZ  <%+03d>", tz_h);
        canvas_.draw_text(13, 46, buf, render::pal::ACCENT_GOLD);

        const uint8_t save_col = (nav_active_ && nav_index_ == 3u)
            ? focus_col
            : (time_edit_dirty_ ? render::pal::ACCENT_MINT : render::pal::UI_DIM);
        canvas_.draw_rect(10, 55, 60, 9, save_col);
        canvas_.draw_text(13, 56, "SAVE TIME", save_col);
        return;
    }

    // Page 3 (GAME): Lifecycle mode toggle + room for future game settings
    const bool is_hard = (lifecycle_mode_ == LifecycleMode::Hardcore);
    const uint8_t mode_col = is_hard ? render::pal::ACCENT_RED : render::pal::ACCENT_MINT;
    const uint8_t b0 = (nav_active_ && nav_index_ == 0u) ? focus_col : mode_col;
    canvas_.draw_rect(4, 23, 72, 13, b0);
    canvas_.draw_text(13, 26, is_hard ? "MODE:HARD" : "MODE:COZY", mode_col);

    canvas_.draw_rect(4, 39, 72, 22, render::pal::UI_DIM);
    canvas_.draw_text(13, 47, "MORE SOON", render::pal::UI_DIM);
}

void TamagotchiApp::draw_wifi_sync() {
    if (!wifi_portal_on_) {
        canvas_.draw_text(4, 15, "AP FAILED!", render::pal::ACCENT_RED);
        canvas_.draw_text(4, 28, "NO WIFI HAL", render::pal::UI_DIM);
        canvas_.draw_text(4, 38, "CHECK LOGS", render::pal::UI_DIM);
        canvas_.draw_rect(10, 64, 60, 11, render::pal::ACCENT_GOLD);
        canvas_.draw_text(22, 66, "BACK", render::pal::ACCENT_GOLD);
        return;
    }

    const hal::WifiPortalInfo info = platform_.wifi_portal_info();
    const char* raw_ssid = (info.ssid[0] != '\0') ? info.ssid : "MOCHI-AP";
    const char* raw_ip = (info.ip[0] != '\0') ? info.ip : "192.168.4.1";

    // Animated pixel Wi-Fi waves at top right
    const bool fs_corrupt = (platform_.pet_store_health() == hal::StorageHealth::CorruptNeedsFormat);
    const int pulse = static_cast<int>((anim_ms_ / 350u) % 3u);
    const char* title = fs_corrupt ? (info.sta_connected ? "FS ERR! LAN" : "FS ERR! AP")
                      : (info.sta_connected ? "WIFI LAN ON"
                      : (info.sta_connecting ? "WIFI JOIN.." : "WIFI AP ON"));
    const uint8_t title_col = fs_corrupt ? render::pal::ACCENT_RED
                            : (info.sta_connecting ? render::pal::ACCENT_GOLD : render::pal::ACCENT_MINT);
    canvas_.draw_text(4, 14, title, title_col);
    canvas_.fill_rect(70, 18, 2, 2, render::pal::ACCENT_CYAN);
    if (pulse >= 1) canvas_.draw_hline(68, 16, 6, render::pal::ACCENT_CYAN);
    if (pulse >= 2) canvas_.draw_hline(66, 14, 10, render::pal::ACCENT_GOLD);

    // Sanitize SSID to 9 uppercase ASCII chars so "ID:<ssid>" fits 80-dot width cleanly (<= 12 chars)
    char ssid_line[16] = "ID:";
    size_t out_i = 3;
    for (size_t i = 0; raw_ssid[i] != '\0' && out_i < 12; ++i) {
        unsigned char c = static_cast<unsigned char>(raw_ssid[i]);
        if (c >= 'a' && c <= 'z') c = static_cast<unsigned char>(c - 'a' + 'A');
        ssid_line[out_i++] = (c >= 32 && c <= 126) ? static_cast<char>(c) : '?';
    }
    ssid_line[out_i] = '\0';
    canvas_.draw_text(4, 24, ssid_line, render::pal::UI_FG);

    // Portal IP: standard 5x7 font when <= 12 chars (e.g. 192.168.4.1),
    // or crisp compact 3x5 digits when 13..15 chars (e.g. 192.168.123.100) so it NEVER clips!
    const size_t ip_len = std::strlen(raw_ip);
    if (ip_len <= 12) {
        canvas_.draw_text(4, 33, raw_ip, render::pal::ACCENT_GOLD);
    } else {
        static constexpr uint8_t kDigit3x5[10][5] = {
            {7, 5, 5, 5, 7}, // 0
            {2, 6, 2, 2, 7}, // 1
            {7, 1, 7, 4, 7}, // 2
            {7, 1, 7, 1, 7}, // 3
            {5, 5, 7, 1, 1}, // 4
            {7, 4, 7, 1, 7}, // 5
            {7, 4, 7, 5, 7}, // 6
            {7, 1, 2, 2, 2}, // 7
            {7, 5, 7, 5, 7}, // 8
            {7, 5, 7, 1, 7}, // 9
        };
        int total_w = 0;
        for (size_t i = 0; i < ip_len; ++i) {
            total_w += (raw_ip[i] == '.') ? 2 : 4;
        }
        int cx = (render::LOGICAL_W - total_w) / 2;
        if (cx < 2) cx = 2;
        for (size_t i = 0; i < ip_len; ++i) {
            const char ch = raw_ip[i];
            if (ch == '.') {
                canvas_.set_pixel(cx, 38, render::pal::ACCENT_GOLD);
                cx += 2;
            } else if (ch >= '0' && ch <= '9') {
                const uint8_t* rows = kDigit3x5[ch - '0'];
                for (int r = 0; r < 5; ++r) {
                    for (int c = 0; c < 3; ++c) {
                        if (rows[r] & (1u << (2 - c))) {
                            canvas_.set_pixel(cx + c, 34 + r, render::pal::ACCENT_GOLD);
                        }
                    }
                }
                cx += 4;
            } else {
                cx += 4;
            }
        }
    }

    // Line 4 (y=43): ALWAYS show WPA2 SoftAP password when in pure AP mode (even if FS is corrupt,
    // so the user can connect to SoftAP and open the recovery format modal!).
    if (!info.sta_connected && info.ap_pass[0] != '\0') {
        char pw_line[16];
        std::snprintf(pw_line, sizeof(pw_line), "PW:%.9s", info.ap_pass);
        canvas_.draw_text(4, 43, pw_line, render::pal::ACCENT_MINT);
    } else if (fs_corrupt) {
        canvas_.draw_text(4, 43, "STORAGE ERR!", render::pal::ACCENT_RED);
    } else {
        char pinfo[16];
        std::snprintf(pinfo, sizeof(pinfo), "PETS:%u %s", static_cast<unsigned>(pets_.count()),
                      info.sta_connected ? "LAN" : "AP");
        canvas_.draw_text(4, 43, pinfo, render::pal::UI_DIM);
    }

    // Line 5 (y=53): Live receive/delete flash or 4-digit portal login PIN
    if (wifi_rx_flash_ms_ > 0) {
        if (wifi_flash_is_delete_) {
            canvas_.draw_text(4, 53, "PET REMOVED", render::pal::ACCENT_RED);
        } else {
            canvas_.draw_text(4, 53, "PET ADDED!", render::pal::ACCENT_PINK);
        }
    } else if (info.pin[0] != '\0') {
        char pin_line[16];
        std::snprintf(pin_line, sizeof(pin_line), "PIN:%.4s", info.pin);
        canvas_.draw_text(4, 53, pin_line, render::pal::ACCENT_CYAN);
    } else {
        canvas_.draw_text(4, 53, "WAIT PIN...", render::pal::UI_DIM);
    }

    // Exit AP button (turns off Wi-Fi to save battery)
    const uint8_t exit_col = nav_active_ ? render::pal::ACCENT_GOLD : render::pal::ACCENT_RED;
    canvas_.draw_rect(10, 64, 60, 11, exit_col);
    canvas_.draw_text(16, 66, "EXIT AP", exit_col);
}

void TamagotchiApp::draw_graduation() {
    constexpr int floor_y = 61;

    // Helper: draw tiny pixel travel bindle/backpack next to departing pet
    auto draw_pack = [&](int px, int py) {
        canvas_.fill_rect(px + 1, py, 5, 6, render::pal::POOP_BROWN);
        canvas_.fill_rect(px + 2, py + 1, 3, 2, render::pal::ACCENT_GOLD);
        canvas_.draw_hline(px, py + 2, 7, render::pal::UI_FG);
        canvas_.set_pixel(px + 3, py - 1, render::pal::ACCENT_GOLD);
    };

    const bool saved_flip = pet_flip_;
    const int saved_x = pet_x_;
    pet_x_ = 24;
    pet_flip_ = false;

    if (grad_phase_ == 0) {
        // Phase 0: Pet packed its bag on a raised stage above the TAP SEND button (zero overlap!)
        const bool blink = ((anim_ms_ / 450u) & 1u) != 0;
        canvas_.draw_text(16, 14, "BYE BYE!", render::pal::ACCENT_GOLD);
        canvas_.draw_hline(6, 52, render::LOGICAL_W - 12, render::pal::FLOOR, 2);
        int b_min_x = 24, b_max_x = 55, b_min_y = 24, b_max_y = 50;
        draw_pet_at_stage(pet_.growth_stage(), 1, blink ? -9 : -7, 0, false, b_min_x, b_max_x, b_min_y, b_max_y);
        draw_pack(b_max_x + 2, 45);
        canvas_.draw_icon_1bit(b_min_x - 9, b_min_y + (blink ? -2 : 0), kIconHeart, 7, 6, render::pal::ACCENT_PINK);
        canvas_.draw_icon_1bit(b_max_x + 3, b_min_y - 2, kIconSpark, 5, 5, render::pal::ACCENT_CYAN);

        // Clear prompt box: TAP SEND
        const uint8_t box_col = blink ? render::pal::ACCENT_MINT : render::pal::ACCENT_CYAN;
        canvas_.draw_rect(12, 55, 56, 9, box_col);
        canvas_.draw_text(16, 56, "TAP SEND", box_col);
    } else {
        canvas_.draw_hline(6, floor_y, render::LOGICAL_W - 12, render::pal::FLOOR, 2);
        // Phase 1: Departure walk-off -> places Egg in center -> walks off right edge!
        const uint32_t elapsed = (GRAD_DEPART_MS > grad_anim_ms_) ? (GRAD_DEPART_MS - grad_anim_ms_) : GRAD_DEPART_MS;
        if (elapsed < 900u) {
            canvas_.draw_text(16, 14, "SEE YOU!", render::pal::ACCENT_PINK);
            const int hop = ((elapsed / 220u) & 1u) ? -3 : 0;
            int b_min_x = 24, b_max_x = 55, b_min_y = 24, b_max_y = 55;
            draw_pet_at_stage(pet_.growth_stage(), 1, hop, 0, false, b_min_x, b_max_x, b_min_y, b_max_y);
            draw_pack(b_max_x + 2, floor_y - 12 + hop);
            if (elapsed >= 550u) {
                draw_egg_sprite(0);
                canvas_.draw_icon_1bit(25, 36, kIconSpark, 5, 5, render::pal::ACCENT_GOLD);
            }
            canvas_.draw_icon_1bit(14, 24, kIconHeart, 7, 6, render::pal::ACCENT_PINK);
            canvas_.draw_icon_1bit(60, 24, kIconHeart, 7, 6, render::pal::ACCENT_PINK);
        } else if (elapsed < 2700u) {
            canvas_.draw_text(16, 14, "SEE YOU!", render::pal::ACCENT_GOLD);
            // Egg stays safely behind in center while pet bounces away to the right!
            draw_egg_sprite(0);
            const uint32_t walk_t = elapsed - 900u;
            const int x_off = static_cast<int>((walk_t * 62u) / 1800u);
            const int step_bob = ((walk_t / 160u) & 1u) ? -2 : 0;
            int b_min_x = 24, b_max_x = 55, b_min_y = 24, b_max_y = 55;
            draw_pet_at_stage(pet_.growth_stage(), 1, step_bob, x_off, false, b_min_x, b_max_x, b_min_y, b_max_y);
            if (b_max_x + 2 < render::LOGICAL_W - 6) {
                draw_pack(b_max_x + 2, floor_y - 12 + step_bob);
            }
            // Trailing sparkles behind departing pet
            if (x_off > 12 && x_off < 50) {
                canvas_.draw_icon_1bit(24 + x_off - 6, 36 + step_bob, kIconSpark, 5, 5, render::pal::ACCENT_CYAN);
            }
        } else {
            // Pet has departed -> gleaming new Egg sits alone under NEW EGG!
            canvas_.draw_text(16, 15, "NEW EGG!", render::pal::ACCENT_MINT);
            const int wob = (((elapsed / 220u) & 1u) ? 1 : -1);
            draw_egg_sprite(wob);
            canvas_.draw_icon_1bit(22, 34, kIconSpark, 5, 5, render::pal::ACCENT_GOLD);
            canvas_.draw_icon_1bit(54, 34, kIconSpark, 5, 5, render::pal::ACCENT_PINK);
        }
    }

    pet_flip_ = saved_flip;
    pet_x_ = saved_x;
}

void TamagotchiApp::draw_grid_menu_chrome(const char* title, uint8_t page, uint8_t page_count, uint8_t focused_nav) {
    canvas_.draw_text(4, 14, title, render::pal::ACCENT_GOLD);

    char pbuf[10];
    std::snprintf(
        pbuf, sizeof(pbuf), "%u/%u",
        static_cast<unsigned>(page + 1u),
        static_cast<unsigned>(page_count > 0 ? page_count : 1u)
    );
    const int pw = static_cast<int>(std::strlen(pbuf)) * 6 - 1;
    canvas_.draw_text(render::LOGICAL_W - 4 - pw, 14, pbuf,
                      page_count > 1u ? render::pal::ACCENT_CYAN : render::pal::UI_DIM);

    canvas_.draw_hline(4, 65, render::LOGICAL_W - 8, render::pal::UI_DIM, 2);

    const bool multi = (page_count > 1u);
    const uint8_t prev_col = (nav_active_ && focused_nav == 4u)
        ? render::pal::ACCENT_GOLD
        : (multi ? render::pal::ACCENT_CYAN : render::pal::UI_DIM);
    const uint8_t back_col = (nav_active_ && focused_nav == 5u)
        ? render::pal::ACCENT_GOLD
        : render::pal::UI_FG;
    const uint8_t next_col = (nav_active_ && focused_nav == 6u)
        ? render::pal::ACCENT_GOLD
        : (multi ? render::pal::ACCENT_CYAN : render::pal::UI_DIM);

    canvas_.draw_rect(4, 67, 18, 11, prev_col);
    canvas_.draw_text(10, 69, "<", prev_col);

    canvas_.draw_rect(25, 67, 30, 11, back_col);
    canvas_.draw_text(28, 69, "BACK", back_col);

    canvas_.draw_rect(58, 67, 18, 11, next_col);
    canvas_.draw_text(64, 69, ">", next_col);
}

void TamagotchiApp::draw_food_menu() {
    const uint8_t pages = food_page_count();
    if (food_page_ >= pages) food_page_ = 0;
    sync_food_menu_page_cache();
    draw_grid_menu_chrome("FOOD", food_page_, pages, nav_index_);

    static constexpr int kCellX[4] = {4, 41, 4, 41};
    static constexpr int kCellY[4] = {22, 22, 44, 44};

    for (uint8_t slot = 0; slot < 4u; ++slot) {
        const int cx = kCellX[slot];
        const int cy = kCellY[slot];
        const size_t idx = static_cast<size_t>(food_page_) * 4u + slot;
        const bool focused = nav_active_ && nav_index_ == slot;
        const assets::FoodEntry* entry = foods_.at(idx);

        if (entry) {
            const bool is_snack = (entry->category == FoodCategory::Snack);
            const uint8_t border_col = focused
                ? render::pal::UI_FG
                : (is_snack ? render::pal::ACCENT_PINK : render::pal::ACCENT_GOLD);
            const uint8_t label_col = is_snack ? render::pal::ACCENT_PINK : render::pal::ACCENT_GOLD;

            canvas_.draw_rect(cx, cy, 35, 20, border_col);
            if (entry->built_in) {
                draw_food_item(entry->builtin_id, cx + 13, cy + 2, 3, false, 0);
            } else if (food_menu_cache_valid_[slot] && food_menu_cache_[slot].valid()) {
                const auto& pack = food_menu_cache_[slot];
                const int sw = static_cast<int>(pack.meta.width);
                const int sh = static_cast<int>(pack.meta.height);
                const int dw = std::min(sw, 9);
                const int dh = std::min(sh, 9);
                const int ix = cx + (35 - dw) / 2;
                const int iy = cy + 1 + (9 - dh) / 2;
                canvas_.draw_sprite_scaled(ix, iy, pack.frame_data(0), sw, sh, dw, dh, render::pal::food_pal_base(slot));
            } else {
                canvas_.draw_icon_1bit(cx + 13, cy + 2, kIconFood, 8, 7, label_col);
            }

            const int tw = static_cast<int>(entry->label.size()) * 6 - 1;
            const int tx = cx + (35 - tw) / 2;
            canvas_.draw_text(tx, cy + 11, entry->label.c_str(), label_col);
        } else {
            canvas_.draw_rect(cx, cy, 35, 20, focused ? render::pal::UI_FG : render::pal::UI_DIM);
            canvas_.draw_text(cx + 9, cy + 7, "---", render::pal::UI_DIM);
        }
    }
}

void TamagotchiApp::draw_game_menu() {
    const uint8_t pages = game_page_count();
    if (game_page_ >= pages) game_page_ = 0;
    sync_game_menu_page_cache();
    draw_grid_menu_chrome("GAME", game_page_, pages, nav_index_);

    static constexpr int kCellX[4] = {4, 41, 4, 41};
    static constexpr int kCellY[4] = {22, 22, 44, 44};

    for (uint8_t slot = 0; slot < 4u; ++slot) {
        const int cx = kCellX[slot];
        const int cy = kCellY[slot];
        const size_t idx = static_cast<size_t>(game_page_) * 4u + slot;
        const bool focused = nav_active_ && nav_index_ == slot;
        const games::GameEntry* entry = games_.at(idx);

        if (entry && entry->enabled) {
            if (entry->faulted) {
                const uint8_t border_col = focused ? render::pal::UI_FG : render::pal::ACCENT_RED;
                canvas_.draw_rect(cx, cy, 35, 20, border_col);
                canvas_.draw_text(cx + 9, cy + 3, "ERR", render::pal::ACCENT_RED);
                const int tw = static_cast<int>(entry->label.size()) * 6 - 1;
                const int tx = cx + (35 - tw) / 2;
                canvas_.draw_text(tx, cy + 11, entry->label.c_str(), render::pal::UI_DIM);
            } else {
                const uint8_t border_col = focused ? render::pal::UI_FG : render::pal::ACCENT_MINT;
                canvas_.draw_rect(cx, cy, 35, 20, border_col);
                if (entry->is_mgm && game_menu_icon_cache_[slot].valid) {
                    const auto& ic = game_menu_icon_cache_[slot];
                    const int scale = (ic.width > 12 || ic.height > 10) ? 2 : 1;
                    const int dw = std::max(1, static_cast<int>(ic.width) / scale);
                    const int dh = std::max(1, static_cast<int>(ic.height) / scale);
                    const int ix = cx + (35 - dw) / 2;
                    const int iy = cy + std::max(1, (10 - dh) / 2 + 1);
                    canvas_.draw_sprite_scaled(ix, iy, ic.pixels, ic.width, ic.height, dw, dh, render::pal::game_pal_base(slot));
                } else {
                    canvas_.draw_icon_1bit(cx + 13, cy + 2, kIconGame, 8, 7, render::pal::ACCENT_MINT);
                }

                const int tw = static_cast<int>(entry->label.size()) * 6 - 1;
                const int tx = cx + (35 - tw) / 2;
                canvas_.draw_text(tx, cy + 11, entry->label.c_str(), render::pal::ACCENT_MINT);
            }
        } else {
            canvas_.draw_rect(cx, cy, 35, 20, focused ? render::pal::UI_FG : render::pal::UI_DIM);
            canvas_.draw_text(cx + 6, cy + 7, "SOON", render::pal::UI_DIM);
        }
    }
}

void TamagotchiApp::draw_minigame() {
    if (!active_game_) return;
    games::GameHost host{canvas_, blitter_, synth_, pets_.active(), anim_ms_};
    active_game_->render(host);
}

void TamagotchiApp::draw_hud_bottom() {
    canvas_.draw_hline(4, 65, render::LOGICAL_W - 8, render::pal::UI_DIM, 2);

    struct SlotIcon {
        const uint8_t* bits;
        uint8_t color;
    };
    const SlotIcon icons[5] = {
        {kIconFood,  render::pal::ACCENT_GOLD},
        {pet_.sick ? kIconSyringe : kIconClean, pet_.sick ? render::pal::ACCENT_RED : render::pal::ACCENT_CYAN},
        {kIconGame,  render::pal::ACCENT_MINT},
        {kIconSleep, pet_.sleeping ? render::pal::ACCENT_GOLD : render::pal::ACCENT_PINK},
        {kIconTheme, render::pal::UI_FG},
    };

    for (int i = 0; i < 5; ++i) {
        const int bx = 2 + i * 16;
        const bool focused = nav_active_ && scene_ == Scene::MainRoom && nav_index_ == static_cast<uint8_t>(i);
        canvas_.draw_rect(bx, 68, 12, 10, focused ? render::pal::ACCENT_GOLD : render::pal::UI_DIM);
        canvas_.draw_icon_1bit(bx + 2, 70, icons[i].bits, 8, 7, icons[i].color);
    }
}

void TamagotchiApp::pump_audio(uint32_t dt_ms) {
    if (!synth_.active()) {
        return;
    }
    const size_t samples = static_cast<size_t>((audio::ChiptuneSynth::SAMPLE_RATE * dt_ms) / 1000u);
    int16_t pcm[1024];
    size_t remaining = samples;
    while (remaining > 0) {
        const size_t chunk = (remaining > 1024) ? 1024 : remaining;
        if (synth_.render(pcm, chunk)) {
            platform_.push_audio_pcm(pcm, chunk);
        }
        remaining -= chunk;
    }
}

} // namespace tama
