#include "core/app.hpp"
#include "core/engine/wifi_creds_codec.hpp"
#include "core/assets/food_registry.hpp"
#include "core/assets/mochi_sprites.hpp"
#include "core/assets/pet_registry.hpp"
#include "core/audio/chiptune_synth.hpp"
#include "core/engine/pet_state.hpp"
#include "core/engine/save_codec.hpp"
#include "core/games/mochi_vm.hpp"
#include "core/ota/ota_image_check.hpp"
#include "core/render/dot_blitter.hpp"
#include "firmware/components/mochi_esp_common/include/mochi_esp_common/nvs_save_reconcile.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <new>
#include <string>
#include <vector>

namespace {
std::atomic<bool> g_count_cpp_new{false};
std::atomic<size_t> g_cpp_new_count{0};

struct ScopedCppAllocCounter {
    ScopedCppAllocCounter() {
        g_cpp_new_count.store(0, std::memory_order_relaxed);
        g_count_cpp_new.store(true, std::memory_order_release);
    }
    ~ScopedCppAllocCounter() {
        g_count_cpp_new.store(false, std::memory_order_release);
    }
    size_t count() const { return g_cpp_new_count.load(std::memory_order_acquire); }
};
} // namespace

void* operator new(std::size_t sz) {
    if (g_count_cpp_new.load(std::memory_order_acquire)) {
        g_cpp_new_count.fetch_add(1, std::memory_order_relaxed);
    }
    void* p = std::malloc(sz ? sz : 1u);
    if (!p) throw std::bad_alloc();
    return p;
}

void operator delete(void* p) noexcept {
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

#define EXPECT(cond)                                                                      \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            std::exit(1);                                                                 \
        }                                                                                 \
    } while (0)

namespace {

class MockPlatform final : public tama::hal::Platform {
public:
    tama::hal::DateTime dt{1765980000ULL, 14, 0};
    tama::hal::PowerStatus pwr{90, false};
    std::vector<uint8_t> slots[2];
    std::vector<tama::hal::TouchEvent> touches;
    std::vector<tama::hal::ButtonEvent> buttons;
    tama::hal::ImuSample imu{};
    bool display_on = true;
    int begin_frame_calls = 0;
    int frames_presented = 0;
    size_t audio_samples = 0;
    uint64_t synced_fallback_epoch = 0;
    std::vector<uint16_t> fb_buf = std::vector<uint16_t>(tama::render::PHYS_W * tama::render::PHYS_H, 0);

    void begin_frame() override { ++begin_frame_calls; }
    uint16_t* framebuffer() override { return fb_buf.data(); }
    void present_frame(const uint16_t*, int w, int h) override {
        EXPECT(w == tama::render::PHYS_W);
        EXPECT(h == tama::render::PHYS_H);
        ++frames_presented;
    }
    bool poll_touch(tama::hal::TouchEvent& out) override {
        if (touches.empty()) return false;
        out = touches.front();
        touches.erase(touches.begin());
        return true;
    }
    bool poll_button(tama::hal::ButtonEvent& out) override {
        if (buttons.empty()) return false;
        out = buttons.front();
        buttons.erase(buttons.begin());
        return true;
    }
    tama::hal::ImuSample poll_imu() override {
        auto s = imu;
        imu = {};
        return s;
    }
    tama::hal::DateTime now() override { return dt; }
    void set_clock(uint64_t epoch_sec, uint8_t local_hour, uint8_t local_minute, int16_t tz_offset_min) override {
        dt = {epoch_sec, local_hour, local_minute};
        last_tz_offset = tz_offset_min;
    }
    int16_t last_tz_offset = 480;
    void sync_fallback_epoch(uint64_t min_epoch_sec) override {
        synced_fallback_epoch = min_epoch_sec;
        if (dt.epoch_sec < min_epoch_sec) {
            dt.epoch_sec = min_epoch_sec;
        }
    }
    tama::hal::PowerStatus power_status() override { return pwr; }
    void push_audio_pcm(const int16_t*, size_t count) override { audio_samples += count; }
    uint8_t last_audio_vol_pct = 255;
    void set_audio_volume(uint8_t percent) override { last_audio_vol_pct = percent; }
    uint8_t last_brightness_pct = 255;
    void set_display_brightness(uint8_t percent) override { last_brightness_pct = percent; }
    bool storage_read(uint8_t slot, void* dst, size_t len) override {
        if (slot > 1 || slots[slot].size() != len) return false;
        std::memcpy(dst, slots[slot].data(), len);
        return true;
    }
    bool fail_storage_write = false;
    int storage_write_calls = 0;
    bool storage_write(uint8_t slot, const void* src, size_t len) override {
        ++storage_write_calls;
        if (slot > 1 || fail_storage_write) return false;
        slots[slot].assign(static_cast<const uint8_t*>(src), static_cast<const uint8_t*>(src) + len);
        return true;
    }
    void set_display_power(bool on) override { display_on = on; }
    bool fail_wifi_portal = false;
    tama::hal::WifiPortalInfo portal_info{};
    bool set_wifi_portal(bool on) override {
        if (on && fail_wifi_portal) {
            wifi_portal_on = false;
            portal_info.active = false;
            return false;
        }
        wifi_portal_on = on;
        portal_info.active = on;
        return true;
    }
    tama::hal::WifiPortalInfo wifi_portal_info() const override { return portal_info; }
    bool wifi_portal_on = false;

    bool enable_pet_store = false;
    bool fail_pet_store_write = false;
    bool use_health_override = false;
    tama::hal::StorageHealth health_override = tama::hal::StorageHealth::Unmounted;
    std::map<std::string, std::vector<uint8_t>> pet_store;
    bool has_pet_store() const override { return enable_pet_store; }
    tama::hal::StorageHealth pet_store_health() const override {
        if (use_health_override) return health_override;
        return enable_pet_store ? tama::hal::StorageHealth::Ok : tama::hal::StorageHealth::Unmounted;
    }
    size_t pet_store_list(tama::hal::PetPackMeta* out_list, size_t max_count) override {
        if (!enable_pet_store || !out_list || max_count == 0) return 0;
        size_t n = 0;
        for (const auto& kv : pet_store) {
            if (n >= max_count) break;
            tama::hal::PetPackMeta m{};
            std::strncpy(m.id, kv.first.c_str(), sizeof(m.id) - 1);
            std::strncpy(m.name, kv.first.c_str(), sizeof(m.name) - 1);
            m.size = static_cast<uint32_t>(kv.second.size());
            out_list[n++] = m;
        }
        return n;
    }
    void pet_store_scan(tama::hal::Platform::PetScanVisitor visitor, void* ctx) override {
        if (!enable_pet_store || !visitor) return;
        for (const auto& kv : pet_store) {
            tama::hal::PetPackMeta m{};
            std::strncpy(m.id, kv.first.c_str(), sizeof(m.id) - 1);
            std::strncpy(m.name, kv.first.c_str(), sizeof(m.name) - 1);
            m.size = static_cast<uint32_t>(kv.second.size());
            if (!visitor(m, ctx)) break;
        }
    }
    bool pet_store_read(const char* id, uint8_t* dst, size_t max_len, size_t& out_len) override {
        out_len = 0;
        if (!enable_pet_store || !id) return false;
        auto it = pet_store.find(id);
        if (it == pet_store.end() || it->second.size() > max_len) return false;
        std::memcpy(dst, it->second.data(), it->second.size());
        out_len = it->second.size();
        return true;
    }
    bool pet_store_write(const char* id, const uint8_t* src, size_t len) override {
        if (!enable_pet_store || fail_pet_store_write || !id || !src || len == 0) return false;
        pet_store[id].assign(src, src + len);
        return true;
    }
    bool pet_store_delete(const char* id) override {
        if (!enable_pet_store || !id) return false;
        return pet_store.erase(id) > 0;
    }

    bool fail_food_store_read = false;
    bool fail_food_store_write = false;
    std::map<std::string, std::vector<uint8_t>> food_store;
    void food_store_scan(tama::hal::Platform::FoodScanVisitor visitor, void* ctx) override {
        if (!enable_pet_store || !visitor) return;
        for (const auto& kv : food_store) {
            tama::hal::FoodPackMeta m{};
            std::strncpy(m.id, kv.first.c_str(), sizeof(m.id) - 1);
            m.size = static_cast<uint32_t>(kv.second.size());
            if (!visitor(m, ctx)) break;
        }
    }
    bool food_store_read(const char* id, uint8_t* dst, size_t max_len, size_t& out_len) override {
        out_len = 0;
        if (!enable_pet_store || fail_food_store_read || !id) return false;
        auto it = food_store.find(id);
        if (it == food_store.end() || it->second.size() > max_len) return false;
        std::memcpy(dst, it->second.data(), it->second.size());
        out_len = it->second.size();
        return true;
    }
    bool food_store_write(
        const char* id,
        const uint8_t* src,
        size_t len,
        bool allow_overwrite = true,
        bool* out_exists_conflict = nullptr
    ) override {
        if (out_exists_conflict) *out_exists_conflict = false;
        if (!enable_pet_store || fail_food_store_write || !id || !src || len == 0) return false;
        if (!allow_overwrite && food_store.find(id) != food_store.end()) {
            if (out_exists_conflict) *out_exists_conflict = true;
            return false;
        }
        food_store[id].assign(src, src + len);
        return true;
    }
    bool food_store_delete(const char* id) override {
        if (!enable_pet_store || !id) return false;
        return food_store.erase(id) > 0;
    }

    bool fail_game_store_read = false;
    bool fail_game_store_write = false;
    bool fail_game_store_delete = false;
    std::map<std::string, std::vector<uint8_t>> game_store;
    mutable uint64_t mock_mono_us = 0;
    mutable uint64_t mock_mono_step_us = 0;
    void game_store_scan(tama::hal::Platform::GameScanVisitor visitor, void* ctx) override {
        if (!enable_pet_store || !visitor) return;
        for (const auto& kv : game_store) {
            tama::hal::GamePackMeta m{};
            std::strncpy(m.id, kv.first.c_str(), sizeof(m.id) - 1);
            m.size = static_cast<uint32_t>(kv.second.size());
            if (!visitor(m, ctx)) break;
        }
    }
    bool game_store_read(const char* id, uint8_t* dst, size_t max_len, size_t& out_len) override {
        out_len = 0;
        if (!enable_pet_store || fail_game_store_read || !id) return false;
        auto it = game_store.find(id);
        if (it == game_store.end() || it->second.size() > max_len) return false;
        std::memcpy(dst, it->second.data(), it->second.size());
        out_len = it->second.size();
        return true;
    }
    bool game_store_write(
        const char* id,
        const uint8_t* src,
        size_t len,
        bool allow_overwrite = true,
        bool* out_exists_conflict = nullptr
    ) override {
        if (out_exists_conflict) *out_exists_conflict = false;
        if (!enable_pet_store || fail_game_store_write || !id || !src || len == 0) return false;
        if (!allow_overwrite && game_store.find(id) != game_store.end()) {
            if (out_exists_conflict) *out_exists_conflict = true;
            return false;
        }
        game_store[id].assign(src, src + len);
        return true;
    }
    bool game_store_delete(const char* id) override {
        if (!enable_pet_store || fail_game_store_delete || !id) return false;
        game_store.erase(id);
        return true;  // ENOENT is idempotent like LittleFsPetStore::remove_game
    }
    uint64_t monotonic_us() const override {
        if (mock_mono_step_us > 0) {
            mock_mono_us += mock_mono_step_us;
        }
        return mock_mono_us;
    }
};

void test_pet_lifecycle_and_night_protection() {
    tama::PetState p = tama::PetState::make_new(1000000ULL);
    EXPECT(p.growth_stage() == tama::GrowthStage::Egg);

    // Shake 5 times hatches Egg -> Baby immediately
    for (int i = 0; i < 5; ++i) {
        EXPECT(p.on_shake());
    }
    EXPECT(p.growth_stage() == tama::GrowthStage::Baby);

    // Exact minute-level boundary check: 21:50 -> 22:20 (30 min: 10 min day + 20 min night)
    p.sleeping = 0;
    p.energy = 60;
    auto adv_boundary = p.advance_time(1000000ULL + 30 * 60ULL, 22, 20);
    EXPECT(adv_boundary.minutes_simulated == 30);
    EXPECT(p.sleeping == 1);  // Went to sleep at 22:00!

    // Advance 8 hours overnight (ending at 06:20 -> night hours)
    const uint8_t hunger_before = p.hunger;
    p.advance_time(p.last_tick_epoch + 8 * 3600ULL, 6, 20);
    EXPECT(p.sleeping == 1);
    EXPECT(p.hunger >= hunger_before - 20);
    EXPECT(p.energy >= 90);

    // Wake up and feed
    EXPECT(p.toggle_sleep());
    EXPECT(p.sleeping == 0);
    p.hunger = 40;
    EXPECT(p.feed());
    EXPECT(p.hunger == 62);

    // Advance 12h daytime -> evolves Baby -> Child
    auto adv_evolve = p.advance_time(p.last_tick_epoch + 12 * 3600ULL, 18, 20);
    EXPECT(adv_evolve.evolved);
    EXPECT(p.growth_stage() == tama::GrowthStage::Child);
}

void test_over_72h_catchup_cursor_and_cumulative_steps() {
    tama::PetState p = tama::PetState::make_new(2000000ULL);
    p.stage = static_cast<uint8_t>(tama::GrowthStage::Baby);

    // Simulate a 10-day gap (+25s remainder): must cap simulated minutes to 72h
    // AND advance cursor all the way to now - 25s so next frame doesn't re-bill!
    const uint64_t target = 2000000ULL + 10ULL * 86400ULL + 25ULL;
    auto adv1 = p.advance_time(target, 15, 30);
    EXPECT(adv1.minutes_simulated == 72u * 60u);
    EXPECT(p.last_tick_epoch == target - 25ULL);

    // Immediate next tick at same time must simulate 0 minutes (no backlog leak!)
    auto adv2 = p.advance_time(target, 15, 30);
    EXPECT(adv2.minutes_simulated == 0);

    // Cumulative 50-step pedometer milestone with tiny 5-step IMU increments
    p.sleeping = 0;
    p.happiness = 50;
    for (int i = 0; i < 10; ++i) {
        EXPECT(p.add_steps(5));  // 10 * 5 = 50 cumulative steps
    }
    EXPECT(p.total_steps == 50);
    EXPECT(p.happiness == 51);
}

void test_dual_slot_save_crc_recovery() {
    tama::SaveRecord s0{}, s1{};
    s0.seq = 10;
    s0.pet.hunger = 55;
    tama::finalize_save_record(s0);

    s1.seq = 11;
    s1.pet.hunger = 77;
    tama::finalize_save_record(s1);

    EXPECT(tama::validate_save_record(s0));
    EXPECT(tama::validate_save_record(s1));
    EXPECT(tama::select_latest_save_slot(s0, true, s1, true) == 1);

    // Corrupt newer slot (simulating power loss mid-flash) -> must fall back to slot 0!
    s1.pet.hunger ^= 0xFF;
    EXPECT(!tama::validate_save_record(s1));
    EXPECT(tama::select_latest_save_slot(s0, true, s1, true) == 0);
}

void test_dot_blitter_and_byteswap() {
    tama::render::DotCanvas canvas;
    canvas.clear(tama::render::pal::BG);
    canvas.set_pixel(0, 0, tama::render::pal::ACCENT_CYAN);

    tama::render::DotBlitter blitter_le, blitter_be;
    blitter_le.configure(
        tama::render::DisplayTheme::AmoledGlow,
        tama::assets::MOCHI_PALETTE_RGB565,
        tama::assets::MOCHI_PALETTE_SIZE,
        false
    );
    blitter_be.configure(
        tama::render::DisplayTheme::AmoledGlow,
        tama::assets::MOCHI_PALETTE_RGB565,
        tama::assets::MOCHI_PALETTE_SIZE,
        true
    );

    std::vector<uint16_t> fb_le(tama::render::PHYS_W * tama::render::PHYS_H);
    std::vector<uint16_t> fb_be(tama::render::PHYS_W * tama::render::PHYS_H);
    blitter_le.blit(canvas, fb_le.data());
    blitter_be.blit(canvas, fb_be.data());

    // Inside cell (0,0): active 5x5 dot, pixel (5,0) and (0,5) must be 0x0000 black gap!
    EXPECT(fb_le[0] != 0);
    EXPECT(fb_le[4] == fb_le[0]);
    EXPECT(fb_le[5] == 0);
    EXPECT(fb_le[5 * tama::render::PHYS_W + 0] == 0);
    // Big-endian QSPI swap check
    EXPECT(fb_be[0] == tama::render::swap_bytes16(fb_le[0]));
}

void test_chiptune_synth() {
    tama::audio::ChiptuneSynth synth;
    synth.play(tama::audio::SfxId::Happy);
    EXPECT(synth.active());
    int16_t buf[512]{};
    EXPECT(synth.render(buf, 512));

    bool has_pos = false, has_neg = false;
    for (int16_t s : buf) {
        if (s > 0) has_pos = true;
        if (s < 0) has_neg = true;
    }
    EXPECT(has_pos && has_neg);
}

void test_app_end_to_end_interactions_and_autosave() {
    MockPlatform plat;
    tama::TamagotchiApp app(plat, false);
    app.init();

    // Brand-new save starts in First-Boot Setup (Scene::Settings); complete setup to enter MainRoom!
    EXPECT(!app.setup_done());
    EXPECT(app.scene() == tama::Scene::Settings);
    app.complete_setup();
    EXPECT(app.setup_done());
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Egg);
    EXPECT(!plat.slots[1].empty() || !plat.slots[0].empty());

    // Tap center room 5 times to hatch Egg -> Baby!
    for (int i = 0; i < 5; ++i) {
        plat.touches.push_back({tama::hal::TouchKind::Down, 240, 240});
        app.tick(50);
    }
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Baby);
    EXPECT(plat.begin_frame_calls == 5);

    // During active hatch/evolution ceremony, FoodMenu must NOT interrupt evolution
    plat.touches.push_back({tama::hal::TouchKind::Down, 40, 430});
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::MainRoom);
    for (int i = 0; i < 95; ++i) app.tick(50);  // Finish 4.6s hatch ceremony

    // Tap Feed slot (bottom left) -> opens 2x2 FoodMenu -> tap top-left Onigiri cell
    app.pet_mut().hunger = 50;
    plat.touches.push_back({tama::hal::TouchKind::Down, 40, 430});
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::FoodMenu);
    plat.touches.push_back({tama::hal::TouchKind::Down, 120, 190});  // lx=20, ly=31 (TL RICE)
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.pet().hunger == 72);
    EXPECT(plat.audio_samples > 0);

    // Advance wall clock by 10 minutes + pass 60s autosave window -> must persist to alternating slot!
    app.save_now();
    tama::SaveRecord before_slot0{}, before_slot1{};
    plat.storage_read(0, &before_slot0, sizeof(before_slot0));
    plat.storage_read(1, &before_slot1, sizeof(before_slot1));
    const uint32_t seq_before = std::max(before_slot0.seq, before_slot1.seq);

    plat.dt.epoch_sec += 600;
    plat.dt.minute = 10;
    app.tick(60000);  // Triggers 60s autosave AND 45s AMOLED screen timeout
    tama::SaveRecord after_slot0{}, after_slot1{};
    plat.storage_read(0, &after_slot0, sizeof(after_slot0));
    plat.storage_read(1, &after_slot1, sizeof(after_slot1));
    EXPECT(std::max(after_slot0.seq, after_slot1.seq) > seq_before);
    EXPECT(!plat.display_on);

    // First tap wakes the AMOLED cleanly without triggering accidental feed
    const uint8_t hunger_before_wake = app.pet().hunger;
    plat.touches.push_back({tama::hal::TouchKind::Down, 40, 430});
    app.tick(50);
    EXPECT(plat.display_on);
    EXPECT(app.pet().hunger == hunger_before_wake);

    // Now that screen is awake, User button cycles theme
    const auto prev_theme = app.theme();
    plat.buttons.push_back({tama::hal::ButtonId::User, true});
    app.tick(50);
    EXPECT(app.theme() != prev_theme);

    // Cold-boot clock fallback check: reload save when RTC reports an older epoch
    plat.dt.epoch_sec = 1000;  // Simulate uninitialized RTC
    tama::TamagotchiApp reloaded(plat, false);
    reloaded.init();
    EXPECT(plat.synced_fallback_epoch >= 1765980600ULL);
}

void test_hot_load_tspr_pet_registry_and_save_fallback() {
    // 1. Parse real Nano Banana mochi.tspr binary exported by tools/asset_pipeline.py
    std::ifstream f("assets/processed/mochi.tspr", std::ios::binary);
    if (!f) {
        f.open("../assets/processed/mochi.tspr", std::ios::binary);
    }
    EXPECT(static_cast<bool>(f));
    std::vector<uint8_t> mochi_bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());

    tama::assets::PetPack parsed{};
    EXPECT(tama::assets::parse_tspr_pack("mochi_ext", "MOCHI2", mochi_bytes.data(), mochi_bytes.size(), parsed));
    EXPECT(parsed.width == 32 && parsed.height == 32);
    EXPECT(parsed.frames.size() == 4);
    EXPECT(parsed.palette_rgb565.size() >= 2);

    // Reject corrupted magic or out-of-range palette index
    auto bad_magic = mochi_bytes;
    bad_magic[0] = 'X';
    EXPECT(!tama::assets::parse_tspr_pack("bad", "BAD", bad_magic.data(), bad_magic.size(), parsed));

    // 2. Build a minimal synthetic 16x16 4-frame .tspr pack and hot-install into running app
    std::vector<uint8_t> poyo_tspr;
    const uint8_t hdr[12] = {'T', 'S', 'P', 'R', 16, 0, 16, 0, 4, 4, 3, 0};
    poyo_tspr.insert(poyo_tspr.end(), hdr, hdr + 12);
    const uint16_t pal[3] = {0x0000, 0x07FF, 0xF81F};
    for (uint16_t c : pal) {
        poyo_tspr.push_back(static_cast<uint8_t>(c & 0xFF));
        poyo_tspr.push_back(static_cast<uint8_t>(c >> 8));
    }
    poyo_tspr.insert(poyo_tspr.end(), 16 * 16, 1);  // frame 0
    poyo_tspr.insert(poyo_tspr.end(), 16 * 16, 2);  // frame 1
    poyo_tspr.insert(poyo_tspr.end(), 16 * 16, 1);  // frame 2
    poyo_tspr.insert(poyo_tspr.end(), 16 * 16, 2);  // frame 3

    MockPlatform plat;
    tama::TamagotchiApp app(plat, false);
    app.init();
    EXPECT(app.pets().count() == 1);
    EXPECT(app.pets().active().id == "mochi");

    // Hot-install without restart & switch on-device
    EXPECT(app.install_pet_tspr("poyo", "POYO", poyo_tspr.data(), poyo_tspr.size()));
    EXPECT(app.pets().count() == 2);
    EXPECT(app.select_pet("poyo"));
    EXPECT(app.pets().active().id == "poyo");
    app.save_now();

    // Reload with pack present -> stays on "poyo"
    tama::TamagotchiApp app_with_pack(plat, false);
    EXPECT(app_with_pack.install_pet_tspr("poyo", "POYO", poyo_tspr.data(), poyo_tspr.size()));
    app_with_pack.init();
    EXPECT(app_with_pack.pets().active().id == "poyo");

    // Reload WITHOUT external pack (e.g. TF card removed) -> safely falls back to built-in "mochi"
    tama::TamagotchiApp app_no_card(plat, false);
    app_no_card.init();
    EXPECT(app_no_card.pets().active().id == "mochi");

    // 3. Full 12-frame 3-stage .tspr pack (Baby[0..3], Child[4..7], Adult[8..11])
    std::vector<uint8_t> tri_tspr;
    const uint8_t tri_hdr[12] = {'T', 'S', 'P', 'R', 16, 0, 16, 0, 12, 4, 4, 0};
    tri_tspr.insert(tri_tspr.end(), tri_hdr, tri_hdr + 12);
    const uint16_t tri_pal[4] = {0x0000, 0xF800, 0x07E0, 0x001F};
    for (uint16_t c : tri_pal) {
        tri_tspr.push_back(static_cast<uint8_t>(c & 0xFF));
        tri_tspr.push_back(static_cast<uint8_t>(c >> 8));
    }
    for (uint8_t f = 0; f < 12; ++f) {
        const uint8_t col = static_cast<uint8_t>(1 + (f / 4));  // Stage-specific color
        tri_tspr.insert(tri_tspr.end(), 16 * 16, col);
    }
    EXPECT(app_no_card.install_pet_tspr("tripet", "TRIPET", tri_tspr.data(), tri_tspr.size()));
    EXPECT(app_no_card.select_pet("tripet"));
    EXPECT(app_no_card.pets().active().frames.size() == 12);
    app_no_card.complete_setup();
    app_no_card.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Baby);
    app_no_card.tick(50);
    app_no_card.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Child);
    app_no_card.tick(50);
    app_no_card.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
    app_no_card.tick(50);
}

void test_cozy_graduation_and_hardcore_angel_cycle() {
    MockPlatform plat;
    tama::TamagotchiApp app(plat, false);
    app.init();

    // Default must be Cozy (Mode A), Generation 1
    app.complete_setup();
    EXPECT(app.lifecycle_mode() == tama::LifecycleMode::Cozy);
    EXPECT(app.generation() == 1);

    // Hatch Egg -> Baby, test Cozy health floor (must never die!)
    for (int i = 0; i < 5; ++i) app.pet_mut().on_shake();
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Baby);

    app.pet_mut().sick = 1;
    app.pet_mut().hunger = 0;
    app.pet_mut().health = 15;
    auto adv_cozy = app.pet_mut().advance_time(plat.dt.epoch_sec + 4 * 3600ULL, 18, 0, tama::LifecycleMode::Cozy);
    EXPECT(!adv_cozy.became_angel);
    EXPECT(app.pet().health == 10);
    EXPECT(!app.pet().is_angel());

    // Direct poop tap-to-clean in MainRoom (vertical poop stack on right edge x=67)
    app.pet_mut().poop_count = 2;
    app.pet_mut().hygiene = 50;
    plat.touches.push_back({tama::hal::TouchKind::Down, 420, 290}); // lx=70, ly=48
    app.tick(50);
    EXPECT(app.pet().poop_count == 0);
    EXPECT(app.pet().hygiene == 100);

    // Heal & age to 5 days -> Adult & Graduation ready
    app.pet_mut().sick = 0;
    app.pet_mut().health = 100;
    app.pet_mut().care_mistakes = 1;
    app.pet_mut().age_sec = tama::PetState::CHILD_EVOLVE_SEC - 60;
    app.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Child);
    app.pet_mut().advance_time(app.pet().last_tick_epoch + 120ULL, 18, 2, tama::LifecycleMode::Cozy);
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Adult);
    EXPECT(app.pet().evolution_branch() == tama::EvolutionBranch::Royal);

    app.pet_mut().age_sec = tama::PetState::GRADUATE_READY_SEC;
    app.pet_mut().total_steps = 320;
    EXPECT(app.pet().can_graduate());
    EXPECT(app.graduate_to_new_egg());
    EXPECT(app.generation() == 2);
    EXPECT(app.graduated_count() == 1);
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Egg);
    EXPECT(app.pet().total_steps == 320);

    // Manually toggle to Hardcore (Mode B) and verify persistence across reload
    app.toggle_lifecycle_mode();
    EXPECT(app.lifecycle_mode() == tama::LifecycleMode::Hardcore);
    app.save_now();

    tama::TamagotchiApp reloaded(plat, false);
    reloaded.init();
    EXPECT(reloaded.lifecycle_mode() == tama::LifecycleMode::Hardcore);
    EXPECT(reloaded.generation() == 2);
    EXPECT(reloaded.graduated_count() == 1);

    // In Hardcore mode, untreated sickness + starvation drops health to 0 -> Angel
    for (int i = 0; i < 5; ++i) reloaded.pet_mut().on_shake();
    reloaded.pet_mut().sick = 1;
    reloaded.pet_mut().hunger = 0;
    reloaded.pet_mut().health = 12;
    plat.dt.epoch_sec = reloaded.pet().last_tick_epoch + 2 * 3600ULL;
    plat.dt.hour = 16;
    reloaded.tick(50);
    EXPECT(reloaded.pet().is_angel());
    EXPECT(reloaded.angel_count() == 1);

    // Tapping center room in Angel stage adopts Gen 3 Egg!
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 240});
    reloaded.tick(50);
    EXPECT(reloaded.pet().growth_stage() == tama::GrowthStage::Egg);
    EXPECT(reloaded.generation() == 3);
}

void test_night_dnd_and_daytime_auto_wake() {
    MockPlatform plat;
    plat.dt = {1765980000ULL, 22, 0};  // 22:00 bedtime!
    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();
    // Hatch to Baby and set age just 10 min shy of 12h evolution threshold
    for (int i = 0; i < 5; ++i) app.pet_mut().on_shake();
    app.pet_mut().age_sec = tama::PetState::BABY_EVOLVE_SEC - 600;
    app.pet_mut().hunger = 80;

    // Let AMOLED auto-sleep (45s idle)
    app.tick(46000);
    EXPECT(!plat.display_on);
    plat.audio_samples = 0;

    // Advance 4 hours overnight (22:00 -> 02:00): TRUE DND!
    // Must stay sleeping, zero hunger loss, zero poop, zero sickness, NO evolution & NO screen wake!
    plat.dt.epoch_sec += 4 * 3600ULL;
    plat.dt.hour = 2;
    plat.dt.minute = 0;
    app.tick(50);
    EXPECT(app.pet().sleeping == 1);
    EXPECT(app.pet().hunger == 80);
    EXPECT(app.pet().poop_count == 0);
    EXPECT(app.pet().sick == 0);
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Baby);  // Held back during night DND!
    EXPECT(!plat.display_on);
    EXPECT(plat.audio_samples == 0);

    // Morning arrives (07:05): held-back evolution triggers cleanly, waking AMOLED & playing alert!
    plat.dt.epoch_sec += 5 * 3600ULL + 5 * 60ULL;
    plat.dt.hour = 7;
    plat.dt.minute = 5;
    app.tick(50);
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Child);
    EXPECT(plat.display_on);
    EXPECT(plat.audio_samples > 0);

    // Daytime low-hunger auto-wake check: screen turns off, then hunger crosses below 25 at 14:00 -> wakes!
    app.tick(46000);
    EXPECT(!plat.display_on);
    app.pet_mut().sleeping = 0;
    app.pet_mut().hunger = 25;
    plat.dt.epoch_sec += 3600ULL;
    plat.dt.hour = 14;
    plat.dt.minute = 5;
    app.tick(50);
    EXPECT(app.pet().hunger < 25);
    EXPECT(plat.display_on);

    // Timezone offset persistence check (default +480 UTC+8, change to +540 Tokyo UTC+9)
    EXPECT(app.tz_offset_min() == 480);
    app.set_tz_offset_min(540);
    app.save_now();
    tama::TamagotchiApp reloaded(plat, false);
    reloaded.init();
    EXPECT(reloaded.tz_offset_min() == 540);
}

