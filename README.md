# nativeshvc - a true native Super Nintendo / Super Famicom

nativeshvc is a native engine for decompiled SNES games. It provides what the SNES provided, natively, with zero emulation.
A game uses it once its C is converted to native code calling nativeshvc's API. Games that are not converted can still be
played from their original ROM in any emulator.

It is to decompiled SNES games what Unity is to its games: a game writes against one API and builds for every platform the
engine supports.

**Maintainer:** Jeffrey Wilbur, Strut B, LLC\
**Contact:** [retro@strutb.com](mailto:retro@strutb.com)\
**Licence:** AGPL-3.0

The engine is at API 6.41. The newest parts are picture shaders and Cathode, a simulated CRT television (6.41; the television
itself since 6.37), smooth fades and shading (6.38, 6.39), sound made at 96,120 Hz (6.36), the local network (6.31) and
run-ahead (6.28). [docs/api.md](docs/api.md) says what each version added (section 11), and
[docs/native-engine-plan.md](docs/native-engine-plan.md) what has and has not been run on each platform.

![How a game and nativeshvc fit together: the game calls the API and the engine calls the game; the engine's parts; the picture's layers and how each picture reaches the window through the renderer and the host](docs/architecture.svg)

## What it provides

### The loop and threads

- **A loop.** The engine calls the game's `update` at the rate it chooses and its `draw` once per picture, telling it how far
  it is between two updates. Sprites, layers and Mode 7 can stand between pixels, in 256ths, so what moves can be drawn
  smoothly on a fast display.
- **Even pacing.** On a Mac whose display refreshes at the game's own rate, each picture is one update on from the one
  before, and one more is kept ready while pictures come late.
- **Run-ahead, when a game asks.** The game is stepped past the real update for the picture and then put back, up to 8 updates, so a
  press is seen sooner. The game says what its state is, and `--ahead-check` finds what it left out.
- **Threads.** System, game, render and audio threads, and a job pool. Two pictures are in flight: the game makes the next while
  the last is drawn. Game state depends only on the updates run and their input.

### The picture

- **Drawn natively on the GPU.** Layers, tiles, maps, palettes, sprites (every size, with the SNES's line
  limits, priority rotation and OBJ interlace), windows, colour maths, mosaic, Mode 7, hires, interlace, overscan, direct
  colour and offset-per-tile, as the SNES had them, at any screen size, with per-line changes from a table of values. Each
  becomes native geometry and GPU state: tile layers and sprites are instanced quads, Mode 7 a textured plane (read through
  its smaller levels, by arithmetic, where it shrinks), priorities depth, windows stencil, per-line changes strips of rows.
  The colour maths are done where each layer's colour is written, exactly as the SNES defines them. Texels stay sharp, and
  edges are smoothed by 4 samples a pixel where the GPU has them, else fewer. Interlaced screens are drawn progressive, every
  row in every picture.
- **Past the SNES's limits.** Tiles of more than one texel a pixel, tile sets and maps of any size, any number of sprite palettes, a Mode 7
  plane as large as its map, 24-bit colours, a brightness between the 16 levels, offset-per-tile from a table of the layer's
  own, and layers made from an image or a draw list, which can share a layer with its tiles line by line.
- **Smooth fades and shading.** The fixed colour can fade down the picture at the window's own pixels, and shading a game gives
  in steps, such as a menu window's, can be drawn as the smooth shade the steps stand for.
- **Four renderers.** Metal, Vulkan, Direct3D 12 and Direct3D 11. On Windows the last two are in one program, and Direct3D 11
  opens where Direct3D 12 cannot.

### Cathode and picture shaders

`nshvc_picture_shader_set` picks what the picture is shown through, at any time; by default nothing. The engine names each shader, so
a game's settings can list them all, and there is room for more.

The first is **Cathode**, a simulated consumer CRT with nothing to set:

- Scanlines whose width follows their brightness, a slot mask, phosphor that decays, bloom, light spread in the glass, and
  a picture that swells for a moment when it is suddenly brighter.
- It works from the scene's own dots and layers, not a finished window, so there is no window size it is made for.
- A layer drawn on every other dot, such as a shadow or a waterfall, is see-through over a background that stays sharp, and small
  writing keeps its holes.
