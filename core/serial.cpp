#include "serial.h"
#include "gb.h"

void Serial::tick() {
    // +4: div_counter is biased 4 T-cycles low so CPU-visible DIV reads match
    // hardware (see Timer::reset_post_boot); the serial clock needs the
    // unbiased phase.
    bool clock_bit = ((u16)(gb_.timer.div_counter + 4) >> 8) & 1;
    bool falling = prev_clock_bit_ && !clock_bit;
    prev_clock_bit_ = clock_bit;
    if (!falling || bits_left_ == 0) return;
    if (!(sc_ & 0x01)) return;  // external clock: never advances (no partner)
    sb_ = (u8)((sb_ << 1) | 1); // shift out MSB, shift in 1 (disconnected line)
    if (--bits_left_ == 0) {
        sc_ &= 0x7F;
        gb_.request_interrupt(INT_SERIAL);
    }
}

u8 Serial::read(u16 addr) const {
    if (addr == 0xFF01) return sb_;
    if (addr == 0xFF02) return sc_ | 0x7E;  // unused bits read 1
    return 0xFF;
}

void Serial::write(u16 addr, u8 v) {
    if (addr == 0xFF01) {
        sb_ = v;
    } else if (addr == 0xFF02) {
        sc_ = v & 0x81;
        if ((sc_ & 0x80) && (sc_ & 0x01)) {
            out_buffer.push_back((char)sb_);  // byte leaves unchanged; capture now
            bits_left_ = 8;
        }
    }
}

void Serial::reset_post_boot() {
    sb_ = 0x00;
    sc_ = 0x7E;
    bits_left_ = 0;
    prev_clock_bit_ = false;
}
