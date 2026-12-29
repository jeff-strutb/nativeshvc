# nativeshvc - a true native Super Nintendo / Super Famicom

nativeshvc is a native engine for decompiled SNES games. It provides what the SNES provided, natively, with zero emulation.
A game uses it once its C is converted to native code calling nativeshvc's API. Games that are not converted can still be
played from their original ROM in any emulator.

It is to decompiled SNES games what Unity is to its games: a game writes against one API and builds for every platform the
engine supports.

**Maintainer:** Jeffrey Wilbur, Strut B, LLC\
**Contact:** [retro@strutb.com](mailto:retro@strutb.com)\
**Licence:** AGPL-3.0

The engine is at API 6.34 (one update a picture on a display of the game's own rate, and a picture more kept ready while they come late; macOS): 6.33.1 draws a picture of whole dots at its own size and enlarges it once, a tenth of the GPU's time in a large window; 6.31 adds the local network, packets between copies of a game on one network (docs/api.md section 8.1); 6.30 lets a phone or tablet be turned any way the app lists, upright too, and gives the safe area on Android; 6.29 adds `nshvc_text_typed`, what is typed on a phone's on-screen keyboard as it was typed, small letters and signs too; 6.28 adds run-ahead, the game stepped past the real update for the picture and put back, so a
press is seen sooner, for a game that asks for it and says what its state is (docs/api.md section 1.1); 6.27 adds `pressed` and `released` to each controller, so that a tap shorter than an update
counts, as a key's does; 6.26 adds `whole_map` to Mode 7, a plane as large as its map and not the console's
1024 x 1024; 6.25 adds `nshvc_picture_lists`, a picture of a game's own draw lists alone, each over the
one before, with nothing of the console's picture model; 6.24 adds `mix` to `nshvc_music`, a game's own sound as plain PCM, mixed with the voices'
output at `NSHVC_SOUND_HZ`; 6.23 keeps two pictures in flight, the game updating and drawing the next while the one
before is recorded and on the GPU; 6.22 makes the shaders' work a pixel cheaper (a game's shader looks up the palette's
version once a pixel, not once a texel it reads; the colour maths takes a short path in the common case); 6.21 draws a reversed draw list with a depth of its own in the picture's own pass, not a
window-sized target of its own, where the main screen alone shows it; 6.20 gave the screens 4 samples a pixel, not 8,
and leaves out a sub screen that shows only the fixed colour, for GPUs that keep their samples in memory; 6.19 added a Direct3D 11 renderer on Windows, which the
same program opens where Direct3D 12 cannot (`docs/api.md` says what each version added). `docs/native-engine-plan.md` opens with what has and has not been run
on each platform.

![How a game and nativeshvc fit together: the game calls the API and the engine calls the game; the engine's parts; the picture's layers and how each picture reaches the window through the renderer and the host](docs/architecture.svg)

## What it provides

- **A loop.** The engine calls the game's `update` at the rate it chooses and its `draw` once per picture, telling it how far
  it is between two updates.
- **Threads.** System, game, render and audio threads, and a job pool. Game state depends only on the updates run and their
  input.
