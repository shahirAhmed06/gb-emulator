#include "cartridge.h"
#include <cstdio>
#include <cstring>
#include <ctime>

bool Cartridge::load(const std::string& rom_path) {
    FILE* f = std::fopen(rom_path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size < 0x150) { std::fclose(f); return false; }
    rom_.resize((size_t)size);
    size_t got = std::fread(rom_.data(), 1, (size_t)size, f);
    std::fclose(f);
    if (got != (size_t)size) return false;

    type_byte_ = rom_[0x147];
    switch (type_byte_) {
        case 0x00: case 0x08: case 0x09:
            mbc_ = MBC::None; battery_ = (type_byte_ == 0x09); break;
        case 0x01: case 0x02: case 0x03:
            mbc_ = MBC::MBC1; battery_ = (type_byte_ == 0x03); break;
        case 0x05: case 0x06:
            mbc_ = MBC::MBC2; battery_ = (type_byte_ == 0x06); break;
        case 0x0F: case 0x10:
            mbc_ = MBC::MBC3; battery_ = true; has_rtc_ = true; break;
        case 0x11: case 0x12: case 0x13:
            mbc_ = MBC::MBC3; battery_ = (type_byte_ == 0x13); break;
        case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E:
            mbc_ = MBC::MBC5; battery_ = (type_byte_ == 0x1B || type_byte_ == 0x1E); break;
        default:
            // Unknown mapper: treat as MBC1-like so at least something runs.
            mbc_ = MBC::MBC1; break;
    }

    u8 rom_size_code = rom_[0x148];
    rom_banks_ = (rom_size_code <= 8) ? (2u << rom_size_code) : 2u;

    static const unsigned ram_bank_table[6] = {0, 0, 1, 4, 16, 8};
    u8 ram_size_code = rom_[0x149];
    ram_banks_ = (ram_size_code < 6) ? ram_bank_table[ram_size_code] : 0;
    // MBC1 carts with type 02/03 but size code 0 still may claim RAM; MBC3+RTC
    // may have no RAM. Allocate what the header says (min 1 bank if type implies RAM).
    if (ram_banks_ == 0 && (type_byte_ == 0x02 || type_byte_ == 0x03))
        ram_banks_ = 1;
    ram_.assign(ram_banks_ * 0x2000u, 0xFF);
    // MBC2 has 512x4 bits of built-in RAM regardless of the header RAM code.
    if (mbc_ == MBC::MBC2) { ram_banks_ = 0; ram_.assign(0x200, 0xFF); }

    title_.assign(16, '\0');
    for (int i = 0; i < 16; i++) {
        char c = (char)rom_[0x134 + i];
        if (!c) break;
        title_[i] = (c >= 32 && c < 127) ? c : '?';
    }
    title_ = title_.c_str();  // trim at NUL
    return true;
}

void Cartridge::RTC::tick_seconds(u64 secs) {
    if (dh & 0x40) return;  // halted
    while (secs--) {
        if (++s == 60) {
            s = 0;
            if (++m == 60) {
                m = 0;
                if (++h == 24) {
                    h = 0;
                    unsigned days = ((dh & 1) << 8) | dl;
                    days++;
                    if (days > 511) { days = 0; dh |= 0x80; }  // day carry
                    dl = days & 0xFF;
                    dh = (dh & 0xFE) | ((days >> 8) & 1);
                }
            }
        }
        // Out-of-range values (settable by games) wrap through 63 like hardware.
        s &= 0x3F; m &= 0x3F; h &= 0x1F;
    }
}

void Cartridge::RTC::latch() {
    latch_s = s; latch_m = m; latch_h = h; latch_dl = dl; latch_dh = dh;
}

void Cartridge::tick(unsigned tcycles) {
    if (!has_rtc_) return;
    rtc_.sub_cycles += tcycles;
    const u64 CPS = 4194304;
    if (rtc_.sub_cycles >= CPS) {
        u64 secs = rtc_.sub_cycles / CPS;
        rtc_.sub_cycles %= CPS;
        rtc_.tick_seconds(secs);
    }
}

unsigned Cartridge::rom_offset_low() const {
    if (mbc_ == MBC::MBC1 && mbc1_mode_)
        return ((ram_bank_ << 5) % rom_banks_) * 0x4000u;
    return 0;
}

unsigned Cartridge::rom_offset_high() const {
    unsigned bank = rom_bank_;
    if (mbc_ == MBC::MBC1) bank = (rom_bank_ | (ram_bank_ << 5));
    if (mbc_ == MBC::None) bank = 1;
    bank %= rom_banks_;
    return bank * 0x4000u;
}

unsigned Cartridge::ram_offset() const {
    unsigned bank = 0;
    if (mbc_ == MBC::MBC1) bank = mbc1_mode_ ? ram_bank_ : 0;
    else if (mbc_ == MBC::MBC3) bank = ram_bank_;
    else if (mbc_ == MBC::MBC5) bank = ram_bank_;
    if (ram_banks_) bank %= ram_banks_;
    return bank * 0x2000u;
}

u8 Cartridge::read_rom(u16 addr) const {
    if (rom_.empty()) return 0xFF;
    size_t off = (addr < 0x4000) ? rom_offset_low() + addr
                                 : rom_offset_high() + (addr - 0x4000u);
    return off < rom_.size() ? rom_[off] : 0xFF;
}

