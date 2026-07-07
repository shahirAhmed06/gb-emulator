// Headless test harness: runs test ROMs and self-checks results.
//   blargg     - watch serial output / the 0xA000 memory protocol
//   mooneye    - stop on LD B,B, expect Fibonacci in B,C,D,E,H,L
//   screenshot - run to LD B,B, compare framebuffer against a reference PNG
#include "core/gb.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

static constexpr u64 CYCLES_PER_SEC = 4194304;

struct Options {
    std::string protocol;
    std::string rom;
    std::string ref;
    std::string boot;
    std::string dump_fb;
    std::string dump_txt;
    double timeout_sec = 120.0;
    u64 trace = 0;
    bool print_serial = false;
};

struct Outcome {
    bool pass = false;
    std::string detail;
};

// --------------------------------------------------------------------------
// Helpers
// --------------------------------------------------------------------------

static void write_bmp(const std::string& path, const u8* shades, int w, int h) {
    static const u8 pal[4][3] = {{255, 255, 255}, {170, 170, 170}, {85, 85, 85}, {0, 0, 0}};
    int row = (w * 3 + 3) & ~3;
    int data = row * h;
    u8 header[54] = {'B', 'M'};
    u32 fsize = 54 + data;
    memcpy(header + 2, &fsize, 4);
    u32 off = 54;
    memcpy(header + 10, &off, 4);
    u32 hsz = 40;
    memcpy(header + 14, &hsz, 4);
    s32 ww = w, hh = h;
    memcpy(header + 18, &ww, 4);
    memcpy(header + 22, &hh, 4);
    u16 planes = 1, bpp = 24;
    memcpy(header + 26, &planes, 2);
    memcpy(header + 28, &bpp, 2);
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    fwrite(header, 1, 54, f);
    std::vector<u8> line(row, 0);
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            u8 s = shades[y * w + x] & 3;
            line[x * 3 + 0] = pal[s][2];
            line[x * 3 + 1] = pal[s][1];
            line[x * 3 + 2] = pal[s][0];
        }
        fwrite(line.data(), 1, row, f);
    }
    fclose(f);
}

// Decode a reference PNG and quantize to shades 0..3 by luminance ranking of
// its unique colors, so any 4-color palette works.
static bool load_reference(const std::string& path, std::vector<u8>& out, std::string& err) {
    int w, h, n;
    unsigned char* img = stbi_load(path.c_str(), &w, &h, &n, 3);
    if (!img) { err = "cannot decode PNG: " + path; return false; }
    if (w != 160 || h != 144) {
        err = "reference is not 160x144";
        stbi_image_free(img);
        return false;
    }
    struct Col { u32 rgb; double lum; };
    std::vector<Col> uniq;
    for (int i = 0; i < w * h; i++) {
        u32 rgb = (u32)((img[i * 3] << 16) | (img[i * 3 + 1] << 8) | img[i * 3 + 2]);
        bool found = false;
        for (auto& c : uniq) if (c.rgb == rgb) { found = true; break; }
        if (!found) {
            double lum = 0.2126 * img[i * 3] + 0.7152 * img[i * 3 + 1] + 0.0722 * img[i * 3 + 2];
            uniq.push_back({rgb, lum});
            if (uniq.size() > 8) { err = "reference has too many colors"; stbi_image_free(img); return false; }
        }
    }
    std::sort(uniq.begin(), uniq.end(), [](const Col& a, const Col& b) { return a.lum > b.lum; });
    // With 4 colors, rank order determines each shade. With fewer, rank
    // ordering misassigns (e.g. black in a 3-color image would become shade 2,
    // not 3), so map each color to the nearest of the 4 evenly spaced shades.
    std::vector<u8> shade_of(uniq.size());
    for (size_t k = 0; k < uniq.size(); k++)
        shade_of[k] = (uniq.size() == 4) ? (u8)k
                                         : (u8)(3 - (int)(uniq[k].lum / 255.0 * 3.0 + 0.5));
    out.resize(w * h);
    for (int i = 0; i < w * h; i++) {
        u32 rgb = (u32)((img[i * 3] << 16) | (img[i * 3 + 1] << 8) | img[i * 3 + 2]);
        for (size_t k = 0; k < uniq.size(); k++)
            if (uniq[k].rgb == rgb) { out[i] = shade_of[k]; break; }
    }
    stbi_image_free(img);
    return true;
}

static void print_trace_line(GB& gb) {
    fprintf(stderr,
            "PC:%04X AF:%04X BC:%04X DE:%04X HL:%04X SP:%04X IME:%d "
            "op:%02X %02X %02X\n",
            gb.cpu.pc, gb.cpu.af(), gb.cpu.bc(), gb.cpu.de(), gb.cpu.hl(),
            gb.cpu.sp, gb.cpu.ime ? 1 : 0, gb.debug_read(gb.cpu.pc),
            gb.debug_read((u16)(gb.cpu.pc + 1)), gb.debug_read((u16)(gb.cpu.pc + 2)));
}