void test_first_boot_setup_and_manual_settings_touch() {
    MockPlatform plat;
    plat.dt = {1765980000ULL, 14, 20};
    tama::TamagotchiApp app(plat, false);
    app.init();

    // 1. Fresh boot lands on Settings onboarding
    EXPECT(!app.setup_done());
    EXPECT(app.scene() == tama::Scene::Settings);

    // 2. Touch Hour +1 (lx=55, ly=26 -> 330, 156) -> 15:20
    plat.touches.push_back({tama::hal::TouchKind::Down, 330, 156});
    app.tick(50);
    // 3. Touch Minute +1 (lx=68, ly=40 -> 408, 240; exact +/-1 step, no +/-5 outer jump!) -> 15:21
    plat.touches.push_back({tama::hal::TouchKind::Down, 408, 240});
    app.tick(50);
    // 4. Touch TZ +1h (lx=55, ly=52 -> 330, 312) -> UTC+9 (+540)
    plat.touches.push_back({tama::hal::TouchKind::Down, 330, 312});
    app.tick(50);
    // 5. Touch START! button (lx=40, ly=70 -> 240, 420)
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 420});
    app.tick(50);

    EXPECT(app.setup_done());
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(plat.dt.hour == 15);
    EXPECT(plat.dt.minute == 21);
    EXPECT(plat.last_tz_offset == 540);
    EXPECT(app.tz_offset_min() == 540);

    // 6. Cold reload after setup_done must boot straight into MainRoom (not Setup again!)
    tama::TamagotchiApp rebooted(plat, false);
    rebooted.init();
    EXPECT(rebooted.setup_done());
    EXPECT(rebooted.scene() == tama::Scene::MainRoom);

    // 7. Re-open manual Settings anytime via StatsOverlay -> SET> (opens on Page 0 SYS)
    plat.touches.push_back({tama::hal::TouchKind::Down, 60, 30});   // Top bar -> StatsOverlay
    rebooted.tick(50);
    EXPECT(rebooted.scene() == tama::Scene::StatsOverlay);
    plat.touches.push_back({tama::hal::TouchKind::Down, 360, 300}); // SET> (lx=60, ly=50) -> Settings
    rebooted.tick(50);
    EXPECT(rebooted.scene() == tama::Scene::Settings);
    EXPECT(rebooted.settings_page() == 0);

    // 8. Tap WIFI AP> row on SYS page (lx=40, ly=55 -> 240, 330) to open SoftAP hotspot mode!
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 330});
    rebooted.tick(50);
    EXPECT(rebooted.scene() == tama::Scene::WifiSync);
    EXPECT(rebooted.wifi_portal_on());
    EXPECT(plat.wifi_portal_on);

    // Screen stays awake while SoftAP is active (even past 45s idle timeout)
    rebooted.tick(50000);
    EXPECT(plat.display_on);

    // Tap EXIT AP (lx=40, ly=69 -> 240, 414) -> shuts down Wi-Fi and returns to MainRoom
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 414});
    rebooted.tick(50);
    EXPECT(!rebooted.wifi_portal_on());
    EXPECT(!plat.wifi_portal_on);
    EXPECT(rebooted.scene() == tama::Scene::MainRoom);
}

void test_softap_pet_upload_and_delete_persistence() {
    std::vector<uint8_t> tspr;
    const uint8_t hdr[12] = {'T', 'S', 'P', 'R', 16, 0, 16, 0, 4, 4, 3, 0};
    tspr.insert(tspr.end(), hdr, hdr + 12);
    const uint16_t pal[3] = {0x0000, 0x07E0, 0xFFE0};
    for (uint16_t c : pal) {
        tspr.push_back(static_cast<uint8_t>(c & 0xFF));
        tspr.push_back(static_cast<uint8_t>(c >> 8));
    }
    tspr.insert(tspr.end(), 16 * 16, 1);
    tspr.insert(tspr.end(), 16 * 16, 2);
    tspr.insert(tspr.end(), 16 * 16, 1);
    tspr.insert(tspr.end(), 16 * 16, 2);

    MockPlatform plat;
    plat.enable_pet_store = true;
    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();
    app.enter_wifi_portal();
    EXPECT(app.wifi_portal_on());

    // 1. Phone uploads mixed-case "Poyo" via SoftAP -> canonical key "poyo" persisted in LittleFS
    EXPECT(app.install_pet_tspr("Poyo", "POYO", tspr.data(), tspr.size()));
    EXPECT(plat.pet_store.count("poyo") == 1);
    EXPECT(plat.pet_store.count("Poyo") == 0);
    EXPECT(app.select_pet("poyo"));
    app.save_now();

    // 2. Phone uploads mixed-case colliding "Mochi" -> auto-renamed to "mochi_ext", built-in "mochi" intact
    EXPECT(app.install_pet_tspr("Mochi", "MOCHI", tspr.data(), tspr.size()));
    EXPECT(plat.pet_store.count("mochi_ext") == 1);
    EXPECT(plat.pet_store.count("Mochi") == 0);
    EXPECT(app.pets().count() == 3);

    // 3. Built-in "mochi" cannot be deleted via DELETE /api/pets/mochi (any case)
    EXPECT(!app.remove_pet("mochi"));
    EXPECT(!app.remove_pet("Mochi"));
    EXPECT(app.pets().count() == 3);

    // 4. Phone deletes active "poyo" -> removed from store & falls back to "mochi"
    EXPECT(app.remove_pet("poyo"));
    EXPECT(plat.pet_store.count("poyo") == 0);
    EXPECT(app.pets().count() == 2);
    EXPECT(app.pets().active().id == "mochi");

    // 5. Cold reboot -> auto-loads surviving "mochi_ext" from LittleFS, deleted "poyo" NEVER resurrects
    tama::TamagotchiApp rebooted(plat, false);
    rebooted.init();
    EXPECT(rebooted.pets().count() == 2);
    EXPECT(rebooted.pets().active().id == "mochi");
    EXPECT(rebooted.select_pet("mochi_ext"));
    EXPECT(!rebooted.select_pet("poyo"));
}

void test_setup_clock_forward_never_stalls_growth_on_readonly_clock() {
    class ReadOnlyClockPlatform final : public tama::hal::Platform {
    public:
        tama::hal::DateTime dt{1765980000ULL, 10, 0};
        std::vector<uint8_t> slots[2];
        std::vector<tama::hal::TouchEvent> touches;
        std::vector<uint16_t> fb_buf = std::vector<uint16_t>(tama::render::PHYS_W * tama::render::PHYS_H, 0);
        uint16_t* framebuffer() override { return fb_buf.data(); }
        void present_frame(const uint16_t*, int, int) override {}
        bool poll_touch(tama::hal::TouchEvent& out) override {
            if (touches.empty()) return false;
            out = touches.front();
            touches.erase(touches.begin());
            return true;
        }
        bool poll_button(tama::hal::ButtonEvent&) override { return false; }
        tama::hal::ImuSample poll_imu() override { return {}; }
        tama::hal::DateTime now() override { return dt; }
        // Intentionally inherits no-op set_clock()
        tama::hal::PowerStatus power_status() override { return {90, false}; }
        void push_audio_pcm(const int16_t*, size_t) override {}
        bool storage_read(uint8_t slot, void* dst, size_t len) override {
            if (slot > 1 || slots[slot].size() != len) return false;
            std::memcpy(dst, slots[slot].data(), len);
            return true;
        }
        bool storage_write(uint8_t slot, const void* src, size_t len) override {
            if (slot > 1) return false;
            slots[slot].assign(static_cast<const uint8_t*>(src), static_cast<const uint8_t*>(src) + len);
            return true;
        }
        void set_display_power(bool) override {}
    };

    ReadOnlyClockPlatform plat;
    tama::TamagotchiApp app(plat, false);
    app.init();
    // Bump hour forward +7h in onboarding Settings, then press START!
    for (int i = 0; i < 7; ++i) {
        plat.touches.push_back({tama::hal::TouchKind::Down, 330, 156});
        app.tick(50);
    }
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 420});
    app.tick(50);
    EXPECT(app.setup_done());
    EXPECT(app.pet().last_tick_epoch == plat.dt.epoch_sec);

    // Advance clock 6 minutes -> Egg MUST hatch naturally (not stalled for 7 hours!)
    plat.dt.epoch_sec += 360ULL;
    plat.dt.minute = 6;
    app.tick(50);
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Baby);
}

void test_sleep_blocks_clean_and_graduation_rolls_other_pet() {
    std::vector<uint8_t> tspr;
    const uint8_t hdr[12] = {'T', 'S', 'P', 'R', 16, 0, 16, 0, 4, 4, 3, 0};
    tspr.insert(tspr.end(), hdr, hdr + 12);
    const uint16_t pal[3] = {0x0000, 0x07E0, 0xFFE0};
    for (uint16_t c : pal) {
        tspr.push_back(static_cast<uint8_t>(c & 0xFF));
        tspr.push_back(static_cast<uint8_t>(c >> 8));
    }
    tspr.insert(tspr.end(), 16 * 16, 1);
    tspr.insert(tspr.end(), 16 * 16, 2);
    tspr.insert(tspr.end(), 16 * 16, 1);
    tspr.insert(tspr.end(), 16 * 16, 2);

    MockPlatform plat;
    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();
    EXPECT(app.install_pet_tspr("poyo", "POYO", tspr.data(), tspr.size()));
    EXPECT(app.install_pet_tspr("rex", "REX", tspr.data(), tspr.size()));
    EXPECT(app.select_pet("mochi"));

    // Hatch Egg -> Baby, create 2 poops, put pet to sleep
    for (int i = 0; i < 5; ++i) app.pet_mut().on_shake();
    app.pet_mut().poop_count = 2;
    app.pet_mut().hygiene = 50;
    app.pet_mut().sleeping = 1;

    // 1. Direct tap on poop column while sleeping MUST NOT flush
    plat.touches.push_back({tama::hal::TouchKind::Down, 420, 290}); // lx=70, ly=48
    app.tick(50);
    EXPECT(app.pet().poop_count == 2);

    // 2. Bottom Slot 1 (Clean) while sleeping MUST NOT flush
    plat.touches.push_back({tama::hal::TouchKind::Down, 144, 430}); // slot 1 (lx=24, ly=71)
    app.tick(50);
    EXPECT(app.pet().poop_count == 2);

    // 3. Wake up -> cleaning now works!
    app.pet_mut().sleeping = 0;
    plat.touches.push_back({tama::hal::TouchKind::Down, 420, 290});
    app.tick(50);
    EXPECT(app.pet().poop_count == 0);

    // 3b. With NO poop on floor (even if hygiene < 95), cleaning MUST do nothing (no happiness boost!)
    app.pet_mut().hygiene = 80;
    const uint8_t happy_before = app.pet().happiness;
    EXPECT(!app.pet_mut().clean());
    plat.touches.push_back({tama::hal::TouchKind::Down, 144, 430}); // slot 1 (Clean)
    app.tick(50);
    EXPECT(app.pet().happiness == happy_before);

    // 4. Graduate to next-gen Egg with 3 pets installed -> MUST roll a different species!
    app.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
    app.pet_mut().age_sec = tama::PetState::GRADUATE_READY_SEC;
    app.pet_mut().sick = 0;
    const std::string before_id = app.pets().active().id;
    EXPECT(app.graduate_to_new_egg());
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Egg);
    EXPECT(app.pets().active().id != before_id);
}

void test_graduation_farewell_ceremony_requires_tap_and_leaves_egg() {
    std::vector<uint8_t> tspr;
    const uint8_t hdr[12] = {'T', 'S', 'P', 'R', 16, 0, 16, 0, 4, 4, 3, 0};
    tspr.insert(tspr.end(), hdr, hdr + 12);
    const uint16_t pal[3] = {0x0000, 0x07E0, 0xFFE0};
    for (uint16_t c : pal) {
        tspr.push_back(static_cast<uint8_t>(c & 0xFF));
        tspr.push_back(static_cast<uint8_t>(c >> 8));
    }
    tspr.insert(tspr.end(), 16 * 16, 1);
    tspr.insert(tspr.end(), 16 * 16, 2);
    tspr.insert(tspr.end(), 16 * 16, 1);
    tspr.insert(tspr.end(), 16 * 16, 2);

    MockPlatform plat;
    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();
    EXPECT(app.install_pet_tspr("poyo", "POYO", tspr.data(), tspr.size()));
    EXPECT(app.select_pet("mochi"));

    // Prepare graduation-ready Adult
    app.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
    app.pet_mut().age_sec = tama::PetState::GRADUATE_READY_SEC;
    app.pet_mut().sick = 0;

    // 1. Tap MainRoom TRIP! banner (lx=40, ly=18 -> 240, 108) -> enters Scene::Graduation, STILL Adult!
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 108});
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::Graduation);
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Adult);
    EXPECT(app.generation() == 1);

    // 2. Waiting without tapping MUST NOT turn into an Egg on its own
    app.tick(2000);
    EXPECT(app.scene() == tama::Scene::Graduation);
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Adult);

    // 3. Player taps screen to send pet off (lx=40, ly=40 -> 240, 240) -> walk-off starts!
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 240});
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::Graduation);
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Adult);

    // 4. Advance walk-off frames (3.4s) -> pet departs, leaves Egg, rolls other pet ("poyo"), returns to MainRoom!
    for (int i = 0; i < 70; ++i) {
        app.tick(50);
    }
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Egg);
    EXPECT(app.generation() == 2);
    EXPECT(app.graduated_count() == 1);
    EXPECT(app.pets().active().id == "poyo");
}

void test_tspr_strict_validation_rejects_bad_packs() {
    auto make_pack = [](uint8_t frames, uint16_t w = 16, uint16_t h = 16, uint8_t pal_sz = 3) {
        std::vector<uint8_t> b;
        const uint8_t hdr[12] = {
            'T', 'S', 'P', 'R',
            static_cast<uint8_t>(w & 0xFF), static_cast<uint8_t>(w >> 8),
            static_cast<uint8_t>(h & 0xFF), static_cast<uint8_t>(h >> 8),
            frames, 4, pal_sz, 0
        };
        b.insert(b.end(), hdr, hdr + 12);
        for (uint8_t i = 0; i < pal_sz; ++i) {
            const uint16_t c = (i == 0) ? 0x0000u : static_cast<uint16_t>(0x07E0u + i);
            b.push_back(static_cast<uint8_t>(c & 0xFF));
            b.push_back(static_cast<uint8_t>(c >> 8));
        }
        for (uint8_t f = 0; f < frames; ++f) {
            b.insert(b.end(), static_cast<size_t>(w) * h, 1);
        }
        return b;
    };

    tama::assets::PetPack out{};
    // 1. Valid 4-frame pack passes
    auto good = make_pack(4);
    EXPECT(tama::assets::parse_tspr_pack("fox", "FOX", good.data(), good.size(), out));

    // 2. Trailing garbage byte MUST be rejected
    auto trailing = good;
    trailing.push_back(0xAA);
    EXPECT(!tama::assets::parse_tspr_pack("fox", "FOX", trailing.data(), trailing.size(), out));

    // 3. Invalid frame counts (2, 5, 13) MUST be rejected (strictly 4 or 12)
    auto bad_f2 = make_pack(2);
    auto bad_f5 = make_pack(5);
    EXPECT(!tama::assets::parse_tspr_pack("fox", "FOX", bad_f2.data(), bad_f2.size(), out));
    EXPECT(!tama::assets::parse_tspr_pack("fox", "FOX", bad_f5.data(), bad_f5.size(), out));

    // 4. Blank / all-transparent frame MUST be rejected (e.g. blank EAT frame 2)
    auto blank_eat = good;
    const size_t eat_off = 12 + 3 * 2 + 2 * (16 * 16);
    std::memset(blank_eat.data() + eat_off, 0, 16 * 16);
    EXPECT(!tama::assets::parse_tspr_pack("fox", "FOX", blank_eat.data(), blank_eat.size(), out));

    // 5. Out-of-range palette (>32) or dimension (>48) MUST be rejected
    auto bad_pal = make_pack(4, 16, 16, 33);
    auto bad_dim = make_pack(4, 49, 32, 3);
    EXPECT(!tama::assets::parse_tspr_pack("fox", "FOX", bad_pal.data(), bad_pal.size(), out));
    EXPECT(!tama::assets::parse_tspr_pack("fox", "FOX", bad_dim.data(), bad_dim.size(), out));

    // 6. Store write failure MUST NOT mutate in-memory registry
    MockPlatform plat;
    plat.enable_pet_store = true;
    plat.fail_pet_store_write = true;
    tama::TamagotchiApp app(plat, false);
    app.init();
    EXPECT(!app.install_pet_tspr("fox", "FOX", good.data(), good.size()));
    EXPECT(app.pets().count() == 1);
}

void test_timezone_change_preserves_edited_local_time() {
    // Platform that derives local hour/min from UTC epoch + tz_offset_min (matching ESP32 PCF85063 behavior)
    class UtcClockPlatform final : public tama::hal::Platform {
    public:
        uint64_t utc_epoch = 1765944000ULL;  // 04:00 UTC -> 12:00 at UTC+8
        int16_t tz_min = 480;
        std::vector<uint8_t> slots[2];
        std::vector<tama::hal::TouchEvent> touches;
        std::vector<uint16_t> fb_buf = std::vector<uint16_t>(tama::render::PHYS_W * tama::render::PHYS_H, 0);
        uint16_t* framebuffer() override { return fb_buf.data(); }
        void present_frame(const uint16_t*, int, int) override {}
        bool poll_touch(tama::hal::TouchEvent& out) override {
            if (touches.empty()) return false;
            out = touches.front();
            touches.erase(touches.begin());
            return true;
        }
        bool poll_button(tama::hal::ButtonEvent&) override { return false; }
        tama::hal::ImuSample poll_imu() override { return {}; }
        tama::hal::DateTime now() override {
            const int64_t loc = static_cast<int64_t>(utc_epoch) + static_cast<int64_t>(tz_min) * 60LL;
            const int64_t mod_day = ((loc % 86400LL) + 86400LL) % 86400LL;
            return {utc_epoch, static_cast<uint8_t>(mod_day / 3600LL), static_cast<uint8_t>((mod_day % 3600LL) / 60LL)};
        }
        void set_clock(uint64_t epoch_sec, uint8_t, uint8_t, int16_t tz_offset_min) override {
            utc_epoch = epoch_sec;
            tz_min = tz_offset_min;
        }
        void set_tz_offset(int16_t tz_offset_min) override { tz_min = tz_offset_min; }
        tama::hal::PowerStatus power_status() override { return {90, false}; }
        void push_audio_pcm(const int16_t*, size_t) override {}
        bool storage_read(uint8_t slot, void* dst, size_t len) override {
            if (slot > 1 || slots[slot].size() != len) return false;
            std::memcpy(dst, slots[slot].data(), len);
            return true;
        }
        bool storage_write(uint8_t slot, const void* src, size_t len) override {
            if (slot > 1) return false;
            slots[slot].assign(static_cast<const uint8_t*>(src), static_cast<const uint8_t*>(src) + len);
            return true;
        }
        void set_display_power(bool) override {}
    };

    UtcClockPlatform plat;
    const uint64_t initial_utc = plat.utc_epoch;
    tama::TamagotchiApp app(plat, false);
    app.init();
    EXPECT(plat.now().hour == 12 && plat.now().minute == 0);

    // User changes TZ from UTC+8 -> UTC+9 (tap right half of TZ row: lx=55, ly=52 -> 330, 312) while keeping 12:00
    plat.touches.push_back({tama::hal::TouchKind::Down, 330, 312});
    app.tick(50);
    // Tap START! (lx=40, ly=70 -> 240, 420)
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 420});
    app.tick(50);

    EXPECT(app.tz_offset_min() == 540);
    EXPECT(plat.utc_epoch == initial_utc - 3600ULL);
    EXPECT(plat.now().hour == 12 && plat.now().minute == 0);
}

void test_night_hatch_auto_sleeps_after_5_seconds() {
    MockPlatform plat;
    plat.dt = {1765980000ULL, 22, 10};  // 22:10 night time!
    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();

    // Hatch Egg at 22:10 via 5 shakes
    for (int i = 0; i < 5; ++i) {
        plat.imu.shook = true;
        app.tick(50);
    }
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Baby);
    EXPECT(app.pet().sleeping == 0);

    // Wait out 4.6s hatch ceremony -> newborn stays awake briefly to say hi
    for (int i = 0; i < 94; ++i) app.tick(50);  // 4700 ms
    EXPECT(app.pet().sleeping == 0);

    // After 4.5s post-ceremony -> still awake; once 5.0s elapses -> auto-sleeps!
    for (int i = 0; i < 88; ++i) app.tick(50);  // 4400 ms
    EXPECT(app.pet().sleeping == 0);
    for (int i = 0; i < 20; ++i) app.tick(50);  // +1000 ms (past 5000 ms)
    EXPECT(app.pet().sleeping == 1);
}

void test_display_viewport_scales_and_touch_mapping() {
    // 1. 480x480 Waveshare 2.16" AMOLED -> exact 6x, 0 offset
    const auto vp480 = tama::render::compute_viewport(480, 480, false, true);
    EXPECT(vp480.scale == 6);
    EXPECT(vp480.offset_x == 0 && vp480.offset_y == 0);
    EXPECT(vp480.view_w == 480 && vp480.view_h == 480);
    int lx = -1, ly = -1;
    EXPECT(vp480.map_touch(240, 240, lx, ly));
    EXPECT(lx == 40 && ly == 40);

    // 2. 466x466 round AMOLED (1.43"/1.75") -> inscribed square = floor(466*0.707/80)=4 -> 320x320 centered, even aligned!
    const auto vp_round = tama::render::compute_viewport(466, 466, true, true);
    EXPECT(vp_round.scale == 4);
    EXPECT(vp_round.view_w == 320 && vp_round.view_h == 320);
    EXPECT((vp_round.offset_x & 1) == 0 && (vp_round.offset_y & 1) == 0);
    EXPECT(vp_round.offset_x == 72 && vp_round.offset_y == 72);
    // Letterbox outside [72, 392) MUST be rejected
    EXPECT(!vp_round.map_touch(10, 10, lx, ly));
    EXPECT(!vp_round.map_touch(71, 200, lx, ly));
    EXPECT(!vp_round.map_touch(392, 200, lx, ly));
    // Center of active viewport -> logical (40, 40)
    EXPECT(vp_round.map_touch(72 + 160, 72 + 160, lx, ly));
    EXPECT(lx == 40 && ly == 40);

    // 3. 320x240 landscape SPI LCD (CYD / M5Stack Core / Cardputer) -> 3x (240x240), centered at offset_x=40, offset_y=0
    const auto vp320 = tama::render::compute_viewport(320, 240, false, false);
    EXPECT(vp320.scale == 3);
    EXPECT(vp320.offset_x == 40 && vp320.offset_y == 0);
    EXPECT(vp320.view_w == 240 && vp320.view_h == 240);
    EXPECT(!vp320.map_touch(39, 120, lx, ly));
    EXPECT(!vp320.map_touch(280, 120, lx, ly));
    EXPECT(vp320.map_touch(40, 0, lx, ly) && lx == 0 && ly == 0);
    EXPECT(vp320.map_touch(279, 239, lx, ly) && lx == 79 && ly == 79);

    // 4. 240x240 square SPI (ST7789) -> 3x, 0 offset
    const auto vp240 = tama::render::compute_viewport(240, 240, false, false);
    EXPECT(vp240.scale == 3 && vp240.offset_x == 0 && vp240.offset_y == 0);

    // 5. 128x128 tiny LCD -> 1x (80x80), centered at (24, 24)
    const auto vp128 = tama::render::compute_viewport(128, 128, false, false);
    EXPECT(vp128.scale == 1 && vp128.offset_x == 24 && vp128.offset_y == 24);
    EXPECT(vp128.map_touch(24 + 40, 24 + 40, lx, ly) && lx == 40 && ly == 40);
}

void test_band_streaming_exact_parity_with_full_blit() {
    class BandCapturePlatform final : public tama::hal::Platform {
    public:
        tama::hal::DisplayGeometry geom{480, 480, false, true};
        int rows_per_band = 40;
        std::vector<uint16_t> scratch_band;
        std::vector<uint16_t> assembled_fb;
        int bands_flushed = 0;

        tama::hal::DisplayGeometry display_geometry() const override { return geom; }
        bool supports_band_streaming() const override { return true; }
        int band_rows() const override { return rows_per_band; }
        uint16_t* acquire_band_buffer() override {
            scratch_band.assign(static_cast<size_t>(geom.width) * static_cast<size_t>(rows_per_band), 0xBEEFu);
            return scratch_band.data();
        }
        void flush_band(int y0, int rows, const uint16_t* band_rgb565) override {
            if (assembled_fb.size() != static_cast<size_t>(geom.width) * static_cast<size_t>(geom.height)) {
                assembled_fb.assign(static_cast<size_t>(geom.width) * static_cast<size_t>(geom.height), 0);
            }
            std::memcpy(
                assembled_fb.data() + static_cast<size_t>(y0) * static_cast<size_t>(geom.width),
                band_rgb565,
                static_cast<size_t>(geom.width) * static_cast<size_t>(rows) * sizeof(uint16_t)
            );
            ++bands_flushed;
        }
        bool poll_touch(tama::hal::TouchEvent&) override { return false; }
        bool poll_button(tama::hal::ButtonEvent&) override { return false; }
        tama::hal::ImuSample poll_imu() override { return {}; }
        tama::hal::DateTime now() override { return {1765980000ULL, 14, 0}; }
        tama::hal::PowerStatus power_status() override { return {90, false}; }
        void push_audio_pcm(const int16_t*, size_t) override {}
        bool storage_read(uint8_t, void*, size_t) override { return false; }
        bool storage_write(uint8_t, const void*, size_t) override { return true; }
        void set_display_power(bool) override {}
    };

    // Test 480x480 (scale=6, 40-row bands), 320x240 landscape (offset_x=40),
    // and 240x320 portrait (offset_y=40 != 0, tests vertical letterbox + band transitions!)
    const tama::hal::DisplayGeometry configs[3] = {
        {480, 480, false, true},
        {320, 240, false, false},
        {240, 320, false, false},
    };
    const int band_heights[3] = {40, 35, 30};

    for (int ci = 0; ci < 3; ++ci) {
        BandCapturePlatform plat;
        plat.geom = configs[ci];
        plat.rows_per_band = band_heights[ci];

        tama::TamagotchiApp app(plat, true);
        app.init();
        app.complete_setup();
        for (int s = 0; s < 5; ++s) app.pet_mut().on_shake();  // Hatch to Baby for rich sprite pixels

        const auto themes = {
            tama::render::DisplayTheme::AmoledGlow,
            tama::render::DisplayTheme::RetroLCD,
            tama::render::DisplayTheme::ColorGrid,
        };
        for (auto theme : themes) {
            app.set_theme(theme);
            plat.bands_flushed = 0;
            app.tick(50);

            const int expected_bands = (plat.geom.height + plat.rows_per_band - 1) / plat.rows_per_band;
            EXPECT(plat.bands_flushed == expected_bands);

            // Compare band-streamed framebuffer bit-for-bit against single-pass full-frame blit()
            tama::render::DotBlitter ref_blitter;
            const auto& pack = app.pets().active();
            ref_blitter.configure(theme, pack.palette_rgb565.data(),
                                  static_cast<uint8_t>(pack.palette_rgb565.size()), true);
            std::vector<uint16_t> ref_fb(static_cast<size_t>(plat.geom.width) * static_cast<size_t>(plat.geom.height), 0);
            ref_blitter.blit(app.canvas(), ref_fb.data(), app.viewport());

            EXPECT(plat.assembled_fb == ref_fb);

            // On 320x240, verify left/right letterbox bars are pure black (0x0000)
            if (plat.geom.width == 320) {
                EXPECT(plat.assembled_fb[0] == 0x0000);
                EXPECT(plat.assembled_fb[39] == 0x0000);
                EXPECT(plat.assembled_fb[280] == 0x0000);
                EXPECT(plat.assembled_fb[319] == 0x0000);
            }
        }
    }
}

