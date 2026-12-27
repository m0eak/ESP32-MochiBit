#pragma once
#include <cstddef>
#include <cstdint>

namespace tama::audio {

enum class SfxId : uint8_t {
    Beep = 0,
    Feed,
    Happy,
    Flush,          // Short gentle water-sweep sound during toilet flush
    CleanCheer,     // Joyful 3-hop celebration melody played AFTER flush completes
    Alert,
    Refuse,         // Playful low double-beep when full pet shakes head to refuse food
    EvolveAlert,    // Classic "Di - Di - Di" 3 short warning beeps before evolution
    EvolveMorph,    // Accelerating 8-bit morph arpeggio synchronized with form flashing
    EvolveFanfare,  // Grand triumphant fanfare when new evolved form is revealed
    // Legacy aliases for backwards compatibility with callers/tests
    Clean = CleanCheer,
    Evolve = EvolveFanfare,
};

struct Note {
    uint16_t freq_hz;
    uint16_t duration_ms;
};

// Lightweight 16kHz mono 8-bit square-wave synthesizer (drives ES8311 via I2S).
class ChiptuneSynth {
public:
    static constexpr uint32_t SAMPLE_RATE = 16000;
    static constexpr uint8_t MAX_VOLUME = 4;

    void set_volume(uint8_t level) {
        if (level > MAX_VOLUME) level = MAX_VOLUME;
        volume_ = level;
        if (level > 0) {
            last_nonzero_vol_ = level;
        }
        muted_ = (level == 0);
    }
    uint8_t volume() const { return volume_; }
    uint8_t volume_percent() const { return static_cast<uint8_t>(volume_ * 25u); }

    void set_muted(bool muted) {
        if (muted) {
            volume_ = 0;
            muted_ = true;
        } else {
            volume_ = (last_nonzero_vol_ > 0) ? last_nonzero_vol_ : 3;
            muted_ = false;
        }
    }
    bool muted() const { return muted_ || volume_ == 0; }

    using PlayHook = void (*)(SfxId, void*);
    void set_play_hook(PlayHook fn, void* ctx) {
        play_hook_ = fn;
        play_hook_ctx_ = ctx;
    }

    void play(SfxId sfx) {
        if (play_hook_) play_hook_(sfx, play_hook_ctx_);
        if (muted_) return;
        static constexpr Note kBeep[] = {{1046, 60}};
        // Crisp single chomp-chew chirp (fired right as mouth bites each 1/3 of the onigiri!)
        static constexpr Note kFeed[] = {
            {622, 65}, {466, 95}
        };
        // Light playful pet/shake chirp
        static constexpr Note kHappy[] = {
            {659, 80}, {784, 80}, {1046, 150}
        };
        // Soft water-flush downward sweep (only during flush phase)
        static constexpr Note kFlush[] = {
            {880, 65}, {740, 65}, {622, 70}, {523, 80}, {440, 90}
        };
        // Cheerful 3-jump celebration synchronized to 3x 600ms hops AFTER flush finishes
        static constexpr Note kCleanCheer[] = {
            {659, 95}, {880, 145}, {0, 340},
            {740, 95}, {988, 145}, {0, 340},
            {784, 100}, {1046, 120}, {1318, 260}
        };
        static constexpr Note kAlert[] = {{988, 100}, {0, 70}, {988, 100}};
        // Playful low descending double-beep for head-shake refusal ("full!")
        static constexpr Note kRefuse[] = {{392, 95}, {0, 65}, {294, 150}};

        // Evolution Phase 1: Classic "Di - Di - Di" 3 short alert beeps (~1.05s)
        static constexpr Note kEvolveAlert[] = {
            {1318, 95}, {0, 265},
            {1318, 95}, {0, 265},
            {1318, 110}
        };
        // Evolution Phase 2: Accelerating morph pulse (~1.75s) matching old<->new flashing
        static constexpr Note kEvolveMorph[] = {
            {440, 110}, {554, 110}, {440, 110}, {587, 110},
            {523, 95},  {659, 95},  {523, 95},  {740, 95},
            {659, 80},  {880, 80},  {740, 80},  {988, 80},
            {880, 70},  {1175, 70}, {988, 70},  {1318, 110}
        };
        // Evolution Phase 3: Grand triumphant reveal fanfare (~1.45s)
        static constexpr Note kEvolveFanfare[] = {
            {523, 110}, {659, 110}, {784, 110}, {1046, 220}, {0, 70},
            {784, 100}, {988, 100}, {1175, 110}, {1568, 420}
        };

        const Note* seq = kBeep;
        size_t len = 1;
        switch (sfx) {
            case SfxId::Beep:          seq = kBeep;          len = sizeof(kBeep) / sizeof(Note); break;
            case SfxId::Feed:          seq = kFeed;          len = sizeof(kFeed) / sizeof(Note); break;
            case SfxId::Happy:         seq = kHappy;         len = sizeof(kHappy) / sizeof(Note); break;
            case SfxId::Flush:         seq = kFlush;         len = sizeof(kFlush) / sizeof(Note); break;
            case SfxId::CleanCheer:    seq = kCleanCheer;    len = sizeof(kCleanCheer) / sizeof(Note); break;
            case SfxId::Alert:         seq = kAlert;         len = sizeof(kAlert) / sizeof(Note); break;
            case SfxId::Refuse:        seq = kRefuse;        len = sizeof(kRefuse) / sizeof(Note); break;
            case SfxId::EvolveAlert:   seq = kEvolveAlert;   len = sizeof(kEvolveAlert) / sizeof(Note); break;
            case SfxId::EvolveMorph:   seq = kEvolveMorph;   len = sizeof(kEvolveMorph) / sizeof(Note); break;
            case SfxId::EvolveFanfare: seq = kEvolveFanfare; len = sizeof(kEvolveFanfare) / sizeof(Note); break;
        }
        queue_len_ = (len > MAX_NOTES) ? MAX_NOTES : len;
        for (size_t i = 0; i < queue_len_; ++i) {
            queue_[i] = seq[i];
        }
        queue_pos_ = 0;
        samples_left_ = 0;
        phase_acc_ = 0;
    }

