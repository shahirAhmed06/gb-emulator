// SDL2 frontend: video + input + audio + debugger.
// Keys: arrows=dpad  Z=A  X=B  Enter=Start  RShift=Select
//       Space=turbo  Esc=quit
// Debugger: P pause/resume  N step instr  M step frame  R regs+disasm
//           T dump tiles.bmp & print OAM  (breakpoints via --break XXXX)
#include "core/gb.h"
#include "core/disasm.h"
#include <SDL.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#endif

static const u32 SHADE_RGB[4] = {0xFFE0F8D0, 0xFF88C070, 0xFF346856, 0xFF081820};

static void print_cpu_state(GB& gb) {
    std::string dis;
    disasm(gb, gb.cpu.pc, dis);
    printf("PC=%04X AF=%04X BC=%04X DE=%04X HL=%04X SP=%04X IME=%d "
           "LY=%3d STAT=%02X | %s\n",
           gb.cpu.pc, gb.cpu.af(), gb.cpu.bc(), gb.cpu.de(), gb.cpu.hl(),
           gb.cpu.sp, gb.cpu.ime ? 1 : 0, gb.debug_read(0xFF44),
           gb.debug_read(0xFF41), dis.c_str());
    fflush(stdout);
}

static void print_disasm_context(GB& gb) {
    u16 a = gb.cpu.pc;
    for (int i = 0; i < 8; i++) {
        std::string dis;
        int len = disasm(gb, a, dis);
        printf("  %s %04X: %s\n", i == 0 ? ">" : " ", a, dis.c_str());
        a = (u16)(a + len);
    }
    fflush(stdout);
}

// Write the 384 tiles of VRAM tile data as a 128x192 BMP sheet.
static void dump_tiles(GB& gb, const char* path) {
    const int TW = 16, TH = 24;  // tiles across / down
    static u8 img[128 * 192];
    u8* vram = gb.ppu.vram_raw();
    for (int t = 0; t < 384; t++) {
        int ox = (t % TW) * 8, oy = (t / TW) * 8;
        for (int row = 0; row < 8; row++) {
            u8 lo = vram[t * 16 + row * 2], hi = vram[t * 16 + row * 2 + 1];
            for (int col = 0; col < 8; col++) {
                int bit = 7 - col;
                img[(oy + row) * 128 + ox + col] =
                    (u8)(((lo >> bit) & 1) | (((hi >> bit) & 1) << 1));
            }
        }
    }
    static const u8 pal[4][3] = {{255,255,255},{170,170,170},{85,85,85},{0,0,0}};
    int w = 128, h = TH * 8;
    int rowsz = (w * 3 + 3) & ~3;
    u32 fsize = 54 + rowsz * h, off = 54, hsz = 40;
    u16 planes = 1, bpp = 24;
    u8 hdr[54] = {'B', 'M'};
    memcpy(hdr + 2, &fsize, 4); memcpy(hdr + 10, &off, 4);
    memcpy(hdr + 14, &hsz, 4); memcpy(hdr + 18, &w, 4); memcpy(hdr + 22, &h, 4);
    memcpy(hdr + 26, &planes, 2); memcpy(hdr + 28, &bpp, 2);
    FILE* f = fopen(path, "wb");
    if (!f) return;
    fwrite(hdr, 1, 54, f);
    std::vector<u8> line(rowsz, 0);
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            u8 s = img[y * w + x] & 3;
            line[x * 3] = pal[s][2]; line[x * 3 + 1] = pal[s][1]; line[x * 3 + 2] = pal[s][0];
        }
        fwrite(line.data(), 1, rowsz, f);
    }
    fclose(f);
    printf("tile sheet written to %s\n", path);
}

static void print_oam(GB& gb) {
    printf("OAM (idx: Y X tile flags):\n");
    for (int i = 0; i < 40; i++) {
        u8* e = gb.ppu.oam_raw() + i * 4;
        if (e[0] == 0 && e[1] == 0) continue;
        printf("  %2d: y=%3d x=%3d tile=%02X flags=%02X\n", i, e[0], e[1], e[2], e[3]);
    }
    fflush(stdout);
}