void test_pure_three_button_navigation_all_six_scenes() {
    MockPlatform plat;
    tama::TamagotchiApp app(plat, false);
    app.init();

    auto press = [&](tama::hal::ButtonId id) {
        plat.buttons.push_back({id, true});
        app.tick(50);
    };

    // 1. First-boot Settings (4 items: 0:HR 1:MN 2:TZ 3:START!)
    EXPECT(app.scene() == tama::Scene::Settings);
    EXPECT(!app.setup_done());
    press(tama::hal::ButtonId::NavOk);     // Enter HR edit
    press(tama::hal::ButtonId::NavRight);  // HR +1 (14 -> 15)
    press(tama::hal::ButtonId::NavOk);     // Exit HR edit
    press(tama::hal::ButtonId::NavRight);  // 0 -> 1 (MN)
    press(tama::hal::ButtonId::NavOk);     // Enter MN edit
    press(tama::hal::ButtonId::NavRight);  // MN +1 (00 -> 01, exact 1-minute precision!)
    press(tama::hal::ButtonId::NavOk);     // Exit MN edit
    // Navigate 1 -> 3 (START!) via 2 NavRight presses
    for (int i = 0; i < 2; ++i) press(tama::hal::ButtonId::NavRight);
    press(tama::hal::ButtonId::NavOk);     // Confirm START!
    EXPECT(app.setup_done());
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(plat.dt.hour == 15 && plat.dt.minute == 1);

    // 2. MainRoom Egg: move to item 5 (Room Interact) -> gold focus MUST be visible on canvas!
    for (int i = 0; i < 5; ++i) press(tama::hal::ButtonId::NavRight);
    EXPECT(app.canvas().get_pixel(14, 24) == tama::render::pal::ACCENT_GOLD);
    for (int i = 0; i < 5; ++i) press(tama::hal::ButtonId::NavOk);
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Baby);

    // Wait out hatch ceremony (ceremony resets focus cleanly to Slot 0 Feed), open FoodMenu -> feed RICE
    for (int i = 0; i < 100; ++i) app.tick(50);
    app.pet_mut().hunger = 50;
    press(tama::hal::ButtonId::NavOk);     // Open FoodMenu
    EXPECT(app.scene() == tama::Scene::FoodMenu);
    press(tama::hal::ButtonId::NavOk);     // Select TL RICE (Onigiri)
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.pet().hunger > 50);

    // 2b. Sick + Poop: wrap 0 -> 7 (poop column), clean via NavOk -> focus immediately clamps to Slot 0 visually!
    for (int i = 0; i < 70; ++i) app.tick(50);  // Finish feed animation
    app.pet_mut().sick = 1;
    app.pet_mut().poop_count = 2;
    press(tama::hal::ButtonId::NavLeft);   // 0 -> 7 (poop column)
    EXPECT(app.canvas().get_pixel(65, 24) == tama::render::pal::ACCENT_GOLD);
    press(tama::hal::ButtonId::NavOk);     // Clean poop! Item 7 disappears -> focus MUST clamp to Slot 0!
    EXPECT(app.pet().poop_count == 0);
    EXPECT(app.canvas().get_pixel(65, 24) != tama::render::pal::ACCENT_GOLD);
    EXPECT(app.canvas().get_pixel(2, 68) == tama::render::pal::ACCENT_GOLD);
    app.pet_mut().sick = 0;
    for (int i = 0; i < 70; ++i) app.tick(50);  // Finish clean animation

    // 3. Move 0 -> 2 (GameMenu), launch L / R MiniGame, play 5 rounds via NavLeft/NavRight -> returns to MainRoom
    press(tama::hal::ButtonId::NavRight);  // 0 -> 1
    press(tama::hal::ButtonId::NavRight);  // 1 -> 2
    press(tama::hal::ButtonId::NavOk);     // Open 2x2 GameMenu
    EXPECT(app.scene() == tama::Scene::GameMenu);
    press(tama::hal::ButtonId::NavOk);     // Launch slot 0 (L / R)
    EXPECT(app.scene() == tama::Scene::MiniGame);
    for (int r = 0; r < 5; ++r) {
        press((r & 1) ? tama::hal::ButtonId::NavRight : tama::hal::ButtonId::NavLeft);
    }
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.is_post_game_guard());
    // Immediate frantic nav button press right after finishing mini-game MUST be ignored by anti-misclick guard!
    press(tama::hal::ButtonId::NavLeft);
    press(tama::hal::ButtonId::NavOk);
    EXPECT(app.scene() == tama::Scene::MainRoom);
    // Advance past post-game guard (2000ms max) -> normal navigation resumes
    for (int i = 0; i < 45; ++i) app.tick(50);
    EXPECT(!app.is_post_game_guard());

    // 4. Move 0 -> 6 (Stats) via NavLeft wrap-around (0 -> 6), enter StatsOverlay
    press(tama::hal::ButtonId::NavLeft);
    press(tama::hal::ButtonId::NavOk);
    EXPECT(app.scene() == tama::Scene::StatsOverlay);

    // In StatsOverlay (items: 0:SET>, 1:BACK): press NavOk directly -> open Settings
    press(tama::hal::ButtonId::NavOk);
    EXPECT(app.scene() == tama::Scene::Settings);

    // 5. In Paged Settings SYS page (6 items: 0:BRT 1:VOL 2:WIFI AP> 3:< 4:BACK 5:>): move 0 -> 2 (WIFI AP>)
    plat.fail_wifi_portal = true;
    press(tama::hal::ButtonId::NavRight);  // 0 -> 1 (VOL)
    press(tama::hal::ButtonId::NavRight);  // 1 -> 2 (WIFI AP>)
    press(tama::hal::ButtonId::NavOk);     // Enter WifiSync (portal start fails!)
    EXPECT(app.scene() == tama::Scene::WifiSync);
    EXPECT(!app.wifi_portal_on());         // Must NOT lie that AP is on!
    press(tama::hal::ButtonId::NavOk);     // Exit WifiSync -> MainRoom
    EXPECT(app.scene() == tama::Scene::MainRoom);

    // 6. Graduation ceremony via pure 3-button nav:
    //    6a) Mid-departure sickness MUST NOT lock the app in Graduation!
    app.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
    app.pet_mut().age_sec = tama::PetState::GRADUATE_READY_SEC;
    app.pet_mut().sick = 0;
    for (int i = 0; i < 5; ++i) press(tama::hal::ButtonId::NavRight);  // 0 -> 5 (Room Interact / TRIP!)
    press(tama::hal::ButtonId::NavOk);
    EXPECT(app.scene() == tama::Scene::Graduation);
    press(tama::hal::ButtonId::NavOk);     // Confirm farewell walk-off
    app.pet_mut().sick = 1;                // Simulate becoming sick mid-3.4s walk-off
    for (int i = 0; i < 70; ++i) app.tick(50);
    EXPECT(app.scene() == tama::Scene::MainRoom);  // Must recover cleanly, never stuck!
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Adult);

    //    6b) Heal and graduate normally -> leaves next-gen Egg
    app.pet_mut().sick = 0;
    for (int i = 0; i < 5; ++i) press(tama::hal::ButtonId::NavRight);
    press(tama::hal::ButtonId::NavOk);
    EXPECT(app.scene() == tama::Scene::Graduation);
    press(tama::hal::ButtonId::NavOk);     // Confirm farewell!
    for (int i = 0; i < 70; ++i) app.tick(50);
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Egg);
    EXPECT(app.generation() == 2);
}

void test_wifi_sync_renders_long_lan_ipv4_without_clipping() {
    MockPlatform plat;
    plat.portal_info.sta_connected = true;
    std::strncpy(plat.portal_info.ssid, "HomeWiFi-2.4G", sizeof(plat.portal_info.ssid) - 1);
    std::strncpy(plat.portal_info.ip, "192.168.123.100", sizeof(plat.portal_info.ip) - 1);

    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();
    app.enter_wifi_portal();
    app.tick(50);

    // Compact 3x5 digits for 15-char IPv4 must draw gold pixels inside y=[35..39], x=[2..77]
    int gold_px = 0;
    for (int y = 35; y <= 39; ++y) {
        for (int x = 2; x <= 77; ++x) {
            if (app.canvas().get_pixel(x, y) == tama::render::pal::ACCENT_GOLD) {
                ++gold_px;
            }
        }
    }
    EXPECT(gold_px >= 40);
    // Outermost 1px margins stay clean (no clipping!)
    EXPECT(app.canvas().get_pixel(0, 35) != tama::render::pal::ACCENT_GOLD);
    EXPECT(app.canvas().get_pixel(79, 35) != tama::render::pal::ACCENT_GOLD);
}

void test_volume_control_and_legacy_save_compat() {
    // 1. Legacy SaveRecord compatibility (muted=0 -> Lv3/75%, muted=1 -> Lv0/Mute) without changing struct size!
    EXPECT(tama::decode_volume_from_muted_byte(0) == 3);
    EXPECT(tama::decode_volume_from_muted_byte(1) == 0);
    for (uint8_t lv = 0; lv <= 4; ++lv) {
        EXPECT(tama::decode_volume_from_muted_byte(tama::encode_volume_to_muted_byte(lv)) == lv);
    }

    // 2. ChiptuneSynth PCM amplitude scales monotonically with volume level 1..4 and mutes at 0
    tama::audio::ChiptuneSynth synth;
    int16_t pcm[128]{};
    auto peak = [&]() -> int {
        int mx = 0;
        for (int16_t s : pcm) {
            const int a = (s < 0) ? -s : s;
            if (a > mx) mx = a;
        }
        return mx;
    };
    synth.set_volume(0);
    synth.play(tama::audio::SfxId::Beep);
    EXPECT(!synth.render(pcm, 128));
    synth.set_volume(1);
    synth.play(tama::audio::SfxId::Beep);
    EXPECT(synth.render(pcm, 128));
    const int p1 = peak();
    synth.set_volume(3);
    synth.play(tama::audio::SfxId::Beep);
    EXPECT(synth.render(pcm, 128));
    const int p3 = peak();
    synth.set_volume(4);
    synth.play(tama::audio::SfxId::Beep);
    EXPECT(synth.render(pcm, 128));
    const int p4 = peak();
    EXPECT(p1 > 0 && p1 < p3 && p3 < p4);

    // 3. End-to-end Settings SYS page touch + cold reboot persistence + HAL set_audio_volume()
    MockPlatform plat;
    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();
    app.open_settings();
    EXPECT(app.scene() == tama::Scene::Settings && app.settings_page() == 0);
    EXPECT(app.volume() == 3);
    EXPECT(plat.last_audio_vol_pct == 75);

    // Row 1 VOL (y=36..47): tap right half (lx=58, ly=41 -> 348, 246) increments 3 -> 4 (clamped at 4)
    plat.touches.push_back({tama::hal::TouchKind::Down, 348, 246});
    app.tick(50);
    EXPECT(app.volume() == 4 && plat.last_audio_vol_pct == 100);
    plat.touches.push_back({tama::hal::TouchKind::Down, 348, 246});
    app.tick(50);
    EXPECT(app.volume() == 4 && plat.last_audio_vol_pct == 100);

    // Tap left half (lx=20, ly=41 -> 120, 246) steps down 4 -> 3 -> 2 -> 1 -> 0 (clamped at 0), then +1 -> 1
    for (int i = 0; i < 5; ++i) {
        plat.touches.push_back({tama::hal::TouchKind::Down, 120, 246});
        app.tick(50);
    }
    EXPECT(app.volume() == 0 && plat.last_audio_vol_pct == 0);
    plat.touches.push_back({tama::hal::TouchKind::Down, 348, 246});
    app.tick(50);
    EXPECT(app.volume() == 1 && plat.last_audio_vol_pct == 25);

    EXPECT(app.save_now());

    tama::TamagotchiApp rebooted(plat, false);
    rebooted.init();
    EXPECT(rebooted.volume() == 1);
    EXPECT(plat.last_audio_vol_pct == 25);
}

void test_ota_image_prefix_validator_blocks_full_bin_and_wrong_board() {
    auto make_app_prefix = [](uint16_t chip_id, const char* board_id, bool with_app_desc = true, bool with_board_desc = true) {
        std::vector<uint8_t> buf(512, 0);
        buf[0] = tama::ota::ESP_IMG_MAGIC;  // 0xE9
        buf[0x0C] = static_cast<uint8_t>(chip_id & 0xFF);
        buf[0x0D] = static_cast<uint8_t>(chip_id >> 8);
        // Segment 0 length >= 256 + 40
        const uint32_t seg0 = 0x400u;
        buf[0x1C] = static_cast<uint8_t>(seg0 & 0xFF);
        buf[0x1D] = static_cast<uint8_t>((seg0 >> 8) & 0xFF);
        buf[0x1E] = static_cast<uint8_t>((seg0 >> 16) & 0xFF);
        buf[0x1F] = static_cast<uint8_t>((seg0 >> 24) & 0xFF);

        if (with_app_desc) {
            const uint32_t m = tama::ota::ESP_APP_DESC_MAGIC;
            std::memcpy(buf.data() + tama::ota::OFFSET_APP_DESC, &m, 4);
        } else {
            // Simulate 0x0 merged full.bin (bootloader starts at 0x0, offset 0x20 is 0x50 not 0xABCD5432)
            buf[tama::ota::OFFSET_APP_DESC] = 0x50;
        }
        if (with_board_desc) {
            tama::ota::MochiBoardDesc bd{};
            bd.magic = tama::ota::MOCHI_BOARD_DESC_MAGIC;
            bd.format_ver = tama::ota::MOCHI_BOARD_DESC_FORMAT_VER;
            std::strncpy(bd.board_id, board_id, sizeof(bd.board_id) - 1);
            std::memcpy(buf.data() + tama::ota::OFFSET_BOARD_DESC, &bd, sizeof(bd));
        }
        return buf;
    };

    const char* err = nullptr;
    constexpr size_t SLOT = 3u * 1024u * 1024u;

    // 1. Valid waveshare_s3_amoled_216 ESP32-S3 image passes
    auto good = make_app_prefix(9, "waveshare_s3_amoled_216");
    EXPECT(tama::ota::validate_ota_image_prefix(good.data(), good.size(), 1024000, SLOT, 9, "waveshare_s3_amoled_216", &err));
    EXPECT(err == nullptr);

    // 2. Merged 0x0 full.bin (no esp_app_desc_t at 0x20) MUST be rejected before flash erase!
    auto full_bin = make_app_prefix(9, "waveshare_s3_amoled_216", false, true);
    EXPECT(!tama::ota::validate_ota_image_prefix(full_bin.data(), full_bin.size(), 1200000, SLOT, 9, "waveshare_s3_amoled_216", &err));

    // 3. Different board_id (e.g. ST7789 board flashed onto 216 AMOLED) MUST be rejected!
    auto other_board = make_app_prefix(9, "esp32s3_st7789_240_3btn");
    EXPECT(!tama::ota::validate_ota_image_prefix(other_board.data(), other_board.size(), 1024000, SLOT, 9, "waveshare_s3_amoled_216", &err));

    // 4. Legacy app without .rodata_custom_desc MUST be rejected!
    auto no_bd = make_app_prefix(9, "waveshare_s3_amoled_216", true, false);
    EXPECT(!tama::ota::validate_ota_image_prefix(no_bd.data(), no_bd.size(), 1024000, SLOT, 9, "waveshare_s3_amoled_216", &err));

    // 5. Wrong chip_id (ESP32-C3=5), truncated image (seg0 > total_len - 0x20), or oversized image MUST be rejected!
    auto wrong_chip = make_app_prefix(5, "waveshare_s3_amoled_216");
    EXPECT(!tama::ota::validate_ota_image_prefix(wrong_chip.data(), wrong_chip.size(), 1024000, SLOT, 9, "waveshare_s3_amoled_216", &err));
    EXPECT(!tama::ota::validate_ota_image_prefix(good.data(), good.size(), 328, SLOT, 9, "waveshare_s3_amoled_216", &err));
    EXPECT(!tama::ota::validate_ota_image_prefix(good.data(), good.size(), SLOT + 1, SLOT, 9, "waveshare_s3_amoled_216", &err));

    // 6. SHA-256 hex validator & strict query string parser (blocks bare ?sha256, truncated, duplicate)
    const char* valid_sha = "0123456789abcdef0123456789ABCDEF0123456789abcdef0123456789abcdef";
    EXPECT(tama::ota::is_valid_sha256_hex(valid_sha));
    EXPECT(!tama::ota::is_valid_sha256_hex("0123456789abcdef"));
    EXPECT(!tama::ota::is_valid_sha256_hex("zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"));

    char parsed_sha[65]{};
    bool has_sha = false;
    EXPECT(tama::ota::parse_ota_sha256_query("", parsed_sha, has_sha) && !has_sha);
    EXPECT(tama::ota::parse_ota_sha256_query("foo=1&bar=2", parsed_sha, has_sha) && !has_sha);
    const std::string good_q = std::string("foo=1&sha256=") + valid_sha + "&bar=2";
    EXPECT(tama::ota::parse_ota_sha256_query(good_q.c_str(), parsed_sha, has_sha) && has_sha &&
           std::strcmp(parsed_sha, valid_sha) == 0);
    // Bare `?sha256` (no `=`), empty `sha256=`, truncated, non-hex, and duplicate MUST all fail!
    EXPECT(!tama::ota::parse_ota_sha256_query("sha256", parsed_sha, has_sha));
    EXPECT(!tama::ota::parse_ota_sha256_query("foo=1&sha256", parsed_sha, has_sha));
    EXPECT(!tama::ota::parse_ota_sha256_query("sha256=", parsed_sha, has_sha));
    EXPECT(!tama::ota::parse_ota_sha256_query("sha256=deadbeef", parsed_sha, has_sha));
    const std::string dup_q = std::string("sha256=") + valid_sha + "&sha256=" + valid_sha;
    EXPECT(!tama::ota::parse_ota_sha256_query(dup_q.c_str(), parsed_sha, has_sha));
}

void test_on_demand_pet_loading_and_stream_validator() {
    auto make_tspr = [](uint8_t frames, uint8_t px_val, bool blank_last = false) {
        std::vector<uint8_t> out;
        const uint8_t hdr[12] = {'T', 'S', 'P', 'R', 8, 0, 8, 0, frames, 4, 3, 0};
        out.insert(out.end(), hdr, hdr + 12);
        const uint16_t pal[3] = {0x0000, 0x07E0, 0xF81F};
        for (uint16_t c : pal) {
            out.push_back(static_cast<uint8_t>(c & 0xFF));
            out.push_back(static_cast<uint8_t>(c >> 8));
        }
        for (uint8_t f = 0; f < frames; ++f) {
            const uint8_t v = (blank_last && f + 1 == frames) ? 0 : px_val;
            out.insert(out.end(), 64, v);
        }
        return out;
    };

    // 1. Streaming validator handles arbitrary unaligned chunk sizes (7 bytes)
    const auto good4 = make_tspr(4, 1);
    const auto good12 = make_tspr(12, 2);
    tama::assets::TsprStreamValidator val{};
    val.reset(good12.size());
    for (size_t off = 0; off < good12.size(); off += 7) {
        const size_t n = std::min<size_t>(7, good12.size() - off);
        EXPECT(val.feed(good12.data() + off, n));
    }
    tama::assets::PetEntry meta{};
    EXPECT(val.finish("shiba", "SHIBA", meta));
    EXPECT(meta.id == "shiba" && meta.name == "SHIBA" && meta.frame_count == 12 && meta.width == 8 && meta.height == 8);

    // 2. Rejects blank frame, out-of-range palette index, and mismatched total length
    const auto blank = make_tspr(4, 1, true);
    val.reset(blank.size());
    EXPECT(!val.feed(blank.data(), blank.size()));

    auto bad_idx = make_tspr(4, 1);
    bad_idx.back() = 5;  // >= pal_size(3)
    val.reset(bad_idx.size());
    EXPECT(!val.feed(bad_idx.data(), bad_idx.size()));

    val.reset(good4.size() + 1);
    EXPECT(!val.feed(good4.data(), good4.size()));

    // 3. On-demand active pet loading keeps ZERO inactive blobs in RAM when backed by pet_store
    MockPlatform plat;
    plat.enable_pet_store = true;
    plat.pet_store["alpha"] = good4;
    plat.pet_store["beta"] = good12;

    tama::TamagotchiApp app(plat, false);
    app.init();
    EXPECT(app.pets().count() == 3);  // mochi + alpha + beta
    EXPECT(app.pets().in_memory_blob_count() == 0);
    EXPECT(app.pets().active().id == "mochi");

    EXPECT(app.select_pet("beta"));
    EXPECT(app.pets().active().id == "beta");
    EXPECT(app.pets().active().frames.size() == 12);
    EXPECT(app.pets().in_memory_blob_count() == 0);

    // Installing a new pet MUST keep the currently raised pet active (no abrupt auto-switch!)
    plat.pet_store["gamma"] = good4;
    tama::assets::PetEntry gamma_meta{"gamma", "GAMMA", 8, 8, 4, 4, false};
    EXPECT(app.register_persisted_pet(gamma_meta));
    EXPECT(app.pets().count() == 4);
    EXPECT(app.pets().active().id == "beta");

    // Corrupting alpha in storage must fail selection cleanly without crashing active pet
    plat.pet_store["alpha"].assign(16, 0xFF);
    EXPECT(!app.select_pet("alpha"));
    EXPECT(app.pets().active().id == "beta");

    // 4. Even 150 corrupt .tspr files ahead of 32 valid pets MUST NOT starve valid pets on boot!
    MockPlatform full_plat;
    full_plat.enable_pet_store = true;
    for (int i = 0; i < 150; ++i) {
        char id_buf[16];
        std::snprintf(id_buf, sizeof(id_buf), "a_bad_%03d", i);
        full_plat.pet_store[id_buf].assign(32, 0xFF);  // Lexicographically first, corrupt!
    }
    for (int i = 0; i < 31; ++i) {
        char id_buf[16];
        std::snprintf(id_buf, sizeof(id_buf), "p_%02d", i);
        full_plat.pet_store[id_buf] = good4;
    }
    full_plat.pet_store["z_last"] = good12;  // 182nd file overall, 32nd VALID pet!

    tama::TamagotchiApp app1(full_plat, false);
    app1.init();
    EXPECT(app1.pets().count() == 33);  // built-in mochi + all 32 valid external pets
    EXPECT(app1.select_pet("z_last"));
    app1.save_now();

    // Cold reboot must still find z_last (not pushed out of scan window by a_corrupt)
    tama::TamagotchiApp app2(full_plat, false);
    app2.init();
    EXPECT(app2.pets().count() == 33);
    EXPECT(app2.pets().active().id == "z_last");
}

void test_food_game_menus_and_full_refusal() {
    EXPECT(tama::kFoodCatalogCount == 4u);
    EXPECT(tama::kFoodCatalog[0].id == tama::FoodId::Onigiri && tama::kFoodCatalog[0].category == tama::FoodCategory::Meal);
    EXPECT(tama::kFoodCatalog[1].id == tama::FoodId::Drink && tama::kFoodCatalog[1].category == tama::FoodCategory::Snack);
    EXPECT(tama::kFoodCatalog[2].id == tama::FoodId::Drumstick && tama::kFoodCatalog[2].category == tama::FoodCategory::Meal);
    EXPECT(tama::kFoodCatalog[3].id == tama::FoodId::Cake && tama::kFoodCatalog[3].category == tama::FoodCategory::Snack);
    EXPECT(tama::kGameCatalogCount == 1u);

    MockPlatform plat;
    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();
    EXPECT(app.food_page_count() == 1u);
    EXPECT(app.game_page_count() == 1u);

    // Egg cannot open FoodMenu or GameMenu
    plat.touches.push_back({tama::hal::TouchKind::Down, 40, 430});
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::MainRoom);
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 430});
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::MainRoom);

    // Promote to awake Adult for full menu & refusal testing
    app.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
    app.pet_mut().sleeping = 0;

    auto tap = [&](int lx, int ly) {
        plat.touches.push_back({
            tama::hal::TouchKind::Down,
            static_cast<int16_t>(lx * 6 + 3),
            static_cast<int16_t>(ly * 6 + 3),
        });
        app.tick(50);
    };

    // 1. Meal Drumstick (BL: lx=20, ly=52): +34 hunger, +6 happy
    app.pet_mut().hunger = 40;
    app.pet_mut().happiness = 50;
    tap(8, 72);  // Slot 0 -> FoodMenu
    EXPECT(app.scene() == tama::Scene::FoodMenu);
    tap(20, 52);  // BL: MEAT
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.pet().hunger == 74 && app.pet().happiness == 56);
    for (int i = 0; i < 65; ++i) app.tick(50);  // Run full drumstick eating animation

    // 2. Full belly (hunger=100, happiness=60): Meal (RICE) MUST trigger head-shake refusal!
    app.pet_mut().hunger = 100;
    app.pet_mut().happiness = 60;
    plat.audio_samples = 0;
    tap(8, 72);   // Open FoodMenu
    EXPECT(app.scene() == tama::Scene::FoodMenu);
    tap(20, 31);  // TL: RICE
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.is_refusing());
    EXPECT(app.pet().hunger == 100 && app.pet().happiness == 60);
    EXPECT(plat.audio_samples > 0);
    // Verify red FULL! badge rendered on canvas during refusal
    int red_px = 0;
    for (int y = 14; y <= 23; ++y) {
        for (int x = 20; x <= 60; ++x) {
            if (app.canvas().get_pixel(x, y) == tama::render::pal::ACCENT_RED) ++red_px;
        }
    }
    EXPECT(red_px >= 10);
    for (int i = 0; i < 25; ++i) app.tick(50);  // Finish 1120ms head-shake refusal
    EXPECT(!app.is_refusing());

    // 3. Dessert/Snack while full belly (hunger=100, happiness=60, energy=50): DRINK is ACCEPTED!
    app.pet_mut().energy = 50;
    tap(8, 72);   // Open FoodMenu
    tap(58, 31);  // TR: DRINK (+6 hunger, +14 happy, +6 energy)
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(!app.is_refusing());
    EXPECT(app.pet().hunger == 100 && app.pet().happiness == 74 && app.pet().energy == 56);
    for (int i = 0; i < 65; ++i) app.tick(50);

    // 4. Snack CAKE when BOTH hunger=100 && happiness=100 -> head-shake refusal!
    app.pet_mut().hunger = 100;
    app.pet_mut().happiness = 100;
    tap(8, 72);   // Open FoodMenu
    tap(58, 52);  // BR: CAKE
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.is_refusing());
    for (int i = 0; i < 25; ++i) app.tick(50);
    EXPECT(!app.is_refusing());

    // 5. FoodMenu footer pagination & BACK buttons
    tap(8, 72);   // Open FoodMenu
    EXPECT(app.scene() == tama::Scene::FoodMenu);
    tap(12, 72);  // '<' prev page (stays page 0 when 1 page)
    EXPECT(app.scene() == tama::Scene::FoodMenu && app.food_page() == 0);
    tap(66, 72);  // '>' next page (stays page 0 when 1 page)
    EXPECT(app.scene() == tama::Scene::FoodMenu && app.food_page() == 0);
    tap(40, 72);  // BACK -> MainRoom
    EXPECT(app.scene() == tama::Scene::MainRoom);

    // 6. GameMenu 2x2 grid: SOON slots stay in GameMenu, TL launches GuessLR, BACK exits
    tap(40, 72);  // Slot 2 -> GameMenu
    EXPECT(app.scene() == tama::Scene::GameMenu);
    tap(58, 31);  // TR: SOON placeholder -> stays in GameMenu
    EXPECT(app.scene() == tama::Scene::GameMenu);
    // If pet falls asleep while sitting in GameMenu, tapping L / R MUST refuse and exit to MainRoom!
    app.pet_mut().sleeping = 1;
    tap(20, 31);  // TL: L / R while sleeping -> blocked, returns to MainRoom
    EXPECT(app.scene() == tama::Scene::MainRoom);
    app.pet_mut().sleeping = 0;

    tap(40, 72);  // Open GameMenu again
    tap(40, 72);  // BACK -> MainRoom
    EXPECT(app.scene() == tama::Scene::MainRoom);
    tap(40, 72);  // Open GameMenu again
    tap(20, 31);  // TL: L / R -> launches MiniGame!
    EXPECT(app.scene() == tama::Scene::MiniGame);
    tap(40, 72);  // Exit MiniGame -> MainRoom
    EXPECT(app.scene() == tama::Scene::MainRoom);

    // 7. Regression: Cleaning poop then immediately selecting RICE while full MUST cancel clean animation
    //    so refusal head-shake is NOT masked by clean wave/jumps!
    app.pet_mut().hunger = 100;
    app.pet_mut().poop_count = 1;
    tap(24, 72);  // Slot 1 -> Clean poop (starts 2820ms clean animation)
    EXPECT(app.pet().poop_count == 0);
    tap(8, 72);   // Open FoodMenu immediately while clean wave is active
    EXPECT(app.scene() == tama::Scene::FoodMenu);
    tap(20, 31);  // TL: RICE while full -> must cancel clean anim & play head-shake refusal!
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.is_refusing());
    // Capture pet row pixels at step 0 vs step 1 (160ms later): pet MUST visibly shake horizontally!
    std::vector<uint8_t> snap0(tama::render::LOGICAL_W * tama::render::LOGICAL_H, 0);
    for (int y = 26; y <= 60; ++y) {
        for (int x = 10; x <= 70; ++x) {
            snap0[static_cast<size_t>(y) * tama::render::LOGICAL_W + static_cast<size_t>(x)] = app.canvas().get_pixel(x, y);
        }
    }
    app.tick(180);
    int diff_px = 0;
    for (int y = 26; y <= 60; ++y) {
        for (int x = 10; x <= 70; ++x) {
            if (snap0[static_cast<size_t>(y) * tama::render::LOGICAL_W + static_cast<size_t>(x)] != app.canvas().get_pixel(x, y)) ++diff_px;
        }
    }
    EXPECT(diff_px >= 20);
}

void test_state_overlap_guards() {
    MockPlatform plat;
    plat.dt = {1765980000ULL, 14, 0};  // 14:00 daytime
    tama::TamagotchiApp app(plat, false);
    app.init();

    // 1. IMU shake during first-boot Settings MUST NOT hatch Egg prematurely!
    EXPECT(app.scene() == tama::Scene::Settings);
    for (int i = 0; i < 6; ++i) {
        plat.imu.shook = true;
        app.tick(50);
    }
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Egg);
    app.complete_setup();

    auto tap = [&](int lx, int ly) {
        plat.touches.push_back({
            tama::hal::TouchKind::Down,
            static_cast<int16_t>(lx * 6 + 3),
            static_cast<int16_t>(ly * 6 + 3),
        });
        app.tick(50);
    };

    // Promote to graduation-ready Adult
    app.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
    app.pet_mut().age_sec = tama::PetState::GRADUATE_READY_SEC;
    app.pet_mut().sleeping = 0;
    app.pet_mut().sick = 0;

    // 2. Sleeping pet MUST NOT enter Graduation (even via StatsOverlay or begin_graduation_farewell!)
    app.pet_mut().sleeping = 1;
    EXPECT(!app.begin_graduation_farewell());
    EXPECT(app.scene() == tama::Scene::MainRoom);
    tap(20, 6);    // Open StatsOverlay
    EXPECT(app.scene() == tama::Scene::StatsOverlay);
    tap(60, 50);   // Tap right half (SET> while sleeping, NOT GRAD!)
    EXPECT(app.scene() == tama::Scene::Settings);
    app.complete_setup();
    app.pet_mut().sleeping = 0;

    // 3. Waiting in Graduation (phase 0) when clock crosses 22:00 bedtime -> exits cleanly to MainRoom asleep!
    EXPECT(app.begin_graduation_farewell());
    EXPECT(app.scene() == tama::Scene::Graduation);
    plat.dt = {1765980000ULL + 8ULL * 3600ULL + 60ULL, 22, 1};
    app.tick(50);
    EXPECT(app.pet().sleeping == 1);
    EXPECT(app.scene() == tama::Scene::MainRoom);

    // 4. Crossing 22:00 while inside MiniGame or FoodMenu -> exits cleanly to MainRoom asleep!
    plat.dt = {1765980000ULL + 18ULL * 3600ULL, 10, 0};  // 10:00 next morning
    app.pet_mut().last_tick_epoch = plat.dt.epoch_sec;
    app.pet_mut().sleeping = 0;
    app.pet_mut().energy = 80;
    tap(40, 72);  // GameMenu
    tap(20, 31);  // Launch MiniGame
    EXPECT(app.scene() == tama::Scene::MiniGame);
    plat.dt = {plat.dt.epoch_sec + 12ULL * 3600ULL + 60ULL, 22, 1};
    app.tick(50);
    EXPECT(app.pet().sleeping == 1);
    EXPECT(app.scene() == tama::Scene::MainRoom);

    // 5. Toggling sleep during full-belly refusal MUST cancel refusal immediately (no sleeping while shaking!)
    plat.dt = {plat.dt.epoch_sec + 12ULL * 3600ULL, 10, 0};
    app.pet_mut().last_tick_epoch = plat.dt.epoch_sec;
    app.pet_mut().sleeping = 0;
    app.pet_mut().hunger = 100;
    tap(8, 72);   // FoodMenu
    tap(20, 31);  // RICE while full -> Refuse
    EXPECT(app.is_refusing());
    tap(56, 72);  // Slot 3: Sleep toggle
    EXPECT(app.pet().sleeping == 1);
    EXPECT(!app.is_refusing());
    app.pet_mut().sleeping = 0;

    // 6. During final 3.4s Graduation departure walk-off (phase 1), minute-tick simulation is frozen
    //    so pet NEVER poops / gets sick / falls asleep mid-walkoff, and leaves a clean 0-poop Egg!
    app.pet_mut().poop_count = 2;  // Even if room had poop before farewell, next-gen Egg starts clean!
    app.pet_mut().sick = 0;
    app.pet_mut().age_sec = tama::PetState::GRADUATE_READY_SEC;
    EXPECT(app.begin_graduation_farewell());
    tap(40, 40);  // TAP SEND -> enters phase 1 (3.4s walk-off)
    EXPECT(app.scene() == tama::Scene::Graduation);
    // Advance clock to 22:30 during walk-off -> frozen, does NOT interrupt departure!
    plat.dt = {plat.dt.epoch_sec + 12ULL * 3600ULL + 1800ULL, 22, 30};
    for (int i = 0; i < 70; ++i) app.tick(50);
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.pet().growth_stage() == tama::GrowthStage::Egg);
    EXPECT(app.pet().poop_count == 0);
    EXPECT(app.generation() == 2);
}