    bool active() const { return queue_pos_ < queue_len_ || samples_left_ > 0; }

    // Render `count` mono 16-bit PCM samples. Returns true if non-silent audio was written.
    bool render(int16_t* out, size_t count, int16_t amplitude = 3600) {
        if (muted_ || volume_ == 0 || !active()) {
            for (size_t i = 0; i < count; ++i) out[i] = 0;
            return false;
        }

        // Smooth perceptual PCM scaling across 4 audible levels (Lv3 preserves original 100% amplitude)
        static constexpr int kGainPct[5] = {0, 25, 55, 100, 140};
        int scaled = (static_cast<int>(amplitude) * kGainPct[volume_]) / 100;
        if (scaled > 30000) scaled = 30000;
        const int16_t eff_amp = static_cast<int16_t>(scaled);

        bool produced = false;
        for (size_t i = 0; i < count; ++i) {
            if (samples_left_ == 0) {
                if (queue_pos_ >= queue_len_) {
                    out[i] = 0;
                    continue;
                }
                const Note n = queue_[queue_pos_++];
                cur_freq_ = n.freq_hz;
                samples_left_ = (static_cast<uint32_t>(n.duration_ms) * SAMPLE_RATE) / 1000u;
                phase_step_ = (cur_freq_ > 0)
                    ? static_cast<uint32_t>((static_cast<uint64_t>(cur_freq_) << 32) / SAMPLE_RATE)
                    : 0u;
            }

            if (cur_freq_ > 0) {
                phase_acc_ += phase_step_;
                out[i] = (phase_acc_ & 0x80000000u) ? eff_amp : static_cast<int16_t>(-eff_amp);
                produced = true;
            } else {
                out[i] = 0;
            }
            --samples_left_;
        }
        return produced;
    }

private:
    static constexpr size_t MAX_NOTES = 24;
    Note queue_[MAX_NOTES]{};
    size_t queue_len_ = 0;
    size_t queue_pos_ = 0;
    uint16_t cur_freq_ = 0;
    uint32_t samples_left_ = 0;
    uint32_t phase_acc_ = 0;
    uint32_t phase_step_ = 0;
    uint8_t volume_ = 3;
    uint8_t last_nonzero_vol_ = 3;
    bool muted_ = false;
    PlayHook play_hook_ = nullptr;
    void* play_hook_ctx_ = nullptr;
};

} // namespace tama::audio
