#include "cpu.h"
#include "gb.h"

// ---------------------------------------------------------------------------
// Cycle plumbing
// ---------------------------------------------------------------------------

u8 CPU::rd(u16 addr) { return gb_.cycle_read(addr); }
void CPU::wr(u16 addr, u8 v) { gb_.cycle_write(addr, v); }
void CPU::ic() { gb_.cycle_internal(); }

u8 CPU::fetch8() {
    u8 v = rd(pc);
    if (halt_bug_) halt_bug_ = false;  // HALT bug: PC fails to advance once
    else pc++;
    return v;
}

u16 CPU::fetch16() {
    u8 lo = fetch8();
    u8 hi = fetch8();
    return (u16)((hi << 8) | lo);
}

void CPU::push16(u16 v) {
    ic();
    wr(--sp, (u8)(v >> 8));
    wr(--sp, (u8)(v & 0xFF));
}

u16 CPU::pop16() {
    u8 lo = rd(sp++);
    u8 hi = rd(sp++);
    return (u16)((hi << 8) | lo);
}

bool CPU::cond(int cc) const {
    switch (cc & 3) {
        case 0: return !fz();
        case 1: return fz();
        case 2: return !fc();
        default: return fc();
    }
}

// ---------------------------------------------------------------------------
// Step / interrupts
// ---------------------------------------------------------------------------

void CPU::step() {
    if (locked) { ic(); return; }  // invalid opcode: bus frozen

    u8 pending = (u8)(gb_.if_reg & gb_.ie_reg & 0x1F);

    if (halted) {
        if (!pending) { ic(); return; }
        halted = false;
    }

    if (ime && pending) {
        dispatch_interrupt();
        return;
    }

    if (ei_pending_) {  // EI takes effect after the following instruction
        ei_pending_ = false;
        ime = true;
    }

    u8 op = fetch8();
    instr_count++;
    execute(op);
}

void CPU::dispatch_interrupt() {
    ime = false;
    ic();
    ic();
    wr(--sp, (u8)(pc >> 8));
    // The interrupt is chosen *after* the high push: writing IE there can
    // cancel dispatch, sending PC to 0x0000 (mooneye ie_push behavior).
    u8 pending = (u8)(gb_.if_reg & gb_.ie_reg & 0x1F);
    u16 vec = 0x0000;
    for (int i = 0; i < 5; i++) {
        if (pending & (1 << i)) {
            gb_.if_reg &= (u8)~(1 << i);
            vec = (u16)(0x40 + i * 8);
            break;
        }
    }
    wr(--sp, (u8)(pc & 0xFF));
    ic();
    pc = vec;
}

// ---------------------------------------------------------------------------
// Operand plumbing: index 6 is (HL) and performs the memory cycle
// ---------------------------------------------------------------------------

u8 CPU::get_r(int i) {
    switch (i) {
        case 0: return b;
        case 1: return c;
        case 2: return d;
        case 3: return e;
        case 4: return h;
        case 5: return l;
        case 6: return rd(hl());
        default: return a;
    }
}

void CPU::set_r(int i, u8 v) {
    switch (i) {
        case 0: b = v; break;
        case 1: c = v; break;
        case 2: d = v; break;
        case 3: e = v; break;
        case 4: h = v; break;
        case 5: l = v; break;
        case 6: wr(hl(), v); break;
        default: a = v; break;
    }
}

// ---------------------------------------------------------------------------
// ALU
// ---------------------------------------------------------------------------

void CPU::alu_add(u8 v, bool carry) {
    int cy = (carry && fc()) ? 1 : 0;
    int res = a + v + cy;
    set_f((res & 0xFF) == 0, false, ((a & 0xF) + (v & 0xF) + cy) > 0xF, res > 0xFF);
    a = (u8)res;
}

void CPU::alu_sub(u8 v, bool carry, bool store) {
    int cy = (carry && fc()) ? 1 : 0;
    int res = a - v - cy;
    set_f((res & 0xFF) == 0, true, ((a & 0xF) - (v & 0xF) - cy) < 0, res < 0);
    if (store) a = (u8)res;
}

void CPU::alu_and(u8 v) { a &= v; set_f(a == 0, false, true, false); }
void CPU::alu_xor(u8 v) { a ^= v; set_f(a == 0, false, false, false); }
void CPU::alu_or(u8 v)  { a |= v; set_f(a == 0, false, false, false); }

u8 CPU::alu_inc(u8 v) {
    u8 res = (u8)(v + 1);
    f = (u8)((f & 0x10) | (res == 0 ? 0x80 : 0) | ((v & 0xF) == 0xF ? 0x20 : 0));
    return res;
}

