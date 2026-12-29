# Bringing a decompiled game to the engine

Do these in order. `docs/api.md` is the full reference, `examples/comet` is a small, complete game, and section 8 covers how a full game was converted.

## 1. Find everything that touches the hardware

Run `tools/nshvc-find-hardware src/`. It lists every spot, along with what replaces it.

## 2. What replaces the hardware

| On the SNES | On the engine |
|---|---|
| Reset vector, main loop | `nshvc_game`, `nshvc_run` |
| NMI handler's game logic | `update` |
| NMI handler's uploads | `draw`, or object writes when the data changes |
| Waiting for vertical blank | Return from `update` |
| IRQ on a line, H-blank write | `nshvc_line`, `nshvc_line_from` |
| BGMODE, BGnSC, BGnNBA, scroll | `nshvc_mode_set`, `nshvc_layer_set` |
| TM, TS | `enabled_main`, `enabled_sub`. Bit 4, the sprites, is `nshvc_sprites_show` |
| M7A to M7D, M7X, M7Y, M7SEL | `nshvc_mode7_set` |
| Window registers | `nshvc_windows_set` |
| CGWSEL, CGADSUB, COLDATA | `nshvc_blend_set` |
| INIDISP | `nshvc_screen_set`: `brightness`, `blank` |
| The TV's shape | `nshvc_screen.aspect`: 0 is 4:3 for 256 x 224 |
| DMA to VRAM | `nshvc_tiles_write` (`NSHVC_TILES_PLANAR` takes the data as it is), `nshvc_map_write_snes` |
| DMA to CGRAM | `nshvc_palette_write` for entries 0-255. If you want more sprite palettes than the SNES's 8, write past 255 and use any number for `nshvc_sprite.palette` (6.8) |
| OAM buffer | `nshvc_sprites_set` (its third argument is the first sprite, for priority rotation) |
| SETINI's OBJ interlace | `nshvc_sprites_interlace` |
| HDMA tables | `nshvc_lines` |
| Joypad registers | Your own controls, read from the `nshvc_input` that `update` gets |
| APU ports | `nshvc_music_send`, read by your music code with `nshvc_music_receive` |
| Sound driver | Music code in `nshvc_music.tick`, calling `nshvc_voice_*` |
| Super FX or other chip | C that fills an `nshvc_draw_list` |
| A chip's 3D: many copies of a model | `nshvc_mesh_write` once, then `nshvc_draw_mesh` with a view and where each one goes. The GPU projects them |
| A chip's 3D: hidden surfaces | Give the list its own depth (`nshvc_draw_depth_own`, `nshvc_draw_depth_order`). Culling, bias and kept depth are in `nshvc_draw_state_set` |
| Battery RAM | `nshvc_save_write`, `nshvc_save_read` |
| ROM data | `nshvc_asset_open`, or data compiled in |

For the multiplier, the divider, and the H and V counters, just use ordinary C.

## 3. Rules for music code

`nshvc_music.tick` runs on the audio thread, so it can't ever wait, lock, allocate memory, touch files or block. The only way the game talks to it is the one-way message queue.

## 4. Clean up

While you're in there, replace the `cpu` register file, the flag helpers and any data at SNES addresses with ordinary C. The engine never sees that code, but your game can't use threads while it's all sharing register state.

## 5. Pacing

Some games ran at whatever speed the SNES could manage. The engine doesn't have a console speed, so if yours is one of those, you need to set the speed in your own code.

## 6. Build

Your `CMakeLists.txt` adds the engine from `NSHVC_ROOT`, which `tools/nshvc-build` sets for you, and calls `nshvc_game()`:

```cmake
cmake_minimum_required(VERSION 3.20)
project(mygame C)
add_subdirectory(${NSHVC_ROOT} nshvc)
include(${NSHVC_ROOT}/cmake/NshvcGame.cmake)
nshvc_game(mygame SOURCES src/a.c src/b.c ASSETS data SHADERS shaders ICON icon.png TITLE "My Game")
```

`ICON` is one square PNG, and the build makes each platform's icon from it. You need Python 3 for this.

| Platform | What it makes |
|---|---|
| macOS | An `.icns` |
| iOS | An asset catalog, compiled by Xcode's `actool`. iOS doesn't show transparency |
| Windows | An `.ico`, linked into the program |
| Linux | The window's icon, and a PNG next to the program for a desktop file |
| Android | The launcher's icon |

If your game plays over the local network, add `NETWORK` with the sentence iOS and macOS should show when they ask the player for permission. It also adds the permission Android needs (`docs/api.md` section 8.1).

