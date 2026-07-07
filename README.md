# gameboy — a cycle-accurate Game Boy (DMG) emulator

A modular C++17 emulator for the original Game Boy, T-cycle-stepped with a
pixel-FIFO PPU, validated against the standard test-ROM suites.

## Verified results

Every claim below is backed by a test ROM run by the bundled headless harness
(`gb_test suite ...`), current as of the last build:

| Suite | Result |
|---|---|
| Blargg `cpu_instrs` (11 singles + combined) | **12/12 pass** |
| Blargg `instr_timing` | **pass** |
| Blargg `mem_timing` + `mem_timing-2` (singles + combined) | **8/8 pass** |
| Blargg `halt_bug` | **pass** |
| Blargg `dmg_sound` (12 singles + combined) | **13/13 pass** |
| **dmg-acid2** (framebuffer vs reference PNG) | **pass — 0/23040 pixels differ** |
| Mooneye acceptance + emulator-only MBC1/MBC2/MBC5 (93 DMG-applicable tests) | **91/93 pass** |

The two remaining Mooneye failures (documented, see Known issues):
`acceptance/ppu/intr_2_mode0_timing_sprites` (fails only the 10-sprites-at-X≥2
sub-cases; all X=0/X=1 cases pass) and `acceptance/timer/rapid_toggle`
(interrupt arrives one 68-cycle loop iteration late).

Passing highlights: all timer tests (`tim*`, `div_write`, `tima_*`,
`boot_div`), all OAM DMA tests (`basic`, `reg_read`, `sources`, `start`,
`restart`, `timing`), all interrupt tests (`ie_push`, `intr_timing`,
`ei_sequence`, `rapid_di_ei`, halt variants), all instruction memory-access
timing tests, all PPU STAT/LY tests (`intr_1_2`, `intr_2_*`, `stat_irq_blocking`,
`stat_lyc_onoff`, `lcdon_timing`, `lcdon_write_timing`, `hblank_ly_scx_timing`,
`vblank_stat_intr`), `boot_hwio`, `boot_regs`, serial `boot_sclk_align`, and
the full MBC1/MBC2/MBC5 emulator-only suites.

## Building

Requires CMake ≥ 3.16, a C++17 compiler, and SDL2 (frontend only; the core and
harness have no SDL dependency).

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

On this machine (MSYS2 UCRT64 + Ninja):

```powershell
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_C_COMPILER=C:/msys64/ucrt64/bin/gcc.exe `
  -DCMAKE_CXX_COMPILER=C:/msys64/ucrt64/bin/g++.exe `
  -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64
cmake --build build -j
```

Produces `gb` (SDL2 frontend, statically linked) and `gb_test` (headless
harness).

## Running games

```sh
gb path/to/game.gb [--boot dmg_boot.bin] [--scale N] [--debug] [--break XXXX]
```

On Windows you can simply double-click `build\gb.exe` — with no arguments it
opens a file dialog to choose a `.gb` ROM and starts playing. The exe is
fully statically linked, so it can be copied anywhere (or shortcut-ed to the
desktop) on its own.

- Keys: arrows = d-pad, `Z` = A, `X` = B, `Enter` = Start, `RShift` = Select,
  `Space` = turbo (8×), `Esc` = quit.
- Battery saves are written to `<rom>.sav` every 5 s and on exit; MBC3 RTC
  state is stored in the standard 48-byte `.sav` footer.
- No boot ROM is bundled (copyright); without `--boot` the machine starts in
  the verified post-boot state (mooneye `boot_regs`/`boot_hwio`/`boot_div`
  all pass). A user-supplied 256-byte DMG boot ROM is executed if given.
- Debugger (with `--debug` and/or `--break`): `P` pause/resume, `N` step one
  instruction, `M` step one frame, `R` print registers + disassembly context,
  `T` dump the 384-tile VRAM sheet to `tiles.bmp` and print live OAM entries.

## Test harness

```sh
gb_test run <rom> [--protocol blargg|mooneye|screenshot] [--ref ref.png]
        [--timeout sec] [--boot rom] [--dump-fb out.bmp] [--dump-txt out.txt]
gb_test suite <manifest.txt>
```