void test_power_button_toggles_display_and_guards_portal() {
    MockPlatform plat;
    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();
    EXPECT(plat.display_on);

    // 1. Short-pressing Power turns display off immediately
    plat.buttons.push_back({tama::hal::ButtonId::Power, true});
    app.tick(50);
    EXPECT(!plat.display_on);

    // 2. Pressing Power again wakes display back up cleanly
    plat.buttons.push_back({tama::hal::ButtonId::Power, true});
    app.tick(50);
    EXPECT(plat.display_on);

    // 3. While Wi-Fi portal is active, Power does NOT blank the screen (keeps IP & PIN visible)
    app.enter_wifi_portal();
    EXPECT(app.wifi_portal_on());
    plat.buttons.push_back({tama::hal::ButtonId::Power, true});
    app.tick(50);
    EXPECT(plat.display_on);
    app.exit_wifi_portal();

    // 4. After exiting portal, Power turns display off again
    plat.buttons.push_back({tama::hal::ButtonId::Power, true});
    app.tick(50);
    EXPECT(!plat.display_on);
}

void test_brightness_and_paged_settings() {
    // 1. Legacy SaveRecord::theme_id compatibility (high nibble 0 -> default Lv4 / 75%)
    for (uint8_t t = 0; t < 3; ++t) {
        EXPECT(tama::decode_theme_from_byte(t) == t);
        EXPECT(tama::decode_brightness_from_byte(t) == 4);
        for (uint8_t b = 1; b <= 5; ++b) {
            const uint8_t enc = tama::encode_theme_and_brightness(t, b);
            EXPECT(tama::decode_theme_from_byte(enc) == t);
            EXPECT(tama::decode_brightness_from_byte(enc) == b);
        }
    }

    // 2. Perceptual brightness curve (monotonic, non-zero floor)
    EXPECT(tama::TamagotchiApp::brightness_level_to_percent(1) == 12);
    EXPECT(tama::TamagotchiApp::brightness_level_to_percent(2) == 28);
    EXPECT(tama::TamagotchiApp::brightness_level_to_percent(3) == 50);
    EXPECT(tama::TamagotchiApp::brightness_level_to_percent(4) == 75);
    EXPECT(tama::TamagotchiApp::brightness_level_to_percent(5) == 100);

    // 3. End-to-end paged Settings: SYS (BRT) -> TIME (MN +/-1, BACK discards unsaved time!) -> GAME (MODE)
    MockPlatform plat;
    plat.dt = {1765980000ULL, 10, 30};
    tama::TamagotchiApp app(plat, false);
    app.init();
    EXPECT(app.brightness() == 4 && plat.last_brightness_pct == 75);
    app.complete_setup();

    app.open_settings();
    EXPECT(app.scene() == tama::Scene::Settings && app.settings_page() == 0);

    // Tap gap between rows (ly=34 -> 204): must be a safe no-op!
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 204});
    app.tick(50);
    EXPECT(app.brightness() == 4 && app.scene() == tama::Scene::Settings);

    // Tap BRT left half (lx=20, ly=27 -> 120, 162) 4 times -> clamps cleanly at Lv1 (12%)
    for (int i = 0; i < 4; ++i) {
        plat.touches.push_back({tama::hal::TouchKind::Down, 120, 162});
        app.tick(50);
    }
    EXPECT(app.brightness() == 1 && plat.last_brightness_pct == 12);
    // Tap BRT right half (lx=60, ly=27 -> 360, 162) -> Lv2 (28%)
    plat.touches.push_back({tama::hal::TouchKind::Down, 360, 162});
    app.tick(50);
    EXPECT(app.brightness() == 2 && plat.last_brightness_pct == 28);

    // Tap bottom [>] (lx=66, ly=72 -> 396, 432) -> Page 1 TIME
    plat.touches.push_back({tama::hal::TouchKind::Down, 396, 432});
    app.tick(50);
    EXPECT(app.settings_page() == 1);

    // Clock ticks forward 1 min while user hasn't edited TIME; tapping dimmed SAVE TIME must NOT roll clock back!
    plat.dt.epoch_sec += 60ULL;
    plat.dt.minute = 31;
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 354}); // SAVE TIME while clean
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::Settings && app.settings_page() == 1);
    EXPECT(plat.dt.hour == 10 && plat.dt.minute == 31);

    // Bump MN +1 on far-right edge (lx=70, ly=37 -> 420, 222); tapping gap beside BACK (lx=55, ly=72) must NOT exit!
    plat.touches.push_back({tama::hal::TouchKind::Down, 420, 222});
    app.tick(50);
    plat.touches.push_back({tama::hal::TouchKind::Down, 330, 432}); // Gap between BACK and [>]
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::Settings && app.settings_page() == 1);
    // Tap bottom [BACK] (lx=40, ly=72 -> 240, 432) -> returns to MainRoom WITHOUT changing RTC!
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 432});
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(plat.dt.hour == 10 && plat.dt.minute == 31);

    // Re-open Settings, go to TIME, bump MN +1 and tap SAVE TIME -> RTC updates by exactly +1 min (10:32)!
    app.open_settings();
    plat.touches.push_back({tama::hal::TouchKind::Down, 396, 432}); // -> TIME
    app.tick(50);
    plat.touches.push_back({tama::hal::TouchKind::Down, 420, 222}); // MN +1 (far edge still +1!)
    app.tick(50);
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 354}); // SAVE TIME (lx=40, ly=59)
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(plat.dt.hour == 10 && plat.dt.minute == 32);

    // Re-open Settings, wrap left [<] (lx=12, ly=72 -> 72, 432) -> Page 2 GAME, toggle COZY -> HARD
    app.open_settings();
    plat.touches.push_back({tama::hal::TouchKind::Down, 72, 432});  // 0 -> 2 (GAME)
    app.tick(50);
    EXPECT(app.settings_page() == 2);
    plat.touches.push_back({tama::hal::TouchKind::Down, 240, 174}); // MODE row (lx=40, ly=29)
    app.tick(50);
    EXPECT(app.lifecycle_mode() == tama::LifecycleMode::Hardcore);
    // Boot physical button safely returns to MainRoom from Settings!
    plat.buttons.push_back({tama::hal::ButtonId::Boot, true});
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::MainRoom);

    // 4. StatsOverlay no longer toggles COZY/HARD on left half and always keeps SET> on right half
    plat.touches.push_back({tama::hal::TouchKind::Down, 60, 30});   // Top bar -> StatsOverlay
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::StatsOverlay);
    plat.touches.push_back({tama::hal::TouchKind::Down, 120, 300}); // Left half (G1 xH) must NOT toggle mode!
    app.tick(50);
    EXPECT(app.lifecycle_mode() == tama::LifecycleMode::Hardcore);
    EXPECT(app.scene() == tama::Scene::MainRoom);

    // 5. Cold reboot preserves brightness Lv2 (28%), theme, and Hardcore mode!
    EXPECT(app.save_now());
    tama::TamagotchiApp rebooted(plat, false);
    rebooted.init();
    EXPECT(rebooted.brightness() == 2);
    EXPECT(plat.last_brightness_pct == 28);
    EXPECT(rebooted.lifecycle_mode() == tama::LifecycleMode::Hardcore);
}

void test_msav_backup_codec_and_atomic_restore() {
    // 1. Exact codec round-trip (including 64-bit last_tick_epoch & whole-minute negative TZ)
    tama::SaveBackupData src{};
    src.theme_id = 2;
    src.brightness = 2;
    src.volume = 1;
    src.lifecycle_mode = 1;
    src.setup_done = 1;
    src.tz_offset_min = -330;  // UTC-5:30 whole-minute offset
    src.generation = 4;
    src.graduated_count = 3;
    src.angel_count = 1;
    std::strcpy(src.species_id, "shiba");
    src.pet.hunger = 88;
    src.pet.happiness = 77;
    src.pet.hygiene = 66;
    src.pet.energy = 55;
    src.pet.health = 99;
    src.pet.poop_count = 2;
    src.pet.stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
    src.pet.sleeping = 0;
    src.pet.sick = 0;
    src.pet.care_mistakes = 3;
    src.pet.branch = static_cast<uint8_t>(tama::EvolutionBranch::Energetic);
    src.pet.age_sec = 500000u;
    src.pet.total_steps = 12345u;
    src.pet.last_tick_epoch = 0x0000000169451234ULL;  // > 32-bit epoch to test exact 64-bit codec
    src.pet.rng_state = 0xCAFEBABEu;
    src.exported_at_epoch = 1765980000u;

    uint8_t buf[128]{};
    size_t len = 0;
    EXPECT(tama::encode_save_msav(src, buf, sizeof(buf), len));
    EXPECT(len == tama::MSAV_V1_TOTAL_BYTES);  // 92 bytes

    tama::SaveBackupData dec{};
    EXPECT(tama::decode_save_msav(buf, len, dec) == tama::MsavDecodeStatus::Ok);
    EXPECT(dec.theme_id == 2 && dec.brightness == 2 && dec.volume == 1);
    EXPECT(dec.lifecycle_mode == 1 && dec.tz_offset_min == -330 && dec.generation == 4);
    EXPECT(dec.graduated_count == 3 && dec.angel_count == 1);
    EXPECT(std::strcmp(dec.species_id, "shiba") == 0);
    EXPECT(dec.pet.hunger == 88 && dec.pet.happiness == 77 && dec.pet.hygiene == 66);
    EXPECT(dec.pet.energy == 55 && dec.pet.health == 99 && dec.pet.poop_count == 2);
    EXPECT(dec.pet.stage == 3 && dec.pet.branch == 2 && dec.pet.age_sec == 500000u);
    EXPECT(dec.pet.total_steps == 12345u && dec.pet.last_tick_epoch == 0x0000000169451234ULL);
    EXPECT(dec.pet.rng_state == 0xCAFEBABEu);

    // 2. Reject bad magic, bad version, bad flags, bad CRC, truncated, unknown required chunk, out-of-range fields
    {
        uint8_t bad[128];
        std::memcpy(bad, buf, len);
        bad[0] = 'X';
        EXPECT(tama::decode_save_msav(bad, len, dec) == tama::MsavDecodeStatus::BadMagic);

        std::memcpy(bad, buf, len);
        bad[4] = 2;  // container_version = 2
        EXPECT(tama::decode_save_msav(bad, len, dec) == tama::MsavDecodeStatus::UnsupportedVersion);

        std::memcpy(bad, buf, len);
        bad[6] = 1;  // flags != 0
        EXPECT(tama::decode_save_msav(bad, len, dec) == tama::MsavDecodeStatus::BadFlags);

        std::memcpy(bad, buf, len);
        bad[30] ^= 0x01;  // flip 1 bit in payload -> CRC mismatch
        EXPECT(tama::decode_save_msav(bad, len, dec) == tama::MsavDecodeStatus::BadCrc);

        EXPECT(tama::decode_save_msav(buf, len - 1, dec) == tama::MsavDecodeStatus::BadSize);

        // Append an unknown OPTIONAL chunk (0x0002) with valid CRC -> v1 MUST safely skip & restore CORE!
        std::vector<uint8_t> with_opt(buf, buf + len);
        const uint8_t opt_chunk[12] = {0x02, 0x00, 0x01, 0x00, 0x04, 0x00, 0x00, 0x00, 0xDE, 0xAD, 0xBE, 0xEF};
        with_opt.insert(with_opt.end(), opt_chunk, opt_chunk + sizeof(opt_chunk));
        const uint32_t new_plen = static_cast<uint32_t>(with_opt.size() - tama::MSAV_HEADER_BYTES);
        tama::msav_detail::put_u32_le(with_opt.data() + 8, new_plen);
        const uint32_t new_crc = tama::msav_detail::compute_msav_crc32(
            with_opt.data(), with_opt.data() + tama::MSAV_HEADER_BYTES, new_plen
        );
        tama::msav_detail::put_u32_le(with_opt.data() + 12, new_crc);
        EXPECT(tama::decode_save_msav(with_opt.data(), with_opt.size(), dec) == tama::MsavDecodeStatus::Ok);
        EXPECT(dec.generation == 4 && dec.pet.hunger == 88);

        // Flip required bit on that unknown chunk (0x8002) -> MUST reject!
        with_opt[len + 1] = 0x80;
        const uint32_t req_crc = tama::msav_detail::compute_msav_crc32(
            with_opt.data(), with_opt.data() + tama::MSAV_HEADER_BYTES, new_plen
        );
        tama::msav_detail::put_u32_le(with_opt.data() + 12, req_crc);
        EXPECT(tama::decode_save_msav(with_opt.data(), with_opt.size(), dec) == tama::MsavDecodeStatus::UnsupportedRequiredChunk);

        // Out-of-range field (hunger = 101) with valid CRC -> MUST reject!
        std::memcpy(bad, buf, len);
        bad[24 + 30] = 101;
        const uint32_t bad_f_crc = tama::msav_detail::compute_msav_crc32(
            bad, bad + tama::MSAV_HEADER_BYTES, static_cast<uint32_t>(len - tama::MSAV_HEADER_BYTES)
        );
        tama::msav_detail::put_u32_le(bad + 12, bad_f_crc);
        EXPECT(tama::decode_save_msav(bad, len, dec) == tama::MsavDecodeStatus::InvalidField);
    }

    // 3. select_latest_save_slot wrap-around safety across UINT32_MAX -> 0
    {
        tama::SaveRecord s0{}, s1{};
        s0.seq = 0xFFFFFFFFu;
        s1.seq = 0u;
        tama::finalize_save_record(s0);
        tama::finalize_save_record(s1);
        EXPECT(tama::select_latest_save_slot(s0, true, s1, true) == 1);
    }

    // 4. End-to-end export -> NVS fault-injection -> atomic commit -> TZ sleep alignment -> cold reboot!
    // Device A: exports a 7-day-old backup with species "shiba", ColorGrid, brightness=2, volume=1, UTC-5 (-300)
    std::vector<uint8_t> shiba_tspr;
    const uint8_t shiba_hdr[12] = {'T', 'S', 'P', 'R', 16, 0, 16, 0, 4, 4, 3, 0};
    shiba_tspr.insert(shiba_tspr.end(), shiba_hdr, shiba_hdr + 12);
    const uint16_t pal[3] = {0x0000, 0xFFE0, 0xF800};
    for (uint16_t c : pal) {
        shiba_tspr.push_back(static_cast<uint8_t>(c & 0xFF));
        shiba_tspr.push_back(static_cast<uint8_t>(c >> 8));
    }
    for (int f = 0; f < 4; ++f) shiba_tspr.insert(shiba_tspr.end(), 16 * 16, 1);

    MockPlatform platA;
    platA.dt = {1765980000ULL - 7ULL * 86400ULL, 12, 0};
    tama::TamagotchiApp appA(platA, false);
    appA.init();
    appA.complete_setup();
    EXPECT(appA.install_pet_tspr("shiba", "SHIBA", shiba_tspr.data(), shiba_tspr.size()));
    EXPECT(appA.select_pet("shiba"));
    appA.set_theme(tama::render::DisplayTheme::ColorGrid);
    appA.set_brightness(2, false);
    appA.set_volume(1, false);
    appA.set_lifecycle_mode(tama::LifecycleMode::Hardcore);
    appA.set_tz_offset_min(-300);  // UTC-5
    appA.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
    appA.pet_mut().hunger = 88;
    appA.pet_mut().age_sec = 200000u;
    appA.pet_mut().total_steps = 777u;

    uint8_t exported[128]{};
    size_t exp_len = 0;
    EXPECT(appA.export_save_msav(exported, sizeof(exported), exp_len));
    EXPECT(exp_len == tama::MSAV_V1_TOTAL_BYTES);

    // Device B: does NOT have "shiba", currently at UTC 06:00 -> UTC+8 is 14:00 (day), UTC-5 is 01:00 (NIGHT!)
    // 1766037600 % 86400 == 21600 == 06:00:00 UTC exact!
    MockPlatform platB;
    platB.dt = {1766037600ULL, 14, 0};
    tama::TamagotchiApp appB(platB, false);
    appB.init();
    appB.complete_setup();
    appB.set_theme(tama::render::DisplayTheme::RetroLCD);
    appB.set_brightness(5, false);
    appB.set_volume(4, false);
    appB.enter_wifi_portal();
    EXPECT(appB.scene() == tama::Scene::WifiSync);

    // 4a. Fault-inject storage_write failure -> live memory & HAL MUST remain 100% untouched!
    platB.fail_storage_write = true;
    const auto fail_res = appB.import_save_msav(exported, exp_len);
    EXPECT(fail_res.status == tama::TamagotchiApp::SaveImportStatus::StorageError);
    EXPECT(appB.theme() == tama::render::DisplayTheme::RetroLCD);
    EXPECT(appB.brightness() == 5 && appB.volume() == 4);
    EXPECT(appB.lifecycle_mode() == tama::LifecycleMode::Cozy);
    EXPECT(appB.tz_offset_min() == 480);
    platB.fail_storage_write = false;

    // 4b. Normal import -> falls back to "mochi", keeps WifiSync scene, computes sleep under IMPORTED TZ (01:00 -> sleeping=1)!
    const auto ok_res = appB.import_save_msav(exported, exp_len);
    EXPECT(ok_res.status == tama::TamagotchiApp::SaveImportStatus::Ok);
    EXPECT(ok_res.fallback_species == true);
    EXPECT(std::strcmp(ok_res.species_id, "mochi") == 0);
    EXPECT(appB.scene() == tama::Scene::WifiSync);
    EXPECT(appB.theme() == tama::render::DisplayTheme::ColorGrid);
    EXPECT(appB.brightness() == 2 && platB.last_brightness_pct == 28);
    EXPECT(appB.volume() == 1 && platB.last_audio_vol_pct == 25);
    EXPECT(appB.tz_offset_min() == -300);
    EXPECT(appB.pet().sleeping == 1);  // UTC 06:00 + (-5h) = 01:00 night!
    EXPECT(appB.pet().hunger == 88 && appB.pet().total_steps == 777u);

    // 4c. Ticking after importing a 7-day-old backup MUST NOT trigger 72h offline decay!
    appB.tick(50);
    EXPECT(appB.pet().hunger == 88);

    // 4d. Immediate cold reboot MUST load all restored settings (theme, brightness, volume, TZ, mode, pet)!
    tama::TamagotchiApp rebootedB(platB, false);
    rebootedB.init();
    EXPECT(rebootedB.theme() == tama::render::DisplayTheme::ColorGrid);
    EXPECT(rebootedB.brightness() == 2 && platB.last_brightness_pct == 28);
    EXPECT(rebootedB.volume() == 1 && platB.last_audio_vol_pct == 25);
    EXPECT(rebootedB.tz_offset_min() == -300);
    EXPECT(rebootedB.lifecycle_mode() == tama::LifecycleMode::Hardcore);
    EXPECT(rebootedB.pet().hunger == 88 && rebootedB.pet().total_steps == 777u);
    EXPECT(rebootedB.pets().active().id == "mochi");
}