- Flat colours keep their light and hue.
- On an HDR display it uses the light above white (macOS, iOS 16 on and Windows). At 120 Hz or more it draws the picture as a
  beam does, over several refreshes, for sharper motion.

### A game's own drawing

A game's own drawing, such as its 3D, goes straight into the frame in a layer's place among the layers and sprites, with game
shaders compiled for every backend at build time:

- triangles, lines and images, with depth and perspective-correct textures;
- instanced meshes: a model kept on the GPU and drawn at thousands of places a picture, projected in the vertex stage;
- a draw's state: face culling, depth bias, and a see-through draw that is tested against the depth without writing it;
- a list's own depth, the whole range in 32-bit float, with either end nearest (nearest at 1 keeps precision far away);
- a list's own samples a pixel;
- a list drawn into one of the game's images on the GPU, for later lists, layers and overlays to read: effects of several
  passes, such as a blur, without the picture shown or read back;
- a picture of the game's draw lists alone, each over the one before, with nothing of the console's picture model;
- in a game's shader, the material's texel, its eight inputs and the place of the pixel being shaded.

A draw's alpha is how much of a pixel it covers, kept as a whole number of the pixel's samples: exact for an edge, and for a
see-through surface a step a sample (a quarter with 4 samples). There is no blended drawing within a list.

### The window

- **The picture's shape.** 4:3 by default, centred with black margins. A game can name another shape, such as
  8:7, or fill the window, and open its window at that shape. A wider screen keeps the original's pixel shape, and a game can
  say which part of it is shown.
- **Overlays.** Up to 32 images of the game's own UI over the picture, in window pixels, margins included.
- **Full screen.** On macOS, Windows and Linux the player switches the window between full screen and a window (macOS's
  View menu; F11 or Alt+Enter), and so can the game, for an options menu, reading which it is in. A game can open in full screen.
- **The display.** The window's size, its scale, the refresh rate, and the safe area round a notch, camera or system bar.
- **Phones and tablets.** The picture turns with the device, any way the app lists. A game can have the phone give a short
  knock, and can stand still while Android has it in the background.

### Sound

- **The SNES's voices.** Envelopes, noise, pitch modulation, echo and its filter, by the SNES's rules and in its time, with the
  game's music code on the audio thread. Samples are BRR or 16-bit PCM, and there are up to 1,024 voices.
- **Native quality.** Sound is made at 96,120 Hz: a note keeps all that is in its sample, where the console's 32,040 Hz lost what
  lay above 16 kHz or folded it back as false tones.
- **A game's own sound.** Plain PCM made on the audio thread, at 32,040 or 96,120 Hz, and mixed with the voices.
- **Lost devices.** When headphones are unplugged or a device fails, the sound opens again and goes on (Windows, Linux, Android
  and iOS).

### Input

- **Every device as it is.** Every keyboard key, controller button, stick and trigger, the pointer and wheel, and every finger on
  a touch screen. The game decides what each one does.
- **Up to 8 controllers.** Each keeps its index while it is connected, and names its buttons as they are labelled. Windows and
  Linux know the controllers in SDL_GameControllerDB as well, and Windows reads the DualShock 4 and DualSense directly.
- **Short taps count.** A press that begins and ends between two updates is still reported.
- **Typed text.** From a keyboard, or from a phone's on-screen keyboard as it was typed.

### Saves, data and the network

- **Saves.** Native files, written off the game's thread, in the system's save folder or, when the game asks, in its own folder
  on a desktop, so a copied game carries its records.
- **Game data.** Assets packaged with the game and read the same way on every platform.
- **The local network.** Packets between copies of a game on one network, over UDP. What they mean is the game's.
- **Profiling and inspection.** Time per thread and per zone, and each picture's state on request.

## Sharp at any window size

An emulator draws a 256x224 picture and then stretches it to the window, so it has to choose a filter. Nearest-neighbour
keeps the pixels hard but gives uneven pixel widths at non-integer scales. Bilinear gives even widths but blurs every
texel edge, more the larger the window. Sharp-bilinear shaders patch over this with an integer pre-scale and a smoothing
pass, and still resample a finished picture.

nativeshvc draws tiles, sprites and Mode 7 as geometry at the window's own resolution, and each window pixel looks up its
texel as it is shaded. The shader does the edge mixing itself (`sharp()` in `src/engine/shaders/common.glsl`): it reads
exact texels with no hardware filtering, and works out from how many texels one window pixel spans how wide the blend at an
edge should be.

