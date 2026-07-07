#include "disasm.h"
#include "gb.h"
#include <cstdio>

static const char* R8[8] = {"B", "C", "D", "E", "H", "L", "(HL)", "A"};
static const char* R16[4] = {"BC", "DE", "HL", "SP"};
static const char* R16S[4] = {"BC", "DE", "HL", "AF"};
static const char* CC[4] = {"NZ", "Z", "NC", "C"};
static const char* ALU[8] = {"ADD A,", "ADC A,", "SUB ", "SBC A,",
                             "AND ", "XOR ", "OR ", "CP "};
static const char* ROT[8] = {"RLC", "RRC", "RL", "RR", "SLA", "SRA", "SWAP", "SRL"};

int disasm(GB& gb, u16 addr, std::string& out) {
    char buf[40];
    u8 op = gb.debug_read(addr);
    u8 n = gb.debug_read((u16)(addr + 1));
    u16 nn = (u16)(n | (gb.debug_read((u16)(addr + 2)) << 8));
    s8 e = (s8)n;
    int len = 1;

    auto f = [&](const char* fmt, auto... args) { snprintf(buf, sizeof(buf), fmt, args...); };

    if (op == 0xCB) {
        int r = n & 7, b = (n >> 3) & 7;
        switch (n >> 6) {
            case 0: f("%s %s", ROT[b], R8[r]); break;
            case 1: f("BIT %d,%s", b, R8[r]); break;
            case 2: f("RES %d,%s", b, R8[r]); break;
            case 3: f("SET %d,%s", b, R8[r]); break;
        }
        out = buf;
        return 2;
    }
    if (op >= 0x40 && op < 0x80) {
        if (op == 0x76) out = "HALT";
        else { f("LD %s,%s", R8[(op >> 3) & 7], R8[op & 7]); out = buf; }
        return 1;
    }
    if (op >= 0x80 && op < 0xC0) {
        f("%s%s", ALU[(op >> 3) & 7], R8[op & 7]);
        out = buf;
        return 1;
    }

    switch (op) {
    case 0x00: f("NOP"); break;
    case 0x01: case 0x11: case 0x21: case 0x31:
        f("LD %s,$%04X", R16[op >> 4], nn); len = 3; break;
    case 0x02: f("LD (BC),A"); break;
    case 0x12: f("LD (DE),A"); break;
    case 0x0A: f("LD A,(BC)"); break;
    case 0x1A: f("LD A,(DE)"); break;
    case 0x22: f("LD (HL+),A"); break;
    case 0x32: f("LD (HL-),A"); break;
    case 0x2A: f("LD A,(HL+)"); break;
    case 0x3A: f("LD A,(HL-)"); break;
    case 0x03: case 0x13: case 0x23: case 0x33: f("INC %s", R16[op >> 4]); break;
    case 0x0B: case 0x1B: case 0x2B: case 0x3B: f("DEC %s", R16[op >> 4]); break;
    case 0x04: case 0x0C: case 0x14: case 0x1C:
    case 0x24: case 0x2C: case 0x34: case 0x3C: f("INC %s", R8[(op >> 3) & 7]); break;
    case 0x05: case 0x0D: case 0x15: case 0x1D:
    case 0x25: case 0x2D: case 0x35: case 0x3D: f("DEC %s", R8[(op >> 3) & 7]); break;
    case 0x06: case 0x0E: case 0x16: case 0x1E:
    case 0x26: case 0x2E: case 0x36: case 0x3E:
        f("LD %s,$%02X", R8[(op >> 3) & 7], n); len = 2; break;
    case 0x07: f("RLCA"); break;
    case 0x0F: f("RRCA"); break;
    case 0x17: f("RLA"); break;
    case 0x1F: f("RRA"); break;
    case 0x08: f("LD ($%04X),SP", nn); len = 3; break;
    case 0x09: case 0x19: case 0x29: case 0x39: f("ADD HL,%s", R16[op >> 4]); break;
    case 0x10: f("STOP"); len = 2; break;
    case 0x18: f("JR $%04X", (u16)(addr + 2 + e)); len = 2; break;
    case 0x20: case 0x28: case 0x30: case 0x38:
        f("JR %s,$%04X", CC[(op >> 3) & 3], (u16)(addr + 2 + e)); len = 2; break;
    case 0x27: f("DAA"); break;
    case 0x2F: f("CPL"); break;
    case 0x37: f("SCF"); break;
    case 0x3F: f("CCF"); break;
    case 0xC0: case 0xC8: case 0xD0: case 0xD8: f("RET %s", CC[(op >> 3) & 3]); break;
    case 0xC9: f("RET"); break;
    case 0xD9: f("RETI"); break;
    case 0xC1: case 0xD1: case 0xE1: case 0xF1: f("POP %s", R16S[(op >> 4) & 3]); break;
    case 0xC5: case 0xD5: case 0xE5: case 0xF5: f("PUSH %s", R16S[(op >> 4) & 3]); break;
    case 0xC3: f("JP $%04X", nn); len = 3; break;
    case 0xC2: case 0xCA: case 0xD2: case 0xDA:
        f("JP %s,$%04X", CC[(op >> 3) & 3], nn); len = 3; break;
    case 0xE9: f("JP HL"); break;
    case 0xCD: f("CALL $%04X", nn); len = 3; break;
    case 0xC4: case 0xCC: case 0xD4: case 0xDC:
        f("CALL %s,$%04X", CC[(op >> 3) & 3], nn); len = 3; break;
    case 0xC7: case 0xCF: case 0xD7: case 0xDF:
    case 0xE7: case 0xEF: case 0xF7: case 0xFF: f("RST $%02X", op & 0x38); break;
    case 0xC6: case 0xCE: case 0xD6: case 0xDE:
    case 0xE6: case 0xEE: case 0xF6: case 0xFE:
        f("%s$%02X", ALU[(op >> 3) & 7], n); len = 2; break;
    case 0xE0: f("LDH ($FF%02X),A", n); len = 2; break;
    case 0xF0: f("LDH A,($FF%02X)", n); len = 2; break;
    case 0xE2: f("LD (C),A"); break;
    case 0xF2: f("LD A,(C)"); break;
    case 0xEA: f("LD ($%04X),A", nn); len = 3; break;
    case 0xFA: f("LD A,($%04X)", nn); len = 3; break;
    case 0xE8: f("ADD SP,%d", e); len = 2; break;
    case 0xF8: f("LD HL,SP%+d", e); len = 2; break;
    case 0xF9: f("LD SP,HL"); break;
    case 0xF3: f("DI"); break;
    case 0xFB: f("EI"); break;
    default: f("DB $%02X", op); break;
    }
    out = buf;
    return len;
}