u8 CPU::alu_dec(u8 v) {
    u8 res = (u8)(v - 1);
    f = (u8)((f & 0x10) | 0x40 | (res == 0 ? 0x80 : 0) | ((v & 0xF) == 0 ? 0x20 : 0));
    return res;
}

void CPU::add_hl(u16 v) {
    u16 old = hl();
    u32 res = (u32)old + v;
    f = (u8)((f & 0x80) | (((old & 0xFFF) + (v & 0xFFF)) > 0xFFF ? 0x20 : 0) |
             (res > 0xFFFF ? 0x10 : 0));
    set_hl((u16)res);
    ic();
}

u16 CPU::add_sp_e() {
    s8 ofs = (s8)fetch8();
    u16 res = (u16)(sp + ofs);
    u8 lo = (u8)(sp & 0xFF);
    set_f(false, false, ((lo & 0xF) + (ofs & 0xF)) > 0xF,
          (lo + (u8)ofs) > 0xFF);
    return res;
}

void CPU::daa() {
    int adj = 0;
    bool carry = fc();
    if (!fn()) {
        if (fh() || (a & 0xF) > 0x9) adj |= 0x06;
        if (carry || a > 0x99) { adj |= 0x60; carry = true; }
        a = (u8)(a + adj);
    } else {
        if (fh()) adj |= 0x06;
        if (carry) adj |= 0x60;
        a = (u8)(a - adj);
    }
    f = (u8)((f & 0x40) | (a == 0 ? 0x80 : 0) | (carry ? 0x10 : 0));
}

// ---------------------------------------------------------------------------
// Rotates / shifts
// ---------------------------------------------------------------------------

u8 CPU::rlc(u8 v) { u8 r = (u8)((v << 1) | (v >> 7)); set_f(r == 0, false, false, v & 0x80); return r; }
u8 CPU::rrc(u8 v) { u8 r = (u8)((v >> 1) | (v << 7)); set_f(r == 0, false, false, v & 1); return r; }
u8 CPU::rl(u8 v)  { u8 r = (u8)((v << 1) | (fc() ? 1 : 0)); set_f(r == 0, false, false, v & 0x80); return r; }
u8 CPU::rr(u8 v)  { u8 r = (u8)((v >> 1) | (fc() ? 0x80 : 0)); set_f(r == 0, false, false, v & 1); return r; }
u8 CPU::sla(u8 v) { u8 r = (u8)(v << 1); set_f(r == 0, false, false, v & 0x80); return r; }
u8 CPU::sra(u8 v) { u8 r = (u8)((v >> 1) | (v & 0x80)); set_f(r == 0, false, false, v & 1); return r; }
u8 CPU::swap(u8 v){ u8 r = (u8)((v << 4) | (v >> 4)); set_f(r == 0, false, false, false); return r; }
u8 CPU::srl(u8 v) { u8 r = (u8)(v >> 1); set_f(r == 0, false, false, v & 1); return r; }

// ---------------------------------------------------------------------------
// Decode / execute
// ---------------------------------------------------------------------------

void CPU::execute_cb() {
    u8 op = fetch8();
    int r = op & 7;
    int n = (op >> 3) & 7;
    switch (op >> 6) {
    case 0: {  // rotate/shift group
        u8 v = get_r(r);
        u8 res;
        switch (n) {
            case 0: res = rlc(v); break;
            case 1: res = rrc(v); break;
            case 2: res = rl(v); break;
            case 3: res = rr(v); break;
            case 4: res = sla(v); break;
            case 5: res = sra(v); break;
            case 6: res = swap(v); break;
            default: res = srl(v); break;
        }
        set_r(r, res);
        break;
    }
    case 1: {  // BIT n,r
        u8 v = get_r(r);
        f = (u8)((f & 0x10) | 0x20 | (((v >> n) & 1) ? 0 : 0x80));
        break;
    }
    case 2: set_r(r, (u8)(get_r(r) & ~(1 << n))); break;  // RES
    default: set_r(r, (u8)(get_r(r) | (1 << n))); break;  // SET
    }
}

