#pragma once
#include "types.h"
#include "cartridge.h"
#include "timer.h"
#include "serial.h"
#include "joypad.h"
#include "ppu.h"
#include "apu.h"
#include "cpu.h"
#include <string>
#include <vector>

// The machine: owns all components and the bus, and advances everything in
// lockstep. The CPU drives time: every memory access / internal cycle calls
// back into cycle_read/cycle_write/cycle_internal which tick the rest of the
// system by 4 T-cycles.
class GB {
public:
    GB();

    bool load_rom(const std::string& path);
    bool load_bootrom(const std::string& path);  // optional 256-byte DMG boot ROM
    void reset();                                // post-boot state (or boot ROM start)

    Cartridge cart;
    Timer timer{*this};
    Serial serial{*this};
    Joypad joypad{*this};
    PPU ppu{*this};
    APU apu;
    CPU cpu{*this};

    u8 wram[0x2000] = {};
    u8 hram[0x7F] = {};
    u8 if_reg = 0xE1;
    u8 ie_reg = 0x00;

    u64 cycles = 0;  // total T-cycles elapsed

    void request_interrupt(u8 bit) { if_reg |= bit; }

    // --- CPU-facing, time-advancing accessors ---
    u8 cycle_read(u16 addr);
    void cycle_write(u16 addr, u8 v);
    void cycle_internal();
    void tick4() { tick_n(4); }
    void tick_n(int n);

    // --- raw bus (CPU view: honors PPU locks and DMA conflicts) ---
    u8 bus_read(u16 addr);
    void bus_write(u16 addr, u8 v);
    u8 debug_read(u16 addr);  // side-effect-free, ignores locks (harness/debugger)

    void step() { cpu.step(); }
    void run_frame();  // until next vblank entry

private:
    // OAM DMA
    u8 dma_reg_ = 0xFF;      // last value written to FF46 (readable)
    u16 dma_src_ = 0xFF00;   // source base of the *running* transfer
    bool dma_active_ = false;
    int dma_index_ = 0;      // byte 0..159
    int dma_sub_ = 0;        // T-cycle within the current byte
    u8 dma_value_ = 0xFF;    // byte currently on the bus
    int dma_start_delay_ = 0;

    bool bootrom_enabled_ = false;
    std::vector<u8> bootrom_;

    u8 io_read(u16 addr);
    void io_write(u16 addr, u8 v);
    void dma_tick();         // one T-cycle
    u8 dma_read(u16 addr);
    static bool external_bus(u16 addr) {
        return addr < 0x8000 || (addr >= 0xA000 && addr < 0xFE00);
    }
};
