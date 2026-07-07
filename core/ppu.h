#pragma once
#include "types.h"

class GB;

// DMG PPU with a real pixel pipeline: BG/window fetcher + sprite fetcher
// feeding 8-pixel FIFOs, SCX fine-scroll discard, window activation and
// sprite fetch penalties. Stepped one dot (T-cycle) at a time.
class PPU {
public:
    static constexpr int W = 160, H = 144;

    explicit PPU(GB& gb) : gb_(gb) {}

    void tick();  // one dot

    // CPU-facing accessors (honor mode-based locking)
    u8 cpu_read_vram(u16 addr) const;
    void cpu_write_vram(u16 addr, u8 v);
    u8 cpu_read_oam(u16 addr) const;
    void cpu_write_oam(u16 addr, u8 v);

    u8 read_reg(u16 addr) const;
    void write_reg(u16 addr, u8 v);

    // Raw access for OAM DMA / debugger
    u8* oam_raw() { return oam_; }
    u8* vram_raw() { return vram_; }

    void reset_post_boot();

    u8 framebuffer[W * H] = {};   // final shade per pixel, 0 (white) .. 3 (black)
    u64 frame_count = 0;          // increments at each vblank entry

    bool lcd_enabled() const { return lcdc_ & 0x80; }
    int mode() const { return mode_; }
    int ly() const { return ly_; }

private:
    GB& gb_;

    u8 vram_[0x2000] = {};
    u8 oam_[0xA0] = {};

    // Registers
    u8 lcdc_ = 0x91;
    u8 stat_ = 0x85;   // only bits 3-6 are storage; bits 0-2 derived
    u8 scy_ = 0, scx_ = 0;
    u8 ly_ = 0, lyc_ = 0;
    u8 bgp_ = 0xFC, obp0_ = 0xFF, obp1_ = 0xFF;
    u8 wy_ = 0, wx_ = 0;

    int mode_ = 2;        // current STAT mode
    int dot_ = 0;         // dot within scanline, 0..455
    bool stat_irq_line_ = false;
    int compare_ly_ = 0;           // LY value the LYC comparison sees; -1 = none
    bool coincidence_bit_ = false; // STAT bit 2; frozen while LCD is off
    bool mode2_early_ = false;     // OAM STAT condition rises before line start
    bool mode0_early_ = false;     // HBlank STAT condition leads readable mode 0
    bool first_line_ = false;      // first line after LCD enable: no mode 2
    int early_dot_ = 448;          // dot (prev line) where OAM condition rises
    int m3_vis_delay_ = 0;         // dots mode 3 stays hidden in STAT reads

    u8 ly_read() const;   // FF44 value (line-153 quirk)
    int vis_mode() const; // mode as seen by STAT reads / IRQ conditions
    bool oam_locked() const;
    bool vram_locked() const;

    // --- OAM scan (mode 2) state ---
    struct Sprite { u8 y, x, tile, flags; u8 oam_index; };
    Sprite line_sprites_[10];
    int sprite_count_ = 0;

    // --- Mode 3 pipeline state ---
    enum class FetchStep { GetTile, GetLow, GetHigh, Push };
    struct BgPixel { u8 color; };
    struct ObjPixel { u8 color; u8 palette; u8 bg_priority; bool occupied; };

    FetchStep fetch_step_ = FetchStep::GetTile;
    int fetch_dot_ = 0;        // sub-dot within the current fetch step
    u8 fetch_tile_no_ = 0;
    u8 fetch_low_ = 0, fetch_high_ = 0;
    int fetch_x_ = 0;          // tile column the fetcher is on (0..31 units)
    bool first_fetch_done_ = false;  // first tile fetch of the line is discarded

    BgPixel bg_fifo_[8];
    int bg_fifo_len_ = 0, bg_fifo_pos_ = 0;
    ObjPixel obj_fifo_[8];

    int lx_ = 0;               // next LCD pixel to emit, 0..159
    int discard_ = 0;          // SCX&7 pixels to drop at line start

    bool win_triggered_frame_ = false;  // LY==WY latched this frame
    bool win_active_line_ = false;      // fetcher currently in window mode
    bool win_rendered_line_ = false;
    int wly_ = 0;                       // window internal line counter

    // sprite fetch in progress
    bool obj_fetch_active_ = false;
    int obj_fetch_dot_ = 0;
    int obj_fetch_index_ = -1;   // index into line_sprites_
    bool sprite_used_[10] = {};

    void start_scanline();
    void start_mode3();
    void oam_scan_dot();
    void mode3_dot();
    void bg_fetcher_dot();
    void try_push_bg();
    void pop_pixel();
    int pending_sprite() const;
    void obj_fetch_dot_step();
    void push_sprite_pixels(const Sprite& s, u8 low, u8 high);
    u16 bg_tile_data_addr(u8 tile_no, int row) const;

    void set_mode(int m);
    void update_stat_irq();
    bool lyc_equal() const;
};
