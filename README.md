# nativeshvc - a true native Super Nintendo / Super Famicom

nativeshvc is a native engine for decompiled SNES games. It gives a game everything the SNES gave it, natively, with zero emulation.

It's to decompiled SNES games what Unity is to its games. You write your game against one API and it builds for every platform the engine supports.

To use it, you take a game that's already been decompiled to C and convert that C to call nativeshvc's API. If a game hasn't been converted, you can still play the original ROM in any emulator.

**Maintainer:** Jeffrey Wilbur, Strut B, LLC\
**Contact:** [retro@strutb.com](mailto:retro@strutb.com)\
**License:** AGPL-3.0

The engine is at API 6.41. The big additions lately are Cathode, a simulated CRT TV (6.37, and one of any number of picture shaders since 6.41), smooth fades and shading (6.38 and 6.39), sound made at 96,120 Hz (6.36), local network play (6.31) and run-ahead (6.28).

Section 11 of [docs/api.md](docs/api.md) lists what every version added. [docs/native-engine-plan.md](docs/native-engine-plan.md) covers what I have and haven't tested on each platform.

![How a game and nativeshvc fit together: the game calls the API and the engine calls the game; the engine's parts; the picture's layers and how each picture reaches the window through the renderer and the host](docs/architecture.svg)

## What you get

### The loop and threads

The engine runs the main loop. It calls your `update` at whatever rate you pick, and your `draw` once per picture. `draw` is told how far it is between two updates, and sprites, layers and Mode 7 can all sit between pixels (in 256ths), so movement can be smooth on a fast display.

- On phones, and on a Mac whose display refreshes at your game's own rate, every picture is exactly one update after the last one. If pictures start coming in late on a Mac, the engine keeps an extra one ready.
- Run-ahead is there if you want it. The engine steps your game up to 8 updates ahead for the picture, then puts everything back, so the player sees a button press sooner. You tell it what your game's state is, and `--ahead-check` catches anything you forgot.
- The system, game, renderer and audio each get their own thread, and there's a job pool for your own work. Your game makes the next picture while the last one is being drawn.
- Game state only depends on the updates that ran and their input, so a recorded run plays back the same.

### The picture

Everything the SNES could draw is here: layers, tiles, maps, palettes, sprites of every size, windows, color math, mosaic, Mode 7, hires, interlace, overscan, direct color and offset-per-tile. That includes the sprite line limits, priority rotation and OBJ interlace, and you can change values on any line. It all works at any screen size.

None of it is emulated. Tile layers and sprites are instanced quads, Mode 7 is a textured plane, priorities use the depth buffer, windows use the stencil buffer, and per-line changes are drawn as strips of rows. Color math happens as each layer's color is written, exactly the way the SNES defines it. Edges are smoothed with 4 samples per pixel, or fewer if the GPU can't do 4. Interlaced screens are drawn progressive, with every row in every picture.

You can also go past what the SNES could do:

- tiles with more than one texel per pixel, and tile sets and maps of any size
- as many sprite palettes as you want, and 24-bit colors
- a Mode 7 plane as big as its map
- brightness in between the SNES's 16 levels
- offset-per-tile from a layer's own table
- layers made from an image or from your own drawing, which can share a layer with its tiles line by line
- fades and stepped shading drawn smooth at the window's resolution

It runs on Metal, Vulkan, Direct3D 12 and Direct3D 11. On Windows both Direct3D versions are in the same program, and it uses 11 if 12 can't open.

### Cathode

Cathode is my CRT shader, and there's nothing to configure. It's one true CRT, a good consumer slot-mask TV.

Other CRT shaders filter a finished picture. Cathode works from the game's own dots and layers before there is a finished picture, so there's no window size it was made for.

- Scanlines get wider as they get brighter, like a real beam's do. There's a slot mask, phosphor that decays, bloom, light spreading in the glass, and a picture that swells for a moment when it suddenly gets brighter.
- Dithered shadows and waterfalls turn see-through, and what's behind them stays sharp. Small text keeps its holes.
- Flat colors keep their brightness and hue.
- It turns HDR on by itself if the display supports it (macOS, iOS 16 and up, and Windows).
- It has an optional beam scan for displays at 120 Hz or more. That draws the picture from the top down over several refreshes, like a real beam, so motion is sharper. Some displays flicker with it, so it's off until the player picks it. Phones run at 60 and don't have it.

