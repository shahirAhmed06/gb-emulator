#include "gb.h"
#include <cstdio>

GB::GB() = default;

bool GB::load_rom(const std::string& path) {
    return cart.load(path);
}

bool GB::load_bootrom(const std::string& path) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;
    bootrom_.resize(256);
    size_t got = std::fread(bootrom_.data(), 1, 256, fp);
    std::fclose(fp);
    if (got != 256) { bootrom_.clear(); return false; }
    return true;
}

void GB::reset() {
    cycles = 0;
    for (auto& b : wram) b = 0;
    for (auto& b : hram) b = 0;
    dma_reg_ = 0xFF;
    dma_active_ = false;
    dma_start_delay_ = 0;
    ppu.reset_post_boot();
    apu.reset_post_boot();
    serial.reset_post_boot();
    joypad.reset_post_boot();
    timer.reset_post_boot();
    if (!bootrom_.empty()) {
        bootrom_enabled_ = true;
        cpu.reset_bootrom();
        // Hardware reset state rather than post-boot state
        if_reg = 0x00;
        ie_reg = 0x00;
        timer.div_counter = 0;
        ppu.write_reg(0xFF40, 0x00);  // LCD off until the boot ROM enables it
    } else {
        bootrom_enabled_ = false;
        cpu.reset_post_boot();
        if_reg = 0xE1;
        ie_reg = 0x00;
    }
}

// ---------------------------------------------------------------------------
// Time
// ---------------------------------------------------------------------------

void GB::tick_n(int n) {
    for (int i = 0; i < n; i++) {
        timer.tick();
        dma_tick();
        ppu.tick();
        serial.tick();
        apu.tick();
    }
    // +4: same DIV bias compensation as the serial clock
    apu.set_div_bit(((u16)(timer.div_counter + 4) >> 12) & 1);
    cart.tick((unsigned)n);
    cycles += (u64)n;
}

u8 GB::cycle_read(u16 addr) {
    tick4();
    return bus_read(addr);
}

void GB::cycle_write(u16 addr, u8 v) {
    tick4();
    bus_write(addr, v);
}

void GB::cycle_internal() {
    tick4();
}

// ---------------------------------------------------------------------------
// OAM DMA
// ---------------------------------------------------------------------------

u8 GB::dma_read(u16 addr) {
    if (addr >= 0xE000) addr -= 0x2000;  // echo: DMA from E000+ reads WRAM
    if (addr < 0x8000) return cart.read_rom(addr);
    if (addr < 0xA000) return ppu.vram_raw()[addr & 0x1FFF];
    if (addr < 0xC000) return cart.read_ram(addr);
    if (addr < 0xE000) return wram[addr - 0xC000];
    return 0xFF;
}

void GB::dma_tick() {
    if (dma_start_delay_ > 0) {
        if (--dma_start_delay_ == 0) {
            // A restart replaces the old transfer only now; until this point
            // the previous DMA kept running from its own source.
            dma_active_ = true;
            dma_src_ = (u16)(dma_reg_ << 8);
            dma_index_ = 0;
            dma_sub_ = 0;
        }
    }
    if (!dma_active_) return;
    if (dma_sub_ == 0) {
        dma_value_ = dma_read((u16)(dma_src_ | dma_index_));
        ppu.oam_raw()[dma_index_] = dma_value_;
    }
    if (++dma_sub_ == 4) {
        dma_sub_ = 0;
        if (++dma_index_ == 160) dma_active_ = false;
    }
}

// ---------------------------------------------------------------------------
// Bus
// ---------------------------------------------------------------------------