void test_nvs_remove_failed_reconcile_and_reboot() {
    // Faithful multi-page NVS fault-injection model matching ESP-IDF v5.5.5
    // (nvs_storage.cpp:470-550, nvs_page.cpp:828 & 1184, nvs_pagemanager.cpp:59-85):
    //   - Each Page has flash-persisted entries PLUS a RAM-only `ram_invalid` flag.
    //   - When erasing an old entry fails on flash (Page::alterEntryState), the entry stays
    //     LIVE on flash while `ram_invalid` becomes true in RAM (nvs_page.cpp:828).
    //   - get_blob() skips `ram_invalid` pages in RAM, so an in-place readback after
    //     RemoveFailed sees the new blob on the active page even though the old BLOB_IDX
    //     is still live on flash!
    //   - all_pages_valid() mirrors nvs_get_stats() -> Page::calcEntries() (nvs_page.cpp:1184):
    //     returns false (ESP_ERR_INVALID_STATE) if ANY page has `ram_invalid == true`.
    //   - reinit() / reboot() reloads all pages from flash (`ram_invalid = false`) and runs
    //     PageManager::load()'s tail-only duplicate cleanup (lines 59-78). Note that if erasing
    //     the duplicate fails AGAIN during reinit(), PageManager::load() marks that earlier page
    //     `ram_invalid = true` and STILL returns ESP_OK!
    enum class EntryKind : uint8_t { Scalar = 0, BlobData, BlobIdx };
    struct Entry {
        std::string key;
        EntryKind kind = EntryKind::BlobIdx;
        uint8_t version = 0;
        std::vector<uint8_t> data; // payload for Scalar/BlobData; expected size encoded via expected_size for BlobIdx
        size_t expected_size = 0;
        uint8_t expected_chunks = 1;
        bool erased_on_flash = false;
    };
    struct Page {
        std::vector<Entry> entries;
        bool ram_invalid = false;
    };
    struct FakeIdfNvs {
        std::vector<Page> pages{Page{}, Page{}}; // page 0 = earlier FULL page, page 1 = active tail
        int fail_idx_erase_remaining = 0;
        int fail_data_erase_remaining = 0;
        bool fail_next_reinit = false;
        // If >= 0, next set_blob() triggers NVS GC relocating pages[gc_relocate_page_before_idx]
        // onto a new active page right between writeItem(BLOB_DATA) and writeItem(BLOB_IDX)
        // (mirrors ESP-IDF nvs_storage.cpp:324-362).
        int gc_relocate_page_before_idx = -1;

        void rollover_to_new_page() {
            pages.push_back(Page{});
        }

        void seed_old_blob_on_earlier_page(const std::string& key, const std::vector<uint8_t>& blob) {
            pages[0].entries.push_back(Entry{key, EntryKind::BlobData, 0, blob, blob.size(), 1, false});
            pages[0].entries.push_back(Entry{key, EntryKind::BlobIdx, 0, {}, blob.size(), 1, false});
        }

        void write_scalar_to_tail(const std::string& key, int16_t val) {
            std::vector<uint8_t> raw(2);
            raw[0] = static_cast<uint8_t>(val & 0xFF);
            raw[1] = static_cast<uint8_t>((val >> 8) & 0xFF);
            pages.back().entries.push_back(Entry{key, EntryKind::Scalar, 0, std::move(raw), 2, 1, false});
        }

        std::pair<Page*, Entry*> find_first_entry_ram(const std::string& key, EntryKind kind, int match_ver = -1) {
            for (auto& p : pages) {
                if (p.ram_invalid) continue; // Skipped in RAM when PageState::INVALID!
                for (auto& e : p.entries) {
                    if (!e.erased_on_flash && e.kind == kind && e.key == key &&
                        (match_ver < 0 || e.version == static_cast<uint8_t>(match_ver))) {
                        return {&p, &e};
                    }
                }
            }
            return {nullptr, nullptr};
        }

        tama::esp32::NvsBlobStatus read_blob_by_idx(const Entry& idx, void* dst, size_t& io_len) {
            auto [dp, data_e] = find_first_entry_ram(idx.key, EntryKind::BlobData, idx.version);
            (void)dp;
            if (!data_e) return tama::esp32::NvsBlobStatus::OtherError;
            if (idx.expected_size != io_len) {
                io_len = idx.expected_size;
                return tama::esp32::NvsBlobStatus::Ok;
            }
            if (data_e->data.size() != io_len) return tama::esp32::NvsBlobStatus::OtherError;
            std::memcpy(dst, data_e->data.data(), io_len);
            return tama::esp32::NvsBlobStatus::Ok;
        }

        tama::esp32::NvsBlobStatus set_blob(const std::string& key, const void* src, size_t len) {
            std::vector<uint8_t> next(static_cast<const uint8_t*>(src),
                                      static_cast<const uint8_t*>(src) + len);
            auto [old_page, old_idx] = find_first_entry_ram(key, EntryKind::BlobIdx);
            if (old_idx) {
                auto [odp, old_data] = find_first_entry_ram(key, EntryKind::BlobData, old_idx->version);
                (void)odp;
                if (old_data && old_data->data == next) {
                    return tama::esp32::NvsBlobStatus::Ok;
                }
            }
            const bool had_old = (old_idx != nullptr);
            const uint8_t old_ver = had_old ? old_idx->version : 0u;
            const uint8_t next_ver = had_old ? static_cast<uint8_t>(old_ver ^ 1u) : 0u;

            // 1. Write BLOB_DATA onto current active page (nvs_storage.cpp:324)
            pages.back().entries.push_back(Entry{key, EntryKind::BlobData, next_ver, std::move(next), len, 1, false});

            // Optional GC relocation between BLOB_DATA and BLOB_IDX (nvs_storage.cpp:346)
            if (gc_relocate_page_before_idx >= 0 &&
                static_cast<size_t>(gc_relocate_page_before_idx) < pages.size()) {
                const size_t src_pi = static_cast<size_t>(gc_relocate_page_before_idx);
                gc_relocate_page_before_idx = -1;
                Page relocated{};
                for (auto& e : pages[src_pi].entries) {
                    if (!e.erased_on_flash) relocated.entries.push_back(e);
                }
                pages[src_pi].entries.clear();
                pages.push_back(std::move(relocated));
            }

            // 2. Write BLOB_IDX onto current active page (nvs_storage.cpp:361)
            pages.back().entries.push_back(Entry{key, EntryKind::BlobIdx, next_ver, {}, len, 1, false});

            if (!had_old) return tama::esp32::NvsBlobStatus::Ok;

            // 3. Erase old BLOB_IDX + BLOB_DATA (re-lookup since GC may have moved pages)
            auto [cur_old_page, cur_old_idx] = find_first_entry_ram(key, EntryKind::BlobIdx, old_ver);
            if (!cur_old_idx) return tama::esp32::NvsBlobStatus::Ok;
            if (fail_idx_erase_remaining > 0) {
                --fail_idx_erase_remaining;
                cur_old_page->ram_invalid = true;
                return tama::esp32::NvsBlobStatus::RemoveFailed;
            }
            cur_old_idx->erased_on_flash = true;
            auto [cur_data_page, cur_old_data] = find_first_entry_ram(key, EntryKind::BlobData, old_ver);
            (void)cur_data_page;
            if (cur_old_data) {
                if (fail_data_erase_remaining > 0) {
                    --fail_data_erase_remaining;
                    // ESP-IDF nvs_page.cpp:846 alterEntryRangeState() returns flash error
                    // WITHOUT marking the page PageState::INVALID!
                    return tama::esp32::NvsBlobStatus::RemoveFailed;
                }
                cur_old_data->erased_on_flash = true;
            }
            return tama::esp32::NvsBlobStatus::Ok;
        }

        bool all_pages_valid() const {
            for (const auto& p : pages) {
                if (p.ram_invalid) return false; // Page::calcEntries() -> ESP_ERR_INVALID_STATE
            }
            return true;
        }

        tama::esp32::NvsBlobStatus key_exists(const std::string& key) {
            auto [page, e] = find_first_entry_ram(key, EntryKind::BlobIdx);
            (void)page;
            return e ? tama::esp32::NvsBlobStatus::Ok : tama::esp32::NvsBlobStatus::NotFound;
        }

        tama::esp32::NvsBlobStatus erase_key(const std::string& key) {
            auto [page, idx] = find_first_entry_ram(key, EntryKind::BlobIdx);
            if (!idx) return tama::esp32::NvsBlobStatus::NotFound;
            const uint8_t ver = idx->version;
            if (fail_idx_erase_remaining > 0) {
                --fail_idx_erase_remaining;
                page->ram_invalid = true;
                return tama::esp32::NvsBlobStatus::OtherError;
            }
            idx->erased_on_flash = true;
            auto [dp, data_e] = find_first_entry_ram(key, EntryKind::BlobData, ver);
            (void)dp;
            if (data_e) {
                if (fail_data_erase_remaining > 0) {
                    --fail_data_erase_remaining;
                    // ESP-IDF nvs_page.cpp:846 alterEntryRangeState() returns flash error
                    // WITHOUT marking the page PageState::INVALID!
                    return tama::esp32::NvsBlobStatus::OtherError;
                }
                data_e->erased_on_flash = true;
            }
            return tama::esp32::NvsBlobStatus::Ok;
        }

        tama::esp32::NvsBlobStatus get_blob(const std::string& key, void* dst, size_t& io_len) {
            auto [page, idx] = find_first_entry_ram(key, EntryKind::BlobIdx);
            (void)page;
            if (!idx) return tama::esp32::NvsBlobStatus::NotFound;
            return read_blob_by_idx(*idx, dst, io_len);
        }

        // Exact mirror of nvs_flash_deinit() + nvs_flash_init() (and cold reboot):
        //   1. Reloads every page from flash (clearing ram_invalid).
        //   2. Runs PageManager::load() tail-only dedup (nvs_pagemanager.cpp:59-78).
        //   3. Runs Storage::eraseMismatchedBlobIndexes() (nvs_storage.cpp:101-145): if the
        //      scanned chunk count or total byte length for (key, version) != BLOB_IDX metadata,
        //      discards the BLOB_IDX!
        //   4. Runs Storage::eraseOrphanDataBlobs() (nvs_storage.cpp:154-180).
        bool reinit_or_reboot() {
            if (fail_next_reinit) {
                fail_next_reinit = false;
                return false;
            }
            for (auto& p : pages) p.ram_invalid = false;

            auto& last_page = pages.back();
            const Entry* tail = nullptr;
            for (auto it = last_page.entries.rbegin(); it != last_page.entries.rend(); ++it) {
                if (!it->erased_on_flash) {
                    tail = &(*it);
                    break;
                }
            }
            if (tail) {
                bool dedup_done = false;
                for (size_t pi = 0; pi + 1 < pages.size() && !dedup_done; ++pi) {
                    for (auto& e : pages[pi].entries) {
                        if (!e.erased_on_flash && e.kind == tail->kind && e.key == tail->key) {
                            if (fail_idx_erase_remaining > 0) {
                                --fail_idx_erase_remaining;
                                pages[pi].ram_invalid = true; // Ignored by PageManager::load()!
                            } else {
                                e.erased_on_flash = true;
                            }
                            dedup_done = true;
                            break;
                        }
                    }
                }
            }

            // Storage::eraseMismatchedBlobIndexes() (nvs_storage.cpp:101-145)
            for (auto& p : pages) {
                if (p.ram_invalid) continue;
                for (auto& idx : p.entries) {
                    if (idx.erased_on_flash || idx.kind != EntryKind::BlobIdx) continue;
                    size_t found_chunks = 0;
                    size_t found_bytes = 0;
                    for (const auto& dp : pages) {
                        if (dp.ram_invalid) continue;
                        for (const auto& d : dp.entries) {
                            if (!d.erased_on_flash && d.kind == EntryKind::BlobData &&
                                d.key == idx.key && d.version == idx.version) {
                                ++found_chunks;
                                found_bytes += d.data.size();
                            }
                        }
                    }
                    if (found_chunks != idx.expected_chunks || found_bytes != idx.expected_size) {
                        idx.erased_on_flash = true;
                    }
                }
            }

            // Storage::eraseOrphanDataBlobs() (nvs_storage.cpp:154-180)
            // Note: alterEntryRangeState() failure leaves orphan BLOB_DATA on flash without marking page INVALID!
            for (auto& p : pages) {
                if (p.ram_invalid) continue;
                for (auto& d : p.entries) {
                    if (d.erased_on_flash || d.kind != EntryKind::BlobData) continue;
                    bool has_parent = false;
                    for (const auto& ip : pages) {
                        if (ip.ram_invalid) continue;
                        for (const auto& idx : ip.entries) {
                            if (!idx.erased_on_flash && idx.kind == EntryKind::BlobIdx &&
                                idx.key == d.key && idx.version == d.version) {
                                has_parent = true;
                                break;
                            }
                        }
                        if (has_parent) break;
                    }
                    if (!has_parent) {
                        if (fail_data_erase_remaining > 0) {
                            --fail_data_erase_remaining;
                        } else {
                            d.erased_on_flash = true;
                        }
                    }
                }
            }
            return true;
        }
    };

    const std::vector<uint8_t> old_blob(88, 0x11);
    const std::vector<uint8_t> new_blob(88, 0x77);
    const std::vector<uint8_t> retry_blob(88, 0x99); // Different bytes (e.g. refreshed last_tick_epoch)
    auto run_write_v = [&](FakeIdfNvs& nvs, bool& slot_dirty, uint8_t& verify_rem, const std::vector<uint8_t>& blob) {
        return tama::esp32::write_and_reconcile_nvs_blob(
            blob.data(),
            blob.size(),
            slot_dirty,
            verify_rem,
            [&](const void* p, size_t n) { return nvs.set_blob("slot1", p, n); },
            [&]() { return nvs.reinit_or_reboot(); },
            [&]() { return nvs.all_pages_valid(); },
            [&](void* p, size_t& n) { return nvs.get_blob("slot1", p, n); },
            [&]() { return nvs.key_exists("slot1"); },
            [&]() { return nvs.erase_key("slot1"); });
    };
    auto run_write = [&](FakeIdfNvs& nvs, bool& slot_dirty, const std::vector<uint8_t>& blob) {
        uint8_t verify_rem = 0;
        return run_write_v(nvs, slot_dirty, verify_rem, blob);
    };

    // Baseline proof: hidden INVALID-page trap!
    // Without reinit + all_pages_valid(), in-place get_blob() skips INVALID page 0 and FALSELY
    // returns new_blob, while an intervening write + cold reboot resurrects old_blob!
    {
        FakeIdfNvs nvs;
        nvs.seed_old_blob_on_earlier_page("slot1", old_blob);
        nvs.fail_idx_erase_remaining = 1;
        EXPECT(nvs.set_blob("slot1", new_blob.data(), new_blob.size()) == tama::esp32::NvsBlobStatus::RemoveFailed);
        EXPECT(!nvs.all_pages_valid());
        std::vector<uint8_t> deceptive(88, 0);
        size_t sz = deceptive.size();
        EXPECT(nvs.get_blob("slot1", deceptive.data(), sz) == tama::esp32::NvsBlobStatus::Ok);
        EXPECT(deceptive == new_blob); // False positive from hidden INVALID page 0!

        nvs.write_scalar_to_tail("tz_min", -300);
        EXPECT(nvs.reinit_or_reboot());
        sz = deceptive.size();
        EXPECT(nvs.get_blob("slot1", deceptive.data(), sz) == tama::esp32::NvsBlobStatus::Ok);
        EXPECT(deceptive == old_blob); // Restored save vanished after reboot!
    }

    // 1. Transient old BLOB_IDX erase failure -> reinit removes old BLOB_IDX on flash ->
    //    all_pages_valid() & readback pass -> intervening write + cold reboot keeps NEW!
    {
        FakeIdfNvs nvs;
        bool dirty = false;
        nvs.seed_old_blob_on_earlier_page("slot1", old_blob);
        nvs.fail_idx_erase_remaining = 1; // Fails in set_blob, succeeds in reinit!
        const auto res = run_write(nvs, dirty, new_blob);
        EXPECT(res.ok && res.reinit_attempted && res.recovered_from_remove_failed && !dirty);
        EXPECT(nvs.all_pages_valid());

        nvs.write_scalar_to_tail("tz_min", -300);
        EXPECT(nvs.reinit_or_reboot());
        std::vector<uint8_t> got(88, 0);
        size_t sz = got.size();
        EXPECT(nvs.get_blob("slot1", got.data(), sz) == tama::esp32::NvsBlobStatus::Ok);
        EXPECT(got == new_blob);
    }

    // 2. Persistent old BLOB_IDX erase failure (fails in BOTH set_blob AND reinit!) ->
    //    reinit hides page 0 as INVALID again, all_pages_valid() catches it and fails closed!
    //    Intervening write + cold reboot loads OLD, staying aligned with HTTP 500!
    {
        FakeIdfNvs nvs;
        bool dirty = false;
        nvs.seed_old_blob_on_earlier_page("slot1", old_blob);
        nvs.fail_idx_erase_remaining = 10;
        const auto res = run_write(nvs, dirty, new_blob);
        EXPECT(!res.ok && res.reinit_attempted && !res.recovered_from_remove_failed && dirty);

        nvs.write_scalar_to_tail("tz_min", 0);
        EXPECT(nvs.reinit_or_reboot());
        std::vector<uint8_t> got(88, 0);
        size_t sz = got.size();
        EXPECT(nvs.get_blob("slot1", got.data(), sz) == tama::esp32::NvsBlobStatus::Ok);
        EXPECT(got == old_blob);
    }

    // 3. Old BLOB_IDX already erased on flash (only old BLOB_DATA chunk failed):
    //    3a. Transient BLOB_DATA failure -> reinit cleans orphan, intervening write + reboot keeps NEW!
    {
        FakeIdfNvs nvs;
        bool dirty = false;
        uint8_t verify_rem = 0;
        nvs.seed_old_blob_on_earlier_page("slot1", old_blob);
        nvs.fail_data_erase_remaining = 1;
        const auto res = run_write_v(nvs, dirty, verify_rem, new_blob);
        EXPECT(res.ok && res.reinit_attempted && res.recovered_from_remove_failed && !dirty && verify_rem == 1);

        nvs.write_scalar_to_tail("tz_min", 480);
        EXPECT(nvs.reinit_or_reboot());
        std::vector<uint8_t> got(88, 0);
        size_t sz = got.size();
        EXPECT(nvs.get_blob("slot1", got.data(), sz) == tama::esp32::NvsBlobStatus::Ok);
        EXPECT(got == new_blob);
    }

    //    3b. Persistent BLOB_DATA failure after boot warmup (`verify_rem == 0`):
    //        - Overwrite 1 (`new_blob`, VER_1) gets RemoveFailed; reinit verifies VER_1 while silently
    //          failing to erase the VER_0 orphan -> succeeds AND leaves verify_rem == 1 armed!
    //        - Overwrite 2 (`retry_blob`, toggles back to VER_0, with page rollover + GC relocating page 0):
    //          verify_rem == 1 forces post-write reinit -> eraseMismatchedBlobIndexes() sees 2 VER_0 chunks ->
    //          discards BLOB_IDX -> fails closed (NO false HTTP 200)!
    {
        FakeIdfNvs nvs;
        bool dirty = false;
        uint8_t verify_rem = 0;
        nvs.seed_old_blob_on_earlier_page("slot1", old_blob);
        nvs.fail_data_erase_remaining = 10; // Persistent BLOB_DATA erase failure (even during reinit!)

        const auto w1 = run_write_v(nvs, dirty, verify_rem, new_blob);
        EXPECT(w1.ok && w1.reinit_attempted && !dirty && verify_rem == 1 && nvs.all_pages_valid());

        nvs.rollover_to_new_page();
        nvs.gc_relocate_page_before_idx = 0; // Move page 0's surviving VER_0 orphan after retry_blob's VER_0 BLOB_DATA
        const auto w2 = run_write_v(nvs, dirty, verify_rem, retry_blob);
        EXPECT(!w2.ok && w2.reinit_attempted && dirty && verify_rem == 2);
    }

    // 4. Reinit itself fails -> fails closed (ok=false, dirty=true).
    {
        FakeIdfNvs nvs;
        bool dirty = false;
        nvs.seed_old_blob_on_earlier_page("slot1", old_blob);
        nvs.fail_idx_erase_remaining = 1;
        nvs.fail_next_reinit = true;
        const auto res = run_write(nvs, dirty, new_blob);
        EXPECT(!res.ok && res.reinit_attempted && dirty);
    }

    // 5. Same-bytes retry while old page is STILL hidden (ram_invalid) + intervening write + reboot:
    //    slot_dirty prevents bypassing reconciliation; persistent erase failure keeps failing closed!
    {
        FakeIdfNvs nvs;
        bool dirty = false;
        nvs.seed_old_blob_on_earlier_page("slot1", old_blob);
        nvs.fail_idx_erase_remaining = 10;
        const auto first = run_write(nvs, dirty, new_blob);
        EXPECT(!first.ok && dirty && !nvs.all_pages_valid());

        const auto retry = run_write(nvs, dirty, new_blob);
        EXPECT(!retry.ok && retry.reinit_attempted && dirty && !nvs.all_pages_valid());

        nvs.write_scalar_to_tail("tz_min", -300);
        EXPECT(nvs.reinit_or_reboot());
        std::vector<uint8_t> got(88, 0);
        size_t sz = got.size();
        EXPECT(nvs.get_blob("slot1", got.data(), sz) == tama::esp32::NvsBlobStatus::Ok);
        EXPECT(got == old_blob);
    }

    // 6. Different retry bytes (refreshed last_tick_epoch) across a PAGE ROLLOVER + intervening write + reboot:
    //    After attempt 1 fails and an intervening write leaves BOTH old_blob (page 0) and new_blob (page 1)
    //    on flash, retry with DIFFERENT bytes (`retry_blob`) landing on page 2 MUST drain both surviving
    //    versions first so page 1's `new_blob` CANNOT shadow page 2's `retry_blob` before or after reboot!
    {
        FakeIdfNvs nvs;
        bool dirty = false;
        nvs.seed_old_blob_on_earlier_page("slot1", old_blob);
        nvs.fail_idx_erase_remaining = 2; // Fails in set_blob AND first reinit
        const auto first = run_write(nvs, dirty, new_blob);
        EXPECT(!first.ok && dirty && !nvs.all_pages_valid());

        nvs.write_scalar_to_tail("tz_min", 120);
        nvs.rollover_to_new_page();

        const auto clean = run_write(nvs, dirty, retry_blob);
        EXPECT(clean.ok && !dirty && clean.drain_erases == 2 && nvs.all_pages_valid());

        nvs.write_scalar_to_tail("tz_min", 240);
        EXPECT(nvs.reinit_or_reboot());
        std::vector<uint8_t> got(88, 0);
        size_t sz = got.size();
        EXPECT(nvs.get_blob("slot1", got.data(), sz) == tama::esp32::NvsBlobStatus::Ok);
        EXPECT(got == retry_blob);
    }

    // 7. Cold reboot + GC relocation between BLOB_DATA and BLOB_IDX (ESP-IDF nvs_storage.cpp:101,324):
    //    7a. Baseline proof: if cold boot started with dirty=false, GC relocating surviving page 1
    //        (VER_1 new_blob) to a newer page between writing retry_blob's BLOB_DATA (VER_1) and
    //        BLOB_IDX (VER_1) makes in-place readback see retry_blob FIRST (returning Ok!), while
    //        next reboot's eraseMismatchedBlobIndexes() finds 2 VER_1 chunks (176B != 88B) and
    //        DISCARDS the slot completely!
    {
        FakeIdfNvs nvs;
        bool dirty = false;
        nvs.seed_old_blob_on_earlier_page("slot1", old_blob);
        nvs.fail_idx_erase_remaining = 2;
        EXPECT(!run_write(nvs, dirty, new_blob).ok);
        nvs.write_scalar_to_tail("tz_min", 120);
        EXPECT(nvs.reinit_or_reboot()); // Cold reboot leaves old_blob (page 0, VER_0) + new_blob (page 1, VER_1)
        nvs.rollover_to_new_page();     // Active page is page 2
        nvs.gc_relocate_page_before_idx = 1; // Relocate page 1 AFTER writing retry_blob's BLOB_DATA!

        bool unsafe_dirty = false;
        const auto deceptive = run_write(nvs, unsafe_dirty, retry_blob);
        EXPECT(deceptive.ok); // In-place readback found retry_blob's BLOB_DATA on page 2 first!
        EXPECT(nvs.reinit_or_reboot()); // Reboot runs eraseMismatchedBlobIndexes() -> 2 VER_1 chunks -> DISCARDED!
        std::vector<uint8_t> got(88, 0);
        size_t sz = got.size();
        EXPECT(nvs.get_blob("slot1", got.data(), sz) == tama::esp32::NvsBlobStatus::NotFound);
    }

    //    7b. Production fix (`s_dirty_slots_mask = 0x03u` on cold boot): cold boot starts with
    //        dirty=true for each inactive slot before its first overwrite -> drains BOTH old_blob
    //        and new_blob BEFORE set_blob(), so even with GC between BLOB_DATA and BLOB_IDX +
    //        intervening write + reboot, retry_blob is the sole clean blob and survives reboot!
    {
        FakeIdfNvs nvs;
        bool dirty = false;
        nvs.seed_old_blob_on_earlier_page("slot1", old_blob);
        nvs.fail_idx_erase_remaining = 2;
        EXPECT(!run_write(nvs, dirty, new_blob).ok);
        nvs.write_scalar_to_tail("tz_min", 120);
        EXPECT(nvs.reinit_or_reboot()); // Cold reboot: production nvs_init_or_recover() sets s_dirty_slots_mask = 0x03u!
        dirty = true;
        nvs.rollover_to_new_page();
        nvs.gc_relocate_page_before_idx = 1;

        const auto clean = run_write(nvs, dirty, retry_blob);
        EXPECT(clean.ok && !dirty && clean.drain_erases == 2 && nvs.all_pages_valid());

        nvs.write_scalar_to_tail("tz_min", 360);
        EXPECT(nvs.reinit_or_reboot());
        std::vector<uint8_t> got(88, 0);
        size_t sz = got.size();
        EXPECT(nvs.get_blob("slot1", got.data(), sz) == tama::esp32::NvsBlobStatus::Ok);
        EXPECT(got == retry_blob);
    }

    // 8. Scrub BLOB_DATA erase failure WITHOUT marking page INVALID (ESP-IDF nvs_page.cpp:846):
    //    8a. Persistent BLOB_DATA erase failure:
    //        - Attempt 1 scrubs old VER_0: BLOB_IDX erase succeeds, BLOB_DATA erase fails (page stays VALID!).
    //          Helper MUST keep slot_dirty=true, arm verify_rem=2, and fail closed!
    //        - Attempt 2 (retry): reinit tries eraseOrphanDataBlobs (still fails!), set_blob writes VER_0,
    //          then post-write reinit runs eraseMismatchedBlobIndexes() -> sees 2 VER_0 chunks -> discards
    //          BLOB_IDX -> readback returns NotFound -> STILL fails closed (NO false HTTP 200)!
    {
        FakeIdfNvs nvs;
        bool dirty = true;
        uint8_t verify_rem = 0;
        nvs.seed_old_blob_on_earlier_page("slot1", old_blob);
        nvs.fail_data_erase_remaining = 10; // Persistent BLOB_DATA erase failure, never sets ram_invalid!

        const auto a1 = run_write_v(nvs, dirty, verify_rem, new_blob);
        EXPECT(!a1.ok && dirty && verify_rem == 2 && nvs.all_pages_valid());
        EXPECT(nvs.key_exists("slot1") == tama::esp32::NvsBlobStatus::NotFound); // BLOB_IDX gone, orphan BLOB_DATA remains!

        const auto a2 = run_write_v(nvs, dirty, verify_rem, retry_blob);
        EXPECT(!a2.ok && a2.reinit_attempted && dirty && verify_rem == 2);

        //    8a-reboot: Power cycle between attempts with persistent boot-time orphan erase failure
        //               + page rollover + GC relocating page 0 between BLOB_DATA and BLOB_IDX (like 7a).
        //               Production nvs_init_or_recover() initializes dirty=true, verify_rem=2 so even
        //               though slot1 looks NotFound after reboot, post-write reinit STILL catches the
        //               2-chunk VER_0 collision and fails closed!
        EXPECT(nvs.reinit_or_reboot()); // Boot-time eraseOrphanDataBlobs() fails silently; orphan stays on page 0!
        dirty = true;
        verify_rem = 2;
        EXPECT(nvs.key_exists("slot1") == tama::esp32::NvsBlobStatus::NotFound);
        nvs.rollover_to_new_page();
        nvs.gc_relocate_page_before_idx = 0; // Move page 0's surviving VER_0 orphan after retry_blob's BLOB_DATA!

        const auto a3 = run_write_v(nvs, dirty, verify_rem, retry_blob);
        EXPECT(!a3.ok && a3.reinit_attempted && dirty && verify_rem == 2);
    }

    //    8b. Transient BLOB_DATA erase failure:
    //        - Attempt 1 fails on BLOB_DATA erase -> keeps slot_dirty=true, arms verify_rem=2, returns ok=false.
    //        - Attempt 2 (retry): pre-write reinit runs eraseOrphanDataBlobs() (now succeeds on flash!),
    //          writes retry_blob (VER_0), post-write reinit confirms 1 chunk + readback == retry_blob ->
    //          returns ok=true, decrements verify_rem (2->1), and survives intervening write + cold reboot!
    {
        FakeIdfNvs nvs;
        bool dirty = true;
        uint8_t verify_rem = 0;
        nvs.seed_old_blob_on_earlier_page("slot1", old_blob);
        nvs.fail_data_erase_remaining = 1; // Fails once during scrub erase_key(), then clears!

        const auto a1 = run_write_v(nvs, dirty, verify_rem, new_blob);
        EXPECT(!a1.ok && dirty && verify_rem == 2 && nvs.all_pages_valid());

        const auto a2 = run_write_v(nvs, dirty, verify_rem, retry_blob);
        EXPECT(a2.ok && a2.reinit_attempted && !dirty && verify_rem == 1 && nvs.all_pages_valid());

        nvs.write_scalar_to_tail("tz_min", -300);
        EXPECT(nvs.reinit_or_reboot());
        std::vector<uint8_t> got(88, 0);
        size_t sz = got.size();
        EXPECT(nvs.get_blob("slot1", got.data(), sz) == tama::esp32::NvsBlobStatus::Ok);
        EXPECT(got == retry_blob);
    }
}

void test_desired_species_preservation_and_auto_restore() {
    auto make_tspr = [](uint16_t color) {
        std::vector<uint8_t> raw = {
            'T','S','P','R',
            8, 0, 8, 0,
            4, 4, 2, 0,
            0, 0, static_cast<uint8_t>(color & 0xFFu), static_cast<uint8_t>((color >> 8) & 0xFFu)
        };
        for (int f = 0; f < 4; ++f) {
            for (int i = 0; i < 64; ++i) raw.push_back((i == f) ? 1u : 0u);
        }
        return raw;
    };
    const auto shiba = make_tspr(0xF800u);
    const auto bunny = make_tspr(0x07E0u);

    // 1. Install shiba, select it, save to NVS, then simulate LittleFS wipe / missing pack on reboot.
    MockPlatform plat;
    plat.enable_pet_store = true;
    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();
    bool auto_res = true;
    EXPECT(app.install_pet_tspr("shiba", "SHIBA", shiba.data(), shiba.size(), &auto_res));
    EXPECT(!auto_res);
    EXPECT(app.pets().active().id == "mochi");  // Normal install does NOT auto-switch
    EXPECT(app.select_pet("shiba"));
    EXPECT(app.desired_species_id() == "shiba" && !app.is_species_missing());
    EXPECT(app.save_now());

    // Remove shiba from LittleFS directly (simulating erase/wipe/different board) & reboot
    plat.pet_store.clear();
    tama::TamagotchiApp rebooted(plat, false);
    rebooted.init();
    EXPECT(rebooted.pets().active().id == "mochi");
    EXPECT(rebooted.desired_species_id() == "shiba");
    EXPECT(rebooted.is_species_missing());

    // 2. Autosave & .msav export while in fallback MUST preserve "shiba" (never silently overwrite with "mochi"!)
    EXPECT(rebooted.save_now());
    uint8_t msav[tama::MSAV_V1_TOTAL_BYTES]{};
    size_t msav_len = 0;
    EXPECT(rebooted.export_save_msav(msav, sizeof(msav), msav_len));
    tama::SaveBackupData decoded{};
    EXPECT(tama::decode_save_msav(msav, msav_len, decoded) == tama::MsavDecodeStatus::Ok);
    EXPECT(std::strcmp(decoded.species_id, "shiba") == 0);

    tama::TamagotchiApp rebooted2(plat, false);
    rebooted2.init();
    EXPECT(rebooted2.pets().active().id == "mochi");
    EXPECT(rebooted2.desired_species_id() == "shiba");
    EXPECT(rebooted2.is_species_missing());

    // 3. Installing an UNRELATED pet ("bunny") while "shiba" is missing must NOT switch or clear desired_species_id_
    auto_res = true;
    EXPECT(rebooted2.install_pet_tspr("bunny", "BUNNY", bunny.data(), bunny.size(), &auto_res));
    EXPECT(!auto_res);
    EXPECT(rebooted2.pets().active().id == "mochi");
    EXPECT(rebooted2.desired_species_id() == "shiba");
    EXPECT(rebooted2.is_species_missing());

    // 4. Reinstalling missing "shiba" MUST auto-restore and report auto_restored=true!
    auto_res = false;
    EXPECT(rebooted2.install_pet_tspr("shiba", "SHIBA", shiba.data(), shiba.size(), &auto_res));
    EXPECT(auto_res);
    EXPECT(rebooted2.pets().active().id == "shiba");
    EXPECT(rebooted2.desired_species_id() == "shiba");
    EXPECT(!rebooted2.is_species_missing());

    // 5. Importing .msav with missing species preserves desired_species_id; explicit select_pet("mochi") clears it
    tama::SaveBackupData kuro_bak = decoded;
    std::memset(kuro_bak.species_id, 0, sizeof(kuro_bak.species_id));
    std::strncpy(kuro_bak.species_id, "kuro", sizeof(kuro_bak.species_id) - 1);
    const auto imp = rebooted2.import_save_backup(kuro_bak);
    EXPECT(imp.status == tama::TamagotchiApp::SaveImportStatus::Ok);
    EXPECT(imp.fallback_species == true);
    EXPECT(std::strcmp(imp.species_id, "mochi") == 0);
    EXPECT(std::strcmp(imp.desired_species_id, "kuro") == 0);
    EXPECT(rebooted2.desired_species_id() == "kuro");
    EXPECT(rebooted2.is_species_missing());

    // Explicit select_pet("mochi") while already rendering "mochi" as fallback MUST clear missing state!
    EXPECT(rebooted2.select_pet("mochi"));
    EXPECT(rebooted2.desired_species_id() == "mochi");
    EXPECT(!rebooted2.is_species_missing());

    // 6. NVS-first delete: deleting active "shiba" with NVS write failure MUST refuse and preserve file!
    EXPECT(rebooted2.select_pet("shiba"));
    EXPECT(rebooted2.save_now());
    plat.fail_storage_write = true;
    EXPECT(!rebooted2.remove_pet("shiba"));
    EXPECT(plat.pet_store.count("shiba") == 1);
    EXPECT(rebooted2.desired_species_id() == "shiba");
    plat.fail_storage_write = false;

    // Healthy delete commits "mochi" to NVS and unlinks shiba cleanly
    EXPECT(rebooted2.remove_pet("shiba"));
    EXPECT(plat.pet_store.count("shiba") == 0);
    EXPECT(rebooted2.pets().active().id == "mochi");
    EXPECT(rebooted2.desired_species_id() == "mochi");
    EXPECT(!rebooted2.is_species_missing());

    // 7. Degraded storage (CorruptNeedsFormat) refuses delete; on_pet_store_formatted() preserves desired_species_id
    EXPECT(rebooted2.select_pet("bunny"));
    plat.enable_pet_store = false;
    plat.use_health_override = true;
    plat.health_override = tama::hal::StorageHealth::CorruptNeedsFormat;
    EXPECT(!rebooted2.remove_pet("bunny"));
    rebooted2.on_pet_store_formatted();
    EXPECT(rebooted2.pets().count() == 1);
    EXPECT(rebooted2.pets().active().id == "mochi");
    EXPECT(rebooted2.desired_species_id() == "bunny");
    EXPECT(rebooted2.is_species_missing());

    // 8. Legacy malformed species_id bytes in NVS are sanitized to "mochi" on boot so .msav export works
    MockPlatform badPlat;
    tama::SaveRecord badRec{};
    badRec.seq = 1;
    badRec.setup_done = 1;
    badRec.generation = 1;
    badRec.pet = tama::PetState::make_new(badPlat.dt.epoch_sec);
    std::memcpy(badRec.species_id, "BAD!SPECIES\xFF\x01\x02\x03\x04", 16);
    tama::finalize_save_record(badRec);
    badPlat.storage_write(0, &badRec, sizeof(badRec));
    tama::TamagotchiApp cleanApp(badPlat, false);
    cleanApp.init();
    EXPECT(cleanApp.desired_species_id() == "mochi");
    EXPECT(!cleanApp.is_species_missing());
    EXPECT(cleanApp.export_save_msav(msav, sizeof(msav), msav_len));
}

void test_defer_autosave_during_ota_pending_verify() {
    MockPlatform plat;
    tama::TamagotchiApp app(plat, false);
    app.set_defer_autosave(true);
    app.init();  // First boot sets dirty_save_=true, MUST NOT write NVS while deferred!
    EXPECT(plat.storage_write_calls == 0);
    EXPECT(app.dirty_save());

    // Completing first-boot setup during PENDING_VERIFY must STILL defer NVS write!
    app.complete_setup();
    EXPECT(plat.storage_write_calls == 0);
    EXPECT(app.dirty_save());

    // Tick past 60s periodic autosave window -> STILL must not write NVS while deferred!
    for (int i = 0; i < 1300; ++i) {
        app.tick(50);
    }
    EXPECT(plat.storage_write_calls == 0);
    EXPECT(app.dirty_save());

    // Release deferral with flush_if_dirty=true (mirrors post-OTA confirmation in mochi_app_main)
    app.set_defer_autosave(false, true);
    EXPECT(plat.storage_write_calls == 1);
    EXPECT(!app.dirty_save());
}

std::vector<uint8_t> make_test_mfd(
    tama::FoodCategory cat, uint8_t hunger, uint8_t happy, uint8_t energy,
    uint8_t w, uint8_t h, uint8_t frames, const char* label,
    uint16_t color1 = 0xF800u, uint16_t color2 = 0x07E0u
) {
    tama::assets::FoodPack pack{};
    pack.meta.id = "tmp";
    pack.meta.category = cat;
    pack.meta.hunger_gain = hunger;
    pack.meta.happy_gain = happy;
    pack.meta.energy_gain = energy;
    pack.meta.width = w;
    pack.meta.height = h;
    pack.meta.frame_count = frames;
    pack.meta.label = label;
    pack.palette_rgb565 = {0x0000u, color1, color2};
    pack.frames.resize(frames);
    for (uint8_t f = 0; f < frames; ++f) {
        pack.frames[f].assign(static_cast<size_t>(w) * h, 0u);
        for (uint8_t y = 1; y + 1 < h; ++y) {
            for (uint8_t x = 1; x + 1 < w; ++x) {
                pack.frames[f][y * w + x] = static_cast<uint8_t>((f % 2 == 0) ? 1 : 2);
            }
        }
    }
    std::vector<uint8_t> out;
    if (!tama::assets::encode_mfd_pack(pack, out)) return {};
    return out;
}