Your game turns it on with `nshvc_picture_shader_set`, and can change it at any time. It's off by default. The engine can hold any number of picture shaders and knows each one's name, so your settings menu can list them all.

### Your own drawing

If your game does its own drawing, like 3D from a Super FX chip, it goes straight into the picture as a layer among the other layers and sprites. Your shaders get compiled for every platform when you build.

- Triangles, lines and images, with depth and perspective-correct textures.
- Instanced meshes: the model stays on the GPU and you can draw it in thousands of places per picture.
- Face culling, depth bias, and see-through drawing that's tested against the depth without changing it.
- A list of drawing can have its own 32-bit float depth with either end nearest, and its own number of samples per pixel.
- You can draw into one of your own images on the GPU and use the result later, for effects like a blur that take several passes.
- You can also make the whole picture out of your own drawing and skip the SNES's picture model completely.
- Your shaders can read the material's texels, eight inputs of your own, and which pixel they're shading.

One limit to know about: there's no blended drawing within a list. A see-through surface covers some of each pixel's samples, so with 4 samples you get steps of a quarter.

### The window

- The picture is 4:3 by default, centered with black margins. You can pick another shape like 8:7, or fill the window. A wider screen keeps the original's pixel shape, and you can choose which part of it is shown.
- You can put up to 32 images of your own UI on top, anywhere in the window, including the margins.
- Players can switch to full screen on macOS (the View menu), Windows and Linux (F11 or Alt+Enter). Your game can switch it too, or start that way.
- The engine tells you the window's size and scale, the refresh rate, and the safe area around notches, cameras and system bars.
- On phones and tablets the picture turns with the device, whichever ways your app allows. You can give the player a short haptic tap, and have the game stop while it's in the background on Android.

### Sound

- Voices follow the SNES's rules and timing, with its envelopes, noise, pitch modulation, echo and echo filter. Your music code runs on the audio thread. Samples can be BRR or 16-bit PCM, and you can have up to 1,024 voices.
- Sound is made at 96,120 Hz. The SNES's 32,040 Hz lost anything above 16 kHz, or folded it back down as tones that shouldn't be there. Here you hear everything that's in the sample.
- If you'd rather make your own sound, hand the engine plain PCM at 32,040 or 96,120 Hz and it mixes it with the voices.
- If someone unplugs their headphones or the sound device fails, the sound comes back by itself on Windows, Linux, Android and iOS.

### Input

- You get every device as it really is: all the keys, controller buttons, sticks and triggers, the pointer and wheel, and every finger on a touch screen. What they do is up to your game.
- Up to 8 controllers. Each keeps its number while it's connected, and you can ask for its button names as they're printed on it. Windows and Linux also know the controllers in SDL_GameControllerDB, and Windows reads the DualShock 4 and DualSense directly.
- Quick taps count, even if they start and end between two updates.
- You can read typed text, from a keyboard or a phone's on-screen keyboard.

### Saves, data and the network

- Saves are normal files, written in the background. They go in the system's save folder, or in the game's own folder on desktop if you want a copied game to bring its saves along.
- Your game's data gets packaged with it, and you read it the same way on every platform.
- Copies of a game can send packets to each other over the local network, using UDP. What's in them is up to you.
- You can see how much time each thread and each part of your code takes, and dump what a picture is made of.

## Sharp at any window size

An emulator draws a 256x224 picture and stretches it to fit the window, so it has to pick a filter. Nearest-neighbor keeps pixels hard, but at non-integer scales some come out wider than others. Bilinear makes them even but blurs every edge, and it gets worse as the window gets bigger. Sharp-bilinear shaders scale up by a whole number first and then smooth, but they're still resampling a finished picture.

nativeshvc draws tiles, sprites and Mode 7 at the window's own resolution. Each window pixel looks up its texel as it's shaded, and the shader works out how wide the blend at an edge should be from how many texels that pixel covers. That's `sharp()` in `src/engine/shaders/common.glsl`, and it doesn't use any hardware filtering.

