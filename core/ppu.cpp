#include "ppu.h"
#include "gb.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>

// ---------------------------------------------------------------------------
// Per-dot machine
// ---------------------------------------------------------------------------

void PPU::tick() {
    if (!lcd_enabled()) return;

    // LYC comparison bookkeeping: the compare value follows LY 4 dots late,
    // with the line-153 sequence (153 briefly, then "no match", then 0).
    // During vblank the OAM STAT condition pulses at dots 4-7 of each line.
    if (dot_ == 4) {
        compare_ly_ = ly_;
        mode2_early_ = (ly_ >= 145);   // line 144's pulse sits at dots 0-3
    } else if (dot_ == 8) {
        if (ly_ >= 144) mode2_early_ = false;
        if (ly_ == 153) compare_ly_ = -1;
    } else if (dot_ == 12 && ly_ == 153) {
        compare_ly_ = 0;
    } else if (dot_ == 451 && ly_ != 153) {
        // Comparison drops together with the early LY flip; processed one dot
        // early so it is CPU-visible from T=452 within the line.
        compare_ly_ = -1;
    }

    if (ly_ < 144) {
        if (dot_ == 0) start_scanline();
        if (dot_ <= 79) {
            if (!first_line_) oam_scan_dot();
            if (dot_ == 79) start_mode3();
        } else if (mode_ == 3) {
            mode3_dot();
        }
    }

    // Before visible lines 1..143 the OAM STAT condition rises early,
    // near the end of the previous line.
    if (dot_ == early_dot_ && ly_ <= 142) mode2_early_ = true;

    dot_++;
    if (dot_ == 456) {
        dot_ = 0;
        mode0_early_ = false;
        first_line_ = false;
        if (win_rendered_line_) wly_++;
        win_rendered_line_ = false;
        win_active_line_ = false;
        ly_++;
        if (ly_ == 144) {
            set_mode(1);
            gb_.request_interrupt(INT_VBLANK);
            frame_count++;
            mode2_early_ = true;  // vblank-entry OAM pulse (dots 0-3)
        } else if (ly_ == 154) {
            ly_ = 0;
            wly_ = 0;
            win_triggered_frame_ = false;
        }
        if (ly_ < 144) set_mode(2);  // mode 2 becomes visible at the wrap
        // The LYC comparison picks up the new line at the wrap; line 153
        // keeps its own delayed sequence (handled at dots 4/8/12).
        if (ly_ != 153) compare_ly_ = ly_;
    }

    coincidence_bit_ = (compare_ly_ == lyc_);
    update_stat_irq();
}

void PPU::start_scanline() {
    // Mode 2 itself is set at the previous line's wrap; after LCD enable,
    // line 0 stays in mode 0 and goes straight to mode 3 (first_line_).
    sprite_count_ = 0;
    // Window Y condition latches for the rest of the frame (checked per line)
    if (ly_ == wy_) win_triggered_frame_ = true;
}

u8 PPU::ly_read() const {
    if (ly_ == 153 && dot_ >= 4) return 0;
    // LY flips to the next line slightly before the line boundary.
    if (dot_ >= 452) return (u8)(ly_ + 1 == 154 ? 0 : ly_ + 1);
    return ly_;
}

// Mode as observed through STAT (reads and interrupt conditions). The mode-3
// flag can lag the actual pipeline start by a few dots.
int PPU::vis_mode() const {
    if (mode_ == 3 && dot_ < 79 + m3_vis_delay_) return 2;
    return mode_;
}

void PPU::oam_scan_dot() {
    if (dot_ & 1) return;               // one OAM entry evaluated per 2 dots
    int idx = dot_ >> 1;                // 0..39
    if (sprite_count_ >= 10) return;
    const u8* e = &oam_[idx * 4];
    int height = (lcdc_ & 0x04) ? 16 : 8;
    int row = ly_ + 16 - e[0];
    if (row >= 0 && row < height)
        line_sprites_[sprite_count_++] = {e[0], e[1], e[2], e[3], (u8)idx};
}

void PPU::start_mode3() {
    set_mode(3);
    // DMG priority: lower X first; ties keep OAM order (stable sort)
    std::stable_sort(line_sprites_, line_sprites_ + sprite_count_,
                     [](const Sprite& a, const Sprite& b) { return a.x < b.x; });
    std::memset(sprite_used_, 0, sizeof(sprite_used_));
    bg_fifo_len_ = 0;
    bg_fifo_pos_ = 0;
    for (auto& p : obj_fifo_) p = {0, 0, 0, false};
    fetch_step_ = FetchStep::GetTile;
    fetch_dot_ = 0;
    fetch_x_ = 0;
    first_fetch_done_ = false;
    lx_ = 0;
    discard_ = scx_ & 7;
    obj_fetch_active_ = false;
    mode0_early_ = false;
}