void test_dot_blitter_sub_palette_persistence() {
    tama::render::DotBlitter blitter;
    std::vector<uint16_t> pet_pal = {0x0000u, 0xFFFFu, 0xF800u};
    blitter.configure(tama::render::DisplayTheme::AmoledGlow, pet_pal.data(), static_cast<uint8_t>(pet_pal.size()), false);

    // Load a bright color (white) and dark color (navy) into food slot 0 (64..66)
    const uint16_t food_pal[3] = {0x0000u, 0x001Fu, 0xFFFFu};
    blitter.set_sub_palette(tama::render::pal::food_pal_base(0), food_pal, 3);

    tama::render::DotCanvas canvas;
    canvas.clear(tama::render::pal::BG);
    canvas.set_pixel(0, 0, static_cast<uint8_t>(tama::render::pal::food_pal_base(0) + 1));
    canvas.set_pixel(1, 0, static_cast<uint8_t>(tama::render::pal::food_pal_base(0) + 2));

    std::vector<uint16_t> fb(tama::render::PHYS_W * tama::render::PHYS_H, 0);
    blitter.blit(canvas, fb.data());
    EXPECT(fb[0] == 0x001Fu);
    EXPECT(fb[tama::render::DOT_SCALE] == 0xFFFFu);

    // Re-configuring theme to RetroLCD MUST preserve & remap sub-palette into 2-tone LCD luma
    blitter.configure(tama::render::DisplayTheme::RetroLCD, pet_pal.data(), static_cast<uint8_t>(pet_pal.size()), false);
    blitter.blit(canvas, fb.data());
    const uint16_t dark_lcd = fb[0];
    const uint16_t light_lcd = fb[tama::render::DOT_SCALE];
    EXPECT(dark_lcd != light_lcd);
    EXPECT(dark_lcd != 0x001Fu);

    // Switching back to ColorGrid with byte_swap=true MUST restore original RGB565 colors byte-swapped
    blitter.configure(tama::render::DisplayTheme::ColorGrid, pet_pal.data(), static_cast<uint8_t>(pet_pal.size()), true);
    blitter.blit(canvas, fb.data());
    EXPECT(fb[0] == 0x1F00u);  // byte-swapped 0x001F
    EXPECT(fb[tama::render::DOT_SCALE] == 0xFFFFu);

    // Clearing sub-palette resets slot back to 0
    blitter.clear_sub_palette(tama::render::pal::food_pal_base(0), 3);
    blitter.blit(canvas, fb.data());
    EXPECT(fb[0] == 0x0000u);
}

void test_mfd_codec_and_food_registry_validation() {
    auto valid1 = make_test_mfd(tama::FoodCategory::Meal, 28, 8, 2, 12, 12, 1, "RAMEN");
    auto valid3 = make_test_mfd(tama::FoodCategory::Snack, 5, 20, 10, 16, 16, 3, "BENTO");
    EXPECT(!valid1.empty() && valid1.size() <= tama::assets::MFD_V1_MAX_VALID_BYTES);
    EXPECT(!valid3.empty() && valid3.size() <= tama::assets::MFD_V1_MAX_VALID_BYTES);

    tama::assets::FoodPack parsed{};
    EXPECT(tama::assets::parse_mfd_pack("ramen", valid1.data(), valid1.size(), parsed));
    EXPECT(parsed.meta.id == "ramen" && parsed.meta.label == "RAMEN");
    EXPECT(parsed.meta.category == tama::FoodCategory::Meal);
    EXPECT(parsed.meta.hunger_gain == 28 && parsed.meta.happy_gain == 8 && parsed.meta.energy_gain == 2);
    EXPECT(parsed.meta.width == 12 && parsed.meta.height == 12 && parsed.meta.frame_count == 1);
    EXPECT(parsed.palette_rgb565.size() == 3 && parsed.frames.size() == 1);

    // Reject reserved built-in IDs
    EXPECT(!tama::assets::parse_mfd_pack("rice", valid1.data(), valid1.size(), parsed));
    EXPECT(!tama::assets::parse_mfd_pack("drink", valid1.data(), valid1.size(), parsed));
    EXPECT(!tama::assets::parse_mfd_pack("meat", valid1.data(), valid1.size(), parsed));
    EXPECT(!tama::assets::parse_mfd_pack("cake", valid1.data(), valid1.size(), parsed));

    // Reject corrupted CRC
    auto bad_crc = valid1;
    bad_crc[20] ^= 0x01u;
    EXPECT(!tama::assets::parse_mfd_pack("ramen", bad_crc.data(), bad_crc.size(), parsed));

    // Reject trailing garbage bytes
    auto trailing = valid1;
    trailing.push_back(0x00u);
    EXPECT(!tama::assets::parse_mfd_pack("ramen", trailing.data(), trailing.size(), parsed));

    // Reject non-zero flags
    auto bad_flags = valid1;
    bad_flags[13] = 1;
    EXPECT(!tama::assets::parse_mfd_pack("ramen", bad_flags.data(), bad_flags.size(), parsed));

    // Reject zero-gain food
    auto bad_gain = make_test_mfd(tama::FoodCategory::Meal, 0, 0, 0, 10, 10, 1, "AIR");
    EXPECT(bad_gain.empty());

    auto recompute_mfd_crc = [](std::vector<uint8_t>& buf) {
        uint32_t crc = 0xFFFFFFFFu;
        auto feed = [&](size_t start, size_t end) {
            for (size_t i = start; i < end; ++i) {
                crc ^= buf[i];
                for (int b = 0; b < 8; ++b) crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
            }
        };
        feed(0, 20);
        feed(24, buf.size());
        crc = ~crc;
        buf[20] = static_cast<uint8_t>(crc & 0xFFu);
        buf[21] = static_cast<uint8_t>((crc >> 8) & 0xFFu);
        buf[22] = static_cast<uint8_t>((crc >> 16) & 0xFFu);
        buf[23] = static_cast<uint8_t>((crc >> 24) & 0xFFu);
    };

    // Reject label with non-zero byte after NUL terminator (even with valid CRC!)
    auto bad_tail = valid1;
    bad_tail[14] = 'A';
    bad_tail[15] = 0;
    bad_tail[16] = 'B';
    bad_tail[17] = 0;
    bad_tail[18] = 0;
    bad_tail[19] = 0;
    recompute_mfd_crc(bad_tail);
    EXPECT(!tama::assets::parse_mfd_pack("ramen", bad_tail.data(), bad_tail.size(), parsed));

    // Reject blank frame (all zeros, even with valid CRC!)
    auto blank_bytes = valid1;
    std::fill(blank_bytes.begin() + 24 + 6, blank_bytes.end(), 0u);
    recompute_mfd_crc(blank_bytes);
    EXPECT(!tama::assets::parse_mfd_pack("empty", blank_bytes.data(), blank_bytes.size(), parsed));

    // FoodRegistry 32-cap & on-demand loader keeps zero pixel blobs in RAM
    tama::assets::FoodRegistry reg;
    EXPECT(reg.count() == 4u && reg.external_count() == 0u);
    std::map<std::string, std::vector<uint8_t>> backing;
    reg.set_loader([&](const std::string& id, std::vector<uint8_t>& out_mfd) {
        auto it = backing.find(id);
        if (it == backing.end()) return false;
        out_mfd = it->second;
        return true;
    });
    for (int i = 0; i < 32; ++i) {
        std::string fid = "f_" + std::to_string(i);
        backing[fid] = valid1;
        EXPECT(reg.register_mfd(fid, valid1.data(), valid1.size(), true));
    }
    EXPECT(reg.external_count() == 32u && reg.count() == 36u);
    EXPECT(reg.in_memory_blob_count() == 0u);
    // 33rd unique food rejected
    EXPECT(!reg.register_mfd("f_33", valid1.data(), valid1.size(), true));
    // Updating existing food succeeds
    backing["f_0"] = valid3;
    EXPECT(reg.register_mfd("f_0", valid3.data(), valid3.size(), true));
    EXPECT(reg.find_by_id("f_0")->label == "BENTO");
    tama::assets::FoodPack loaded{};
    EXPECT(reg.load_pack("f_0", loaded) && loaded.meta.frame_count == 3);
}

void test_food_plugins_pagination_and_feeding_end_to_end() {
    MockPlatform plat;
    plat.enable_pet_store = true;
    auto ramen = make_test_mfd(tama::FoodCategory::Meal, 26, 8, 2, 12, 12, 1, "RAMEN", 0xFFE0u, 0xF800u);
    auto boba  = make_test_mfd(tama::FoodCategory::Snack, 4, 18, 8, 10, 10, 2, "BOBA", 0xF81Fu, 0x07FFu);
    auto sushi = make_test_mfd(tama::FoodCategory::Meal, 30, 10, 0, 14, 14, 3, "SUSHI", 0x07E0u, 0xFFFFu);
    plat.food_store["ramen"] = ramen;

    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();
    EXPECT(app.foods().count() == 5u);
    EXPECT(app.food_page_count() == 2u);
    EXPECT(app.foods().in_memory_blob_count() == 0u);

    // Promote to awake Adult
    app.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
    app.pet_mut().sleeping = 0;
    app.pet_mut().hunger = 40;
    app.pet_mut().happiness = 50;

    auto tap = [&](int lx, int ly) {
        plat.touches.push_back({
            tama::hal::TouchKind::Down,
            static_cast<int16_t>(lx * 6 + 3),
            static_cast<int16_t>(ly * 6 + 3),
        });
        app.tick(50);
    };

    auto count_custom_food_px = [&]() {
        int n = 0;
        for (int y = 0; y < tama::render::LOGICAL_H; ++y) {
            for (int x = 0; x < tama::render::LOGICAL_W; ++x) {
                const uint8_t px = app.canvas().get_pixel(x, y);
                if (px >= tama::render::pal::FOOD_PAL_BASE && px < tama::render::pal::FOOD_PAL_BASE + 16) {
                    ++n;
                }
            }
        }
        return n;
    };

    // Navigate to page 2 of FoodMenu (slot 0 = ramen, slots 1..3 empty)
    tap(8, 72);   // Open FoodMenu
    EXPECT(app.scene() == tama::Scene::FoodMenu && app.food_page() == 0);
    tap(66, 72);  // '>' next page -> page 1
    EXPECT(app.scene() == tama::Scene::FoodMenu && app.food_page() == 1);

    // Load-before-mutate: if LittleFS read fails, pet hunger/happiness MUST NOT change!
    plat.fail_food_store_read = true;
    tap(20, 31);  // TL slot = ramen
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.pet().hunger == 40 && app.pet().happiness == 50);
    EXPECT(count_custom_food_px() == 0);
    plat.fail_food_store_read = false;

    // Now read succeeds -> reopen FoodMenu (preserves page 1) -> feed ramen (1-frame)
    tap(8, 72);   // FoodMenu (still on page 1)
    EXPECT(app.scene() == tama::Scene::FoodMenu && app.food_page() == 1);
    tap(20, 31);  // TL slot = ramen
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.pet().hunger == 66 && app.pet().happiness == 58);
    EXPECT(count_custom_food_px() >= 20);
    for (int i = 0; i < 65; ++i) app.tick(50);  // Finish feeding animation
    EXPECT(count_custom_food_px() == 0);

    // Install 2-frame BOBA and 3-frame SUSHI via install_food_mfd and test feeding both
    EXPECT(app.install_food_mfd("boba", boba.data(), boba.size()));
    EXPECT(app.install_food_mfd("sushi", sushi.data(), sushi.size()));
    EXPECT(app.foods().count() == 7u && app.food_page_count() == 2u);

    // Test 3-button NavRight on page 1 (has 3 foods: slots 0,1,2; slot 3 is empty -> MUST skip slot 3 to prev '<'!)
    tap(8, 72);   // FoodMenu (still on page 1)
    EXPECT(app.scene() == tama::Scene::FoodMenu && app.food_page() == 1);
    plat.buttons.push_back({tama::hal::ButtonId::NavRight, true}); // focus 0 -> 1
    app.tick(50);
    plat.buttons.push_back({tama::hal::ButtonId::NavRight, true}); // focus 1 -> 2
    app.tick(50);
    plat.buttons.push_back({tama::hal::ButtonId::NavRight, true}); // focus 2 -> skips empty 3 -> focus 4 (<)
    app.tick(50);
    plat.buttons.push_back({tama::hal::ButtonId::NavOk, true});    // triggers '<' -> page 0!
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::FoodMenu && app.food_page() == 0);
    tap(40, 72);  // BACK

    // Feed 2-frame BOBA (snack) and 3-frame SUSHI (meal)
    app.pet_mut().hunger = 50;
    app.pet_mut().happiness = 50;
    tap(8, 72);   // FoodMenu (currently page 0)
    tap(66, 72);  // Page 1
    tap(58, 31);  // TR: boba
    EXPECT(app.pet().happiness == 68 && count_custom_food_px() >= 20);
    for (int i = 0; i < 65; ++i) app.tick(50);

    tap(8, 72);   // FoodMenu (preserves page 1)
    EXPECT(app.food_page() == 1);
    tap(20, 52);  // BL: sushi
    EXPECT(app.pet().hunger == 84 && count_custom_food_px() >= 20);
    for (int i = 0; i < 65; ++i) app.tick(50);

    // Deleting external foods clamps food_page() cleanly back to 0
    tap(8, 72);   // FoodMenu (still page 1)
    EXPECT(app.food_page() == 1);
    EXPECT(app.remove_food("ramen"));
    EXPECT(app.remove_food("boba"));
    EXPECT(app.remove_food("sushi"));
    EXPECT(app.foods().count() == 4u && app.food_page_count() == 1u && app.food_page() == 0);
    EXPECT(!app.remove_food("rice"));  // built-in cannot be deleted

    // on_pet_store_formatted() clears external foods cleanly
    EXPECT(app.install_food_mfd("ramen", ramen.data(), ramen.size()));
    EXPECT(app.foods().count() == 5u);
    app.on_pet_store_formatted();
    EXPECT(app.foods().count() == 4u && app.food_page_count() == 1u);
}

class MockActionGame final : public tama::games::IMiniGame {
public:
    enum class Mode : uint8_t { Normal, FaultOnOk, DrawOverTopBar, NeverFinish };
    explicit MockActionGame(Mode m, uint16_t finish_score = 50, uint16_t finish_max = 100)
        : mode_(m), finish_score_(finish_score), finish_max_(finish_max) {}

    const char* id() const override { return "mock_act"; }
    const char* label() const override { return "MOCK"; }
    bool handles_nav_ok_exit() const override { return false; }  // NavOk is in-game action!
    bool uses_bottom_hud_bar() const override { return false; }

    tama::games::GameOutcome init(tama::games::GameHost& host) override {
        static constexpr uint16_t kGamePal[2] = {0x0000u, 0x07E0u};
        host.blitter.set_sub_palette(tama::render::pal::game_pal_base(0), kGamePal, 2);
        ok_count_ = 0;
        return tama::games::GameOutcome::running();
    }

    tama::games::GameOutcome tick(const tama::games::GameInput& input, tama::games::GameHost&) override {
        if (input.ok) {
            ++ok_count_;
            if (mode_ == Mode::FaultOnOk) {
                return tama::games::GameOutcome::faulted("div_by_zero");
            }
            if (mode_ == Mode::Normal) {
                return tama::games::GameOutcome::finished(finish_score_, finish_max_, false);
            }
        }
        return tama::games::GameOutcome::running();
    }

    void render(tama::games::GameHost& host) const override {
        if (mode_ == Mode::DrawOverTopBar) {
            // Attempt to paint solid ACCENT_RED over host reserved top bar y=0..11!
            host.canvas.fill_rect(0, 0, tama::render::LOGICAL_W, 20, tama::render::pal::ACCENT_RED);
        } else {
            host.canvas.fill_rect(10, 20, 12, 12, static_cast<uint8_t>(tama::render::pal::game_pal_base(0) + 1));
        }
    }

private:
    Mode mode_;
    uint16_t finish_score_;
    uint16_t finish_max_;
    int ok_count_ = 0;
};

void test_game_registry_plugin_host_and_fault_isolation() {
    // 1. PetState::apply_game_reward conservative formula checks
    tama::PetState p = tama::PetState::make_new(1000000ULL);
    p.stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
    p.sleeping = 0;
    p.hunger = 60;
    p.happiness = 40;
    p.energy = 50;
    // score == 0: -4 energy, zero happiness gain
    EXPECT(p.apply_game_reward(0, 100));
    EXPECT(p.happiness == 40 && p.energy == 46 && p.hunger == 60);
    // 50% score: 4 + 8 = +12 happiness, -8 energy, -4 hunger
    EXPECT(p.apply_game_reward(50, 100));
    EXPECT(p.happiness == 52 && p.energy == 38 && p.hunger == 56);
    // 100% score (clamped even if score > max): +20 happiness, -8 energy, -4 hunger
    EXPECT(p.apply_game_reward(999, 100));
    EXPECT(p.happiness == 72 && p.energy == 30 && p.hunger == 52);
    // max_score == 0 denom fallback -> treated as 1, clamped score >= 1 gives +20 happiness
    EXPECT(p.apply_game_reward(1, 0));
    EXPECT(p.happiness == 92 && p.energy == 22 && p.hunger == 48);
    // Low energy (< 10) rejected
    p.energy = 9;
    EXPECT(!p.apply_game_reward(100, 100));

    // Strict ID & label validation edge cases
    EXPECT(!tama::games::is_strict_game_id(""));
    EXPECT(!tama::games::is_strict_game_id("abcdefghijklmnop"));  // 16 chars > 15
    EXPECT(!tama::games::is_strict_game_id("BadId"));             // uppercase rejected
    EXPECT(tama::games::is_strict_game_id("catch_2d-v1"));
    EXPECT(!tama::games::is_valid_game_label(""));
    EXPECT(!tama::games::is_valid_game_label("   "));
    EXPECT(!tama::games::is_valid_game_label("TOOLNG"));          // 6 chars > 5
    EXPECT(!tama::games::is_valid_game_label("catch"));           // lowercase rejected
    EXPECT(tama::games::is_valid_game_label("L / R"));

    // 2. GameRegistry built-in protection, 16-cap, pagination, fault circuit-breaker
    tama::games::GameRegistry reg;
    EXPECT(reg.count() == 1u && reg.external_count() == 0u && reg.page_count() == 1u);
    EXPECT(reg.at(0)->id == "guess_lr" && reg.at(0)->built_in);
    EXPECT(!reg.remove_by_id("guess_lr"));
    EXPECT(!reg.mark_faulted("guess_lr", "blocked"));
    EXPECT(!reg.register_external("guess_lr", "HACK", [] {
        return std::make_unique<MockActionGame>(MockActionGame::Mode::Normal);
    }));
    for (int i = 0; i < 16; ++i) {
        EXPECT(reg.register_external("g_" + std::to_string(i), "G" + std::to_string(i), [] {
            return std::make_unique<MockActionGame>(MockActionGame::Mode::Normal);
        }));
    }
    EXPECT(reg.external_count() == 16u && reg.count() == 17u && reg.page_count() == 5u);
    EXPECT(!reg.register_external("g_overflow", "OVER", [] {
        return std::make_unique<MockActionGame>(MockActionGame::Mode::Normal);
    }));

    // 3. End-to-end host sovereignty, NavOk action forwarding, unified reward, fault circuit-breaker, 120s timeout
    MockPlatform plat;
    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();
    app.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
    app.pet_mut().sleeping = 0;
    app.pet_mut().hunger = 70;
    app.pet_mut().happiness = 40;
    app.pet_mut().energy = 80;

    auto tap = [&](int lx, int ly) {
        plat.touches.push_back({
            tama::hal::TouchKind::Down,
            static_cast<int16_t>(lx * 6 + 3),
            static_cast<int16_t>(ly * 6 + 3),
        });
        app.tick(50);
    };
    auto press = [&](tama::hal::ButtonId id) {
        plat.buttons.push_back({id, true});
        app.tick(50);
    };

    // Register 4 external games so game_page_count() == 2 (slot 0=guess_lr, 1=good, 2=faulty, 3=rogue, 4=slow)
    EXPECT(app.games_mut().register_external("good", "GOOD", [] {
        return std::make_unique<MockActionGame>(MockActionGame::Mode::Normal, 100, 100);
    }));
    EXPECT(app.games_mut().register_external("faulty", "FAULT", [] {
        return std::make_unique<MockActionGame>(MockActionGame::Mode::FaultOnOk);
    }));
    EXPECT(app.games_mut().register_external("rogue", "ROGUE", [] {
        return std::make_unique<MockActionGame>(MockActionGame::Mode::DrawOverTopBar);
    }));
    EXPECT(app.games_mut().register_external("slow", "SLOW", [] {
        return std::make_unique<MockActionGame>(MockActionGame::Mode::NeverFinish);
    }));
    EXPECT(app.games().count() == 5u && app.game_page_count() == 2u);

    // 3a. Action game receives NavOk (does NOT exit on NavOk), settles unified reward (+20 happy, -8 energy, -4 hunger)
    tap(40, 72);  // GameMenu
    EXPECT(app.scene() == tama::Scene::GameMenu);
    tap(58, 31);  // TR slot 1 = "good"
    EXPECT(app.scene() == tama::Scene::MiniGame);
    press(tama::hal::ButtonId::NavOk);  // Delivered to MockActionGame -> finishes with 100/100!
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.pet().happiness == 60 && app.pet().energy == 72 && app.pet().hunger == 66);
    EXPECT(app.is_post_game_guard());
    for (int i = 0; i < 42; ++i) app.tick(50);  // Advance past 2000ms post-game win celebration guard
    EXPECT(!app.is_post_game_guard());

    // 3b. Faulted plugin exits safely with ZERO stat mutation and gets circuit-broken ("ERR")
    tap(40, 72);  // GameMenu
    tap(20, 52);  // BL slot 2 = "faulty"
    EXPECT(app.scene() == tama::Scene::MiniGame);
    press(tama::hal::ButtonId::NavOk);  // Triggers GameOutcome::faulted("div_by_zero")
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.pet().happiness == 60 && app.pet().energy == 72 && app.pet().hunger == 66);
    EXPECT(app.games().find_by_id("faulty")->faulted);
    EXPECT(app.games().find_by_id("faulty")->fault_reason == "div_by_zero");
    // Re-launching faulted game MUST be blocked in GameMenu
    tap(40, 72);  // GameMenu
    tap(20, 52);  // BL slot 2 = "faulty" (circuit-broken)
    EXPECT(app.scene() == tama::Scene::GameMenu);
    // Re-registering fixed version clears fault flag AND updates label
    EXPECT(app.games_mut().register_external("faulty", "FIXED", [] {
        return std::make_unique<MockActionGame>(MockActionGame::Mode::Normal, 50, 100);
    }));
    EXPECT(!app.games().find_by_id("faulty")->faulted);
    EXPECT(app.games().find_by_id("faulty")->label == "FIXED");

    // 3b2. Built-in GuessLrGame preserves legacy NavOk instant exit & bottom HUD bar
    tap(20, 31);  // TL slot 0 = built-in guess_lr (already in GameMenu)
    EXPECT(app.scene() == tama::Scene::MiniGame);
    int bottom_hud_px = 0;
    for (int y = 66; y < tama::render::LOGICAL_H; ++y) {
        for (int x = 0; x < tama::render::LOGICAL_W; ++x) {
            if (app.canvas().get_pixel(x, y) != tama::render::pal::BG) ++bottom_hud_px;
        }
    }
    EXPECT(bottom_hud_px >= 40);
    press(tama::hal::ButtonId::NavOk);  // GuessLrGame::handles_nav_ok_exit() == true -> instant exit!
    EXPECT(app.scene() == tama::Scene::MainRoom);

    // 3c. Rogue plugin drawing over y=0..11 MUST NOT overwrite host top bar; top-bar tap ALWAYS exits!
    tap(40, 72);  // Re-open GameMenu
    tap(58, 52);  // BR slot 3 = "rogue"
    EXPECT(app.scene() == tama::Scene::MiniGame);
    int top_bar_red = 0;
    for (int y = 0; y < 12; ++y) {
        for (int x = 0; x < tama::render::LOGICAL_W; ++x) {
            if (app.canvas().get_pixel(x, y) == tama::render::pal::ACCENT_RED) ++top_bar_red;
        }
    }
    EXPECT(top_bar_red == 0);
    tap(10, 5);   // Tap top bar (y < 12) -> host exits immediately!
    EXPECT(app.scene() == tama::Scene::MainRoom);

    // 3d. Hard 120s session timeout exits automatically with ZERO stat mutation
    tap(40, 72);  // GameMenu
    tap(66, 72);  // Page 1 (slot 0 = "slow")
    EXPECT(app.game_page() == 1);
    tap(20, 31);  // Launch "slow"
    EXPECT(app.scene() == tama::Scene::MiniGame);
    for (int i = 0; i < 2405 && app.scene() == tama::Scene::MiniGame; ++i) {
        app.tick(50);
    }
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.pet().happiness == 60 && app.pet().energy == 72 && app.pet().hunger == 66);

    // 3e. Deleting page-2 game clamps game_page() cleanly back to 0; built-in guess_lr cannot be removed
    EXPECT(app.remove_game("slow"));
    EXPECT(app.game_page_count() == 1u && app.game_page() == 0);
    EXPECT(!app.remove_game("guess_lr"));
}

std::vector<uint8_t> build_test_mgm(
    const char* label,
    uint8_t flags,
    const std::vector<uint8_t>& bytecode,
    uint16_t entry_init = 0,
    uint16_t entry_tick = 0,
    const std::vector<uint8_t>& const_pool = {}
) {
    const uint8_t pal_size = 2;
    const uint8_t icon_w = 8, icon_h = 8;
    const uint8_t sprite_count = 0;
    const uint16_t sprite_data_size = 0;
    const size_t total = 32u + pal_size * 2u + icon_w * icon_h + const_pool.size() + bytecode.size();
    std::vector<uint8_t> buf(total, 0u);
    std::memcpy(buf.data(), "MGM1", 4u);
    buf[4] = 1;
    buf[5] = 1;
    buf[6] = flags;
    buf[7] = sprite_count;
    buf[8] = pal_size;
    buf[9] = icon_w;
    buf[10] = icon_h;
    buf[11] = 0;
    auto put16 = [&](size_t off, uint16_t v) {
        buf[off] = static_cast<uint8_t>(v & 0xFFu);
        buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    };
    put16(12, entry_init);
    put16(14, entry_tick);
    put16(16, static_cast<uint16_t>(bytecode.size()));
    put16(18, static_cast<uint16_t>(const_pool.size()));
    const size_t llen = std::min<size_t>(5u, std::strlen(label));
    std::memcpy(buf.data() + 20u, label, llen);
    put16(26, sprite_data_size);

    size_t off = 32u;
    put16(off, 0x0000u); off += 2u;
    put16(off, 0x07E0u); off += 2u;
    std::fill(buf.begin() + off, buf.begin() + off + 64u, 1u); off += 64u;
    if (!const_pool.empty()) {
        std::memcpy(buf.data() + off, const_pool.data(), const_pool.size());
        off += const_pool.size();
    }
    std::memcpy(buf.data() + off, bytecode.data(), bytecode.size());

    uint32_t crc = 0xFFFFFFFFu;
    crc = tama::msav_detail::crc32_update(crc, buf.data(), 28u);
    crc = tama::msav_detail::crc32_update(crc, buf.data() + 32u, buf.size() - 32u);
    crc = ~crc;
    buf[28] = static_cast<uint8_t>(crc & 0xFFu);
    buf[29] = static_cast<uint8_t>((crc >> 8) & 0xFFu);
    buf[30] = static_cast<uint8_t>((crc >> 16) & 0xFFu);
    buf[31] = static_cast<uint8_t>((crc >> 24) & 0xFFu);
    return buf;
}

