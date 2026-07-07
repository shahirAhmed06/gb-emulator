#pragma once
#include "types.h"
#include <cstddef>

// APU: pulse+sweep, pulse, wave, noise; 512 Hz frame sequencer driven by a
// DIV counter bit. Output is generated into a stereo float ring buffer that
// the frontend drains (resampled by fractional decimation).
class APU {
public:
    void tick();                 // one T-cycle
    u8 read(u16 addr) const;
    void write(u16 addr, u8 v);
    void reset_post_boot();
    void set_div_bit(bool bit);  // DIV bit 12 falling edge = frame sequencer

    // Stereo sample ring buffer (interleaved L/R); indices always < SAMPLE_BUF
    static constexpr size_t SAMPLE_BUF = 16384;
    float samples[SAMPLE_BUF * 2] = {};
    size_t sample_write = 0, sample_read = 0;
    size_t samples_available() const {
        return (sample_write + SAMPLE_BUF - sample_read) % SAMPLE_BUF;
    }
    int sample_rate = 48000;

private:
    struct Pulse {
        // registers
        u8 nrx0 = 0, nrx1 = 0, nrx2 = 0, nrx3 = 0, nrx4 = 0;
        bool has_sweep = false;
        // state
        bool enabled = false;
        int length = 0;
        int freq_timer = 0;
        int duty_pos = 0;
        int env_vol = 0, env_timer = 0;
        bool env_dir = false;
        int env_period = 0;
        // sweep
        int sweep_timer = 0;
        int shadow_freq = 0;
        bool sweep_enabled = false;
        bool sweep_negate_used = false;

        bool dac_on() const { return (nrx2 & 0xF8) != 0; }
        int freq() const { return ((nrx4 & 7) << 8) | nrx3; }
        void tick();
        void trigger(int frame_step);
        void clock_length();
        void clock_env();
        int output() const;   // 0-15 digital
        int sweep_calc();     // next frequency; sets sweep_negate_used
        void clock_sweep();
    };

    struct Wave {
        u8 nrx0 = 0, nrx1 = 0, nrx2 = 0, nrx3 = 0, nrx4 = 0;
        u8 wave_ram[16] = {};
        bool enabled = false;
        int length = 0;
        int freq_timer = 0;
        int pos = 0;
        u8 sample_byte = 0;
        int access_recent = 0;  // T-cycles since last wave RAM fetch (window)

        bool dac_on() const { return (nrx0 & 0x80) != 0; }
        int freq() const { return ((nrx4 & 7) << 8) | nrx3; }
        void tick();
        void trigger(int frame_step);
        void clock_length();
        int output() const;
    };

    struct Noise {
        u8 nrx1 = 0, nrx2 = 0, nrx3 = 0, nrx4 = 0;
        bool enabled = false;
        int length = 0;
        int freq_timer = 0;
        u16 lfsr = 0x7FFF;
        int env_vol = 0, env_timer = 0;
        bool env_dir = false;
        int env_period = 0;

        bool dac_on() const { return (nrx2 & 0xF8) != 0; }
        void tick();
        void trigger(int frame_step);
        void clock_length();
        void clock_env();
        int output() const;
    };

    Pulse ch1_, ch2_;
    Wave ch3_;
    Noise ch4_;

    u8 nr50_ = 0, nr51_ = 0;
    bool power_ = true;
    bool prev_div_bit_ = false;
    int frame_step_ = 7;    // step executed most recently
    u32 sample_accum_ = 0;  // fixed-point resampler accumulator

    void frame_sequencer_step();
    void generate_sample();
};