int PPU::pending_sprite() const {
    if (!(lcdc_ & 0x02)) return -1;
    for (int i = 0; i < sprite_count_; i++)
        if (!sprite_used_[i] && line_sprites_[i].x <= lx_ + 8) return i;
    return -1;
}

void PPU::mode3_dot() {
    // Window activation: once per line, immediate fetcher switch
    if (!win_active_line_ && (lcdc_ & 0x20) && win_triggered_frame_ &&
        lx_ >= (int)wx_ - 7) {
        win_active_line_ = true;
        win_rendered_line_ = true;
        bg_fifo_len_ = 0;
        bg_fifo_pos_ = 0;
        fetch_step_ = FetchStep::GetTile;
        fetch_dot_ = 0;
        fetch_x_ = 0;
        discard_ = 0;
    }

    if (obj_fetch_active_) {
        obj_fetch_dot_step();
        return;
    }

    if (discard_ == 0 && pending_sprite() >= 0) {
        // Pixel shifting halts; the BG fetcher first finishes its current
        // fetch and then holds the tile (no push) while consecutive sprite
        // fetches run back-to-back, 6 dots each.
        if (fetch_step_ != FetchStep::Push) {
            bg_fetcher_dot();
            return;
        }
        obj_fetch_active_ = true;
        obj_fetch_index_ = pending_sprite();
        sprite_used_[obj_fetch_index_] = true;
        obj_fetch_dot_ = 0;
        obj_fetch_dot_step();
        return;
    }

    // Pop before stepping the fetcher: a pixel pushed on dot N is first
    // emitted on dot N+1 (first pixel of the line lands on dot 92).
    pop_pixel();
    bg_fetcher_dot();
}

u16 PPU::bg_tile_data_addr(u8 tile_no, int row) const {
    if (lcdc_ & 0x10)
        return tile_no * 16 + row * 2;                       // 8000 unsigned
    return 0x1000 + (s8)tile_no * 16 + row * 2;              // 8800 signed
}

void PPU::bg_fetcher_dot() {
    switch (fetch_step_) {
    case FetchStep::GetTile:
        if (++fetch_dot_ == 2) {
            if (win_active_line_) {
                u16 map = (lcdc_ & 0x40) ? 0x1C00 : 0x1800;
                fetch_tile_no_ = vram_[map + ((wly_ >> 3) & 31) * 32 + (fetch_x_ & 31)];
            } else {
                u16 map = (lcdc_ & 0x08) ? 0x1C00 : 0x1800;
                int tx = ((scx_ >> 3) + fetch_x_) & 31;
                int ty = (((ly_ + scy_) & 0xFF) >> 3);
                fetch_tile_no_ = vram_[map + ty * 32 + tx];
            }
            fetch_step_ = FetchStep::GetLow;
            fetch_dot_ = 0;
        }
        break;
    case FetchStep::GetLow:
        if (++fetch_dot_ == 2) {
            int row = win_active_line_ ? (wly_ & 7) : ((ly_ + scy_) & 7);
            fetch_low_ = vram_[bg_tile_data_addr(fetch_tile_no_, row)];
            fetch_step_ = FetchStep::GetHigh;
            fetch_dot_ = 0;
        }
        break;
    case FetchStep::GetHigh:
        if (++fetch_dot_ == 2) {
            int row = win_active_line_ ? (wly_ & 7) : ((ly_ + scy_) & 7);
            fetch_high_ = vram_[bg_tile_data_addr(fetch_tile_no_, row) + 1];
            fetch_dot_ = 0;
            if (!first_fetch_done_) {
                // The first tile fetch of the line is thrown away and
                // restarted: the canonical 6-dot mode-3 startup delay.
                first_fetch_done_ = true;
                fetch_step_ = FetchStep::GetTile;
            } else {
                fetch_step_ = FetchStep::Push;
                try_push_bg();
            }
        }
        break;
    case FetchStep::Push:
        try_push_bg();
        break;
    }
}

void PPU::try_push_bg() {
    if (fetch_step_ != FetchStep::Push || bg_fifo_len_ != 0) return;
    if (pending_sprite() >= 0) return;  // hold the tile while sprites fetch
    for (int i = 0; i < 8; i++) {
        int bit = 7 - i;
        bg_fifo_[i].color =
            (u8)(((fetch_low_ >> bit) & 1) | (((fetch_high_ >> bit) & 1) << 1));
    }
    bg_fifo_len_ = 8;
    bg_fifo_pos_ = 0;
    fetch_x_++;
    fetch_step_ = FetchStep::GetTile;
    fetch_dot_ = 0;
}