void Cartridge::write_rom(u16 addr, u8 v) {
    switch (mbc_) {
    case MBC::None:
        break;
    case MBC::MBC1:
        if (addr < 0x2000) ram_enable_ = (v & 0x0F) == 0x0A;
        else if (addr < 0x4000) { rom_bank_ = v & 0x1F; if (rom_bank_ == 0) rom_bank_ = 1; }
        else if (addr < 0x6000) ram_bank_ = v & 0x03;
        else mbc1_mode_ = v & 1;
        break;
    case MBC::MBC2:
        // One register area; address bit 8 selects ROMB (set) vs RAMG (clear).
        if (addr < 0x4000) {
            if (addr & 0x100) { rom_bank_ = v & 0x0F; if (rom_bank_ == 0) rom_bank_ = 1; }
            else ram_enable_ = (v & 0x0F) == 0x0A;
        }
        break;
    case MBC::MBC3:
        if (addr < 0x2000) ram_enable_ = (v & 0x0F) == 0x0A;
        else if (addr < 0x4000) { rom_bank_ = v & 0x7F; if (rom_bank_ == 0) rom_bank_ = 1; }
        else if (addr < 0x6000) {
            if (v >= 0x08 && v <= 0x0C) rtc_sel_ = v;
            else { rtc_sel_ = 0xFF; ram_bank_ = v & 0x03; }
        } else {
            if (rtc_latch_prev_ == 0x00 && v == 0x01) rtc_.latch();
            rtc_latch_prev_ = v;
        }
        break;
    case MBC::MBC5:
        if (addr < 0x2000) ram_enable_ = (v & 0x0F) == 0x0A;
        else if (addr < 0x3000) rom_bank_ = (rom_bank_ & 0x100) | v;
        else if (addr < 0x4000) rom_bank_ = (rom_bank_ & 0x0FF) | ((v & 1) << 8);
        else if (addr < 0x6000) ram_bank_ = v & 0x0F;
        break;
    }
}

u8 Cartridge::read_ram(u16 addr) const {
    if (!ram_enable_) return 0xFF;
    if (mbc_ == MBC::MBC3 && rtc_sel_ != 0xFF) {
        switch (rtc_sel_) {
            case 0x08: return rtc_.latch_s;
            case 0x09: return rtc_.latch_m;
            case 0x0A: return rtc_.latch_h;
            case 0x0B: return rtc_.latch_dl;
            case 0x0C: return rtc_.latch_dh;
        }
    }
    if (ram_.empty()) return 0xFF;
    if (mbc_ == MBC::MBC2)  // 512 half-bytes echoed across A000-BFFF; high nibble open
        return ram_[addr & 0x1FF] | 0xF0;
    size_t off = ram_offset() + (addr & 0x1FFF);
    return off < ram_.size() ? ram_[off] : 0xFF;
}

void Cartridge::write_ram(u16 addr, u8 v) {
    if (!ram_enable_) return;
    if (mbc_ == MBC::MBC3 && rtc_sel_ != 0xFF) {
        switch (rtc_sel_) {
            case 0x08: rtc_.s = v & 0x3F; rtc_.sub_cycles = 0; return;
            case 0x09: rtc_.m = v & 0x3F; return;
            case 0x0A: rtc_.h = v & 0x1F; return;
            case 0x0B: rtc_.dl = v; return;
            case 0x0C: rtc_.dh = v & 0xC1; return;
        }
    }
    if (ram_.empty()) return;
    if (mbc_ == MBC::MBC2) { ram_[addr & 0x1FF] = v & 0x0F; return; }
    size_t off = ram_offset() + (addr & 0x1FFF);
    if (off < ram_.size()) ram_[off] = v;
}

// .sav layout: raw RAM, then (if RTC) the common 48-byte RTC footer:
// 5 live regs + 5 latched regs as little-endian u32 each, then u64 unix time.
void Cartridge::load_save(const std::string& sav_path) {
    if (!battery_) return;
    FILE* f = std::fopen(sav_path.c_str(), "rb");
    if (!f) return;
    if (!ram_.empty())
        (void)!std::fread(ram_.data(), 1, ram_.size(), f);
    if (has_rtc_) {
        u32 regs[10]; u64 saved_time = 0;
        if (std::fread(regs, 4, 10, f) == 10 && std::fread(&saved_time, 8, 1, f) == 1) {
            rtc_.s = regs[0] & 0xFF; rtc_.m = regs[1] & 0xFF; rtc_.h = regs[2] & 0xFF;
            rtc_.dl = regs[3] & 0xFF; rtc_.dh = regs[4] & 0xFF;
            rtc_.latch_s = regs[5] & 0xFF; rtc_.latch_m = regs[6] & 0xFF;
            rtc_.latch_h = regs[7] & 0xFF; rtc_.latch_dl = regs[8] & 0xFF;
            rtc_.latch_dh = regs[9] & 0xFF;
            u64 now = (u64)std::time(nullptr);
            if (now > saved_time) rtc_.tick_seconds(now - saved_time);
        }
    }
    std::fclose(f);
}

void Cartridge::save_battery(const std::string& sav_path) const {
    if (!battery_) return;
    FILE* f = std::fopen(sav_path.c_str(), "wb");
    if (!f) return;
    if (!ram_.empty())
        std::fwrite(ram_.data(), 1, ram_.size(), f);
    if (has_rtc_) {
        u32 regs[10] = {rtc_.s, rtc_.m, rtc_.h, rtc_.dl, rtc_.dh,
                        rtc_.latch_s, rtc_.latch_m, rtc_.latch_h, rtc_.latch_dl, rtc_.latch_dh};
        u64 now = (u64)std::time(nullptr);
        std::fwrite(regs, 4, 10, f);
        std::fwrite(&now, 8, 1, f);
    }
    std::fclose(f);
}
