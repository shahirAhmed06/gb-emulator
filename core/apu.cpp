#include "apu.h"

static const u8 duty_table[4] = {0x01, 0x81, 0x87, 0x7E};

// ---------------------------------------------------------------------------
// Pulse channel
// ---------------------------------------------------------------------------

void APU::Pulse::tick() {
    if (--freq_timer <= 0) {
        freq_timer = (2048 - freq()) * 4;
        duty_pos = (duty_pos + 1) & 7;
    }
}

int APU::Pulse::output() const {
    if (!enabled || !dac_on()) return 0;
    int duty = (nrx1 >> 6) & 3;
    int bit = (duty_table[duty] >> (7 - duty_pos)) & 1;
    return bit ? env_vol : 0;
}

void APU::Pulse::clock_length() {
    if ((nrx4 & 0x40) && length > 0) {
        if (--length == 0) enabled = false;
    }
}

void APU::Pulse::clock_env() {
    if (env_period == 0) return;
    if (--env_timer <= 0) {
        env_timer = env_period;
        if (env_dir && env_vol < 15) env_vol++;
        else if (!env_dir && env_vol > 0) env_vol--;
    }
}

int APU::Pulse::sweep_calc() {
    int shift = nrx0 & 7;
    int delta = shadow_freq >> shift;
    int next = (nrx0 & 0x08) ? shadow_freq - delta : shadow_freq + delta;
    if (nrx0 & 0x08) sweep_negate_used = true;
    return next;
}

void APU::Pulse::clock_sweep() {
    if (!has_sweep) return;
    if (--sweep_timer > 0) return;
    int period = (nrx0 >> 4) & 7;
    sweep_timer = period ? period : 8;
    if (!sweep_enabled || period == 0) return;
    int next = sweep_calc();
    if (next > 2047) { enabled = false; return; }
    int shift = nrx0 & 7;
    if (shift) {
        shadow_freq = next;
        nrx3 = (u8)(next & 0xFF);
        nrx4 = (u8)((nrx4 & 0xF8) | ((next >> 8) & 7));
        if (sweep_calc() > 2047) enabled = false;
    }
}

void APU::Pulse::trigger(int frame_step) {
    enabled = dac_on();
    if (length == 0) {
        length = 64;
        // Triggering with length enabled in the first half of the length
        // period reloads to max-1.
        if ((nrx4 & 0x40) && (frame_step & 1) == 0) length = 63;
    }
    freq_timer = (2048 - freq()) * 4;
    env_vol = nrx2 >> 4;
    env_dir = nrx2 & 0x08;
    env_period = nrx2 & 0x07;
    env_timer = env_period ? env_period : 8;
    if (has_sweep) {
        shadow_freq = freq();
        int period = (nrx0 >> 4) & 7;
        sweep_timer = period ? period : 8;
        sweep_enabled = period || (nrx0 & 7);
        sweep_negate_used = false;
        if ((nrx0 & 7) && sweep_calc() > 2047) enabled = false;
    }
}

// ---------------------------------------------------------------------------
// Wave channel
// ---------------------------------------------------------------------------

void APU::Wave::tick() {
    if (access_recent > 0) access_recent--;
    if (!enabled) return;
    if (--freq_timer <= 0) {
        freq_timer = (2048 - freq()) * 2;
        pos = (pos + 1) & 31;
        sample_byte = wave_ram[pos >> 1];
        access_recent = 2;  // CPU wave-RAM access window (DMG)
    }
}

int APU::Wave::output() const {
    if (!enabled || !dac_on()) return 0;
    int nib = (pos & 1) ? (sample_byte & 0x0F) : (sample_byte >> 4);
    static const int shift[4] = {4, 0, 1, 2};
    return nib >> shift[(nrx2 >> 5) & 3];
}

void APU::Wave::clock_length() {
    if ((nrx4 & 0x40) && length > 0) {
        if (--length == 0) enabled = false;
    }
}

void APU::Wave::trigger(int frame_step) {
    // DMG wave RAM corruption: retriggering while the channel is about to
    // fetch a sample corrupts the first bytes of wave RAM.
    if (enabled && dac_on() && freq_timer <= 2) {
        int idx = ((pos + 1) & 31) >> 1;
        if (idx < 4) {
            wave_ram[0] = wave_ram[idx];
        } else {
            for (int i = 0; i < 4; i++)
                wave_ram[i] = wave_ram[(idx & ~3) + i];
        }
    }
    enabled = dac_on();
    if (length == 0) {
        length = 256;
        if ((nrx4 & 0x40) && (frame_step & 1) == 0) length = 255;
    }
    freq_timer = (2048 - freq()) * 2 + 6;  // small trigger delay
    pos = 0;
}