- A pixel inside a texel takes that texel's colour whole, exactly.
- Only a pixel an edge between texels falls in mixes the neighbouring texels, so every edge is about one window pixel wide.
- That holds at any window size, shape and non-integer scale, with no integer pre-scale, no black bars forced by it, and no
  post-filter.

Where every layer and sprite stands on whole dots, and there is no Mode 7, hires row, draw list or finer tile, the picture is
drawn a pixel a dot and enlarged once by the same rule, which takes a tenth of the GPU's time in a large window. Cathode
draws the picture its own way, as above.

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
| `tools/nshvc-padmap GAMECONTROLLERDB.txt` | Makes the engine's controller tables again from SDL_GameControllerDB |

```bash
tools/nshvc-build macos path/to/game
```

Platforms: `headless`, `macos`, `ios`, `android`, `windows` (Direct3D 12, and Direct3D 11 where 12 cannot open: a GPU or
system without it, or a driver without shader model 6.0; `NSHVC_D3D=11` or `12` names one), `windows-vulkan`, `linux`.

A game's `CMakeLists.txt` calls `nshvc_game()` with its sources, assets, shaders, icon and title, and `NETWORK` if it plays over
the local network ([docs/conversion-guide.md](docs/conversion-guide.md), section 6).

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
     --real-time                      with --headless: the updates at their own rate, for games that play with each other
     --net-lag MS[,JITTER[,LOSS]]     what comes from the network held back, and LOSS packets in a hundred lost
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
- `tests/scenes/pixel.c`, `palettes.c`, `subpixel.c`, `whole_map.c`, `brightness_sub.c` and `rewrite.c` check the pixel's
  place in a game's shader, sprite palettes past 7, places between pixels, Mode 7's plane of a whole map, a brightness between
  levels, and that the last of several writes to one place is the one shown.
- `tests/scenes/crt.c` and the `crt_*.c` beside it check Cathode: light, colour, dither, halo and evenness in numbers, at any
  `RR_SIZE` and with `RR_HDR`; layers drawn on every other dot; stepped shading; the swelling of a picture suddenly brighter;
  that a scanned picture adds up to the steady one; and that what scrolls between dots keeps its light and its place.
- `tests/scenes/ahead.py` holds runs with run-ahead against runs without it, `pace.c` checks which update each picture shows,
  and `net.c` the local network's packets.
- `tests/scenes/voice_sample.c` checks a voice's sample changed while it plays.
- `tests/scenes/sound_native.py` runs `sound_native.c` and measures the native sound: tones as loud as the console's softening
  makes them, up to 22 kHz, with nothing folded or mirrored, and a game's own voice the same as the engine's.
- `tests/scenes/pad_sony.c` checks the reports of the DualShock 4 and the DualSense, over USB and Bluetooth, button by button.
- `m7check` measures Mode 7's anti-aliasing against the exact area mean of the console's lookup, and `cost` times the
  drawing case by case.
- `tools/nshvc-check` compares a converted game's sound with the original's.

What has been run:

- **6.41 on Metal, headless.** Of the 121 scenes, 116 match bsnes byte for byte, none fail, and 5 are listed as differing by
  design: rotated or scaled Mode 7 (3), Mode 7 whose scroll changes by two texels a line, and OBJ interlace, which is drawn
  progressive. The other checks in `tests/` that have a pass mark pass.
- **Direct3D 12, Direct3D 11 and Vulkan on Windows (AMD).** Cathode's checks passed on all three at 6.40.1. The scenes last ran
  at 6.19 on Direct3D 12 and 11, and at 6.16 on Vulkan, with no failures.
- **Vulkan on Linux (AMD, through dzn).** The scenes last ran at 6.7, with no failures.
- **Games.** A converted game has been played in a window on macOS, and on macOS, Windows and Linux together over a network (6.31).
  Mode 7 and run-ahead have been run on an iPhone 15 Pro Max (6.28.2). The iOS Simulator and the Android emulator have run games
  upright and turned.

Not run: a real Android phone, the local network on a phone, and the full game in `examples/` on the renderer that 6.0 brought.
How Cathode looks on an HDR display has not been judged by eye. A game's pictures at the window's resolution are not compared
with an emulator's. [docs/native-engine-plan.md](docs/native-engine-plan.md) has the details, version by version.