- A pixel inside a texel gets that texel's exact color.
- Only a pixel with an edge running through it gets mixed, so every edge is about one window pixel wide.
- This works at any window size or shape. There's no integer scaling, no black bars because of it, and no filter afterward.

There's one shortcut. If every layer and sprite is on whole dots, and there's no Mode 7, hires, custom drawing or high-resolution tiles, the picture is drawn at one pixel per dot and enlarged once using the same rule. It takes a tenth of the GPU time in a large window. Cathode draws its own way, as described above.

## Using it

Start with [docs/conversion-guide.md](docs/conversion-guide.md), which walks you through bringing a game over and uses a full game as its example. [docs/api.md](docs/api.md) is the full reference.

[examples/comet](examples/comet) is a small, complete game that uses each part of the engine. [`examples/`](examples) also has a full commercial game converted to it, with credit to its original authors.

| Tool | What it does |
|---|---|
| `tools/nshvc-find-hardware` | Lists what you need to change in a game's C |
| `tools/nshvc-build PLATFORM GAME_DIR` | Builds and packages a game |
| `tools/nshvc-shaders SRC OUT [RENDER [SDK [MIN]]]` | Compiles a game's shaders for every platform, including a Metal library for the SDK. `nshvc_game` runs it for you |
| `tools/nshvc-icons IMAGE OUT PLATFORM` | Makes a platform's icon from one square PNG. `nshvc_game` runs it for `ICON` |
| `tools/nshvc-check` | Compares a converted game's sound with the original ROM running in bsnes |
| `tools/nshvc-padmap GAMECONTROLLERDB.txt` | Rebuilds the engine's controller tables from SDL_GameControllerDB |

```bash
tools/nshvc-build macos path/to/game
```

The platforms are `headless`, `macos`, `ios`, `android`, `windows`, `windows-vulkan` and `linux`.

`windows` uses Direct3D 12. It falls back to Direct3D 11 if the GPU or system doesn't have 12, or if the driver can't run shader model 6.0. Set `NSHVC_D3D=11` or `12` to force one.

Your game's `CMakeLists.txt` calls `nshvc_game()` with its sources, assets, shaders, icon and title. Add `NETWORK` if it plays over the local network. Section 6 of the [conversion guide](docs/conversion-guide.md) has the details.

For Android you need `ANDROID_HOME` and `ANDROID_NDK_HOME` set, and you get a signed APK.

If your game has shaders, you need `glslangValidator` and `spirv-cross` installed, plus `dxc` for Direct3D 12. Without `dxc`, builds for other platforms just leave those shaders out. The Direct3D 11 shaders are HLSL (`NAME.hlsl50`), and the player's computer compiles them once and keeps the result.

## Running

```
game                                  in a window
game --headless --updates N           N updates, one picture each, as fast as they run
     --updates N                      stop after N updates
     --input FILE                     play back input by update number (docs/api.md section 7)
     --shots DIR                      save each picture as DIR/NNNNNN.ppm
     --sound FILE                     save the voices as the SNES makes them: 16-bit stereo at 32,040 Hz (headless)
     --sound-heard FILE               save what a player hears: 16-bit stereo at 48,000 Hz (headless)
     --ahead N                        run N updates ahead, up to what the game allows (docs/api.md section 1.1)
     --state FILE                     write a hash of the game's kept memory after each real update
     --ahead-check                    compare each real update with the one run ahead; exits 1 if any differ
     --real-time                      with --headless: run at the game's own rate, for games that play each other
     --net-lag MS[,JITTER[,LOSS]]     delay what comes from the network, and lose LOSS packets in a hundred
     --inspect FILE                   write out a picture's state each time you press F12
```

## The SNES's limits

There aren't any by default. If your game wants them back, use `nshvc_limits_set` for sprites per line, and `nshvc_sound_limits_set` for voices and sample memory.

## Tests

Build with `-DNSHVC_TESTS=ON`. Each test covers one part of the engine, and none of them is a game. They're in `tests/scenes`.

**Against bsnes:** `scenes.py` builds a test ROM for each of the SNES's picture features, runs it in bsnes through `tests/oracle`, runs the same scene in the engine at the SNES's resolution, and compares the two byte for byte.