// ---------------------------------------------------------------------------
// Noise channel
// ---------------------------------------------------------------------------

void APU::Noise::tick() {
    if (--freq_timer <= 0) {
        static const int divisor[8] = {8, 16, 32, 48, 64, 80, 96, 112};
        freq_timer = divisor[nrx3 & 7] << (nrx3 >> 4);
        int bit = (lfsr ^ (lfsr >> 1)) & 1;
        lfsr >>= 1;
        lfsr |= (u16)(bit << 14);
        if (nrx3 & 0x08) {
            lfsr = (u16)((lfsr & ~(1 << 6)) | (bit << 6));
        }
    }
}

int APU::Noise::output() const {
    if (!enabled || !dac_on()) return 0;
    return (~lfsr & 1) ? env_vol : 0;
}

void APU::Noise::clock_length() {
    if ((nrx4 & 0x40) && length > 0) {
        if (--length == 0) enabled = false;
    }
}

void APU::Noise::clock_env() {
    if (env_period == 0) return;
    if (--env_timer <= 0) {
        env_timer = env_period;
        if (env_dir && env_vol < 15) env_vol++;
        else if (!env_dir && env_vol > 0) env_vol--;
    }
}

void APU::Noise::trigger(int frame_step) {
    enabled = dac_on();
    if (length == 0) {
        length = 64;
        if ((nrx4 & 0x40) && (frame_step & 1) == 0) length = 63;
    }
    static const int divisor[8] = {8, 16, 32, 48, 64, 80, 96, 112};
    freq_timer = divisor[nrx3 & 7] << (nrx3 >> 4);
    lfsr = 0x7FFF;
    env_vol = nrx2 >> 4;
    env_dir = nrx2 & 0x08;
    env_period = nrx2 & 0x07;
    env_timer = env_period ? env_period : 8;
}

// ---------------------------------------------------------------------------
// APU
// ---------------------------------------------------------------------------

void APU::frame_sequencer_step() {
    frame_step_ = (frame_step_ + 1) & 7;
    if ((frame_step_ & 1) == 0) {
        ch1_.clock_length();
        ch2_.clock_length();
        ch3_.clock_length();
        ch4_.clock_length();
    }
    if (frame_step_ == 2 || frame_step_ == 6) ch1_.clock_sweep();
    if (frame_step_ == 7) {
        ch1_.clock_env();
        ch2_.clock_env();
        ch4_.clock_env();
    }
}

void APU::set_div_bit(bool bit) {
    if (prev_div_bit_ && !bit && power_) frame_sequencer_step();
    prev_div_bit_ = bit;
}

void APU::tick() {
    if (power_) {
        ch1_.tick();
        ch2_.tick();
        ch3_.tick();
        ch4_.tick();
    }
    sample_accum_ += (u32)sample_rate;
    if (sample_accum_ >= 4194304u) {
        sample_accum_ -= 4194304u;
        generate_sample();
    }
}

void APU::generate_sample() {
    float left = 0.0f, right = 0.0f;
    int digital[4] = {ch1_.output(), ch2_.output(), ch3_.output(), ch4_.output()};
    bool dacs[4] = {ch1_.dac_on() && ch1_.enabled, ch2_.dac_on() && ch2_.enabled,
                    ch3_.dac_on() && ch3_.enabled, ch4_.dac_on() && ch4_.enabled};
    for (int c = 0; c < 4; c++) {
        float analog = dacs[c] ? (digital[c] / 7.5f - 1.0f) : 0.0f;
        if (nr51_ & (1 << (c + 4))) left += analog;
        if (nr51_ & (1 << c)) right += analog;
    }
    left = left / 4.0f * (((nr50_ >> 4) & 7) + 1) / 8.0f;
    right = right / 4.0f * ((nr50_ & 7) + 1) / 8.0f;

    size_t next = (sample_write + 1) % SAMPLE_BUF;
    if (next == sample_read) return;  // full: drop
    samples[sample_write * 2] = left;
    samples[sample_write * 2 + 1] = right;
    sample_write = next;
}

