#pragma once
#include "types.h"

class GB;

// DIV/TIMA/TMA/TAC built on the internal 16-bit counter with falling-edge
// detection and the TIMA overflow reload delay ("cycle A"/"cycle B" windows).
class Timer {
public:
    explicit Timer(GB& gb) : gb_(gb) {}

    void tick();  // advance one T-cycle

    u8 read(u16 addr) const;        // FF04-FF07
    void write(u16 addr, u8 v);

    void reset_post_boot();

    u16 div_counter = 0;

private:
    enum class Ovf { None, Delay, Reload };

    GB& gb_;
    u8 tima_ = 0, tma_ = 0, tac_ = 0xF8;
    bool prev_signal_ = false;
    Ovf ovf_ = Ovf::None;
    int ovf_t_ = 0;

    bool mux_signal() const;
    void check_edge();
    void increment_tima();
};
