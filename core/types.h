#pragma once
#include <cstdint>

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using s8 = int8_t;
using s16 = int16_t;
using s32 = int32_t;

// Interrupt bits in IF/IE
enum : u8 {
    INT_VBLANK = 1 << 0,
    INT_STAT   = 1 << 1,
    INT_TIMER  = 1 << 2,
    INT_SERIAL = 1 << 3,
    INT_JOYPAD = 1 << 4,
};