u8 APU::read(u16 addr) const {
    static const u8 masks[0x17] = {
        0x80, 0x3F, 0x00, 0xFF, 0xBF,   // NR10-NR14
        0xFF, 0x3F, 0x00, 0xFF, 0xBF,   // FF15, NR21-NR24
        0x7F, 0xFF, 0x9F, 0xFF, 0xBF,   // NR30-NR34
        0xFF, 0xFF, 0x00, 0x00, 0xBF,   // FF1F, NR41-NR44
        0x00, 0x00, 0x70,               // NR50-NR52
    };
    if (addr >= 0xFF30 && addr <= 0xFF3F) {
        // Wave RAM while CH3 plays: readable only in the brief window right
        // after the channel fetches a byte, and it reads that byte.
        if (ch3_.enabled)
            return ch3_.access_recent > 0 ? ch3_.wave_ram[ch3_.pos >> 1] : 0xFF;
        return ch3_.wave_ram[addr - 0xFF30];
    }
    if (addr < 0xFF10 || addr > 0xFF26) return 0xFF;

    u8 v = 0xFF;
    switch (addr) {
        case 0xFF10: v = ch1_.nrx0; break;
        case 0xFF11: v = ch1_.nrx1; break;
        case 0xFF12: v = ch1_.nrx2; break;
        case 0xFF13: v = ch1_.nrx3; break;
        case 0xFF14: v = ch1_.nrx4; break;
        case 0xFF16: v = ch2_.nrx1; break;
        case 0xFF17: v = ch2_.nrx2; break;
        case 0xFF18: v = ch2_.nrx3; break;
        case 0xFF19: v = ch2_.nrx4; break;
        case 0xFF1A: v = ch3_.nrx0; break;
        case 0xFF1B: v = ch3_.nrx1; break;
        case 0xFF1C: v = ch3_.nrx2; break;
        case 0xFF1D: v = ch3_.nrx3; break;
        case 0xFF1E: v = ch3_.nrx4; break;
        case 0xFF20: v = ch4_.nrx1; break;
        case 0xFF21: v = ch4_.nrx2; break;
        case 0xFF22: v = ch4_.nrx3; break;
        case 0xFF23: v = ch4_.nrx4; break;
        case 0xFF24: v = nr50_; break;
        case 0xFF25: v = nr51_; break;
        case 0xFF26: {
            u8 r = (u8)((power_ ? 0x80 : 0x00) | 0x70);
            if (ch1_.enabled) r |= 1;
            if (ch2_.enabled) r |= 2;
            if (ch3_.enabled) r |= 4;
            if (ch4_.enabled) r |= 8;
            return r;
        }
        default: v = 0xFF; break;
    }
    return v | masks[addr - 0xFF10];
}

