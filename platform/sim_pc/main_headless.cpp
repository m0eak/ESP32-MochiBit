#include "core/app.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

class HeadlessPlatform final : public tama::hal::Platform {
public:
    tama::hal::DateTime dt{1765980000ULL, 14, 20};
    tama::hal::PowerStatus pwr{86, false};
    std::vector<uint8_t> slot_data[2];
    std::vector<tama::hal::TouchEvent> touches;
    std::vector<tama::hal::ButtonEvent> buttons;
    tama::hal::ImuSample next_imu{};
    bool display_on = true;
    std::vector<uint16_t> fb_buf = std::vector<uint16_t>(tama::render::PHYS_W * tama::render::PHYS_H, 0);
    std::vector<uint16_t> last_frame;

    uint16_t* framebuffer() override { return fb_buf.data(); }
    void present_frame(const uint16_t* fb, int w, int h) override {
        last_frame.assign(fb, fb + static_cast<size_t>(w) * static_cast<size_t>(h));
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
        auto s = next_imu;
        next_imu = {};
        return s;
    }
    tama::hal::DateTime now() override { return dt; }
    tama::hal::PowerStatus power_status() override { return pwr; }
    void push_audio_pcm(const int16_t*, size_t) override {}
    bool storage_read(uint8_t slot, void* dst, size_t len) override {
        if (slot > 1 || slot_data[slot].size() != len) return false;
        std::memcpy(dst, slot_data[slot].data(), len);
        return true;
    }
    bool storage_write(uint8_t slot, const void* src, size_t len) override {
        if (slot > 1) return false;
        slot_data[slot].assign(static_cast<const uint8_t*>(src), static_cast<const uint8_t*>(src) + len);
        return true;
    }
    void set_display_power(bool on) override { display_on = on; }
};

void write_ppm(const std::string& path, const uint16_t* fb, int w, int h) {
    std::ofstream f(path, std::ios::binary);
    f << "P6\n" << w << " " << h << "\n255\n";
    std::vector<uint8_t> rgb(static_cast<size_t>(w) * 3);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const uint16_t c = fb[y * w + x];
            rgb[x * 3 + 0] = static_cast<uint8_t>(((c >> 11) & 0x1Fu) * 255 / 31);
            rgb[x * 3 + 1] = static_cast<uint8_t>(((c >> 5) & 0x3Fu) * 255 / 63);
            rgb[x * 3 + 2] = static_cast<uint8_t>((c & 0x1Fu) * 255 / 31);
        }
        f.write(reinterpret_cast<const char*>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
    }
}

} // namespace

int main(int argc, char** argv) {
    const std::string out_dir = (argc > 1) ? argv[1] : ".";
    HeadlessPlatform plat;
    tama::TamagotchiApp app(plat, false);
    app.init();
    app.complete_setup();

    // 0. Brand-new Egg screen
    app.set_theme(tama::render::DisplayTheme::AmoledGlow);
    app.tick(50);
    write_ppm(out_dir + "/sim_480_egg.ppm", plat.last_frame.data(), tama::render::PHYS_W, tama::render::PHYS_H);

    // Hatch Egg -> Baby via 5 shakes
    for (int i = 0; i < 5; ++i) {
        plat.next_imu.shook = true;
        app.tick(50);
    }
    // Wait for happy hatch timer to return to Idle
    app.tick(2000);

    // 1. AmoledGlow main room (Idle Baby)
    app.set_theme(tama::render::DisplayTheme::AmoledGlow);
    app.tick(50);
    write_ppm(out_dir + "/sim_480_amoled_glow.ppm", plat.last_frame.data(), tama::render::PHYS_W, tama::render::PHYS_H);

    // 2. RetroLCD main room (trigger feeding animation)
    app.set_theme(tama::render::DisplayTheme::RetroLCD);
    plat.touches.push_back({tama::hal::TouchKind::Down, 48, 430});
    app.tick(50);
    write_ppm(out_dir + "/sim_480_retro_lcd_eat.ppm", plat.last_frame.data(), tama::render::PHYS_W, tama::render::PHYS_H);

    // 3. ColorGrid main room (happy jump!)
    app.set_theme(tama::render::DisplayTheme::ColorGrid);
    plat.next_imu.shook = true;
    app.tick(50);
    write_ppm(out_dir + "/sim_480_color_grid_happy.ppm", plat.last_frame.data(), tama::render::PHYS_W, tama::render::PHYS_H);

    // 4. Stats overlay
    app.set_theme(tama::render::DisplayTheme::AmoledGlow);
    plat.touches.push_back({tama::hal::TouchKind::Down, 120, 30});
    app.tick(50);
    write_ppm(out_dir + "/sim_480_stats.ppm", plat.last_frame.data(), tama::render::PHYS_W, tama::render::PHYS_H);

    std::printf("Rendered 5 real 480x480 simulator frames into %s\n", out_dir.c_str());
    return 0;
}