void PPU::pop_pixel() {
    if (bg_fifo_len_ == 0) return;

    u8 bg_color = bg_fifo_[bg_fifo_pos_].color;
    bg_fifo_pos_ = (bg_fifo_pos_ + 1) & 7;
    bg_fifo_len_--;

    if (discard_ > 0) {  // SCX fine scroll: dropped before reaching the LCD
        discard_--;
        return;
    }

    ObjPixel sp = obj_fifo_[0];
    std::memmove(&obj_fifo_[0], &obj_fifo_[1], sizeof(ObjPixel) * 7);
    obj_fifo_[7] = {0, 0, 0, false};

    if (!(lcdc_ & 0x01)) bg_color = 0;  // BG disabled: blank (white via BGP)

    u8 shade;
    if (sp.occupied && sp.color != 0 && (lcdc_ & 0x02) &&
        !(sp.bg_priority && bg_color != 0)) {
        u8 pal = sp.palette ? obp1_ : obp0_;
        shade = (pal >> (sp.color * 2)) & 3;
    } else {
        shade = (bgp_ >> (bg_color * 2)) & 3;
    }
    framebuffer[ly_ * W + lx_] = shade;

    lx_++;
    // The HBlank STAT interrupt condition rises one M-cycle before the
    // readable mode-0 transition.
    if (lx_ == W - 4) mode0_early_ = true;
    if (lx_ == W) set_mode(0);  // mode 3 ends when pixel 159 is emitted
}

void PPU::obj_fetch_dot_step() {
    if (++obj_fetch_dot_ < 6) return;

    const Sprite& s = line_sprites_[obj_fetch_index_];
    int height = (lcdc_ & 0x04) ? 16 : 8;
    int row = ly_ + 16 - s.y;
    if (s.flags & 0x40) row = height - 1 - row;  // Y flip
    u8 tile = s.tile;
    if (height == 16) tile = (tile & 0xFE) | (row >= 8 ? 1 : 0);
    u16 addr = tile * 16 + (row & 7) * 2;        // sprites always use 8000 area
    push_sprite_pixels(s, vram_[addr], vram_[addr + 1]);

    obj_fetch_active_ = false;
    obj_fetch_dot_ = 0;
}

void PPU::push_sprite_pixels(const Sprite& s, u8 low, u8 high) {
    int start = (s.x < 8) ? (8 - s.x) : 0;  // pixels hanging off screen left
    for (int i = start; i < 8; i++) {
        int slot = i - start;
        int bit = (s.flags & 0x20) ? i : (7 - i);  // X flip
        u8 color = (u8)(((low >> bit) & 1) | (((high >> bit) & 1) << 1));
        ObjPixel& p = obj_fifo_[slot];
        // Earlier (lower-X / lower-OAM) sprites win unless transparent there
        if (!p.occupied || (p.color == 0 && color != 0))
            p = {color, (u8)((s.flags >> 4) & 1), (u8)((s.flags >> 7) & 1), true};
    }
}

// ---------------------------------------------------------------------------
// STAT / mode plumbing
// ---------------------------------------------------------------------------

void PPU::set_mode(int m) {
    mode_ = m;
}

bool PPU::lyc_equal() const { return coincidence_bit_; }

void PPU::update_stat_irq() {
    bool line = false;
    if ((stat_ & 0x40) && coincidence_bit_) line = true;
    if (lcd_enabled()) {
        int m = vis_mode();
        if ((stat_ & 0x08) && (m == 0 || mode0_early_)) line = true;
        if ((stat_ & 0x10) && m == 1) line = true;
        if ((stat_ & 0x20) && (m == 2 || mode2_early_)) line = true;
    }
    if (line && !stat_irq_line_) gb_.request_interrupt(INT_STAT);
    stat_irq_line_ = line;
}

// ---------------------------------------------------------------------------
// Bus interface
// ---------------------------------------------------------------------------

u8 PPU::cpu_read_vram(u16 addr) const {
    if (vram_locked()) return 0xFF;
    return vram_[addr & 0x1FFF];
}

void PPU::cpu_write_vram(u16 addr, u8 v) {
    // Unlike reads (which lock a few dots early), VRAM writes are only
    // blocked during mode 3 itself (mooneye lcdon_write_timing).
    if (lcd_enabled() && mode_ == 3) return;
    vram_[addr & 0x1FFF] = v;
}

bool PPU::vram_locked() const {
    if (!lcd_enabled()) return false;
    if (mode_ == 3) return true;
    // VRAM locks a few dots before mode 3 begins, near the end of OAM scan.
    return mode_ == 2 && dot_ >= 76;
}

