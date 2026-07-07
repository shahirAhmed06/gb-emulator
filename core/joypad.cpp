#include "joypad.h"
#include "gb.h"

u8 Joypad::low_nibble() const {
    u8 n = 0x0F;
    if (!(select_ & 0x10)) n &= dirs_;
    if (!(select_ & 0x20)) n &= btns_;
    return n;
}

u8 Joypad::read() const {
    return 0xC0 | select_ | low_nibble();
}

void Joypad::write(u8 v) {
    u8 before = low_nibble();
    select_ = v & 0x30;
    u8 after = low_nibble();
    if (before & ~after & 0x0F) gb_.request_interrupt(INT_JOYPAD);
}

void Joypad::set_button(Button b, bool pressed) {
    u8 before = low_nibble();
    u8 bit = 1 << (b & 3);
    u8& group = (b < A) ? dirs_ : btns_;
    if (pressed) group &= ~bit; else group |= bit;
    u8 after = low_nibble();
    if (before & ~after & 0x0F) gb_.request_interrupt(INT_JOYPAD);
}
