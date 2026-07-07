#pragma once
#include "types.h"
#include <string>

class GB;

// Serial port (FF01/FF02). No link partner: incoming bits are 1s.
// Outgoing bytes are captured into out_buffer for the test harness.
class Serial {
public:
    explicit Serial(GB& gb) : gb_(gb) {}

    void tick();  // one T-cycle

    u8 read(u16 addr) const;
    void write(u16 addr, u8 v);
    void reset_post_boot();

    std::string out_buffer;

private:
    GB& gb_;
    u8 sb_ = 0x00, sc_ = 0x7E;
    int bits_left_ = 0;
    bool prev_clock_bit_ = false;  // internal clock = DIV counter bit 8 (8192 Hz)
};
