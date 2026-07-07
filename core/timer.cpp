#include "timer.h"
#include "gb.h"

// TAC bit 1-0 selects which DIV counter bit clocks TIMA.
static int tac_bit(u8 tac) {
    switch (tac & 3) {
        case 0: return 9;   // 4096 Hz
        case 1: return 3;   // 262144 Hz
        case 2: return 5;   // 65536 Hz
        default: return 7;  // 16384 Hz
    }
}

bool Timer::mux_signal() const {
    return (tac_ & 4) && ((div_counter >> tac_bit(tac_)) & 1);
}

void Timer::increment_tima() {
    if (++tima_ == 0) {          // overflowed 0xFF -> 0x00
        ovf_ = Ovf::Delay;       // reads as 0 for 4 T-cycles, then reload
        ovf_t_ = 0;
    }
}

void Timer::check_edge() {
    bool sig = mux_signal();
    if (prev_signal_ && !sig) increment_tima();
    prev_signal_ = sig;
}

void Timer::tick() {
    if (ovf_ == Ovf::Delay) {
        if (++ovf_t_ == 4) {
            tima_ = tma_;
            gb_.request_interrupt(INT_TIMER);
            ovf_ = Ovf::Reload;
            ovf_t_ = 0;
        }
    } else if (ovf_ == Ovf::Reload) {
        if (++ovf_t_ == 4) ovf_ = Ovf::None;
    }
    div_counter++;
    check_edge();
}

u8 Timer::read(u16 addr) const {
    switch (addr) {
        case 0xFF04: return div_counter >> 8;
        case 0xFF05: return tima_;
        case 0xFF06: return tma_;
        case 0xFF07: return 0xF8 | (tac_ & 7);
    }
    return 0xFF;
}

void Timer::write(u16 addr, u8 v) {
    switch (addr) {
    case 0xFF04:
        div_counter = 0;
        check_edge();            // reset can produce a falling edge
        break;
    case 0xFF05:
        if (ovf_ == Ovf::Reload) break;   // reload cycle: write ignored
        tima_ = v;
        if (ovf_ == Ovf::Delay) ovf_ = Ovf::None;  // cancels pending reload+IRQ
        break;
    case 0xFF06:
        tma_ = v;
        if (ovf_ == Ovf::Reload) tima_ = v;
        break;
    case 0xFF07:
        tac_ = v & 7;
        check_edge();            // disabling/re-muxing can produce a falling edge
        break;
    }
}

void Timer::reset_post_boot() {
    // DIV phase at PC=0x0100 on DMG; value chosen to match mooneye boot_div
    // (4 T-cycles below the nominal 0xABCC because reads here sample after
    // the M-cycle has ticked).
    div_counter = 0xABC8;
    tima_ = 0; tma_ = 0; tac_ = 0xF8 & 7;
    prev_signal_ = mux_signal();
    ovf_ = Ovf::None;
}