int main(int argc, char** argv) {
    std::string rom_path;
    if (argc >= 2) {
        rom_path = argv[1];
    } else {
#ifdef _WIN32
        // Launched with no arguments (e.g. double-clicked): ask for a ROM.
        char file[MAX_PATH] = "";
        OPENFILENAMEA ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.lpstrFilter = "Game Boy ROMs (*.gb)\0*.gb\0All files (*.*)\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrTitle = "Choose a Game Boy ROM";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (!GetOpenFileNameA(&ofn)) return 0;  // cancelled
        rom_path = file;
#else
        fprintf(stderr, "usage: gb <rom.gb> [--boot dmg_boot.bin] [--scale N]\n");
        return 2;
#endif
    }
    std::string boot_path;
    int scale = 4;
    bool debug = false;
    std::vector<u16> breakpoints;
    for (int i = 2; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--boot" && i + 1 < argc) boot_path = argv[++i];
        else if (a == "--scale" && i + 1 < argc) scale = atoi(argv[++i]);
        else if (a == "--debug") debug = true;
        else if (a == "--break" && i + 1 < argc)
            breakpoints.push_back((u16)strtol(argv[++i], nullptr, 16));
    }

    GB gb;
    if (!gb.load_rom(rom_path)) {
        fprintf(stderr, "cannot load ROM: %s\n", rom_path.c_str());
#ifdef _WIN32
        MessageBoxA(nullptr, ("Cannot load ROM:\n" + rom_path).c_str(), "gb", MB_ICONERROR);
#endif
        return 1;
    }
    if (!boot_path.empty() && !gb.load_bootrom(boot_path)) {
        fprintf(stderr, "cannot load boot ROM: %s\n", boot_path.c_str());
        return 1;
    }
    std::string sav_path = rom_path + ".sav";
    {
        size_t dot = rom_path.find_last_of('.');
        if (dot != std::string::npos) sav_path = rom_path.substr(0, dot) + ".sav";
    }
    gb.cart.load_save(sav_path);
    gb.reset();

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }

    SDL_AudioSpec want{}, have{};
    want.freq = 48000;
    want.format = AUDIO_F32SYS;
    want.channels = 2;
    want.samples = 1024;
    SDL_AudioDeviceID audio =
        SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (audio) {
        gb.apu.sample_rate = have.freq;
        SDL_PauseAudioDevice(audio, 0);
    }
    SDL_Window* win = SDL_CreateWindow(
        ("gb - " + gb.cart.title()).c_str(), SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED, PPU::W * scale, PPU::H * scale,
        SDL_WINDOW_RESIZABLE);
    SDL_Renderer* ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC);
    SDL_RenderSetLogicalSize(ren, PPU::W, PPU::H);
    SDL_Texture* tex =
        SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
                          SDL_TEXTUREACCESS_STREAMING, PPU::W, PPU::H);

    bool running = true, turbo = false, paused = false;
    u32 pixels[PPU::W * PPU::H];
    u64 last_save = SDL_GetTicks64();
    if (debug) {
        printf("debugger: P pause  N step  M frame  R regs  T tiles/OAM\n");
        fflush(stdout);
    }

    bool bp_just_resumed = false;
    auto run_one_frame = [&]() {
        if (breakpoints.empty()) {
            gb.run_frame();
            return;
        }
        u64 start = gb.ppu.frame_count;
        u64 budget = gb.cycles + 70224 * 2;
        while (gb.ppu.frame_count == start && gb.cycles < budget) {
            // break when about to execute the breakpoint address
            if (!bp_just_resumed) {
                for (u16 bp : breakpoints) {
                    if (gb.cpu.pc == bp) {
                        printf("breakpoint hit at %04X\n", bp);
                        print_cpu_state(gb);
                        paused = true;
                        bp_just_resumed = true;  // step past it on resume
                        return;
                    }
                }
            }
            bp_just_resumed = false;
            gb.step();
        }
    };

    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) running = false;
            if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
                bool down = ev.type == SDL_KEYDOWN;
                switch (ev.key.keysym.sym) {
                    case SDLK_ESCAPE: running = false; break;
                    case SDLK_SPACE: turbo = down; break;
                    case SDLK_RIGHT: gb.joypad.set_button(Joypad::RIGHT, down); break;
                    case SDLK_LEFT: gb.joypad.set_button(Joypad::LEFT, down); break;
                    case SDLK_UP: gb.joypad.set_button(Joypad::UP, down); break;
                    case SDLK_DOWN: gb.joypad.set_button(Joypad::DOWN, down); break;
                    case SDLK_z: gb.joypad.set_button(Joypad::A, down); break;
                    case SDLK_x: gb.joypad.set_button(Joypad::B, down); break;
                    case SDLK_RETURN: gb.joypad.set_button(Joypad::START, down); break;
                    case SDLK_RSHIFT: gb.joypad.set_button(Joypad::SELECT, down); break;
                    case SDLK_p:
                        if (down) {
                            paused = !paused;
                            printf(paused ? "paused\n" : "resumed\n");
                            if (paused) print_cpu_state(gb);
                        }
                        break;
                    case SDLK_n:
                        if (down && paused) { gb.step(); print_cpu_state(gb); }
                        break;
                    case SDLK_m:
                        if (down && paused) { run_one_frame(); print_cpu_state(gb); }
                        break;
                    case SDLK_r:
                        if (down) { print_cpu_state(gb); print_disasm_context(gb); }
                        break;
                    case SDLK_t:
                        if (down) { dump_tiles(gb, "tiles.bmp"); print_oam(gb); }
                        break;
                }
            }
        }

        int frames = turbo ? 8 : 1;
        if (!paused)
            for (int i = 0; i < frames && !paused; i++) run_one_frame();

        if (audio) {
            // Drain the APU ring into the SDL queue; cap the queue so latency
            // and drift stay bounded (drop excess when turboing).
            float chunk[2048];
            while (gb.apu.samples_available() > 0) {
                size_t n = 0;
                while (n < 1024 && gb.apu.samples_available() > 0) {
                    chunk[n * 2] = gb.apu.samples[gb.apu.sample_read * 2];
                    chunk[n * 2 + 1] = gb.apu.samples[gb.apu.sample_read * 2 + 1];
                    gb.apu.sample_read =
                        (gb.apu.sample_read + 1) % APU::SAMPLE_BUF;
                    n++;
                }
                if (SDL_GetQueuedAudioSize(audio) < 48000 / 4 * 2 * sizeof(float))
                    SDL_QueueAudio(audio, chunk, (u32)(n * 2 * sizeof(float)));
            }
        }

        for (int i = 0; i < PPU::W * PPU::H; i++)
            pixels[i] = SHADE_RGB[gb.ppu.framebuffer[i] & 3];
        SDL_UpdateTexture(tex, nullptr, pixels, PPU::W * 4);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, nullptr, nullptr);
        SDL_RenderPresent(ren);

        if (gb.cart.has_battery() && SDL_GetTicks64() - last_save > 5000) {
            gb.cart.save_battery(sav_path);
            last_save = SDL_GetTicks64();
        }
    }

    if (gb.cart.has_battery()) gb.cart.save_battery(sav_path);
    if (audio) SDL_CloseAudioDevice(audio);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
