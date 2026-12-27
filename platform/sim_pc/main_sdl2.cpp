#include "core/app.hpp"

#include <SDL2/SDL.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

class SdlPlatform final : public tama::hal::Platform {
public:
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* texture = nullptr;
    SDL_AudioDeviceID audio_dev = 0;

    std::vector<tama::hal::TouchEvent> touches;
    std::vector<tama::hal::ButtonEvent> buttons;
    tama::hal::ImuSample next_imu{};
    uint64_t time_offset_sec = 0;
    bool display_on = true;
    std::vector<uint16_t> fb_buf = std::vector<uint16_t>(tama::render::PHYS_W * tama::render::PHYS_H, 0);

    uint16_t* framebuffer() override { return fb_buf.data(); }

    void present_frame(const uint16_t* fb, int w, int h) override {
        SDL_UpdateTexture(texture, nullptr, fb, w * static_cast<int>(sizeof(uint16_t)));
        SDL_RenderClear(renderer);
        SDL_RenderCopy(renderer, texture, nullptr, nullptr);
        SDL_RenderPresent(renderer);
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

    tama::hal::DateTime now() override {
        const uint64_t base = 1765980000ULL + SDL_GetTicks64() / 1000ULL + time_offset_sec;
        const uint64_t day_sec = base % 86400ULL;
        return {base, static_cast<uint8_t>(day_sec / 3600ULL), static_cast<uint8_t>((day_sec % 3600ULL) / 60ULL)};
    }

    tama::hal::PowerStatus power_status() override { return {88, false}; }

    void push_audio_pcm(const int16_t* samples, size_t count) override {
        if (audio_dev != 0 && count > 0) {
            SDL_QueueAudio(audio_dev, samples, static_cast<Uint32>(count * sizeof(int16_t)));
        }
    }

    bool storage_read(uint8_t slot, void* dst, size_t len) override {
        std::ifstream f("sim_save_" + std::to_string(slot) + ".bin", std::ios::binary);
        if (!f) return false;
        f.read(static_cast<char*>(dst), static_cast<std::streamsize>(len));
        return static_cast<size_t>(f.gcount()) == len;
    }

    bool storage_write(uint8_t slot, const void* src, size_t len) override {
        std::ofstream f("sim_save_" + std::to_string(slot) + ".bin", std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(static_cast<const char*>(src), static_cast<std::streamsize>(len));
        return f.good();
    }

    void set_display_power(bool on) override {
        display_on = on;
        if (!on) {
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderClear(renderer);
            SDL_RenderPresent(renderer);
        }
    }
};

} // namespace

int main() {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window* win = SDL_CreateWindow(
        "ESP32-MochiBit (480x480 AMOLED Sim)",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        tama::render::PHYS_W, tama::render::PHYS_H,
        SDL_WINDOW_SHOWN
    );
    SdlPlatform plat;
    plat.renderer = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    plat.texture = SDL_CreateTexture(
        plat.renderer, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING,
        tama::render::PHYS_W, tama::render::PHYS_H
    );

    SDL_AudioSpec want{};
    want.freq = static_cast<int>(tama::audio::ChiptuneSynth::SAMPLE_RATE);
    want.format = AUDIO_S16SYS;
    want.channels = 1;
    want.samples = 512;
    plat.audio_dev = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
    if (plat.audio_dev != 0) {
        SDL_PauseAudioDevice(plat.audio_dev, 0);
    }

    tama::TamagotchiApp app(plat, false);
    app.init();

    bool running = true;
    uint32_t last_ms = SDL_GetTicks();
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                running = false;
            } else if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
                plat.touches.push_back({
                    tama::hal::TouchKind::Down,
                    static_cast<int16_t>(ev.button.x),
                    static_cast<int16_t>(ev.button.y),
                });
            } else if (ev.type == SDL_KEYDOWN) {
                switch (ev.key.keysym.sym) {
                    case SDLK_SPACE: plat.next_imu.shook = true; break;
                    case SDLK_t: plat.buttons.push_back({tama::hal::ButtonId::User, true}); break;
                    case SDLK_s: plat.buttons.push_back({tama::hal::ButtonId::Boot, true}); break;
                    case SDLK_LEFT: plat.buttons.push_back({tama::hal::ButtonId::NavLeft, true}); break;
                    case SDLK_RIGHT: plat.buttons.push_back({tama::hal::ButtonId::NavRight, true}); break;
                    case SDLK_RETURN:
                    case SDLK_KP_ENTER: plat.buttons.push_back({tama::hal::ButtonId::NavOk, true}); break;
                    case SDLK_ESCAPE: plat.buttons.push_back({tama::hal::ButtonId::NavBack, true}); break;
                    case SDLK_EQUALS: plat.time_offset_sec += 3600; break;  // +1h fast-forward
                    case SDLK_w: plat.next_imu.step_delta += 100; break;    // +100 steps
                    default: break;
                }
            }
        }

        const uint32_t now_ms = SDL_GetTicks();
        const uint32_t dt = now_ms - last_ms;
        if (dt >= 50) {
            last_ms = now_ms;
            app.tick(dt);
        } else {
            SDL_Delay(5);
        }
    }

    app.save_now();
    if (plat.audio_dev != 0) SDL_CloseAudioDevice(plat.audio_dev);
    SDL_DestroyTexture(plat.texture);
    SDL_DestroyRenderer(plat.renderer);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