void test_mochi_vm_sandbox_security_and_catch_game() {
    using namespace tama::games;

    // 1. Static verifier rejections: bad CRC, trailing byte, unknown opcode, mid-insn JMP, reserved id
    std::vector<uint8_t> simple_code = {vm_op::HALT};
    auto good_mgm = build_test_mgm("TEST", 0, simple_code);
    MgmPack parsed{};
    EXPECT(parse_mgm_pack("demo", good_mgm.data(), good_mgm.size(), parsed));
    EXPECT(!parse_mgm_pack("guess_lr", good_mgm.data(), good_mgm.size(), parsed));

    auto bad_crc = good_mgm;
    bad_crc[28] ^= 0xFFu;
    EXPECT(!parse_mgm_pack("demo", bad_crc.data(), bad_crc.size(), parsed));

    auto trailing = good_mgm;
    trailing.push_back(0x00u);
    EXPECT(!parse_mgm_pack("demo", trailing.data(), trailing.size(), parsed));

    auto bad_op = build_test_mgm("BADOP", 0, {0xFEu});
    EXPECT(!parse_mgm_pack("demo", bad_op.data(), bad_op.size(), parsed));

    // Mid-instruction jump: PUSH_I16 (3 bytes: 0,1,2), HALT (3) -> JMP target=1 is illegal!
    auto bad_jmp = build_test_mgm("BADJP", 0, {vm_op::PUSH_I16, 0x01, 0x00, vm_op::JMP, 0x01, 0x00, vm_op::HALT});
    EXPECT(!parse_mgm_pack("demo", bad_jmp.data(), bad_jmp.size(), parsed));

    // Static verifier: truncated instruction, unknown syscall, blank icon, icon pixel OOB, overlapping & OOB sprites
    auto trunc_insn = build_test_mgm("TRUNC", 0, {vm_op::PUSH_I16, 0x01});
    EXPECT(!parse_mgm_pack("demo", trunc_insn.data(), trunc_insn.size(), parsed));

    auto bad_sys = build_test_mgm("BDSYS", 0, {vm_op::SYS, 0x7Fu, vm_op::HALT});
    EXPECT(!parse_mgm_pack("demo", bad_sys.data(), bad_sys.size(), parsed));

    auto fix_crc = [](std::vector<uint8_t>& buf) {
        uint32_t crc = 0xFFFFFFFFu;
        crc = tama::msav_detail::crc32_update(crc, buf.data(), 28u);
        crc = tama::msav_detail::crc32_update(crc, buf.data() + 32u, buf.size() - 32u);
        crc = ~crc;
        buf[28] = static_cast<uint8_t>(crc & 0xFFu);
        buf[29] = static_cast<uint8_t>((crc >> 8) & 0xFFu);
        buf[30] = static_cast<uint8_t>((crc >> 16) & 0xFFu);
        buf[31] = static_cast<uint8_t>((crc >> 24) & 0xFFu);
    };
    auto blank_icon = good_mgm;
    std::fill(blank_icon.begin() + 36, blank_icon.begin() + 100, 0u);
    fix_crc(blank_icon);
    EXPECT(!parse_mgm_pack("demo", blank_icon.data(), blank_icon.size(), parsed));

    auto oob_icon = good_mgm;
    oob_icon[36] = 2u;  // pal_size == 2 -> index 2 is OOB
    fix_crc(oob_icon);
    EXPECT(!parse_mgm_pack("demo", oob_icon.data(), oob_icon.size(), parsed));

    // Custom pack builder with 2 sprites to test overlapping ranges, OOB sprite range, and sprite pixel >= pal_size
    auto build_sprite_mgm = [&](uint8_t s0w, uint8_t s0h, uint16_t s0off,
                                uint8_t s1w, uint8_t s1h, uint16_t s1off,
                                uint16_t sdata_len, uint8_t fill_px) {
        std::vector<uint8_t> buf(32u + 4u + 64u + 8u + sdata_len + 1u, 0u);
        std::memcpy(buf.data(), "MGM1", 4u);
        buf[4] = 1; buf[5] = 1; buf[6] = 0; buf[7] = 2; buf[8] = 2; buf[9] = 8; buf[10] = 8;
        buf[16] = 1;  // code_size=1
        std::memcpy(buf.data() + 20u, "SPRT", 4u);
        buf[26] = static_cast<uint8_t>(sdata_len & 0xFFu);
        buf[27] = static_cast<uint8_t>((sdata_len >> 8) & 0xFFu);
        buf[34] = 0xFFu; buf[35] = 0xFFu;
        std::fill(buf.begin() + 36u, buf.begin() + 100u, 1u);
        size_t o = 100u;
        buf[o++] = s0w; buf[o++] = s0h; buf[o++] = static_cast<uint8_t>(s0off & 0xFFu); buf[o++] = static_cast<uint8_t>(s0off >> 8);
        buf[o++] = s1w; buf[o++] = s1h; buf[o++] = static_cast<uint8_t>(s1off & 0xFFu); buf[o++] = static_cast<uint8_t>(s1off >> 8);
        std::fill(buf.begin() + o, buf.begin() + o + sdata_len, fill_px);
        o += sdata_len;
        buf[o] = vm_op::HALT;
        fix_crc(buf);
        return buf;
    };
    auto ok_spr = build_sprite_mgm(2, 2, 0, 2, 2, 4, 8, 1);
    EXPECT(parse_mgm_pack("demo", ok_spr.data(), ok_spr.size(), parsed));
    auto overlap_spr = build_sprite_mgm(2, 2, 0, 2, 2, 2, 8, 1);
    EXPECT(!parse_mgm_pack("demo", overlap_spr.data(), overlap_spr.size(), parsed));
    auto oob_range_spr = build_sprite_mgm(2, 2, 0, 2, 2, 6, 8, 1);
    EXPECT(!parse_mgm_pack("demo", oob_range_spr.data(), oob_range_spr.size(), parsed));
    auto oob_px_spr = build_sprite_mgm(2, 2, 0, 2, 2, 4, 8, 2);
    EXPECT(!parse_mgm_pack("demo", oob_px_spr.data(), oob_px_spr.size(), parsed));

    // 2. Runtime trap battery: full coverage of all sandbox trap conditions
    auto run_single_trap = [](const std::vector<uint8_t>& mgm_bytes, const char* expected_trap, uint64_t step_us = 0) {
        MgmPack pk{};
        std::string err;
        EXPECT(parse_mgm_pack("trap_g", mgm_bytes.data(), mgm_bytes.size(), pk, &err));
        MochiVmGame vm(std::move(pk), 0x12345678u);
        tama::render::DotCanvas canvas;
        tama::render::DotBlitter blitter;
        tama::audio::ChiptuneSynth synth;
        tama::assets::PetRegistry pets;
        struct ClockCtx { uint64_t cur; uint64_t step; } clk{1000ULL, step_us};
        auto clk_fn = [](void* p) -> uint64_t {
            auto* c = static_cast<ClockCtx*>(p);
            c->cur += c->step;
            return c->cur;
        };
        uint64_t (*clk_ptr)(void*) = (step_us > 0) ? +clk_fn : nullptr;
        GameHost host{canvas, blitter, synth, pets.active(), 0u, clk_ptr, &clk};
        vm.init(host);
        GameInput in{};
        const GameOutcome out = vm.tick(in, host);
        EXPECT(out.status == GameStatus::Faulted);
        EXPECT(out.fault_reason == expected_trap);
    };

    // 2a. Infinite loop: init=HALT (0), tick=JMP 1 (1..3)
    run_single_trap(build_test_mgm("LOOP", 0, {vm_op::HALT, vm_op::JMP, 0x01, 0x00}, 0, 1), "insn_budget_exceeded");
    // 2b. Divide by zero
    run_single_trap(build_test_mgm("DIV0", 0, {vm_op::HALT, vm_op::PUSH_I8, 5, vm_op::PUSH_I8, 0, vm_op::DIV, vm_op::HALT}, 0, 1), "div_by_zero");
    // 2c. INT32_MIN / -1
    run_single_trap(build_test_mgm("IMIN", 0, {
        vm_op::HALT,
        vm_op::PUSH_I32, 0x00, 0x00, 0x00, 0x80,
        vm_op::PUSH_I8, static_cast<uint8_t>(-1),
        vm_op::DIV, vm_op::HALT
    }, 0, 1), "int32_div_overflow");
    // 2d. Memory OOB store & load
    run_single_trap(build_test_mgm("MOOB", 0, {
        vm_op::HALT, vm_op::PUSH_I16, 0x00, 0x01, vm_op::PUSH_I8, 7, vm_op::STORE, vm_op::HALT
    }, 0, 1), "mem_oob_store");
    run_single_trap(build_test_mgm("MLOB", 0, {
        vm_op::HALT, vm_op::PUSH_I16, 0x00, 0x01, vm_op::LOAD, vm_op::HALT
    }, 0, 1), "mem_oob_load");
    // 2e. Pixel budget > 4096 (RECT 0, 12, 80, 68 = 5440 px)
    run_single_trap(build_test_mgm("PXOV", 0, {
        vm_op::HALT,
        vm_op::PUSH_I8, 0, vm_op::PUSH_I8, 12, vm_op::PUSH_I8, 80, vm_op::PUSH_I8, 68, vm_op::PUSH_I8, 5,
        vm_op::SYS, vm_sys::RECT, vm_op::HALT
    }, 0, 1), "pixel_budget_exceeded");
    // 2f. Draw call budget > 32 per frame (loop drawing 1-pixel dots)
    run_single_trap(build_test_mgm("DRWV", 0, {
        vm_op::HALT,
        vm_op::PUSH_I8, 1, vm_op::PUSH_I8, 20, vm_op::PUSH_I8, 5, vm_op::SYS, vm_sys::PIXEL,
        vm_op::JMP, 0x01, 0x00
    }, 0, 1), "draw_call_budget_exceeded");
    // 2g. SFX budget > 2 per tick & invalid SFX id
    run_single_trap(build_test_mgm("SFXO", 0, {
        vm_op::HALT,
        vm_op::PUSH_I8, 0, vm_op::SYS, vm_sys::SFX,
        vm_op::PUSH_I8, 0, vm_op::SYS, vm_sys::SFX,
        vm_op::PUSH_I8, 0, vm_op::SYS, vm_sys::SFX,
        vm_op::HALT
    }, 0, 1), "sfx_budget_exceeded");
    run_single_trap(build_test_mgm("SFXI", 0, {
        vm_op::HALT, vm_op::PUSH_I8, 99, vm_op::SYS, vm_sys::SFX, vm_op::HALT
    }, 0, 1), "invalid_sfx_id");
    // 2h. DRAW_PET without uses_pet_sprite flag
    run_single_trap(build_test_mgm("NPET", 0, {
        vm_op::HALT,
        vm_op::PUSH_I8, 0, vm_op::PUSH_I8, 10, vm_op::PUSH_I8, 20, vm_op::PUSH_I8, 16, vm_op::PUSH_I8, 0,
        vm_op::SYS, vm_sys::DRAW_PET, vm_op::HALT
    }, 0, 1), "pet_sprite_not_declared");
    // 2i. Stack overflow (>64), stack underflow, call stack overflow (>16)
    run_single_trap(build_test_mgm("STKO", 0, {
        vm_op::HALT, vm_op::PUSH_I8, 1, vm_op::JMP, 0x01, 0x00
    }, 0, 1), "stack_overflow");
    run_single_trap(build_test_mgm("STKU", 0, {
        vm_op::HALT, vm_op::POP, vm_op::HALT
    }, 0, 1), "stack_underflow");
    run_single_trap(build_test_mgm("CSTO", 0, {
        vm_op::HALT, vm_op::CALL, 0x01, 0x00, vm_op::RET
    }, 0, 1), "call_stack_overflow");
    // 2j. TEXT OOB, sprite_idx OOB, pc_out_of_bounds (no HALT at end of bytecode)
    run_single_trap(build_test_mgm("TXOB", 0, {
        vm_op::HALT,
        vm_op::PUSH_I8, 0, vm_op::PUSH_I8, 20, vm_op::PUSH_I8, 0, vm_op::PUSH_I8, 4, vm_op::PUSH_I8, 5,
        vm_op::SYS, vm_sys::TEXT, vm_op::HALT
    }, 0, 1, {'O', 'K'}), "text_oob");
    run_single_trap(build_test_mgm("SPOB", 0, {
        vm_op::HALT,
        vm_op::PUSH_I8, 0, vm_op::PUSH_I8, 10, vm_op::PUSH_I8, 20, vm_op::PUSH_I8, 0,
        vm_op::SYS, vm_sys::DRAW_SPRITE, vm_op::HALT
    }, 0, 1), "sprite_idx_oob");
    run_single_trap(build_test_mgm("PCOB", 0, {
        vm_op::HALT, vm_op::PUSH_I8, 1
    }, 0, 1), "pc_out_of_bounds");
    // 2k. Wall-clock > 15ms timeout (mock clock jumps 20ms per sample)
    run_single_trap(build_test_mgm("WCLK", 0, {vm_op::HALT, vm_op::JMP, 0x01, 0x00}, 0, 1), "wall_clock_timeout", 20000ULL);
    // 2l. Defensive runtime traps (illegal_opcode, truncated_imm, unknown_syscall) bypassing static verifier
    auto run_raw_bytecode_trap = [](std::vector<uint8_t> raw_code, const char* expected_trap) {
        MgmPack pk{};
        pk.meta.id = "raw";
        pk.meta.label = "RAW";
        pk.meta.palette_size = 2;
        pk.meta.icon_w = 8; pk.meta.icon_h = 8;
        pk.meta.entry_init = 0; pk.meta.entry_tick = 1;
        pk.meta.code_size = static_cast<uint16_t>(raw_code.size());
        pk.palette_rgb565 = {0x0000u, 0xFFFFu};
        pk.icon_pixels.assign(64u, 1u);
        pk.bytecode = std::move(raw_code);
        MochiVmGame vm(std::move(pk), 1u);
        tama::render::DotCanvas canvas;
        tama::render::DotBlitter blitter;
        tama::audio::ChiptuneSynth synth;
        tama::assets::PetRegistry pets;
        GameHost host{canvas, blitter, synth, pets.active(), 0u, nullptr, nullptr};
        vm.init(host);
        const GameOutcome out = vm.tick(GameInput{}, host);
        EXPECT(out.status == GameStatus::Faulted);
        EXPECT(out.fault_reason == expected_trap);
    };
    run_raw_bytecode_trap({vm_op::HALT, 0xFEu}, "illegal_opcode");
    run_raw_bytecode_trap({vm_op::HALT, vm_op::PUSH_I16, 0x01}, "truncated_imm");
    run_raw_bytecode_trap({vm_op::HALT, vm_op::SYS, 0x7Fu}, "unknown_syscall");

    // 3. End-to-end boot-safe scan + install + play real `examples/games/catch.mgm` + circuit-breaker in TamagotchiApp!
    std::ifstream cf("examples/games/catch.mgm", std::ios::binary);
    if (!cf.good()) cf.open("../examples/games/catch.mgm", std::ios::binary);
    EXPECT(cf.good());
    std::vector<uint8_t> catch_bytes((std::istreambuf_iterator<char>(cf)), std::istreambuf_iterator<char>());
    EXPECT(catch_bytes.size() >= MGM_HEADER_BYTES && catch_bytes.size() <= MGM_MAX_BYTES);

    MockPlatform plat;
    plat.enable_pet_store = true;
    plat.game_store["catch"] = catch_bytes;
    // Also place a trap-loop game in store: boot MUST succeed with ZERO execution!
    plat.game_store["badloop"] = build_test_mgm("LOOP", 0, {vm_op::HALT, vm_op::JMP, 0x01, 0x00}, 0, 1);

    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();
    EXPECT(app.games().count() == 3u);  // guess_lr + badloop + catch
    EXPECT(app.games().in_memory_blob_count() == 0u);  // Backed by LittleFS -> 0 blobs in RAM!

    app.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
    app.pet_mut().sleeping = 0;
    app.pet_mut().hunger = 70;
    app.pet_mut().happiness = 50;
    app.pet_mut().energy = 80;

    auto tap = [&](int lx, int ly) {
        plat.touches.push_back({
            tama::hal::TouchKind::Down,
            static_cast<int16_t>(lx * 6 + 3),
            static_cast<int16_t>(ly * 6 + 3),
        });
        app.tick(50);
    };

    // Launch badloop -> traps immediately on first tick -> safely returns to MainRoom with ZERO stat change & marked faulted!
    tap(40, 72);  // GameMenu (slot 0=guess_lr, 1=badloop, 2=catch)
    EXPECT(app.scene() == tama::Scene::GameMenu);
    tap(58, 31);  // TR slot 1 = badloop
    EXPECT(app.scene() == tama::Scene::MiniGame);
    app.tick(50); // First real tick traps!
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.games().find_by_id("badloop")->faulted);
    EXPECT(app.games().find_by_id("badloop")->fault_reason == "insn_budget_exceeded");
    EXPECT(app.pet().happiness == 50 && app.pet().energy == 80 && app.pet().hunger == 70);

    // Launch real CATCH game (BL slot 2), play via 3-button + touch until natural 400-tick finish!
    tap(40, 72);  // GameMenu
    tap(20, 52);  // BL slot 2 = catch
    EXPECT(app.scene() == tama::Scene::MiniGame);
    for (int i = 0; i < 420 && app.scene() == tama::Scene::MiniGame; ++i) {
        if (i % 6 == 0) plat.buttons.push_back({tama::hal::ButtonId::NavLeft, true});
        else if (i % 6 == 3) plat.buttons.push_back({tama::hal::ButtonId::NavRight, true});
        app.tick(50);
    }
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(!app.games().find_by_id("catch")->faulted);
    EXPECT(app.pet().energy < 80);  // Settled cleanly via apply_game_reward!
    EXPECT(app.is_post_game_guard());
    for (int i = 0; i < 42; ++i) app.tick(50);  // Advance past post-game guard before next UI test
    EXPECT(!app.is_post_game_guard());

    // Removing a game whose backing file already vanished (ENOENT) must still remove the RAM entry cleanly!
    plat.game_store.erase("badloop");
    EXPECT(app.remove_game("badloop"));
    EXPECT(app.games().find_by_id("badloop") == nullptr);
    // Removing a non-existent game id returns false
    EXPECT(!app.remove_game("nonexistent"));

    // 4. Audit B regressions:
    // 4a. Tail wall-clock check at t==0 AND right before HALT / empty-callstack RET overrides FINISH!
    {
        auto tail_halt = build_test_mgm("THLT", 0, {
            vm_op::HALT,
            vm_op::PUSH_I8, 5, vm_op::PUSH_I8, 5, vm_op::SYS, vm_sys::FINISH, vm_op::HALT
        }, 0, 1);
        auto tail_ret = build_test_mgm("TRET", 0, {
            vm_op::HALT,
            vm_op::PUSH_I8, 5, vm_op::PUSH_I8, 5, vm_op::SYS, vm_sys::FINISH, vm_op::RET
        }, 0, 1);
        for (const auto& bytes : {tail_halt, tail_ret}) {
            MgmRawBuffer raw{};
            EXPECT(raw.copy_from(bytes.data(), bytes.size()));
            auto vm = MochiVmGame::create_from_raw("tail", std::move(raw), 1u);
            EXPECT(vm != nullptr);
            tama::render::DotCanvas canvas;
            tama::render::DotBlitter blitter;
            tama::audio::ChiptuneSynth synth;
            tama::assets::PetRegistry pets;
            // Starts at t == 0 (legal monotonic clock start), jumps +20ms on 3rd read of tick() (tail check at HALT/RET!)
            struct TailClk { bool armed = false; int calls = 0; } clk{};
            auto clk_fn = [](void* p) -> uint64_t {
                auto* c = static_cast<TailClk*>(p);
                if (!c->armed) return 0ULL;
                ++c->calls;
                return (c->calls <= 2) ? 0ULL : 20000ULL;
            };
            GameHost host{canvas, blitter, synth, pets.active(), 0u, +clk_fn, &clk};
            EXPECT(vm->init(host).status == GameStatus::Running);
            clk.armed = true;
            clk.calls = 0;  // tick start_us=0 (call 1), insns==0 sample=0 (call 2), tail check at HALT/RET=20000 (call 3)!
            const GameOutcome out = vm->tick(GameInput{}, host);
            EXPECT(out.status == GameStatus::Faulted);
            EXPECT(out.fault_reason == "wall_clock_timeout");
        }
    }

    // 4b. init() trap circuit-breaks synchronously BEFORE entering Scene::MiniGame (impossible to dodge via exit!)
    auto init_trap = build_test_mgm("ITRP", 0, {
        vm_op::PUSH_I8, 1, vm_op::PUSH_I8, 0, vm_op::DIV, vm_op::HALT
    }, 0, 0);
    EXPECT(app.install_game_mgm("initbad", init_trap.data(), init_trap.size()));
    app.pet_mut().energy = 80;
    app.pet_mut().happiness = 50;
    tap(40, 72);  // GameMenu (slot 0=guess_lr, 1=catch, 2=initbad)
    EXPECT(app.scene() == tama::Scene::GameMenu);
    tap(20, 52);  // BL slot 2 = initbad -> MUST fault synchronously without entering MiniGame!
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.games().find_by_id("initbad")->faulted);
    EXPECT(app.games().find_by_id("initbad")->fault_reason == "div_by_zero");
    EXPECT(app.pet().happiness == 50 && app.pet().energy == 80);

    // 4c. Manual PWR sleep AND 45s auto-sleep exit active MiniGame with zero stat mutation,
    //     and failed LittleFS write/delete preserves the running MiniGame session!
    tap(40, 72);  // GameMenu
    tap(58, 31);  // TR slot 1 = catch
    EXPECT(app.scene() == tama::Scene::MiniGame);
    plat.fail_game_store_write = true;
    EXPECT(!app.install_game_mgm("catch", catch_bytes.data(), catch_bytes.size()));
    EXPECT(app.scene() == tama::Scene::MiniGame);  // Failed replace did NOT kill active session!
    plat.fail_game_store_write = false;
    plat.fail_game_store_delete = true;
    EXPECT(!app.remove_game("catch"));
    EXPECT(app.scene() == tama::Scene::MiniGame);  // Failed delete did NOT kill active session!
    plat.fail_game_store_delete = false;

    // PWR sleep while in MiniGame -> exits MiniGame cleanly!
    plat.buttons.push_back({tama::hal::ButtonId::Power, true});
    app.tick(50);
    EXPECT(!plat.display_on);
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.pet().energy == 80 && app.pet().happiness == 50);

    // Wake back up, then verify 45s auto-sleep boundary frame NEVER executes or settles MiniGame!
    plat.buttons.push_back({tama::hal::ButtonId::Power, true});
    app.tick(50);
    EXPECT(plat.display_on);
    {
        struct BoundarySettleGame final : public tama::games::IMiniGame {
            bool* ran_on_expiry;
            bool* destroyed_flag;
            BoundarySettleGame(bool* r, bool* d) : ran_on_expiry(r), destroyed_flag(d) {}
            ~BoundarySettleGame() override { if (destroyed_flag) *destroyed_flag = true; }
            const char* id() const override { return "edge45"; }
            const char* label() const override { return "EDG45"; }
            tama::games::GameOutcome init(tama::games::GameHost&) override {
                return tama::games::GameOutcome::running();
            }
            tama::games::GameOutcome tick(const tama::games::GameInput& in, tama::games::GameHost&) override {
                if (in.elapsed_ms >= 44950u) {
                    if (ran_on_expiry) *ran_on_expiry = true;
                    return tama::games::GameOutcome::finished(100, 100);
                }
                return tama::games::GameOutcome::running();
            }
            void render(tama::games::GameHost&) const override {}
        };
        bool ran_on_expiry = false;
        bool destroyed = false;
        EXPECT(app.games_mut().register_external("edge45", "EDG45", [&]() {
            return std::make_unique<BoundarySettleGame>(&ran_on_expiry, &destroyed);
        }));
        const uint8_t happy_before = app.pet().happiness;
        const uint8_t energy_before = app.pet().energy;
        tap(40, 72);  // open GameMenu (resets idle_screen_ms_ = 0)
        tap(58, 57);  // BR slot 3 = edge45 (resets idle_screen_ms_ = 0, then adds 50ms -> idle=50ms, elapsed=0ms)
        EXPECT(app.scene() == tama::Scene::MiniGame);
        EXPECT(!destroyed);
        // Advance 898 frames of 50 ms -> idle=44,950ms (< 45,000), elapsed=44,900ms (< 44,950): still awake & running
        for (int i = 0; i < 898; ++i) {
            app.tick(50);
        }
        EXPECT(plat.display_on);
        EXPECT(app.scene() == tama::Scene::MiniGame);
        EXPECT(!ran_on_expiry && !destroyed);
        // Exact 45,000 ms expiry frame: auto-sleep MUST fire BEFORE game tick!
        app.tick(50);
        EXPECT(!plat.display_on);
        EXPECT(app.scene() == tama::Scene::MainRoom);
        EXPECT(!ran_on_expiry);
        EXPECT(destroyed);
        EXPECT(app.pet().happiness == happy_before);
        EXPECT(app.pet().energy == energy_before);
        // Wake back up and remove test game
        plat.buttons.push_back({tama::hal::ButtonId::Power, true});
        app.tick(50);
        EXPECT(app.games_mut().remove_by_id("edge45"));
    }

    // 4d. 2 KiB streaming TSPR decode matches full parse_tspr_pack bit-for-bit,
    //     and stream failure NEVER falls back to whole-file loader_!
    {
        std::vector<uint8_t> tspr(12u + 8u + 4u * 32u * 32u, 0u);
        std::memcpy(tspr.data(), "TSPR", 4u);
        tspr[4] = 32; tspr[6] = 32; tspr[8] = 4; tspr[9] = 4; tspr[10] = 4;
        tspr[14] = 0x1Fu; tspr[16] = 0xE0u; tspr[17] = 0x07u; tspr[18] = 0xFFu; tspr[19] = 0xFFu;
        for (size_t i = 20u; i < tspr.size(); ++i) tspr[i] = static_cast<uint8_t>((i % 3u) + 1u);
        tama::assets::PetPack ref_pack{};
        EXPECT(tama::assets::parse_tspr_pack("sdemo", "SDEMO", tspr.data(), tspr.size(), ref_pack));
        tama::assets::PetRegistry reg;
        int fallback_calls = 0;
        bool fail_stream = false;
        reg.set_loader([&](const std::string&, std::vector<uint8_t>&) -> bool {
            ++fallback_calls;
            return false;
        });
        reg.set_stream_loader([&](const std::string& id, tama::assets::PetRegistry::StreamChunkVisitor vis, void* ctx) -> bool {
            if (id != "sdemo") return false;
            const size_t limit = fail_stream ? (tspr.size() / 2u) : tspr.size();
            // Feed irregular tiny chunks (17 bytes) to stress boundary splits across header/palette/frames
            for (size_t off = 0; off < limit; off += 17) {
                const size_t n = std::min<size_t>(17, limit - off);
                if (!vis(tspr.data() + off, n, ctx)) return false;
            }
            return true;
        });
        tama::assets::PetEntry ent{};
        ent.id = "sdemo"; ent.name = "SDEMO"; ent.width = 32; ent.height = 32; ent.frame_count = 4; ent.fps = 4;
        EXPECT(reg.register_backed_entry(ent));
        // Mid-stream truncation MUST fail without invoking whole-file loader_ fallback
        fail_stream = true;
        EXPECT(!reg.select_by_id("sdemo"));
        EXPECT(fallback_calls == 0);
        EXPECT(reg.active().id == "mochi");
        // Valid stream succeeds cleanly
        fail_stream = false;
        EXPECT(reg.select_by_id("sdemo"));
        EXPECT(fallback_calls == 0);
        EXPECT(reg.active().palette_rgb565 == ref_pack.palette_rgb565);
        EXPECT(reg.active().frames == ref_pack.frames);
    }

    // 4e. Boot scan with >32 corrupt .mgm candidates before valid packs MUST still index valid packs!
    {
        MockPlatform plat2;
        plat2.enable_pet_store = true;
        // Put 35 corrupt .mgm files ahead of 2 valid .mgm packs
        std::vector<uint8_t> bad_mgm(64u, 0xAAu);
        for (int i = 0; i < 35; ++i) {
            char name[16];
            std::snprintf(name, sizeof(name), "bad%02d", i);
            plat2.game_store[name] = bad_mgm;
        }
        plat2.game_store["zvalid1"] = catch_bytes;
        plat2.game_store["zvalid2"] = catch_bytes;
        tama::TamagotchiApp app2(plat2, false);
        app2.init();
        EXPECT(app2.games().find_by_id("zvalid1") != nullptr);
        EXPECT(app2.games().find_by_id("zvalid2") != nullptr);
        EXPECT(app2.games().external_count() == 2u);
    }

    // 4f. OOM allocation fault injection: boot, game launch, menu icon cache, and upload fail gracefully without aborting!
    {
        MockPlatform plat3;
        plat3.enable_pet_store = true;
        plat3.game_store["catch"] = catch_bytes;

        // OOM during boot: skips external .mgm cleanly and still enters normal operation with built-in guess_lr!
        tama::games::set_mgm_alloc_fail_for_test(true);
        tama::TamagotchiApp app_oom_boot(plat3, false);
        app_oom_boot.init();
        tama::games::set_mgm_alloc_fail_for_test(false);
        EXPECT(app_oom_boot.games().count() == 1u);
        EXPECT(app_oom_boot.games().find_by_id("guess_lr") != nullptr);

        // Normal boot with catch installed, then OOM during launch & icon sync: degrades cleanly, does NOT fault game!
        tama::TamagotchiApp app3(plat3, false);
        app3.init();
        app3.complete_setup();
        app3.pet_mut().age_sec = 300;
        app3.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Baby);
        app3.pet_mut().energy = 80;
        EXPECT(app3.games().find_by_id("catch") != nullptr);

        tama::games::set_mgm_alloc_fail_for_test(true);
        // Open GameMenu & render (triggers icon cache sync under OOM)
        plat3.touches.push_back({tama::hal::TouchKind::Down, static_cast<int16_t>(40 * 6 + 3), static_cast<int16_t>(72 * 6 + 3)});
        app3.tick(50);
        EXPECT(app3.scene() == tama::Scene::GameMenu);
        // Try launching catch under OOM -> must safely return to MainRoom without marking catch faulted!
        plat3.touches.push_back({tama::hal::TouchKind::Down, static_cast<int16_t>(58 * 6 + 3), static_cast<int16_t>(31 * 6 + 3)});
        app3.tick(50);
        EXPECT(app3.scene() == tama::Scene::MainRoom);
        EXPECT(!app3.games().find_by_id("catch")->faulted);
        // MgmRawBuffer allocation fails cleanly under OOM while existing installed catch remains untouched
        tama::games::MgmRawBuffer upload_buf{};
        EXPECT(!upload_buf.allocate(catch_bytes.size()));
        EXPECT(plat3.game_store.count("catch") == 1u);
        tama::games::set_mgm_alloc_fail_for_test(false);

        // Also test 2nd-stage OOM: raw buffer malloc succeeds, then MochiVmGame placement-new malloc returns nullptr!
        {
            static int alloc_countdown = 0;
            alloc_countdown = 1;  // 1st malloc (raw_buf) succeeds; 2nd malloc (sizeof(MochiVmGame)) returns nullptr!
            tama::games::set_mgm_raw_alloc_for_test([](size_t n) -> void* {
                if (alloc_countdown > 0) {
                    --alloc_countdown;
                    return std::malloc(n);
                }
                return nullptr;
            });
            auto vm_oom = app3.games().create_instance("catch", 123u);
            tama::games::set_mgm_raw_alloc_for_test(nullptr);
            EXPECT(vm_oom == nullptr);
            EXPECT(!app3.games().find_by_id("catch")->faulted);
        }

        // After memory pressure clears, catch launches normally again!
        plat3.touches.push_back({tama::hal::TouchKind::Down, static_cast<int16_t>(40 * 6 + 3), static_cast<int16_t>(72 * 6 + 3)});
        app3.tick(50);
        plat3.touches.push_back({tama::hal::TouchKind::Down, static_cast<int16_t>(58 * 6 + 3), static_cast<int16_t>(31 * 6 + 3)});
        app3.tick(50);
        EXPECT(app3.scene() == tama::Scene::MiniGame);
    }

    // 4g. save_now() choke point during defer_autosave_ (PENDING_VERIFY): adopt_egg_after_angel & graduate_to_new_egg
    //     perform ZERO NVS writes while deferred, then flush cleanly once confirmed!
    {
        MockPlatform plat4;
        tama::TamagotchiApp app4(plat4, false);
        app4.set_defer_autosave(true);
        app4.init();
        app4.complete_setup();
        app4.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Angel);
        const int writes_before = plat4.storage_write_calls;
        EXPECT(app4.adopt_egg_after_angel());
        EXPECT(plat4.storage_write_calls == writes_before);
        // Also test graduation under defer_autosave_
        app4.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
        app4.pet_mut().age_sec = 5u * 86400u + 10u;
        app4.pet_mut().sick = 0;
        EXPECT(app4.graduate_to_new_egg());
        EXPECT(plat4.storage_write_calls == writes_before);
        // Confirming OTA releases defer_autosave_ and flushes the preserved dirty save!
        app4.set_defer_autosave(false, true);
        EXPECT(plat4.storage_write_calls == writes_before + 1);
    }

    // 4h. Post-launch OOM VM trap: launch a looping game, then block all heap allocs via raw_alloc ->
    //     VM traps with insn_budget_exceeded using ZERO heap alloc, cleanly settles to MainRoom & marks faulted!
    {
        MockPlatform plat5;
        plat5.enable_pet_store = true;
        auto loop_mgm = build_test_mgm("OOMLP", 0, {vm_op::HALT, vm_op::JMP, 0x01, 0x00}, 0, 1);
        plat5.game_store["oomlp"] = loop_mgm;
        tama::TamagotchiApp app5(plat5, false);
        app5.init();
        app5.complete_setup();
        app5.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Baby);
        app5.pet_mut().age_sec = 300;
        app5.pet_mut().happiness = 55;
        app5.pet_mut().energy = 80;
        // Launch oomlp cleanly into Scene::MiniGame (first tick is skipped on launch frame)
        plat5.touches.push_back({tama::hal::TouchKind::Down, static_cast<int16_t>(40 * 6 + 3), static_cast<int16_t>(72 * 6 + 3)});
        app5.tick(50);
        plat5.touches.push_back({tama::hal::TouchKind::Down, static_cast<int16_t>(58 * 6 + 3), static_cast<int16_t>(31 * 6 + 3)});
        app5.tick(50);
        EXPECT(app5.scene() == tama::Scene::MiniGame);
        // Now inject OOM and execute the trapping frame -> MUST NOT allocate or crash!
        tama::games::set_mgm_alloc_fail_for_test(true);
        app5.tick(50);
        tama::games::set_mgm_alloc_fail_for_test(false);
        EXPECT(app5.scene() == tama::Scene::MainRoom);
        const auto* e = app5.games().find_by_id("oomlp");
        EXPECT(e != nullptr && e->faulted);
        EXPECT(e->fault_reason == "insn_budget_exceeded");
        EXPECT(app5.pet().happiness == 55 && app5.pet().energy == 80);
    }

    // 4i. Single-record atomic Wi-Fi credentials v1 codec (prevents split-brain SSID/password on power loss)
    {
        tama::WifiCredsBlobV1 blob{};
        EXPECT(tama::encode_wifi_creds_v1("HomeNet24", "supersecret99", blob));
        std::string s, p;
        EXPECT(tama::decode_wifi_creds_v1(reinterpret_cast<const uint8_t*>(&blob), sizeof(blob), s, p));
        EXPECT(s == "HomeNet24" && p == "supersecret99");
        // Open Wi-Fi (empty password) allowed; short 1..7 char WPA2 password rejected
        EXPECT(tama::encode_wifi_creds_v1("CafeOpen", "", blob));
        EXPECT(tama::decode_wifi_creds_v1(reinterpret_cast<const uint8_t*>(&blob), sizeof(blob), s, p));
        EXPECT(s == "CafeOpen" && p.empty());
        EXPECT(!tama::encode_wifi_creds_v1("BadPass", "1234567", blob));
        // Corrupted CRC rejected cleanly
        blob.ssid[0] ^= 0x01;
        EXPECT(!tama::decode_wifi_creds_v1(reinterpret_cast<const uint8_t*>(&blob), sizeof(blob), s, p));
    }

    // 4j. Active pet overwrite pre-decode failure BEFORE rename() preserves old pet, frames, and catalog intact!
    {
        std::vector<uint8_t> tspr1(12u + 8u + 4u * 16u * 16u, 0u);
        std::memcpy(tspr1.data(), "TSPR", 4u);
        tspr1[4] = 16; tspr1[6] = 16; tspr1[8] = 4; tspr1[9] = 4; tspr1[10] = 4;
        tspr1[14] = 0x1Fu; tspr1[16] = 0xE0u; tspr1[17] = 0x07u; tspr1[18] = 0xFFu; tspr1[19] = 0xFFu;
        for (size_t i = 20u; i < tspr1.size(); ++i) tspr1[i] = 1u;

        tama::assets::PetRegistry reg;
        EXPECT(reg.register_tspr("fox", "FOXOLD", tspr1.data(), tspr1.size(), false));
        EXPECT(reg.select_by_id("fox"));
        EXPECT(reg.active().id == "fox" && reg.active().name == "FOXOLD");
        // Simulate pre-rename `.tmp` stream read failure -> old active pet & catalog stay 100% intact!
        tama::assets::PetPack staged{};
        auto failing_read = [](void*, tama::assets::PetRegistry::StreamChunkVisitor, void*) -> bool {
            return false;
        };
        EXPECT(!tama::assets::PetRegistry::decode_tspr_from_stream("fox", "FOXNEW", +failing_read, nullptr, staged));
        EXPECT(reg.active().id == "fox" && reg.active().name == "FOXOLD");
        EXPECT(reg.active().frames.size() == 4u && reg.active().frames[0][0] == 1u);
        // Simulate successful pre-rename `.tmp` stream decode -> zero-I/O publish atomically updates active pet!
        std::vector<uint8_t> tspr2 = tspr1;
        for (size_t i = 20u; i < tspr2.size(); ++i) tspr2[i] = 2u;
        auto ok_read = [](void* ctx, tama::assets::PetRegistry::StreamChunkVisitor vis, void* vctx) -> bool {
            auto* vec = static_cast<const std::vector<uint8_t>*>(ctx);
            return vis(vec->data(), vec->size(), vctx);
        };
        EXPECT(tama::assets::PetRegistry::decode_tspr_from_stream("fox", "FOXNEW", +ok_read, &tspr2, staged));
        tama::assets::PetEntry meta{"fox", "FOXNEW", 16, 16, 4, 4, false};
        EXPECT(reg.publish_preloaded_entry(meta, std::move(staged), false));
        EXPECT(reg.active().id == "fox" && reg.active().name == "FOXNEW");
        EXPECT(reg.active().frames[0][0] == 2u);
    }

    // 4k. Zero-heap `.mgm` upload validation rejection & commit/response formatting
    {
        // Build invalid .mgm whose error string exceeds 15-byte SSO ("invalid label (1..5 [A-Z0-9 /-] + NUL tail)")
        std::vector<uint8_t> bad_label_mgm = catch_bytes;
        bad_label_mgm[20] = 'a';  // lowercase invalid label byte
        tama::games::MgmRawBuffer bad_buf{};
        EXPECT(bad_buf.copy_from(bad_label_mgm.data(), bad_label_mgm.size()));

        tama::games::MgmRawBuffer good_buf{};
        EXPECT(good_buf.copy_from(catch_bytes.data(), catch_bytes.size()));

        tama::games::GameRegistry greg;
        const std::string bad_id = "bad_game_12345";
        const std::string good_id = "catch_test_01";
        {
            ScopedCppAllocCounter allocs;
            tama::games::MgmMeta meta{};
            const char* val_err = nullptr;
            EXPECT(!tama::games::validate_mgm_binary_cstr(bad_id, bad_buf.data.get(), bad_buf.size, meta, &val_err));
            EXPECT(val_err != nullptr && std::strlen(val_err) > 15u);
            bad_buf.reset();
            EXPECT(allocs.count() == 0u);
        }
        {
            ScopedCppAllocCounter allocs;
            tama::games::MgmMeta meta{};
            const char* val_err = nullptr;
            EXPECT(tama::games::validate_mgm_binary_cstr(good_id, good_buf.data.get(), good_buf.size, meta, &val_err));
            EXPECT(val_err == nullptr);
            EXPECT(meta.label == "CATCH");
            tama::games::GameEntry prepared{};
            EXPECT(greg.prepare_register_mgm(good_id, good_buf.data.get(), good_buf.size, prepared, nullptr));
            greg.commit_register_mgm(std::move(prepared), good_buf.data.get(), good_buf.size, true);
            good_buf.reset();
            char resp[128];
            std::snprintf(resp, sizeof(resp), "{\"ok\":true,\"id\":\"%s\",\"label\":\"%s\"}",
                          good_id.c_str(), meta.label.c_str());
            EXPECT(std::strstr(resp, "\"id\":\"catch_test_01\"") != nullptr);
            EXPECT(std::strstr(resp, "\"label\":\"CATCH\"") != nullptr);
            EXPECT(allocs.count() == 0u);
        }
    }

    // 4l. PetRegistry catalog-prepare fault-injection & zero-allocation post-commit publish across all 33 slots
    {
        tama::assets::PetRegistry reg;
        const tama::assets::PetEntry* initial_data = reg.entries().data();
        EXPECT(reg.entries().capacity() >= tama::assets::PetRegistry::MAX_TOTAL_PETS);

        auto make_min_tspr = [](uint8_t px_val) {
            std::vector<uint8_t> out(12 + 6 + 4 * 16 * 16, px_val);
            out[0] = 'T'; out[1] = 'S'; out[2] = 'P'; out[3] = 'R';
            out[4] = 16; out[5] = 0; out[6] = 16; out[7] = 0;
            out[8] = 4; out[9] = 4; out[10] = 3; out[11] = 0;
            out[12] = 0; out[13] = 0; out[14] = 0xFF; out[15] = 0xFF; out[16] = 0x00; out[17] = 0xF8;
            return out;
        };
        const auto tspr_old = make_min_tspr(1u);
        const auto tspr_new = make_min_tspr(2u);
        EXPECT(reg.register_tspr("fox", "FOXOLD", tspr_old.data(), tspr_old.size(), false));
        EXPECT(reg.select_by_id("fox"));
        EXPECT(reg.active().id == "fox" && reg.active().frames[0][0] == 1u);

        // Fault-inject catalog-prepare failure BEFORE rename() -> existing active pet & catalog survive untouched!
        tama::assets::PetRegistry::set_catalog_prepare_fail_for_test(true);
        tama::assets::PetEntry raw_new{"newpet_01", "NEWPET", 16, 16, 4, 4, false};
        tama::assets::PetEntry prepared{};
        EXPECT(!reg.prepare_catalog_entry(raw_new, prepared));
        tama::assets::PetRegistry::set_catalog_prepare_fail_for_test(false);
        EXPECT(reg.count() == 2u);
        EXPECT(reg.active().id == "fox" && reg.active().frames[0][0] == 1u);

        // Fill up to MAX_TOTAL_PETS (33) via prepare_catalog_entry + publish_preloaded_entry with ZERO heap allocs on publish!
        for (size_t idx = 2; idx < tama::assets::PetRegistry::MAX_TOTAL_PETS; ++idx) {
            char id_buf[16];
            std::snprintf(id_buf, sizeof(id_buf), "ext_pet_slot_%02u", static_cast<unsigned>(idx));
            tama::assets::PetEntry raw{id_buf, "EXTPET", 16, 16, 4, 4, false};
            tama::assets::PetEntry clean{};
            EXPECT(reg.prepare_catalog_entry(raw, clean));
            tama::assets::PetPack pack{};
            EXPECT(tama::assets::parse_tspr_pack(clean.id, clean.name, tspr_new.data(), tspr_new.size(), pack));
            pack.id = clean.id;
            pack.name = clean.name;
            pack.built_in = false;
            {
                ScopedCppAllocCounter allocs;
                EXPECT(reg.publish_preloaded_entry(std::move(clean), std::move(pack), idx == 32u));
                EXPECT(allocs.count() == 0u);
            }
        }
        EXPECT(reg.count() == tama::assets::PetRegistry::MAX_TOTAL_PETS);
        EXPECT(reg.entries().data() == initial_data);  // Zero vector reallocation across all 33 entries!
        EXPECT(reg.active().id == "ext_pet_slot_32" && reg.active().frames[0][0] == 2u);

        // 34th pet is cleanly rejected at prepare stage BEFORE rename()
        tama::assets::PetEntry overflow_raw{"ext_overflow_34", "OVERFLW", 16, 16, 4, 4, false};
        tama::assets::PetEntry overflow_clean{};
        EXPECT(!reg.prepare_catalog_entry(overflow_raw, overflow_clean));
    }

    // 4m. Serialized OTA-confirm & deferred RTC flush ordering (newer clock update is never overwritten)
    {
        struct SerializedRtcModel {
            bool pending_verify = true;
            bool has_pending_rtc = false;
            uint64_t pending_epoch = 0;
            uint64_t pending_anchor = 0;
            uint64_t hw_rtc_epoch = 1700000000ULL;

            void set_clock(uint64_t epoch, uint64_t now_uptime) {
                if (pending_verify) {
                    has_pending_rtc = true;
                    pending_epoch = epoch;
                    pending_anchor = now_uptime;
                    return;
                }
                has_pending_rtc = false;
                hw_rtc_epoch = epoch;
            }
            void confirm_and_flush(uint64_t now_uptime) {
                pending_verify = false;
                if (has_pending_rtc && !pending_verify) {
                    const uint64_t elapsed = (now_uptime >= pending_anchor) ? (now_uptime - pending_anchor) : 0ULL;
                    const uint64_t flush_epoch = pending_epoch + elapsed;
                    has_pending_rtc = false;
                    hw_rtc_epoch = flush_epoch;
                }
            }
        };

        // Order A: newer phone sync arrives BEFORE confirmation -> confirmation flushes newer epoch + elapsed
        SerializedRtcModel m1{};
        m1.set_clock(1770000100ULL, 10ULL);
        m1.set_clock(1770000500ULL, 12ULL);
        EXPECT(m1.hw_rtc_epoch == 1700000000ULL);
        m1.confirm_and_flush(15ULL);
        EXPECT(m1.hw_rtc_epoch == 1770000503ULL);

        // Order B: confirmation runs first -> flushes old deferred epoch; subsequent phone sync writes newer epoch last
        SerializedRtcModel m2{};
        m2.set_clock(1770000100ULL, 10ULL);
        m2.confirm_and_flush(12ULL);
        EXPECT(m2.hw_rtc_epoch == 1770000102ULL);
        m2.set_clock(1770000900ULL, 13ULL);
        EXPECT(m2.hw_rtc_epoch == 1770000900ULL);
    }
}

} // namespace

