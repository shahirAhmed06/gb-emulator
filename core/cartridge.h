#pragma once
#include "types.h"
#include <string>
#include <vector>

// Cartridge with MBC0 (none), MBC1, MBC2, MBC3 (+RTC), MBC5.
// RTC note: the MBC3 RTC is clocked from emulated cycles while running and the
// wall-clock delta stored in the .sav footer is applied at load time
// (standard 48-byte RTC .sav footer). It does not tick while the emulator is
// closed beyond that load-time catch-up.
class Cartridge {
public:
    bool load(const std::string& rom_path);
    // Battery-backed RAM (+ RTC) persistence
    void load_save(const std::string& sav_path);
    void save_battery(const std::string& sav_path) const;

    u8 read_rom(u16 addr) const;   // 0000-7FFF
    void write_rom(u16 addr, u8 v);
    u8 read_ram(u16 addr) const;   // A000-BFFF
    void write_ram(u16 addr, u8 v);

    void tick(unsigned tcycles);   // advances RTC

    bool has_battery() const { return battery_; }
    const std::string& title() const { return title_; }
    u8 mbc_type_byte() const { return type_byte_; }

private:
    enum class MBC { None, MBC1, MBC2, MBC3, MBC5 };

    struct RTC {
        u8 s = 0, m = 0, h = 0, dl = 0, dh = 0;   // live registers
        u8 latch_s = 0, latch_m = 0, latch_h = 0, latch_dl = 0, latch_dh = 0;
        u64 sub_cycles = 0;   // T-cycles toward the next second
        void tick_seconds(u64 secs);
        void latch();
    };

    std::vector<u8> rom_;
    std::vector<u8> ram_;
    MBC mbc_ = MBC::None;
    u8 type_byte_ = 0;
    bool battery_ = false;
    bool has_rtc_ = false;
    std::string title_;

    unsigned rom_banks_ = 2;    // count of 16KB banks
    unsigned ram_banks_ = 0;    // count of 8KB banks

    // MBC state
    bool ram_enable_ = false;
    unsigned rom_bank_ = 1;     // MBC1: low 5 bits; MBC3: 7 bits; MBC5: 9 bits
    unsigned ram_bank_ = 0;     // MBC1: 2-bit second register; MBC3: RAM bank or RTC reg select
    bool mbc1_mode_ = false;    // false = simple/ROM banking mode
    u8 rtc_sel_ = 0xFF;         // MBC3: 0x08-0x0C selects RTC register, 0xFF = RAM
    u8 rtc_latch_prev_ = 0xFF;
    RTC rtc_;

    unsigned rom_offset_low() const;   // effective bank for 0000-3FFF
    unsigned rom_offset_high() const;  // effective bank for 4000-7FFF
    unsigned ram_offset() const;
};