// --------------------------------------------------------------------------
// Protocols
// --------------------------------------------------------------------------

static bool blargg_memory_signature(GB& gb) {
    return gb.debug_read(0xA001) == 0xDE && gb.debug_read(0xA002) == 0xB0 &&
           gb.debug_read(0xA003) == 0x61;
}

static std::string blargg_memory_text(GB& gb) {
    std::string s;
    for (u16 a = 0xA004; a < 0xB000; a++) {
        u8 c = gb.debug_read(a);
        if (!c) break;
        s.push_back((char)c);
    }
    return s;
}

static Outcome run_blargg(GB& gb, const Options& opt) {
    Outcome r;
    u64 budget = (u64)(opt.timeout_sec * CYCLES_PER_SEC);
    u64 traced = 0;
    bool mem_mode_seen = false;
    while (gb.cycles < budget) {
        if (traced < opt.trace) { print_trace_line(gb); traced++; }
        gb.step();
        if ((gb.cpu.instr_count & 0x3FF) != 0) continue;

        // serial protocol
        const std::string& out = gb.serial.out_buffer;
        if (out.find("Passed") != std::string::npos) {
            r.pass = true;
            r.detail = out;
            return r;
        }
        if (out.find("Failed") != std::string::npos) {
            // give it a moment to finish printing the failure details
            u64 tail = gb.cycles + CYCLES_PER_SEC / 2;
            while (gb.cycles < tail) gb.step();
            r.pass = false;
            r.detail = gb.serial.out_buffer;
            return r;
        }
        // memory protocol
        if (blargg_memory_signature(gb)) {
            mem_mode_seen = true;
            u8 status = gb.debug_read(0xA000);
            if (status != 0x80) {
                r.pass = (status == 0);
                r.detail = blargg_memory_text(gb);
                char buf[48];
                snprintf(buf, sizeof(buf), " [status=0x%02X]", status);
                r.detail += buf;
                return r;
            }
        }
    }
    r.pass = false;
    r.detail = "timeout; serial=\"" + gb.serial.out_buffer + "\"";
    if (mem_mode_seen) r.detail += " mem=\"" + blargg_memory_text(gb) + "\"";
    return r;
}

static Outcome run_mooneye(GB& gb, const Options& opt) {
    Outcome r;
    u64 budget = (u64)(opt.timeout_sec * CYCLES_PER_SEC);
    u64 traced = 0;
    while (gb.cycles < budget && !gb.cpu.ld_b_b_hit) {
        if (traced < opt.trace) { print_trace_line(gb); traced++; }
        gb.step();
    }
    if (!gb.cpu.ld_b_b_hit) {
        r.pass = false;
        r.detail = "timeout (LD B,B never executed)";
        return r;
    }
    CPU& c = gb.cpu;
    r.pass = c.b == 3 && c.c == 5 && c.d == 8 && c.e == 13 && c.h == 21 && c.l == 34;
    char buf[96];
    snprintf(buf, sizeof(buf), "B=%d C=%d D=%d E=%d H=%d L=%d", c.b, c.c, c.d, c.e,
             c.h, c.l);
    r.detail = buf;
    return r;
}

static Outcome run_screenshot(GB& gb, const Options& opt) {
    Outcome r;
    std::vector<u8> ref;
    std::string err;
    if (!load_reference(opt.ref, ref, err)) {
        r.pass = false;
        r.detail = err;
        return r;
    }
    u64 budget = (u64)(opt.timeout_sec * CYCLES_PER_SEC);
    while (gb.cycles < budget && !gb.cpu.ld_b_b_hit) gb.step();
    // let the current frame finish rendering
    for (int i = 0; i < 3; i++) gb.run_frame();

    int diff = 0;
    for (int i = 0; i < PPU::W * PPU::H; i++)
        if (gb.ppu.framebuffer[i] != ref[i]) diff++;
    char buf[96];
    snprintf(buf, sizeof(buf), "%d/%d pixels differ%s", diff, PPU::W * PPU::H,
             gb.cpu.ld_b_b_hit ? "" : " (timeout)");
    r.detail = buf;
    r.pass = (diff == 0);
    if (!opt.dump_fb.empty())
        write_bmp(opt.dump_fb, gb.ppu.framebuffer, PPU::W, PPU::H);
    return r;
}

// --------------------------------------------------------------------------
// Driver
// --------------------------------------------------------------------------

static std::string detect_protocol(const std::string& rom) {
    std::string low = rom;
    std::transform(low.begin(), low.end(), low.begin(), ::tolower);
    if (low.find("mooneye") != std::string::npos || low.find("mts-") != std::string::npos)
        return "mooneye";
    if (low.find("acid") != std::string::npos) return "screenshot";
    return "blargg";
}