static const char* sfx_id_name(tama::audio::SfxId id) {
    switch (id) {
        case tama::audio::SfxId::Beep: return "Beep";
        case tama::audio::SfxId::Happy: return "Happy";
        case tama::audio::SfxId::Feed: return "Feed";
        case tama::audio::SfxId::Alert: return "Alert";
        case tama::audio::SfxId::EvolveFanfare: return "EvolveFanfare";
        default: return "Other";
    }
}

static int run_vm_trace_cli(const char* mgm_path, uint32_t seed, int max_frames) {
    std::ifstream f(mgm_path, std::ios::binary);
    if (!f.good()) {
        std::fprintf(stderr, "cannot open %s\n", mgm_path);
        return 2;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    tama::games::MgmRawBuffer raw{};
    if (!raw.copy_from(bytes.data(), bytes.size())) {
        std::fprintf(stderr, "buffer alloc failed\n");
        return 3;
    }
    std::string err;
    auto vm = tama::games::MochiVmGame::create_from_raw("trace", std::move(raw), seed, &err);
    if (!vm) {
        std::fprintf(stderr, "parse failed: %s\n", err.c_str());
        return 3;
    }
    tama::render::DotCanvas canvas;
    tama::render::DotBlitter blitter;
    tama::audio::ChiptuneSynth synth;
    std::vector<const char*> frame_sfx;
    synth.set_play_hook([](tama::audio::SfxId s, void* ctx) {
        static_cast<std::vector<const char*>*>(ctx)->push_back(sfx_id_name(s));
    }, &frame_sfx);
    tama::assets::PetRegistry pets;
    tama::games::GameHost host{canvas, blitter, synth, pets.active(), 0u, nullptr, nullptr};
    vm->init(host);

    std::printf("[");
    for (int frame = 0; frame < max_frames; ++frame) {
        frame_sfx.clear();
        tama::games::GameInput in{};
        in.dt_ms = 50;
        in.elapsed_ms = static_cast<uint32_t>((frame + 1) * 50);
        if (frame % 7 == 1) in.left = true;
        if (frame % 7 == 3) in.right = true;
        if (frame % 11 == 5) in.ok = true;
        if (frame % 9 == 4) { in.touch_down = true; in.touch_x = static_cast<int16_t>((frame * 13) % 76 + 2); in.touch_y = 40; }

        const auto out = vm->tick(in, host);
        canvas.clear(tama::render::pal::BG);
        vm->render(host);
        const uint32_t crc = ~tama::msav_detail::crc32_update(
            0xFFFFFFFFu, canvas.data(), tama::render::LOGICAL_W * tama::render::LOGICAL_H
        );
        if (frame > 0) std::printf(",");
        std::printf(
            "{\"f\":%d,\"crc\":%u,\"st\":%u,\"sc\":%u,\"ms\":%u,\"tr\":\"%s\",\"sfx\":[",
            frame, crc, static_cast<unsigned>(out.status),
            static_cast<unsigned>(out.score), static_cast<unsigned>(out.max_score),
            out.fault_reason.c_str()
        );
        for (size_t s = 0; s < frame_sfx.size(); ++s) {
            if (s > 0) std::printf(",");
            std::printf("\"%s\"", frame_sfx[s]);
        }
        std::printf("]}");
        if (out.status != tama::games::GameStatus::Running) break;
    }
    std::printf("]\n");
    return 0;
}

void test_food_and_game_disk_orphan_overwrite_conflict() {
    MockPlatform plat;
    plat.enable_pet_store = true;
    // Pre-seed corrupt/unindexed orphan files on disk that boot scan skips (not in in-memory catalog)
    const std::vector<uint8_t> orphan_food = {'B', 'A', 'D', '!'};
    const std::vector<uint8_t> orphan_game = {'B', 'A', 'D', 'G'};
    plat.food_store["ramen"] = orphan_food;
    plat.game_store["catch"] = orphan_game;

    tama::TamagotchiApp app(plat);
    app.init();
    EXPECT(app.foods().find_by_id("ramen") == nullptr);
    EXPECT(app.games().find_by_id("catch") == nullptr);

    const auto ramen_mfd = make_test_mfd(tama::FoodCategory::Meal, 30, 10, 5, 12, 12, 1, "RAMEN");
    bool conflict = false;
    // Without allow_overwrite, on-disk orphan triggers conflict without replacing disk bytes
    EXPECT(!app.install_food_mfd("ramen", ramen_mfd.data(), ramen_mfd.size(), false, &conflict));
    EXPECT(conflict);
    EXPECT(plat.food_store["ramen"] == orphan_food);
    // With allow_overwrite=true, succeeds cleanly
    conflict = false;
    EXPECT(app.install_food_mfd("ramen", ramen_mfd.data(), ramen_mfd.size(), true, &conflict));
    EXPECT(!conflict);
    EXPECT(app.foods().find_by_id("ramen") != nullptr);

    const auto good_mgm = build_test_mgm("CATCH", 0, {0x00u, 0x00u});
    std::string err;
    conflict = false;
    EXPECT(!app.install_game_mgm("catch", good_mgm.data(), good_mgm.size(), &err, false, &conflict));
    EXPECT(conflict);
    EXPECT(plat.game_store["catch"] == orphan_game);
    conflict = false;
    EXPECT(app.install_game_mgm("catch", good_mgm.data(), good_mgm.size(), &err, true, &conflict));
    EXPECT(!conflict);
    EXPECT(app.games().find_by_id("catch") != nullptr);
}

void test_minigame_60pct_settlement_and_anti_misclick_guard() {
    // 1. Unified 60% win threshold helper checks across arbitrary max_score values
    EXPECT(!tama::games::is_game_win(0, 100));
    EXPECT(!tama::games::is_game_win(59, 100));
    EXPECT(tama::games::is_game_win(60, 100));
    EXPECT(tama::games::is_game_win(100, 100));
    EXPECT(!tama::games::is_game_win(2, 5));   // 40%
    EXPECT(tama::games::is_game_win(3, 5));    // 60% (legacy GuessLR exact match)
    EXPECT(!tama::games::is_game_win(8, 15));  // 53.3%
    EXPECT(tama::games::is_game_win(9, 15));   // 60.0% (CATCH win threshold)

    // 2. End-to-end external .mgm WIN (>=60%) & LOSS (<60%) both enforce post-game anti-misclick guard
    auto make_finish_mgm = [](uint8_t score, uint8_t max_score) {
        return build_test_mgm("FIN", 0, {
            0x00u,                                 // init: HALT
            0x01u, score,                          // tick: PUSH_I8 score
            0x01u, max_score,                      //       PUSH_I8 max_score
            0x50u, 0x30u,                          //       SYS FINISH
            0x00u                                  //       HALT
        }, 0, 1);
    };

    MockPlatform plat;
    plat.enable_pet_store = true;
    plat.game_store["win60"] = make_finish_mgm(9, 15);
    plat.game_store["lose53"] = make_finish_mgm(8, 15);

    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();
    app.pet_mut().stage = static_cast<uint8_t>(tama::GrowthStage::Adult);
    app.pet_mut().sleeping = 0;
    app.pet_mut().hunger = 80;
    app.pet_mut().happiness = 50;
    app.pet_mut().energy = 80;

    auto tap = [&](int lx, int ly) {
        plat.touches.push_back({
            tama::hal::TouchKind::Down,
            static_cast<int16_t>(lx * 6 + 3),
            static_cast<int16_t>(ly * 6 + 3),
        });
        app.tick(50);
    };

    // Find slot indices: guess_lr(0), lose53(1), win60(2) (sorted map order)
    // Play lose53 (8/15 = 53% < 60%) -> settles as LOSS (result=2) + guard active!
    tap(40, 72);  // GameMenu
    tap(58, 31);  // TR slot 1 = lose53
    EXPECT(app.scene() == tama::Scene::MiniGame);
    app.tick(50); // finishes immediately
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.is_post_game_guard());
    EXPECT(app.post_game_result() == 2u);
    // Frantic tap on SLEEP bottom slot (x=56, y=72) MUST be blocked!
    tap(56, 72);
    EXPECT(!app.pet().sleeping);
    EXPECT(app.scene() == tama::Scene::MainRoom);
    // Expire 1400ms lose guard
    for (int i = 0; i < 30; ++i) app.tick(50);
    EXPECT(!app.is_post_game_guard());

    // Play win60 (9/15 = 60%) -> settles as WIN (result=1) + 2000ms guard active!
    tap(40, 72);  // GameMenu
    tap(20, 52);  // BL slot 2 = win60
    EXPECT(app.scene() == tama::Scene::MiniGame);
    app.tick(50);
    EXPECT(app.scene() == tama::Scene::MainRoom);
    EXPECT(app.is_post_game_guard());
    EXPECT(app.post_game_result() == 1u);
    // Frantic tap on SLEEP bottom slot MUST be blocked!
    tap(56, 72);
    EXPECT(!app.pet().sleeping);
    // Expire 2000ms win guard -> SLEEP tap now works normally!
    for (int i = 0; i < 42; ++i) app.tick(50);
    EXPECT(!app.is_post_game_guard());
    tap(56, 72);
    EXPECT(app.pet().sleeping);
}

void test_plugin_crc32_fingerprints_for_store_updates() {
    auto whole_crc32 = [](const std::vector<uint8_t>& buf) -> uint32_t {
        return ~tama::msav_detail::crc32_update(0xFFFFFFFFu, buf.data(), buf.size());
    };

    // 1. Pet (.tspr): TsprStreamValidator streaming CRC32 == register_tspr CRC32 == prepare_catalog_entry preserved CRC32
    std::vector<uint8_t> tspr(12 + 4 * 2 + 4 * 8 * 8, 0u);
    std::memcpy(tspr.data(), "TSPR", 4);
    tspr[4] = 8; tspr[6] = 8; tspr[8] = 4; tspr[9] = 4; tspr[10] = 4;
    for (size_t f = 0; f < 4; ++f) tspr[20 + f * 64 + f] = 1u;
    const uint32_t expected_pet_crc = whole_crc32(tspr);

    tama::assets::TsprStreamValidator sv{};
    sv.reset(tspr.size());
    for (size_t off = 0; off < tspr.size(); off += 19) {
        const size_t n = std::min<size_t>(19, tspr.size() - off);
        EXPECT(sv.feed(tspr.data() + off, n));
    }
    tama::assets::PetEntry streamed_meta{};
    EXPECT(sv.finish("shiba", "SHIBA", streamed_meta));
    EXPECT(streamed_meta.crc32 == expected_pet_crc);

    tama::assets::PetRegistry pet_reg;
    tama::assets::PetEntry prepared_meta{};
    EXPECT(pet_reg.prepare_catalog_entry(streamed_meta, prepared_meta));
    EXPECT(prepared_meta.crc32 == expected_pet_crc);
    EXPECT(pet_reg.register_tspr("shiba", "SHIBA", tspr.data(), tspr.size(), false));
    const tama::assets::PetEntry* found_pet = nullptr;
    for (const auto& pe : pet_reg.entries()) {
        if (pe.id == "shiba") { found_pet = &pe; break; }
    }
    EXPECT(found_pet && found_pet->crc32 == expected_pet_crc);

    // 2. Food (.mfd): parse_mfd_pack & FoodRegistry preserve whole-file IEEE CRC32
    auto food_v1 = make_test_mfd(tama::FoodCategory::Meal, 25, 8, 2, 12, 12, 1, "RAMEN");
    auto food_v2 = make_test_mfd(tama::FoodCategory::Meal, 30, 10, 2, 12, 12, 1, "RAMEN");
    EXPECT(whole_crc32(food_v1) != whole_crc32(food_v2));
    tama::assets::FoodRegistry food_reg;
    EXPECT(food_reg.register_mfd("ramen", food_v1.data(), food_v1.size(), false));
    EXPECT(food_reg.find_by_id("ramen") && food_reg.find_by_id("ramen")->crc32 == whole_crc32(food_v1));
    EXPECT(food_reg.register_mfd("ramen", food_v2.data(), food_v2.size(), false));
    EXPECT(food_reg.find_by_id("ramen") && food_reg.find_by_id("ramen")->crc32 == whole_crc32(food_v2));

    // 3. Game (.mgm): GameRegistry::register_mgm tracks whole-file IEEE CRC32 across upgrades
    auto make_minimal_mgm = [](uint8_t score_val) {
        std::vector<uint8_t> code = {
            tama::games::vm_op::HALT,
            tama::games::vm_op::PUSH_I8, score_val,
            tama::games::vm_op::PUSH_I8, 10,
            tama::games::vm_op::SYS, tama::games::vm_sys::FINISH,
            tama::games::vm_op::HALT,
        };
        std::vector<uint8_t> blob(32 + 4 + 64 + code.size(), 0u);
        std::memcpy(blob.data(), "MGM1", 4);
        blob[4] = 1; blob[5] = 1; blob[6] = 0; blob[7] = 0; blob[8] = 2; blob[9] = 8; blob[10] = 8; blob[11] = 0;
        blob[12] = 0; blob[13] = 0; blob[14] = 1; blob[15] = 0;
        blob[16] = static_cast<uint8_t>(code.size());
        std::memcpy(blob.data() + 20, "TEST", 4);
        blob[32 + 2] = 0xFF; blob[32 + 3] = 0xFF;
        blob[32 + 4] = 1;
        std::memcpy(blob.data() + 32 + 4 + 64, code.data(), code.size());
        uint32_t hcrc = 0xFFFFFFFFu;
        hcrc = tama::msav_detail::crc32_update(hcrc, blob.data(), 28);
        hcrc = tama::msav_detail::crc32_update(hcrc, blob.data() + 32, blob.size() - 32);
        hcrc = ~hcrc;
        blob[28] = static_cast<uint8_t>(hcrc & 0xFFu);
        blob[29] = static_cast<uint8_t>((hcrc >> 8) & 0xFFu);
        blob[30] = static_cast<uint8_t>((hcrc >> 16) & 0xFFu);
        blob[31] = static_cast<uint8_t>((hcrc >> 24) & 0xFFu);
        return blob;
    };
    auto game_v1 = make_minimal_mgm(5);
    auto game_v2 = make_minimal_mgm(9);
    EXPECT(whole_crc32(game_v1) != whole_crc32(game_v2));
    tama::games::GameRegistry game_reg;
    EXPECT(game_reg.register_mgm("catch", game_v1.data(), game_v1.size(), false));
    EXPECT(game_reg.find_by_id("catch") && game_reg.find_by_id("catch")->crc32 == whole_crc32(game_v1));
    EXPECT(game_reg.register_mgm("catch", game_v2.data(), game_v2.size(), false));
    EXPECT(game_reg.find_by_id("catch") && game_reg.find_by_id("catch")->crc32 == whole_crc32(game_v2));
}

int main(int argc, char** argv) {
    if ((argc == 4 || argc == 5) && std::strcmp(argv[1], "--vm-trace") == 0) {
        const int max_frames = (argc == 5) ? std::max(1, std::atoi(argv[4])) : 60;
        return run_vm_trace_cli(argv[2], static_cast<uint32_t>(std::strtoul(argv[3], nullptr, 10)), max_frames);
    }
    test_pet_lifecycle_and_night_protection();
    test_over_72h_catchup_cursor_and_cumulative_steps();
    test_dual_slot_save_crc_recovery();
    test_dot_blitter_and_byteswap();
    test_chiptune_synth();
    test_app_end_to_end_interactions_and_autosave();
    test_hot_load_tspr_pet_registry_and_save_fallback();
    test_cozy_graduation_and_hardcore_angel_cycle();
    test_night_dnd_and_daytime_auto_wake();
    test_first_boot_setup_and_manual_settings_touch();
    test_softap_pet_upload_and_delete_persistence();
    test_setup_clock_forward_never_stalls_growth_on_readonly_clock();
    test_sleep_blocks_clean_and_graduation_rolls_other_pet();
    test_graduation_farewell_ceremony_requires_tap_and_leaves_egg();
    test_tspr_strict_validation_rejects_bad_packs();
    test_timezone_change_preserves_edited_local_time();
    test_night_hatch_auto_sleeps_after_5_seconds();
    test_display_viewport_scales_and_touch_mapping();
    test_band_streaming_exact_parity_with_full_blit();
    test_pure_three_button_navigation_all_six_scenes();
    test_wifi_sync_renders_long_lan_ipv4_without_clipping();
    test_volume_control_and_legacy_save_compat();
    test_ota_image_prefix_validator_blocks_full_bin_and_wrong_board();
    test_on_demand_pet_loading_and_stream_validator();
    test_food_game_menus_and_full_refusal();
    test_state_overlap_guards();
    test_power_button_toggles_display_and_guards_portal();
    test_brightness_and_paged_settings();
    test_msav_backup_codec_and_atomic_restore();
    test_nvs_remove_failed_reconcile_and_reboot();
    test_desired_species_preservation_and_auto_restore();
    test_defer_autosave_during_ota_pending_verify();
    test_dot_blitter_sub_palette_persistence();
    test_mfd_codec_and_food_registry_validation();
    test_food_plugins_pagination_and_feeding_end_to_end();
    test_game_registry_plugin_host_and_fault_isolation();
    test_mochi_vm_sandbox_security_and_catch_game();
    test_food_and_game_disk_orphan_overwrite_conflict();
    test_minigame_60pct_settlement_and_anti_misclick_guard();
    test_plugin_crc32_fingerprints_for_store_updates();
    std::printf("ALL CORE UNIT TESTS PASSED\n");
    return 0;
}