u8 PPU::cpu_read_oam(u16 addr) const {
    if (oam_locked()) return 0xFF;
    return oam_[addr - 0xFE00];
}

void PPU::cpu_write_oam(u16 addr, u8 v) {
    // Write blocking differs from read locking (mooneye lcdon_write_timing):
    // blocked during mode 3 and most of mode 2, but writes land during the
    // last dots of mode 2 (>= 76) and during the pre-line window.
    if (lcd_enabled() && (mode_ == 3 || (mode_ == 2 && dot_ < 76))) return;
    oam_[addr - 0xFE00] = v;
}

bool PPU::oam_locked() const {
    if (!lcd_enabled()) return false;
    if (mode_ == 2 || mode_ == 3) return true;
    // OAM locks a few dots before a visible line begins, together with the
    // early OAM STAT condition.
    int next = (ly_ + 1 == 154) ? 0 : ly_ + 1;
    return dot_ >= 452 && next < 144;
}

u8 PPU::read_reg(u16 addr) const {
    switch (addr) {
    case 0xFF40: return lcdc_;
    case 0xFF41: {
        u8 v = (u8)(0x80 | (stat_ & 0x78) | (coincidence_bit_ ? 0x04 : 0));
        if (lcd_enabled()) v |= (u8)vis_mode();
        return v;
    }
    case 0xFF42: return scy_;
    case 0xFF43: return scx_;
    case 0xFF44: return ly_read();
    case 0xFF45: return lyc_;
    case 0xFF47: return bgp_;
    case 0xFF48: return obp0_;
    case 0xFF49: return obp1_;
    case 0xFF4A: return wy_;
    case 0xFF4B: return wx_;
    }
    return 0xFF;
}

void PPU::write_reg(u16 addr, u8 v) {
    switch (addr) {
    case 0xFF40: {
        bool was_on = lcd_enabled();
        lcdc_ = v;
        if (was_on && !lcd_enabled()) {
            // Coincidence bit freezes at its current value; the STAT IRQ line
            // keeps evaluating (LYC condition only) so no spurious edges fire.
            ly_ = 0;
            dot_ = 0;
            mode_ = 0;
            mode2_early_ = false;
            update_stat_irq();
        } else if (!was_on && lcd_enabled()) {
            ly_ = 0;
            dot_ = 0;
            win_triggered_frame_ = false;
            wly_ = 0;
            first_line_ = true;              // line 0: no mode 2, straight to 3
            mode_ = 0;
            compare_ly_ = 0;                 // comparison restarts immediately
            coincidence_bit_ = (compare_ly_ == lyc_);
            sprite_count_ = 0;
            update_stat_irq();
        }
        break;
    }
    case 0xFF41: {
        // DMG STAT write bug: behaves as if 0xFF is written for one cycle
        u8 real = v & 0x78;
        stat_ = 0x78;
        update_stat_irq();
        stat_ = real;
        update_stat_irq();
        break;
    }
    case 0xFF42: scy_ = v; break;
    case 0xFF43: scx_ = v; break;
    case 0xFF44: break;  // LY read-only
    case 0xFF45:
        lyc_ = v;
        if (lcd_enabled()) {
            coincidence_bit_ = (compare_ly_ == lyc_);
            update_stat_irq();
        }
        break;
    case 0xFF47: bgp_ = v; break;
    case 0xFF48: obp0_ = v; break;
    case 0xFF49: obp1_ = v; break;
    case 0xFF4A: wy_ = v; break;
    case 0xFF4B: wx_ = v; break;
    }
}

void PPU::reset_post_boot() {
    lcdc_ = 0x91;
    stat_ = 0x00;
    scy_ = scx_ = 0;
    ly_ = 0;
    lyc_ = 0;
    bgp_ = 0xFC;
    obp0_ = obp1_ = 0xFF;
    wy_ = wx_ = 0;
    // Approximation of the post-boot PPU phase: start of frame.
    // (Refined against mooneye boot/lcdon tests in stage 4.)
    dot_ = 0;
    mode_ = 2;
    stat_irq_line_ = false;
    frame_count = 0;
    wly_ = 0;
    win_triggered_frame_ = false;
    compare_ly_ = 0;
    coincidence_bit_ = true;
    mode2_early_ = false;
    first_line_ = false;
    // Timing-tuning knobs, overridable for calibration runs
    if (const char* s = std::getenv("GB_EARLY_DOT")) early_dot_ = atoi(s);
    if (const char* s = std::getenv("GB_M3VIS")) m3_vis_delay_ = atoi(s);
}