Protocols (auto-detected from the path when not given):
- **blargg** — watches both the serial port and the `0xA000` memory-result
  protocol for `Passed`/`Failed`.
- **mooneye** — stops on `LD B,B` and checks the Fibonacci register signature.
- **screenshot** — runs to `LD B,B`, then compares the framebuffer against a
  reference PNG (any 4-shade palette, matched by luminance ranking).

Manifests: `protocol|rom[|ref][|timeout]` per line. The bundled ones are
`tests/stage1_blargg.txt`, `tests/stage4_mooneye.txt`, `tests/stage5_sound.txt`,
`tests/ppu_cluster.txt`. Exit code 0 = all pass.

`build/decode_screen.py` decodes a `--dump-txt` screen of a mooneye test into
text using the suite's `font.bin` — reads failure details straight off the LCD.

## Architecture

```
core/            no SDL dependency
  cpu.*          SM83: all opcodes incl. CB, HALT bug, EI delay, IE-push
                 cancellation; every memory access = one M-cycle
  gb.*           bus, OAM DMA (start delay, restart, bus conflicts), IF/IE,
                 boot ROM overlay, 4-T-per-M lockstep tick
  ppu.*          pixel FIFO: BG/window fetcher, sprite fetcher with
                 tile-hold penalties, SCX discard, window line counter,
                 early mode-2/mode-0 STAT conditions, LY(153) quirk,
                 delayed LYC compare, lcdon first-line behavior
  timer.*        16-bit DIV counter, falling-edge mux, TIMA reload windows
  apu.*          2 pulse (+sweep), wave, noise; frame sequencer off DIV;
                 length/trigger/power quirks; wave RAM access window +
                 retrigger corruption
  cartridge.*    MBC0/1/2/3(+RTC)/5, battery saves
  serial.*       clocked from DIV bit 8; harness capture
  joypad.*       matrix + interrupt
  disasm.*       SM83 disassembler (debugger)
harness/         headless test runner (stb_image for PNG references)
frontend/        SDL2 video/input/audio + debugger keys
```

Timing model: the CPU drives time; each memory access or internal cycle
advances every component by 4 T-cycles (`GB::tick_n`), with reads sampling
after the tick. The PPU steps one dot per T-cycle; PPU/timer state the CPU can
observe is calibrated against the mooneye suite at 4-T resolution.

## Assumptions & known issues

- **`timer/rapid_toggle` fails** (interrupt one loop iteration late). The
  missing TIMA increment traces to a sub-M-cycle ordering between a TAC write
  and a DIV bit-9 falling edge in the same T-cycle; modelling it requires
  intra-M-cycle write phases that this architecture intentionally quantizes.
- **`ppu/intr_2_mode0_timing_sprites` fails only for 10 sprites at X≥2.**
  Sprite-count penalties (1-10 sprites at X=0, X=1) are exact; the 1-dot
  differences for higher X require the 8-pixel off-screen shifter preamble
  model rather than this implementation's discard-and-refetch startup.
- **MBC1 multicart (MBC1M) is not supported** (mooneye `multicart_rom_8Mb`
  excluded); standard MBC1 wiring passes all tests.
- **MBC3 RTC is simplified**: it ticks from emulated cycles while running and
  catches up from wall-clock time stored in the `.sav` footer at load; it does
  not model RTC register latch edge cases beyond the standard latch sequence.
- **STOP** is treated as a 2-byte instruction that resets DIV (no LCD/stop
  power states).
- Invalid opcodes lock the CPU (as on hardware).
- The DMG post-boot state is used when no boot ROM is supplied; the PPU boot
  phase approximates the start of a frame (validated by `boot_hwio`/`boot_div`).
- OAM-corruption bug (the FE00-region inc/dec corruption during mode 2) is not
  emulated; Blargg `oam_bug` is out of scope.
- Real-game validation (MBC1/3/5 titles, saves, input) awaits user-supplied
  ROMs; no commercial ROMs or the Nintendo boot ROM are bundled.

## Test ROM sources (freely redistributable)

- Blargg suites: github.com/retrio/gb-test-roms
- Mooneye Test Suite: gekkio.fi/files/mooneye-test-suite (mts-20240926)
- dmg-acid2: github.com/mattcurrie/dmg-acid2