void CPU::execute(u8 op) {
    // LD r,r' block (0x40-0x7F), except 0x76 = HALT
    if (op >= 0x40 && op < 0x80) {
        if (op == 0x76) {  // HALT
            u8 pending = (u8)(gb_.if_reg & gb_.ie_reg & 0x1F);
            if (!ime && pending) halt_bug_ = true;  // HALT bug: not halted
            else halted = true;
            return;
        }
        if (op == 0x40) ld_b_b_hit = true;  // LD B,B: test-ROM breakpoint
        set_r((op >> 3) & 7, get_r(op & 7));
        return;
    }

    // ALU A,r block (0x80-0xBF)
    if (op >= 0x80 && op < 0xC0) {
        u8 v = get_r(op & 7);
        switch ((op >> 3) & 7) {
            case 0: alu_add(v, false); break;
            case 1: alu_add(v, true); break;
            case 2: alu_sub(v, false, true); break;
            case 3: alu_sub(v, true, true); break;
            case 4: alu_and(v); break;
            case 5: alu_xor(v); break;
            case 6: alu_or(v); break;
            case 7: alu_sub(v, false, false); break;  // CP
        }
        return;
    }

    switch (op) {
    case 0x00: break;  // NOP
    case 0x01: set_bc(fetch16()); break;
    case 0x11: set_de(fetch16()); break;
    case 0x21: set_hl(fetch16()); break;
    case 0x31: sp = fetch16(); break;

    case 0x02: wr(bc(), a); break;
    case 0x12: wr(de(), a); break;
    case 0x0A: a = rd(bc()); break;
    case 0x1A: a = rd(de()); break;
    case 0x22: wr(hl(), a); set_hl((u16)(hl() + 1)); break;
    case 0x32: wr(hl(), a); set_hl((u16)(hl() - 1)); break;
    case 0x2A: a = rd(hl()); set_hl((u16)(hl() + 1)); break;
    case 0x3A: a = rd(hl()); set_hl((u16)(hl() - 1)); break;

    case 0x03: set_bc((u16)(bc() + 1)); ic(); break;
    case 0x13: set_de((u16)(de() + 1)); ic(); break;
    case 0x23: set_hl((u16)(hl() + 1)); ic(); break;
    case 0x33: sp++; ic(); break;
    case 0x0B: set_bc((u16)(bc() - 1)); ic(); break;
    case 0x1B: set_de((u16)(de() - 1)); ic(); break;
    case 0x2B: set_hl((u16)(hl() - 1)); ic(); break;
    case 0x3B: sp--; ic(); break;

    case 0x04: b = alu_inc(b); break;
    case 0x0C: c = alu_inc(c); break;
    case 0x14: d = alu_inc(d); break;
    case 0x1C: e = alu_inc(e); break;
    case 0x24: h = alu_inc(h); break;
    case 0x2C: l = alu_inc(l); break;
    case 0x34: wr(hl(), alu_inc(rd(hl()))); break;
    case 0x3C: a = alu_inc(a); break;

    case 0x05: b = alu_dec(b); break;
    case 0x0D: c = alu_dec(c); break;
    case 0x15: d = alu_dec(d); break;
    case 0x1D: e = alu_dec(e); break;
    case 0x25: h = alu_dec(h); break;
    case 0x2D: l = alu_dec(l); break;
    case 0x35: wr(hl(), alu_dec(rd(hl()))); break;
    case 0x3D: a = alu_dec(a); break;

    case 0x06: b = fetch8(); break;
    case 0x0E: c = fetch8(); break;
    case 0x16: d = fetch8(); break;
    case 0x1E: e = fetch8(); break;
    case 0x26: h = fetch8(); break;
    case 0x2E: l = fetch8(); break;
    case 0x36: wr(hl(), fetch8()); break;
    case 0x3E: a = fetch8(); break;

    case 0x07: a = rlc(a); f = (u8)(f & 0x10); break;   // RLCA: Z=0
    case 0x0F: a = rrc(a); f = (u8)(f & 0x10); break;   // RRCA
    case 0x17: a = rl(a);  f = (u8)(f & 0x10); break;   // RLA
    case 0x1F: a = rr(a);  f = (u8)(f & 0x10); break;   // RRA

    case 0x08: {  // LD (nn),SP
        u16 addr = fetch16();
        wr(addr, (u8)(sp & 0xFF));
        wr((u16)(addr + 1), (u8)(sp >> 8));
        break;
    }

    case 0x09: add_hl(bc()); break;
    case 0x19: add_hl(de()); break;
    case 0x29: add_hl(hl()); break;
    case 0x39: add_hl(sp); break;

    case 0x10:  // STOP: consume operand byte, reset DIV
        fetch8();
        gb_.timer.write(0xFF04, 0);
        break;

    case 0x18: { s8 ofs = (s8)fetch8(); ic(); pc = (u16)(pc + ofs); break; }
    case 0x20: case 0x28: case 0x30: case 0x38: {
        s8 ofs = (s8)fetch8();
        if (cond((op >> 3) & 3)) { ic(); pc = (u16)(pc + ofs); }
        break;
    }

    case 0x27: daa(); break;
    case 0x2F: a = (u8)~a; f |= 0x60; break;                       // CPL
    case 0x37: f = (u8)((f & 0x80) | 0x10); break;                 // SCF
    case 0x3F: f = (u8)((f & 0x90) ^ 0x10); break;                 // CCF

    case 0xC0: case 0xC8: case 0xD0: case 0xD8: {  // RET cc
        ic();
        if (cond((op >> 3) & 3)) { pc = pop16(); ic(); }
        break;
    }
    case 0xC9: pc = pop16(); ic(); break;                          // RET
    case 0xD9: pc = pop16(); ic(); ime = true; break;              // RETI

    case 0xC1: set_bc(pop16()); break;
    case 0xD1: set_de(pop16()); break;
    case 0xE1: set_hl(pop16()); break;
    case 0xF1: { u16 v = pop16(); a = (u8)(v >> 8); f = (u8)(v & 0xF0); break; }

    case 0xC5: push16(bc()); break;
    case 0xD5: push16(de()); break;
    case 0xE5: push16(hl()); break;
    case 0xF5: push16(af()); break;

    case 0xC3: { u16 t = fetch16(); ic(); pc = t; break; }         // JP nn
    case 0xC2: case 0xCA: case 0xD2: case 0xDA: {                  // JP cc,nn
        u16 t = fetch16();
        if (cond((op >> 3) & 3)) { ic(); pc = t; }
        break;
    }
    case 0xE9: pc = hl(); break;                                   // JP HL

    case 0xCD: { u16 t = fetch16(); push16(pc); pc = t; break; }   // CALL
    case 0xC4: case 0xCC: case 0xD4: case 0xDC: {                  // CALL cc,nn
        u16 t = fetch16();
        if (cond((op >> 3) & 3)) { push16(pc); pc = t; }
        break;
    }

    case 0xC7: case 0xCF: case 0xD7: case 0xDF:
    case 0xE7: case 0xEF: case 0xF7: case 0xFF:                    // RST
        push16(pc);
        pc = (u16)(op & 0x38);
        break;

    case 0xC6: alu_add(fetch8(), false); break;
    case 0xCE: alu_add(fetch8(), true); break;
    case 0xD6: alu_sub(fetch8(), false, true); break;
    case 0xDE: alu_sub(fetch8(), true, true); break;
    case 0xE6: alu_and(fetch8()); break;
    case 0xEE: alu_xor(fetch8()); break;
    case 0xF6: alu_or(fetch8()); break;
    case 0xFE: alu_sub(fetch8(), false, false); break;             // CP n

    case 0xCB: execute_cb(); break;

    case 0xE0: wr((u16)(0xFF00 + fetch8()), a); break;             // LDH (n),A
    case 0xF0: a = rd((u16)(0xFF00 + fetch8())); break;            // LDH A,(n)
    case 0xE2: wr((u16)(0xFF00 + c), a); break;                    // LD (C),A
    case 0xF2: a = rd((u16)(0xFF00 + c)); break;                   // LD A,(C)
    case 0xEA: wr(fetch16(), a); break;                            // LD (nn),A
    case 0xFA: a = rd(fetch16()); break;                           // LD A,(nn)

    case 0xE8: sp = add_sp_e(); ic(); ic(); break;                 // ADD SP,e
    case 0xF8: set_hl(add_sp_e()); ic(); break;                    // LD HL,SP+e
    case 0xF9: sp = hl(); ic(); break;                             // LD SP,HL

    case 0xF3: ime = false; ei_pending_ = false; break;            // DI
    case 0xFB: ei_pending_ = true; break;                          // EI

    default:  // D3 DB DD E3 E4 EB EC ED F4 FC FD: CPU locks up
        locked = true;
        break;
    }
}

// ---------------------------------------------------------------------------
// Reset
// ---------------------------------------------------------------------------

void CPU::reset_post_boot() {
    a = 0x01; f = 0xB0; b = 0x00; c = 0x13;
    d = 0x00; e = 0xD8; h = 0x01; l = 0x4D;
    sp = 0xFFFE; pc = 0x0100;
    ime = false; halted = false; locked = false;
    ei_pending_ = false; halt_bug_ = false;
    ld_b_b_hit = false; instr_count = 0;
}

void CPU::reset_bootrom() {
    a = f = b = c = d = e = h = l = 0;
    sp = 0x0000; pc = 0x0000;
    ime = false; halted = false; locked = false;
    ei_pending_ = false; halt_bug_ = false;
    ld_b_b_hit = false; instr_count = 0;
}