void APU::write(u16 addr, u8 v) {
    if (addr >= 0xFF30 && addr <= 0xFF3F) {
        // Same access window as reads: an in-window write lands on the byte
        // the channel just fetched; otherwise it is lost.
        if (ch3_.enabled) {
            if (ch3_.access_recent > 0) ch3_.wave_ram[ch3_.pos >> 1] = v;
            return;
        }
        ch3_.wave_ram[addr - 0xFF30] = v;
        return;
    }
    if (addr < 0xFF10 || addr > 0xFF26) return;

    if (addr == 0xFF26) {  // NR52
        bool on = (v & 0x80) != 0;
        if (!on && power_) {
            // Power off: all registers cleared; wave RAM survives
            u8 wave_backup[16];
            for (int i = 0; i < 16; i++) wave_backup[i] = ch3_.wave_ram[i];
            ch1_ = Pulse{};
            ch1_.has_sweep = true;
            ch2_ = Pulse{};
            ch3_ = Wave{};
            ch4_ = Noise{};
            for (int i = 0; i < 16; i++) ch3_.wave_ram[i] = wave_backup[i];
            nr50_ = nr51_ = 0;
        } else if (on && !power_) {
            frame_step_ = 7;  // sequencer restarts at step 0 on next clock
        }
        power_ = on;
        return;
    }

    if (!power_) {
        // DMG quirk: length counters are still writable with the APU off
        switch (addr) {
            case 0xFF11: ch1_.length = 64 - (v & 0x3F); break;
            case 0xFF16: ch2_.length = 64 - (v & 0x3F); break;
            case 0xFF1B: ch3_.length = 256 - v; break;
            case 0xFF20: ch4_.length = 64 - (v & 0x3F); break;
        }
        return;
    }

    // The "extra length clock" quirk on NRx4 writes: enabling length in the
    // first half of the length period clocks it once immediately.
    auto nrx4_write = [this](u8& reg, u8 val, int& length, bool& enabled,
                             bool dac) {
        bool was_len = (reg & 0x40) != 0;
        bool now_len = (val & 0x40) != 0;
        reg = val;
        if (!was_len && now_len && (frame_step_ & 1) == 0 && length > 0) {
            if (--length == 0 && !(val & 0x80)) enabled = false;
        }
        (void)dac;
    };

    switch (addr) {
    case 0xFF10: {
        u8 old = ch1_.nrx0;
        ch1_.nrx0 = v;
        // Clearing negate after a negate-mode calculation kills the channel
        if ((old & 0x08) && !(v & 0x08) && ch1_.sweep_negate_used)
            ch1_.enabled = false;
        break;
    }
    case 0xFF11: ch1_.nrx1 = v; ch1_.length = 64 - (v & 0x3F); break;
    case 0xFF12:
        ch1_.nrx2 = v;
        if (!ch1_.dac_on()) ch1_.enabled = false;
        break;
    case 0xFF13: ch1_.nrx3 = v; break;
    case 0xFF14:
        nrx4_write(ch1_.nrx4, v, ch1_.length, ch1_.enabled, ch1_.dac_on());
        if (v & 0x80) ch1_.trigger(frame_step_);
        break;

    case 0xFF16: ch2_.nrx1 = v; ch2_.length = 64 - (v & 0x3F); break;
    case 0xFF17:
        ch2_.nrx2 = v;
        if (!ch2_.dac_on()) ch2_.enabled = false;
        break;
    case 0xFF18: ch2_.nrx3 = v; break;
    case 0xFF19:
        nrx4_write(ch2_.nrx4, v, ch2_.length, ch2_.enabled, ch2_.dac_on());
        if (v & 0x80) ch2_.trigger(frame_step_);
        break;

    case 0xFF1A:
        ch3_.nrx0 = v;
        if (!ch3_.dac_on()) ch3_.enabled = false;
        break;
    case 0xFF1B: ch3_.nrx1 = v; ch3_.length = 256 - v; break;
    case 0xFF1C: ch3_.nrx2 = v; break;
    case 0xFF1D: ch3_.nrx3 = v; break;
    case 0xFF1E:
        nrx4_write(ch3_.nrx4, v, ch3_.length, ch3_.enabled, ch3_.dac_on());
        if (v & 0x80) ch3_.trigger(frame_step_);
        break;

    case 0xFF20: ch4_.nrx1 = v; ch4_.length = 64 - (v & 0x3F); break;
    case 0xFF21:
        ch4_.nrx2 = v;
        if (!ch4_.dac_on()) ch4_.enabled = false;
        break;
    case 0xFF22: ch4_.nrx3 = v; break;
    case 0xFF23:
        nrx4_write(ch4_.nrx4, v, ch4_.length, ch4_.enabled, ch4_.dac_on());
        if (v & 0x80) ch4_.trigger(frame_step_);
        break;

    case 0xFF24: nr50_ = v; break;
    case 0xFF25: nr51_ = v; break;
    }
}

void APU::reset_post_boot() {
    ch1_ = Pulse{};
    ch1_.has_sweep = true;
    ch2_ = Pulse{};
    ch3_ = Wave{};
    ch4_ = Noise{};
    power_ = true;
    frame_step_ = 7;
    // Post-boot register state (boot chime just finished on channel 1)
    ch1_.nrx0 = 0x80;
    ch1_.nrx1 = 0xBF;
    ch1_.nrx2 = 0xF3;
    ch1_.nrx3 = 0xFF;
    ch1_.nrx4 = 0xBF;
    ch1_.enabled = true;
    ch1_.env_vol = 0;
    ch2_.nrx1 = 0x3F;
    ch3_.nrx0 = 0x7F;
    ch3_.nrx1 = 0xFF;
    ch3_.nrx2 = 0x9F;
    ch3_.nrx4 = 0xBF;
    ch4_.nrx1 = 0xFF;
    ch4_.nrx4 = 0xBF;
    nr50_ = 0x77;
    nr51_ = 0xF3;
}