u8 GB::bus_read(u16 addr) {
    if (dma_active_) {
        if (addr >= 0xFE00 && addr < 0xFEA0) return 0xFF;
        // Bus conflict: reading the bus DMA occupies returns the DMA byte
        u16 src = dma_src_;
        bool src_external = external_bus(src < 0xE000 ? src : (u16)(src - 0x2000));
        bool src_video = !src_external && src >= 0x8000 && src < 0xA000;
        if (external_bus(addr) && src_external) return dma_value_;
        if (addr >= 0x8000 && addr < 0xA000 && src_video) return dma_value_;
    }
    if (bootrom_enabled_ && addr < 0x100) return bootrom_[addr];
    if (addr < 0x8000) return cart.read_rom(addr);
    if (addr < 0xA000) return ppu.cpu_read_vram(addr);
    if (addr < 0xC000) return cart.read_ram(addr);
    if (addr < 0xE000) return wram[addr - 0xC000];
    if (addr < 0xFE00) return wram[addr - 0xE000];
    if (addr < 0xFEA0) return ppu.cpu_read_oam(addr);
    if (addr < 0xFF00) return 0x00;  // DMG "unusable" region
    if (addr < 0xFF80) return io_read(addr);
    if (addr < 0xFFFF) return hram[addr - 0xFF80];
    return ie_reg;
}

void GB::bus_write(u16 addr, u8 v) {
    if (dma_active_ && addr >= 0xFE00 && addr < 0xFEA0) return;
    if (bootrom_enabled_ && addr < 0x100) return;
    if (addr < 0x8000) { cart.write_rom(addr, v); return; }
    if (addr < 0xA000) { ppu.cpu_write_vram(addr, v); return; }
    if (addr < 0xC000) { cart.write_ram(addr, v); return; }
    if (addr < 0xE000) { wram[addr - 0xC000] = v; return; }
    if (addr < 0xFE00) { wram[addr - 0xE000] = v; return; }
    if (addr < 0xFEA0) { ppu.cpu_write_oam(addr, v); return; }
    if (addr < 0xFF00) return;
    if (addr < 0xFF80) { io_write(addr, v); return; }
    if (addr < 0xFFFF) { hram[addr - 0xFF80] = v; return; }
    ie_reg = v;
}

u8 GB::debug_read(u16 addr) {
    if (addr >= 0x8000 && addr < 0xA000) return ppu.vram_raw()[addr & 0x1FFF];
    if (addr >= 0xFE00 && addr < 0xFEA0) return ppu.oam_raw()[addr - 0xFE00];
    if (addr >= 0xA000 && addr < 0xC000) return cart.read_ram(addr);
    if (addr >= 0xFF00 && addr < 0xFF80) return io_read(addr);  // side-effect-free
    return bus_read(addr);
}

// ---------------------------------------------------------------------------
// I/O
// ---------------------------------------------------------------------------

u8 GB::io_read(u16 addr) {
    switch (addr) {
    case 0xFF00: return joypad.read();
    case 0xFF01: case 0xFF02: return serial.read(addr);
    case 0xFF04: case 0xFF05: case 0xFF06: case 0xFF07: return timer.read(addr);
    case 0xFF0F: return 0xE0 | (if_reg & 0x1F);
    case 0xFF46: return dma_reg_;
    case 0xFF50: return 0xFF;
    }
    if (addr >= 0xFF10 && addr <= 0xFF3F) return apu.read(addr);
    if (addr >= 0xFF40 && addr <= 0xFF4B) return ppu.read_reg(addr);
    return 0xFF;
}

void GB::io_write(u16 addr, u8 v) {
    switch (addr) {
    case 0xFF00: joypad.write(v); return;
    case 0xFF01: case 0xFF02: serial.write(addr, v); return;
    case 0xFF04: case 0xFF05: case 0xFF06: case 0xFF07: timer.write(addr, v); return;
    case 0xFF0F: if_reg = v & 0x1F; return;
    case 0xFF46:
        dma_reg_ = v;
        // M=0 write, M=1 OAM still accessible, M=2 transfer running
        dma_start_delay_ = 8;
        return;
    case 0xFF50:
        if (v & 1) bootrom_enabled_ = false;
        return;
    }
    if (addr >= 0xFF10 && addr <= 0xFF3F) { apu.write(addr, v); return; }
    if (addr >= 0xFF40 && addr <= 0xFF4B) { ppu.write_reg(addr, v); return; }
}

void GB::run_frame() {
    u64 start = ppu.frame_count;
    // With the LCD off no vblank ever fires; fall back to one frame of cycles.
    u64 budget = cycles + 70224 * 2;
    while (ppu.frame_count == start && cycles < budget) cpu.step();
}