- **The picture, drawn natively on the GPU.** Layers, tiles, maps, palettes, sprites (every size, with the SNES's line
  limits, priority rotation and OBJ interlace), windows, colour maths, mosaic, Mode 7, hires, interlace, overscan, direct
  colour and offset-per-tile, as the SNES had them, at any screen size, with per-line changes from a table of values. Each becomes native geometry and GPU state at the window's own resolution: tile layers and sprites are
  instanced quads, Mode 7 a textured plane (read through its smaller levels, by arithmetic, where it shrinks), priorities depth,
  windows stencil, per-line changes strips of rows; the colour maths are done where each layer's colour is written,
  exactly as the SNES defines them, so a picture is one pass into the window. Texels stay sharp, with only the pixel an
  edge falls in mixed, and edges are smoothed by 4 samples a pixel where the GPU has them, else fewer (6.20; 8 before; `nshvc_draw_samples`
  sets a draw list's own). Nothing renders a console-sized picture. Backends: Vulkan, Metal, Direct3D 12 and Direct3D 11
  (6.19: in the same Windows program as Direct3D 12, which it stands in for where 12 cannot open).
- **The picture's shape in the window.** 4:3 by default, centred with black margins. A game can name another shape, such as
  8:7, or fill the window, and open its window at that shape. A wider screen keeps the original's pixel shape, and a game can
  say which part of it is shown.
- **Full screen.** On macOS, Windows and Linux the player switches the window between full screen and a window (macOS's
  View menu; F11 or Alt+Enter), and so can the game, for an options menu, reading which it is in. The window opens as the
  game's `init` leaves it, so a game can open in full screen. On iOS and Android the system sizes the window.
- **A drawing pipeline.** A game's own drawing, such as its 3D, straight into the frame in a layer's place among the
  layers and sprites, with game shaders compiled for every backend at build time:
  - triangles, lines and images, with depth and perspective-correct textures;
  - instanced meshes: a model kept on the GPU and drawn at thousands of places a picture, projected in the vertex stage;
  - a draw's state: face culling, depth bias, and a see-through draw that is tested against the depth without writing it;
  - a list's own depth, the whole range in 32-bit float, with either end nearest (nearest at 1 keeps precision far away);
  - a list's own samples a pixel;
  - a list drawn into one of the game's images on the GPU instead of the picture, for later lists, layers and overlays
    to read: effects of several passes, such as a blur, without the picture shown or read back;
  - in a game's shader, the material's texel, its eight inputs and the place of the pixel being shaded.

  A draw's alpha is how much of a pixel it covers, kept as a whole number of the pixel's samples: exact for an edge, and
  for a see-through surface a step a sample (a quarter with 4 samples, an eighth with 8). There is no blended drawing.
- **Picture shaders, when a game asks (6.41).** `nshvc_picture_shader_set` picks what the picture is shown through. The first is
  **Cathode**, a simulated consumer CRT: scanlines whose width follows their brightness, a slot mask, phosphor and glass. The beam draws the scene's own dots, layer by layer,
  so it is the same at any window size, a layer drawn on every other dot is see-through over a sharp background, and flat
  colours keep their light and hue.
- **Sound.** Voices, envelopes, noise, pitch modulation and echo by the SNES's rules and in its time, with the game's music
  code on the audio thread; or (6.24) the game's own sound as plain PCM, made on the audio thread and mixed in. As the
  picture is drawn at the window's size, so (6.36) the sound is made at 96,120 Hz: a note has all that is in its sample,
  where the console's 32,040 Hz lost what lay above 16 kHz or folded it back as false tones.
- **Input.** Every keyboard key, controller button, stick and trigger, the pointer and every finger on a touch screen,
  each as the device has it. The game decides what each one does.
- **Saves and game data.** Native files, written off the game's thread, in the system's save folder or, when the game asks, in its own folder so a copied game carries its records; and packaged assets.
- **Profiling and inspection.** Time per thread and per zone, and each picture's state on request.

## Sharp at any window size

An emulator draws a 256x224 picture and then stretches it to the window, so it has to choose a filter. Nearest-neighbour
keeps the pixels hard but gives uneven pixel widths at non-integer scales. Bilinear gives even widths but blurs every
texel edge, more the larger the window. Sharp-bilinear shaders patch over this with an integer pre-scale and a smoothing
pass, and still resample a finished picture.

nativeshvc has no finished low-resolution picture to stretch. Tiles, sprites and Mode 7 are drawn as geometry at the
window's own resolution, and each window pixel looks up its texel as it is shaded. The shader does the edge mixing itself
(`sharp()` in `src/engine/shaders/common.glsl`): it reads exact texels with no hardware filtering, and works out from how
many texels one window pixel spans how wide the blend at an edge should be.

- A pixel inside a texel takes that texel's colour whole, exactly.
- Only a pixel an edge between texels falls in mixes the neighbouring texels, so every edge is about one window pixel wide.
- That holds at any window size, shape and non-integer scale, with no integer pre-scale, no black bars forced by it, and no
  post-filter.

## Using it

Read [docs/api.md](docs/api.md) for the contract and [docs/conversion-guide.md](docs/conversion-guide.md) to bring a game to
the engine, with a full game as a worked example. [examples/comet](examples/comet) is a complete small game that uses each part of
the engine; [`examples/`](examples) also holds a full commercial-scale game converted to the engine, with credit to its original authors.

| Tool | What it does |
|---|---|
| `tools/nshvc-find-hardware` | Lists what a game's C must change |
| `tools/nshvc-build PLATFORM GAME_DIR` | Builds and packages a game |
| `tools/nshvc-shaders SRC OUT [RENDER [SDK [MIN]]]` | Compiles a game's shaders for every backend as it is built, Metal's into a library for the SDK (`nshvc_game` runs it) |
| `tools/nshvc-icons IMAGE OUT PLATFORM` | Makes a platform's icon from one square PNG (`nshvc_game` runs it for `ICON`) |
| `tools/nshvc-check` | Compares a converted game's sound with its ROM's in bsnes |

```bash
tools/nshvc-build macos path/to/game
```

Platforms: `headless`, `macos`, `ios`, `android`, `windows` (Direct3D 12, and Direct3D 11 where 12 cannot open: a GPU or
system without it, or a driver without shader model 6.0; `NSHVC_D3D=11` or `12` names one), `windows-vulkan`, `linux`.

Android needs `ANDROID_HOME` and `ANDROID_NDK_HOME` and produces a signed APK. Building a game with shaders needs
`glslangValidator` and `spirv-cross` on the build machine, and `dxc` for D3D12 (other builds leave its shaders out).
Direct3D 11's are HLSL (`NAME.hlsl50`), which its renderer compiles on the player's computer once and keeps.

## Running

```
game                                  in a window
game --headless --updates N           N updates, one picture each, no real time
     --updates N                      end after N updates
     --input FILE                     the devices by update number (docs/api.md section 7)
     --shots DIR                      each picture, as DIR/NNNNNN.ppm
     --sound FILE                     16-bit stereo at 32,040 Hz, the voices as the console makes them (headless)
     --sound-heard FILE               what a player hears: 16-bit stereo at 48,000 Hz (headless)
     --ahead N                        N updates run ahead, no more than the game allows (docs/api.md section 1.1)
     --state FILE                     a hash of the game's kept memory after each real update
     --ahead-check                    each real update held against the one run ahead; exits 1 if any differ
     --inspect FILE                   each picture's state, each time F12 is pressed
```

## The SNES's limits

Limits are settings a game chooses: `nshvc_limits_set` for sprites per line, `nshvc_sound_limits_set` for voices and sample
memory. By default there are none.

## Checks

Build with `-DNSHVC_TESTS=ON`. Each check is made for one part of the engine; none is a game.

- `tests/scenes/scenes.py` makes each of the SNES's picture features as a test ROM, run in bsnes through `tests/oracle`,
  and as a scene the engine plays, and compares the two byte for byte at the console's size.
- `tests/scenes/feature.c` checks draw lists, shaders, images, overlays, saves, input replay and jobs against values
  worked out by hand.
- `tests/scenes/mesh.c` checks instanced meshes against the same triangles drawn the other way, against a wall of
  triangles, at the near plane, kept and rewritten, and thousands in a call.
- `tests/scenes/depth.c` checks culling, depth bias, a kept depth, the later of equal depths and a list's own depth in
  both orders, with the precision far away, and an image over a list's other drawing.
- `tests/scenes/to_image.c` checks draw lists drawn into images: coverage, a list smaller than its image, a list reading
  what another drew, depth in both orders, a texel's alpha as its covered share with its colour straight, several lists in
  order in one picture, an image kept until drawn again, a list reading the image it draws into, an indexed image through
  the first row's palette, and a mesh.
- `tests/scenes/sprite_y_sub.c` checks that pieces of one sprite stacked in y, each at a fraction of a row, draw with no line between
  them across the strips a per-line value cuts the picture into (run at `RR_SIZE=256x224`).
- `tests/scenes/fixed_fade.c` checks the fixed colour's smooth fade, row by row: added, taken away, halved, on the sub screen,
  dimmed, and beside lines that have none (run at `RR_SIZE=1024x896`).
- `tests/scenes/shades_smooth.c` checks stepped shading drawn smooth, row by row, and that its edges stay sharp (run at
  `RR_SIZE=1024x896`).
- `tests/scenes/list_place.c` checks a layer with both tiles and a draw list: which of them each line, or part of a line, has,
  and whether the list lies before a sprite or behind it (run at `RR_SIZE=256x224`).
- `tests/scenes/crt.c`, `crt_look.c`, `crt_scan.c` and `crt_scroll.c` check Cathode: light, colour, dither, halo and
  evenness in numbers, at any `RR_SIZE` and with `RR_HDR`, that a scanned picture adds up to the steady one, and that what
  scrolls between dots keeps its light and its place.
- `tests/scenes/sound_native.py` runs `sound_native.c` and measures the native sound: tones as loud as the console's softening
  makes them, up to 22 kHz, with nothing folded or mirrored, and a game's own voice the same as the engine's.
- `tests/scenes/pad_sony.c` checks the reports of the DualShock 4 and the DualSense, over USB and Bluetooth, button by button.
- `m7check` measures Mode 7's anti-aliasing against the exact area mean of the console's lookup, and `cost` times the
  drawing case by case.
- `tools/nshvc-check` compares a converted game's sound with the original's.

What has been run: headless, at the console's size, 116 scenes on Metal, on Vulkan on Linux (dzn, AMD), on Direct3D 12 on Windows
(AMD) and on Vulkan on Windows (AMD): on each, 112 match, 0 fail and 4 (rotated or scaled Mode 7, and Mode 7 whose scroll
changes by two texels a line) are listed as differing by design; and `mesh.c`, `depth.c` and `feature.c` pass on each.
`to_image.c` (6.16) passes on Metal and on Direct3D 12 and Vulkan on Windows (AMD), with the 121 scenes (117 match, the 4
above differ) on each; on Linux it has not been run (the test machine's dzn could not open a device, for any build). The
build with no renderer links. The example game has been looked at on the iOS Simulator and
on the Android emulator, upright and turned, and is the picture the Mac draws. Not run: a window on Windows or Linux, a real
phone, a whole game. A game's pictures at the window's resolution are not compared with an emulator's.
Direct3D 11 (6.19), on Windows 11 (AMD, in a virtual machine), in the same program as Direct3D 12 with `NSHVC_D3D=11`: the
121 scenes (117 match, the 4 differ as above), and `mesh.c`, `depth.c`, `feature.c`, `to_image.c` and `sprite_y_sub.c`
pass; every engine and game shader compiles with Windows' own compiler; in a minute of Stunt Race FX's attract mode its
pictures are Direct3D 12's until the race, whose 3D then differs at polygon edges and in textured objects, as Direct3D
12's and Metal's do from each other. Not run: Direct3D 11 in a window, or chosen because Direct3D 12 could not open.
