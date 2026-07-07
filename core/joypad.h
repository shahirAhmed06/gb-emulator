#pragma once
#include "types.h"

class GB;

// Joypad matrix at FF00. Button state bits are active-low.
class Joypad {
public:
    enum Button { RIGHT = 0, LEFT, UP, DOWN, A, B, SELECT, START };

    explicit Joypad(GB& gb) : gb_(gb) {}

    u8 read() const;
    void write(u8 v);
    void set_button(Button b, bool pressed);
    void reset_post_boot() { select_ = 0x00; }  // P1 reads 0xCF at boot

private:
    GB& gb_;
    u8 select_ = 0x30;    // bits 4 (directions) / 5 (buttons); 0 = selected
    u8 dirs_ = 0x0F;      // right,left,up,down (bit 0..3), 0 = pressed
    u8 btns_ = 0x0F;      // a,b,select,start

    u8 low_nibble() const;
};