static Outcome run_one(const Options& opt) {
    GB gb;
    Outcome r;
    if (!gb.load_rom(opt.rom)) {
        r.pass = false;
        r.detail = "cannot load ROM";
        return r;
    }
    if (!opt.boot.empty() && !gb.load_bootrom(opt.boot)) {
        r.pass = false;
        r.detail = "cannot load boot ROM";
        return r;
    }
    gb.reset();
    std::string proto = opt.protocol.empty() ? detect_protocol(opt.rom) : opt.protocol;
    if (proto == "blargg") r = run_blargg(gb, opt);
    else if (proto == "mooneye") r = run_mooneye(gb, opt);
    else if (proto == "screenshot") r = run_screenshot(gb, opt);
    else { r.pass = false; r.detail = "unknown protocol " + proto; }
    if (opt.print_serial)
        fprintf(stderr, "--- serial ---\n%s\n--------------\n", gb.serial.out_buffer.c_str());
    if (!opt.dump_fb.empty() && proto != "screenshot")
        write_bmp(opt.dump_fb, gb.ppu.framebuffer, PPU::W, PPU::H);
    if (!opt.dump_txt.empty()) {
        // run a few more frames so the test's on-screen dump gets rendered
        for (int i = 0; i < 8; i++) gb.run_frame();
        FILE* f = fopen(opt.dump_txt.c_str(), "wb");
        if (f) {
            static const char glyph[4] = {' ', '.', 'o', '#'};
            for (int y = 0; y < PPU::H; y++) {
                for (int x = 0; x < PPU::W; x++)
                    fputc(glyph[gb.ppu.framebuffer[y * PPU::W + x] & 3], f);
                fputc('\n', f);
            }
            fclose(f);
        }
    }
    return r;
}

static std::string short_name(const std::string& path) {
    // last two path components
    size_t p = path.find_last_of("/\\");
    if (p == std::string::npos) return path;
    size_t q = path.find_last_of("/\\", p - 1);
    return q == std::string::npos ? path : path.substr(q + 1);
}

static int run_suite(const std::string& manifest, const Options& base) {
    std::ifstream in(manifest);
    if (!in) {
        fprintf(stderr, "cannot open manifest %s\n", manifest.c_str());
        return 2;
    }
    int pass = 0, fail = 0;
    std::vector<std::string> failures;
    std::string line;
    printf("%-6s %-58s %s\n", "RESULT", "TEST", "DETAIL");
    printf("---------------------------------------------------------------------------\n");
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        // fields separated by '|': protocol|rom[|ref][|timeout_sec]
        std::vector<std::string> fields;
        std::istringstream ss(line);
        std::string field;
        while (std::getline(ss, field, '|')) fields.push_back(field);
        if (fields.size() < 2) continue;
        Options opt = base;
        opt.protocol = fields[0];
        opt.rom = fields[1];
        if (fields.size() > 2) opt.ref = fields[2];
        if (fields.size() > 3) opt.timeout_sec = atof(fields[3].c_str());
        Outcome r = run_one(opt);
        std::string detail = r.detail;
        std::replace(detail.begin(), detail.end(), '\n', ' ');
        if (detail.size() > 90) detail = detail.substr(0, 90) + "...";
        printf("%-6s %-58s %s\n", r.pass ? "PASS" : "FAIL",
               short_name(opt.rom).c_str(), detail.c_str());
        fflush(stdout);
        if (r.pass) pass++;
        else { fail++; failures.push_back(short_name(opt.rom)); }
    }
    printf("---------------------------------------------------------------------------\n");
    printf("TOTAL: %d passed, %d failed, %d run\n", pass, fail, pass + fail);
    return fail == 0 ? 0 : 1;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr,
                "usage:\n"
                "  gb_test run <rom> [--protocol blargg|mooneye|screenshot] [--ref png]\n"
                "          [--timeout sec] [--boot dmg_boot.bin] [--trace N]\n"
                "          [--dump-fb out.bmp] [--print-serial]\n"
                "  gb_test suite <manifest.txt> [--boot dmg_boot.bin]\n");
        return 2;
    }
    std::string mode = argv[1];
    Options opt;
    std::string target = argv[2];
    for (int i = 3; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { return (i + 1 < argc) ? argv[++i] : ""; };
        if (a == "--protocol") opt.protocol = next();
        else if (a == "--ref") opt.ref = next();
        else if (a == "--timeout") opt.timeout_sec = atof(next().c_str());
        else if (a == "--boot") opt.boot = next();
        else if (a == "--trace") opt.trace = (u64)atoll(next().c_str());
        else if (a == "--dump-fb") opt.dump_fb = next();
        else if (a == "--dump-txt") opt.dump_txt = next();
        else if (a == "--print-serial") opt.print_serial = true;
    }
    if (mode == "suite") return run_suite(target, opt);
    if (mode == "run") {
        opt.rom = target;
        Outcome r = run_one(opt);
        printf("%s: %s\n", r.pass ? "PASS" : "FAIL", r.detail.c_str());
        return r.pass ? 0 : 1;
    }
    fprintf(stderr, "unknown mode %s\n", mode.c_str());
    return 2;
}