**Drawing**, checked against values worked out by hand:

| Test | What it covers |
|---|---|
| `feature.c` | Draw lists, shaders, images, overlays, saves, input playback and jobs |
| `mesh.c` | Instanced meshes against the same triangles drawn the other way, behind a wall of triangles, at the near plane, kept and rewritten, and thousands in one call |
| `depth.c` | Culling, depth bias, kept depth, equal depths, a list's own depth in both orders, precision far away, and an image over a list's other drawing |
| `to_image.c` | Drawing into images: coverage, a list smaller than its image, lists reading each other's results or the image they're drawing into, depth in both orders, alpha, several lists in order, an image kept between pictures, indexed images, and a mesh |
| `sprite_y_sub.c` | Stacked pieces of a sprite, each at a fraction of a row, have no lines between them (`RR_SIZE=256x224`) |
| `fixed_fade.c` | The fixed color's smooth fade, row by row: added, subtracted, halved, on the sub screen, dimmed, and next to lines without one (`RR_SIZE=1024x896`) |
| `shades_smooth.c` | Stepped shading drawn smooth, with its edges still sharp (`RR_SIZE=1024x896`) |
| `list_place.c` | A layer with both tiles and a draw list: which one each line or part of a line gets, and whether the list is in front of a sprite or behind it (`RR_SIZE=256x224`) |
| `pixel.c` | The pixel's position in a game's shader |
| `palettes.c` | Sprite palettes past 7 |
| `subpixel.c` | Positions between pixels |
| `whole_map.c` | A Mode 7 plane as big as its map |
| `brightness_sub.c` | Brightness between levels |
| `rewrite.c` | When something is written several times, the last write is what shows |

**Cathode:** `crt.c` and the other `crt_*.c` files measure light, color, dithering, halo and evenness at any `RR_SIZE` and with `RR_HDR`. They also cover layers drawn on every other dot, stepped shading, and the swell when a picture suddenly gets brighter. They check that a scanned picture adds up to the steady one, and that things scrolling between dots keep their brightness and position.

**Everything else:**

| Test | What it covers |
|---|---|
| `ahead.py` | Runs with run-ahead against runs without it |
| `pace.c` | Which update each picture shows |
| `net.c` | Local network packets |
| `voice_sample.c` | Changing a voice's sample while it plays |
| `sound_native.py` | Runs `sound_native.c` and measures tones up to 22 kHz: as loud as the SNES's own softening makes them, nothing folded or mirrored, and a game's own voice the same as the engine's |
| `pad_sony.c` | DualShock 4 and DualSense reports over USB and Bluetooth, button by button |
| `m7check` | How close Mode 7's anti-aliasing is to an exact average of what the SNES would show. It only measures, there's no pass or fail |
| `cost` | How long drawing takes, case by case. Also just a measurement |

`tools/nshvc-check` compares a converted game's sound with the original's.

### What I've tested

- **6.41 on Metal, headless:** 116 of the 121 scenes match bsnes byte for byte and none fail. The other 5 differ on purpose: three with rotated or scaled Mode 7, one where Mode 7 scrolls by two texels a line, and OBJ interlace, since I draw it progressive. Every other test in `tests/` with a pass or fail passes.
- **Windows, on an AMD GPU:** Cathode's tests passed on Direct3D 12, Direct3D 11 and Vulkan at 6.40.1. I last ran the scenes at 6.19 on Direct3D 12 and 11, and at 6.16 on Vulkan, with no failures.
- **Linux, on Vulkan (AMD, through dzn):** I last ran the scenes at 6.7, with no failures.
- **Real games:** I've played a converted game in a window on macOS, and had macOS, Windows and Linux copies playing each other over a network (6.31). Mode 7 and run-ahead have run on an iPhone 15 Pro Max (6.28.2). Games have also run in the iOS Simulator and the Android emulator, both upright and turned.

What I haven't tested: a real Android phone, the local network on any phone, and the full game in `examples/` on the renderer that came with 6.0. I also haven't seen Cathode on an HDR display with my own eyes.

I don't compare a game's pictures at window resolution with an emulator's. [docs/native-engine-plan.md](docs/native-engine-plan.md) has the details for each version.