If your game has shaders, you need `glslangValidator` and `spirv-cross` installed, plus `dxc` for Direct3D 12. Without `dxc`, builds for other platforms leave the Direct3D 12 shaders out and warn you. Direct3D 11 doesn't need anything extra. Its shaders (`NAME.hlsl50`) get compiled once, on the player's computer.

Then build it:

```bash
tools/nshvc-build macos path/to/game
```

You can use `ios`, `android`, `windows`, `windows-vulkan` or `linux` in place of `macos`. `windows` is Direct3D 12, with Direct3D 11 as the fallback if 12 can't open.

## 7. Check it

Run the game headless, compare what it plays with the original running in bsnes, and look at what it shows:

```bash
game --headless --updates 600 --input keys.txt --sound out.raw
```

`keys.txt` says what's being pressed, by update number (`docs/api.md` section 7). For example, `120 key=0D` holds Return from update 120 on.

`tools/nshvc-check` does the comparison for you. It plays the ROM in bsnes and the game headless for the same number of frames, then compares the sound sample by sample. It doesn't compare pictures, because the engine draws at the window's resolution and an emulator doesn't. Use `--shots` to save each picture and look at them yourself.

Its `inputs.txt` has the original's buttons, one line per change: the update number, then each pad's buttons in hex. `--keys` says which key your controls use for each button, so the game gets the same input:

```bash
tools/nshvc-check --oracle build/tests/oracle --core bsnes_libretro.dylib --rom game.sfc --game "build/game" --input inputs.txt --keys B=5A,A=58,START=0D --frames 1800
```

## 8. Example: a full game

The first full test was converting a complete game's decompilation, about 80,000 lines of C. It's in [`examples/`](../examples), with credit to its authors and the steps to build it. You supply your own ROM, and the game's data is extracted from that. I haven't looked at a picture of it on the 6.0 renderer yet.

The conversion took out the game's imitation PPU, DMA, DSP and APU, its SDL front end, its OpenGL code, and its snapshot and comparison code. `tools/nshvc-find-hardware` finds nothing left in it. The game logic didn't change.

### Starting up

One small file replaces the front end:

| What the game had | On the engine |
|---|---|
| `main`, an SDL window and loop | `nshvc_game` and `nshvc_run` |
| The frame function | `update`, 60 times a second |
| Drawing line by line | `draw` |
| Its joypad word, B in bit 0 | Its own controls (`src/controls.c`). Keys, controller buttons, the left stick and on-screen touch discs all get turned into the joypad word |
| Files on disk | `nshvc_asset_open` for data, `nshvc_save_write` and `nshvc_save_read` for saves |

### Graphics

A small video module replaces video memory. Tile sets and maps are engine objects, and the game writes to them in `update` when its graphics change. Most writes say what they're for, like background or sprite tiles. Some of the game's data tables give a destination by number, so one function turns those into the right object. Mode 7's tiles and map are the game's own arrays, sent when they change.

### The picture

`draw` describes the picture straight from the game's own settings: which layers are on, the scrolls, windows, blending and the palette. Sprites come from the game's own table.

### Changes partway down the picture

The game's per-line effects are arrays with one value per line, like the window edges for the spotlight or Mode 7's zoom on the world map. A few are short runs of lines. `draw` sends each change with `nshvc_line`.

### Music

The game's sound driver was already C, so it became the music code:

- `nshvc_music.tick` runs at 32,040 Hz and counts samples. It takes one driver step every 64 samples, which is the rate of the driver's timer.
- The driver sets voices directly with `nshvc_voice_*`.
- The game thread loads a sound bank's samples with `nshvc_sample_load`, then sends a message that the bank is ready. Commands reach the driver through the same queue, so the audio thread never waits.

### Widescreen

The game sets a wider screen in `nshvc_screen`, moves sprites and windows into it, and uses `show_left` and `show_right` to black out what a room doesn't have. `layer_clip` keeps the status bar in the original columns. What to do with the extra width is up to the game.

### How it was checked

On API 5's renderer, which has since been replaced, the attract sequence matched the ROM in bsnes byte for byte on the frames that lined up. Dungeons, the world map, the item screen, game over, boss scenes and the credits matched the game's previous renderer, apart from the timing of its 3D polygons.

It compiles with API 6.0's renderer on every platform, but hasn't been run with it yet.

Its frame timing is different from the ROM's, because the C doesn't model the original's slow frames. So the music is the same, but it doesn't line up sample for sample.

This test found a real gap in the engine: sprites were being drawn on the sub screen when the game hadn't asked for it. If your game shows a difference, work out whether the conversion or the engine is wrong, and fix it there. I never change the engine for just one game.
