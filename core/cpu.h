#pragma once
#include "types.h"

class GB;

// Sharp SM83. Every memory access and internal cycle advances the machine by
// one M-cycle (4 T-cycles) through GB, so instruction timing emerges from the
// access pattern of each opcode.
class CPU {
public:
    explicit CPU(GB& gb) : gb_(gb) {}

    void step();  // one instruction, halt cycle, or interrupt dispatch

    void reset_post_boot();
    void reset_bootrom();

    u8 a = 0x01, f = 0xB0, b = 0x00, c = 0x13, d = 0x00, e = 0xD8, h = 0x01, l = 0x4D;
    u16 sp = 0xFFFE, pc = 0x0100;
    bool ime = false;
    bool halted = false;
    bool locked = false;      // hit an invalid opcode

    bool ld_b_b_hit = false;  // LD B,B executed (mooneye/acid2 "test done" marker)
    u64 instr_count = 0;

    u16 af() const { return (u16)((a << 8) | f); }
    u16 bc() const { return (u16)((b << 8) | c); }
    u16 de() const { return (u16)((d << 8) | e); }
    u16 hl() const { return (u16)((h << 8) | l); }

private:
    GB& gb_;
    bool ei_pending_ = false;
    bool halt_bug_ = false;

    // cycle-accurate access helpers (each = one M-cycle)
    u8 rd(u16 addr);
    void wr(u16 addr, u8 v);
    void ic();  // internal cycle

    u8 fetch8();
    u16 fetch16();

    void execute(u8 op);
    void execute_cb();
    void dispatch_interrupt();

    void set_bc(u16 v) { b = v >> 8; c = v & 0xFF; }
    void set_de(u16 v) { d = v >> 8; e = v & 0xFF; }
    void set_hl(u16 v) { h = v >> 8; l = v & 0xFF; }

    bool fz() const { return f & 0x80; }
    bool fn() const { return f & 0x40; }
    bool fh() const { return f & 0x20; }
    bool fc() const { return f & 0x10; }
    void set_f(bool z, bool n, bool hc, bool cy) {
        f = (u8)((z << 7) | (n << 6) | (hc << 5) | (cy << 4));
    }

    u8 get_r(int i);          // 0=B..5=L, 6=(HL) [does the memory cycle], 7=A
    void set_r(int i, u8 v);

    // ALU
    void alu_add(u8 v, bool carry);
    void alu_sub(u8 v, bool carry, bool store);
    void alu_and(u8 v);
    void alu_xor(u8 v);
    void alu_or(u8 v);
    u8 alu_inc(u8 v);
    u8 alu_dec(u8 v);
    void add_hl(u16 v);
    u16 add_sp_e();  // shared by ADD SP,e / LD HL,SP+e (reads operand)
    void daa();

    // rotates/shifts (CB + A forms)
    u8 rlc(u8 v); u8 rrc(u8 v); u8 rl(u8 v); u8 rr(u8 v);
    u8 sla(u8 v); u8 sra(u8 v); u8 swap(u8 v); u8 srl(u8 v);

    void push16(u16 v);
    u16 pop16();
    bool cond(int cc) const;  // 0=NZ 1=Z 2=NC 3=C
};
