# The native engine: architecture and plan

**Status: decisions A to G are settled. I approved the plan on 2026-11-08 and it's under way.** The evidence it rests on is in appendix A.

## Where the work stands (2026-11-17)

I wrote this section on 2026-11-17, when the API was at 6.9, and kept adding test records to it up to 6.34. The engine is now at
6.41. There are no records here for 6.35 to 6.41.

Every stage below is built. 6.0 replaced the renderer (stage 3). The picture is native geometry and GPU state at the window's
resolution, and nothing of the earlier per-pixel renderer is left.

Here's what the versions up to 6.9 added:

| Version | What it added |
|---|---|
| 6.0 | The new renderer |
| 6.1 | OBJ interlace |
| 6.2 | Instanced meshes |
| 6.3 | A list's depth state |
| 6.4 | `nshvc_pixel()` in a game's shader |
| 6.5 | A game can switch between full screen and a window itself, and Linux has full screen |
| 6.6 | `nshvc_voice_sample`, which changes a voice's sample without a key-on |
| 6.7 | `blank_hides_sprites` in `nshvc_limits`, and offset-per-tile kept to the lines in modes 2, 4 and 6 |
| 6.8 | Any number of sprite palettes. The palette grows past entry 255 and `nshvc_sprite.palette` is 32 bits |
| 6.9 | `scale` in `nshvc_display`, the window's pixels per system point |

The records come next, newest first. A few terms repeat in them. The "feature scenes" are the ones in `tests/scenes`, compared byte
for byte with the same scenes run in bsnes. "KNOWN" means a scene is meant to differ and is listed that way, never as passing. "dzn"
is the Vulkan driver on my Linux test machine.

### 6.34: one update a picture

I ran this on an M4 Pro with a 60 Hz display of 5760 x 3240, full screen, playing a converted game while another program trained on
the GPU. Out of 1,534 pictures, 3 weren't one update on from the one before, and 7 stayed on screen a refresh or more too long. With
6.33.1 it was 90 and 86 out of 1,582. With its window covered, the game still draws 60 pictures a second, as before.

`tests/scenes/pace.c` checks the rule on made-up displays, with late pictures, long stalls, 59.94 Hz and 60.06 Hz.

Headless, 5,400 pictures of that game and its sound are the same as 6.33.1's, byte for byte. The 121 feature scenes on Metal gave 117
matches, 0 failures and 4 KNOWN, as before. `ahead.py`, `net`, `depth`, `palettes`, `subpixel`, `whole_map`, `brightness_sub` and
`sprite_y_sub` pass.

### 6.33.1: a picture of whole dots

I timed a converted game's map with a sub screen on an M4 Pro at 5760 x 3240. The GPU's time a picture went from 4.75 ms to 0.47 at
the least. With another program keeping the GPU busy, the median went from 22.4 ms to 3.6.

The 121 feature scenes on Metal gave 117 matches, 0 failures and 4 KNOWN, as before. `subpixel`, `depth`, `palettes`,
`brightness_sub`, `sprite_y_sub` and `whole_map` pass.

I also ran 5,400 updates of the game: its title, opening, names, flight and first map. The sound is the same. Where a dot is a whole
number of window pixels, all 235 pictures are the same byte for byte. At 5760 x 3240 it isn't a whole number, so the pixels that an
edge between dots crosses differ. 3 in 1,000 of those differ by more than 16 of 255.

A picture with Mode 7, hires rows, draw lists, finer tiles or a fraction of a dot is drawn at the window's resolution, as before.

### 6.31: the local network (docs/api.md section 8.1)

I ran `tests/scenes/net.c` on macOS and Windows. It sends packets of 1 to 1,200 bytes to the machine itself, both as they come and
held back by `--net-lag`. When packets are lost, the test notices.

I also ran a converted game with a copy each on macOS, Windows and Linux on one network. The copies found each other by asking, and
I played several short games. The game's iOS and Android builds link.

I haven't run it on an iPhone or an Android phone on a network, and I haven't seen the systems ask for permission.

### Android's on-screen keyboard (after 6.30)

`nshvc_text_input(1)` never showed the keyboard. Android only shows one for the view that has the focus, and the activity's content
view couldn't take it. The host now gives that view the focus, on the thread that made it. It asks again when the system hides the
keyboard because the window turned or came back. If the player closed the keyboard, it stays closed.

I tested a converted game's name entry in Android's emulator at 1080 x 2400, on two versions:

- API 35, with Google's keyboard and gesture navigation.
- API 36, with Android's own keyboard and the three-button bar.

On both, the game opened the keyboard and so did a tap. I typed letters, Backspace and Return. The game closed it, and so did Back. I
turned the device to both sides and back, right after opening the keyboard and three times within a second. I also left with Home and
came back. The name stayed in sight above the keyboard each way.

On API 35 I also checked the characters handed on for `nshvc_text_typed`: a capital, a small letter, digits, signs and Backspace.
Before the change, the same steps showed no keyboard on API 35.

I haven't run:

- A real phone or tablet.
- Android 14 or older. Before 11 the host can't tell whether the player closed the keyboard, so it shows it again after a turn.
- A keyboard that writes a language other than English.
- The player's own hardware keyboard used beside it.

### 6.30: turned phones, and Android's safe area

I used a converted game that fills any shape.

In the iOS Simulator (iPhone 17e, iOS 26.5) I started it upright and turned it both ways on its title, in its menus, on a map, with a
menu open over the map, while held, and with the on-screen keyboard showing.

In Android's emulator (API 35, 1080 x 2400, three-button bar, a tall cutout) I started it upright, then turned it to both sides, from
one side to the other and back, and also with a finger down. The safe area keeps clear of the bar and the cutout each time.

I haven't run a real phone or tablet, gesture navigation, or a version of Android before 15.

This is where I found that `nshvc_text_input(1)` showed no keyboard on Android 15. 6.30 didn't cause that, and it's since been fixed
(see above).

### 6.29: characters as they were typed (`nshvc_text_typed`)

I ran the engine's input on its own with made-up keys, under the address and undefined-behavior sanitizers. That covered small and
capital letters, digits, signs, Backspace and Return, reading only part of what was typed, and typing more than is kept.
`nshvc_text_read` gives the same as before beside it. I tested Android's table of keys the same way.

The iOS host compiles in a converted game, and the Android host compiles on its own. I haven't run a real phone's keyboard on either.

### 6.28.2: cheaper Mode 7

I ran a flight over a turned ground with run-ahead on an iPhone 15 Pro Max at 2796 x 1290. The GPU's time a picture went from 25 ms to
6, and the pictures from 40 a second to 120.

The 121 feature scenes on Metal gave 117 matches, 0 failures and 4 KNOWN, as before. Only two of them differ from 6.28.1's pictures,
by 1 of 255 in 47 bytes and 39 bytes. `m7check` gives 6.28.1's numbers to the last digit it prints. `palettes`, `subpixel` and
`whole_map` pass.

I compared 16 pictures of a converted game's flight, its globe and its flat map, in both orientations. At most 125 of 3.6 million
pixels differ, by 2 of 255 at most.

The program is written for all four backends, and it's the only one of their 22 that changed. On Windows (AMD), with Direct3D 11 and
12, the rotated, clear and tile 0 scenes are within 1 of 255 of Metal's, except for 3 pixels of the last. `palettes`, `subpixel` and
`whole_map` pass there too. I haven't run it on Vulkan.

### 6.28.1: a finger's short taps

I ran the engine's input on its own with made-up fingers, under the address and undefined-behavior sanitizers. I tried a tap between
two updates, a tap beside a finger that stays, a finger that lands again under the same id, four at once, and a finger that lasts.
The input code before this version loses the first, the second and the last. I haven't run a real touch screen.

### 6.28: run-ahead (docs/api.md section 1.1)

I ran `tests/scenes/ahead.py` headless on Metal. It plays 400 updates of a made-up world that changes every kind of object, with 1, 2
and 3 steps ahead, and compares that with a run without them:

- The real world after every update is the same, and so are the messages to the music code and the save.
- Wherever the devices didn't change, each picture is the one from that many updates later.
- With every step stopped, the pictures are the ones without run-ahead.
- It's all the same under the address and undefined-behavior sanitizers.

I took out each undo in turn (tiles, maps, images, meshes, palette, overlays, lists, ids, messages), and the test failed each time, as
it should.

The real-time loop on the null host gave the same real world over 400 updates with 0, 1 and 3 steps ahead. Without run-ahead, the 121
feature scenes at 6 pictures each, and the engine's other checks except `m7check` and `cost`, are the same as 6.27's on Metal. The
engine compiles for Windows with mingw.

I haven't run it in a converted game, in a window, or on the other renderers and hosts.

### 6.27: a controller's short taps (`nshvc_input.controller[].pressed`, `.released`)

I ran the engine's input on its own with a made-up controller. I tried a tap between two updates, a press that lasts, a button let go
and pressed again, a controller that's holding a button as it connects, one that goes and comes back, and another device at its index.

I also ran Secret of Mana headless, driving its name screen with presses in the engine's input the way a controller gives them.

The engine compiles on macOS. I haven't run a real controller on any host. I also haven't run the other hosts. Their own code is
unchanged, but it's now called from the system thread too.

### 6.26: a plane of the whole map (`nshvc_mode7.whole_map`)

I ran `tests/scenes/whole_map.c` headless on Metal. It uses a map of 256 x 256 tiles, seen past the console's plane, repeating at its
own size, drawn smaller than its texels, and changing to the console's plane and back.

I drew the 121 scenes at 512 x 448, and the Mode 7 ones at the console's size and at three times it, with the test build of 16
December and with this one. They're identical, and `m7check`'s numbers are the same.

The Vulkan, Direct3D 12 and Direct3D 11 programs are made from the same sources, and those renderers compile. I haven't run them.

### 6.25: a picture of draw lists alone (`nshvc_picture_lists`)

This puts a game's lists into the window one over another, with none of the console's picture model (`docs/api.md` section 3.8). It's
for Stunt Race FX, whose 2D is its own drawing. A renderer gained one depth state, written without a test, to give each list the whole
of the depth.

It compiled on macOS (Metal), and the Vulkan, Direct3D 12 and Direct3D 11 renderers compiled with mingw. I haven't run it.

### 6.24: plain PCM (`nshvc_music.mix`)

I ran Stunt Race FX with the game making its own sound (its own voices in PCM, `src/audio/synth.c`) through `mix` alone, with no voice
calls and no tick. Headless on Metal, I made `--sound` captures of:

- The attract demo, 4,000 updates.
- A race and a Battle Trax race with the throttle held, 3,600 and 2,400.
- The title's menus, 2,400.

Compared with the same game on 6.21's voices, the same sounds come at the same times, and the spectrum is within 0.3 dB on average
over a 2 s window.

A game without `mix` is untouched. That game's earlier build, which is all voices, gives an attract capture on 6.24 that's 6.21's
byte for byte. 6.24 was merged over 6.22 and 6.23, which don't touch the sound. The merge compiled, but I haven't run it.

I haven't run a device's output (it's the same mixing, then the resampler that carries the voices). I also haven't run Windows, Linux,
iOS or Android, or a game that uses voices and `mix` together.

### 6.23: two pictures in flight

The game updates and draws picture N+1 while N is recorded and on the GPU. Here's how each renderer does it:

- Metal, Vulkan and Direct3D 12 keep two frames' buffers. Direct3D 12 also keeps its command allocators and shader-visible heaps.
  Vulkan also keeps its command buffers, fences, acquire semaphores and descriptor sets.
- They let go of a target or texture only once the GPU is past every frame that could use it.
- Metal's texture writes are blits in the frame's command buffer.
- Direct3D 11 with no window waits for the frame two before.

I ran it headless on Metal, and on Vulkan through MoltenVK, against 6.21 built from the same tree. The 121 scenes (`scene_player`, as
many pictures as each has references) and Stunt Race FX courses 0 and 12, 500 pictures each at 960 x 540, are identical. That's all
1146 pictures on each. I ran the two courses again on Metal and they're identical too.

I also timed Stunt Race FX on an M4 Pro:

| Run | Before | After |
|---|---|---|
| In a window, full screen at 5760 x 3240 (`SRFX_PROFILE=1`), pictures a second | 60 | 60 |
| The same, the render thread's time a picture | 14.8 ms | 16.7 ms |
| Headless at 2560 x 1440 (`RR_DRAW=1`), pictures a second | about 600 | about 750 |
| The same, time a picture | 1.67 ms | 1.32 ms |

The render thread no longer waits for the game's 1.9 ms of draw and build.

The engine's tests (except `m7check.c`, as before) and Stunt Race FX for Windows (Direct3D 12 and 11 in one program) compile and link
with mingw, and so does the engine for Windows on Vulkan.

I haven't run Windows, or Direct3D 12 and 11 at all. I haven't run Vulkan under the validation layers or on a GPU of its own, or the
GPU this is for, an i7-1280P's Iris Xe on battery.

### 6.22: cheaper fragment stages

A game's shader (`tools/nshvc-shaders`) now works out the pixel's palette version once in `main`, where its image is indexed. Before,
it did that in every `nshvc_image` call. Stunt Race FX's ocean reads its header texel by texel, about 20 calls a pixel, and each one
copied the row's lookup.

`list_fs.glsl` does it once a pixel where it was once a texel. `maths.glsl` takes a short path with the same values when no hires row,
no dimming and no other screen's pixel is involved. That's every 3D draw of a race picture: the fixed color, prevented inside the
color window.

I took measurements while making this change, on an M4 Pro at 5120 x 2880 with other programs on the GPU (`RR_DRAW=1`, the GPU's time
a picture, noisy by about 0.3 ms). Course 8 took 3.4 ms a picture before, and about 2.7 ms with the palette's version worked out once.
The color math is about 0.5 ms of what's left, and I didn't see the short path cut that on this GPU.

After the change I only ran one macOS build of Stunt Race FX against it. The engine and the game's shaders compile. I chose not to run
the 121 scenes against 6.21, the courses' pictures, the GPU's time after the change, the Windows cross-build or the Iris Xe.

### 6.21: a list's own depth in the picture's pass

A reversed list with a depth of its own, at the picture's samples and on the main screen alone, is now drawn first in the picture's
pass. It used to need a window-sized target of its own. In a one-player race of Stunt Race FX the 3D is a list like that, so a race
picture goes from two 4x window-sized targets to one.

Headless on Metal at 960 x 540, the 121 scenes drawn by 6.20 and 6.21 are all identical, and the same goes for Vulkan through
MoltenVK. `depth.c` and `mesh.c` pass on both, with pictures identical to 6.20's. One of `depth.c`'s pictures takes the new path.
`to_image.c` and `feature.c` fail on this machine the same way they do with 6.20, on the same lines.

I ran Stunt Race FX courses 0 and 12, 500 pictures each, and 496 of them take the new path. Compared with 6.20, 0.39% and 0.08% of
pixels differ, by 5 levels at most, at the 3D's edges. The color math there now runs on each sample, where it used to run on the
pixel the samples were mixed into.

At 2560 x 1440 on an M4 Pro (`RR_DRAW=1`) the GPU's time a picture is the same within its noise, 1.0 to 1.8 ms either way, because
Apple's GPUs resolve on chip.

Stunt Race FX and the engine's tests for Windows (Direct3D 12 and 11 in one program) compile and link. `m7check.c` doesn't build with
mingw, as before.

I haven't run Windows, or Vulkan on a device whose depth was 24 bits before (MoltenVK on Apple's GPUs has none), or the GPU this is
for, an i7-1280P's Iris Xe on battery.

### 6.20: 4 samples, and bare sub screens left out

I ran Stunt Race FX's title and courses 0, 3, 8 and 12 headless on Metal at 960 x 540, 500 pictures each, hashed before and after. The
title and courses 0, 3 and 12 are identical. Apple's GPUs had no 8x, and the bare sub screen's math is the fixed color's own. Course 8
differs between two runs of the same engine, so it says nothing.

The 121 scenes drawn by 6.19 and 6.20 on Metal are all identical. Stunt Race FX for Windows (Direct3D 12 and 11 in one program)
compiles and links.

I haven't run Windows, or any Intel or other GPU that had 8x. That's where the change is meant to show. Stunt Race FX ran at about 20
pictures a second at 2560 x 1440 on an i7-1280P's Iris Xe on battery, and a race picture there goes from three 8x window-sized targets
to two 4x ones.

### 6.19: the Direct3D 11 renderer

I cross-built this with mingw-w64 on macOS: the engine's tests and Stunt Race FX, each one program holding both Direct3D renderers. I
ran them headless on Windows 11 in a virtual machine given part of an AMD RX 6950 XT, once with `NSHVC_D3D=11` and once with
`NSHVC_D3D=12`.

On each, the 121 scenes against bsnes gave 117 matches with the 4 KNOWN differing as before, and `mesh.c`, `depth.c`, `feature.c`,
`to_image.c` and `sprite_y_sub.c` pass.

Both stages of every engine program, and every game and example shader, compile with Windows' own `D3DCompile`
(`d3dcompiler_47.dll`). The shaders (`NAME.hlsl50`) are Stunt Race FX's seven, comet's moon, and the scenes' pixel, texel and tint.

Two things in `mode7.frag` failed there, and I changed them:

- An array in a struct was written at an index known only as it runs (fxc: "not natively addressable").
- Once the arrays were gathered apart and copied in whole, weights read back as 0 in some pixels of `mode7-line-matrix`, different
  ones each run. The cover is now kept in the shader's own variables.

With that change, Metal, and Vulkan through MoltenVK, pass the 121 scenes as before (117, the 4 KNOWN), and `m7check` measures the same
on Metal as the build without it.

I ran Stunt Race FX headless for 3600 updates (the title and the attract mode's race) and kept every picture. Each renderer gives the
same pictures run after run. Direct3D 11 and 12 give the same first 1457. After that the race's 3D differs at polygon edges and in
textured objects, the way Metal's and Direct3D 12's do. At frame 2400, Direct3D 11 differs from Metal in 779 pixels, 56 of them by
more than 8 levels. Direct3D 12 differs from Metal in 2734 pixels, 1662 of them by more than 8 levels.

The first run compiles the engine's programs in 2.9 seconds on 8 threads (3.9 on one core). A later run opens in 0.3.

I haven't run:

- Direct3D 11 presenting to a window (the swap chain).
- The fallback from 12 to 11 on a computer without Direct3D 12. The test machine has it, so only `NSHVC_D3D=11` chose 11.
- A GPU of feature level 11_0.
- Vulkan on Linux, Android or Windows with the new `mode7.frag`.

### 6.8: sprite palettes of any number

`tests/scenes/palettes.c` covers sprite palettes 8, 100 and 70000, the palette's last entry, unwritten palettes, color math, line
changes past entry 255, and incremental page writes. It passes on macOS Metal, on Vulkan through MoltenVK, and on Direct3D 12 on
Windows 11 (AMD RX 6950 XT, cross-built with mingw). All eight pictures are identical on the three. `depth` also passes on Direct3D 12.

Compared with 6.7, the shots of comet, depth and mesh are byte-identical on Metal. So are the palette 0-7 regions of the new check,
with color math and a base-palette line change.

The sprite programs' DXIL was rebuilt with a newer dxc than the rest's, and it runs. I haven't run the scene suite against bsnes, or
Aladdin.

### 6.7: blanked lines, and offset-per-tile by mode

The Aladdin conversion found these two by replaying its recordings (its `docs/aladdin/native/CHECK.md`), headless on Linux (Vulkan,
dzn).

**Offset-per-tile.** It was applied on lines that a line change had put in a mode without it, because `opt_on` in `compose.c` didn't
look at the line's mode. Aladdin's act 7 shows its HUD in mode 1 and switches to mode 2 at line 44, and BG1 took BG3's HUD words as
offsets in 25 of 145 pictures. It now applies only in modes 2, 4 and 6.

**`blank_hides_sprites` in `nshvc_limits`.** The console finds a line's sprites during the line above, and finds none while blanked.
The title's first line after forced blank showed a sprite's row in 2 of 198 pictures.

I added two scenes, `line-blank-sprites` and `offset-per-tile-line-mode`. On 6.6 they differ by 19 and 23,980 pixels, and on 6.7 they
match. All 118 scenes on 6.7 gave 114 matches, with the 4 KNOWN differing as before and no other picture changed.

I compared those through the core's gamma, because that run's core, the Aladdin project's bsnes, draws its colors through a gamma of
1.5. Through the gamma, 6.6 gave 112 matches and the same 4.

Aladdin's replays on 6.7 gave 145 of 145 for act 7 and 196 of 198 for the title. The 2 are Mode 7 drawn smaller than its texels, which
is filtered by design.

I haven't run the scenes on Metal, Direct3D 12 or Vulkan on Windows, or Stunt Race FX. That game doesn't set the new limit, so 6.7
changes nothing it draws unless a line change puts a layer with an offset map in a mode without offsets.

### 6.6: `nshvc_voice_sample`

I ran `tests/scenes/voice_sample.c` headless on Linux. A voice is given a second sample while it plays its first. Its level, output
and end flag are the same in each of 64,079 samples as those of one sample made of the first's blocks and the second's looped ones. A
control voice left on the first differs in 58,016. The run's left and right, which are the two voices, are the same in all 64,080
samples.

Aladdin is the first game that needs it. Its driver sets a voice's source about 8 ms before its key-on.

I haven't compared the other examples' sound before and after. A game that only keys on sees a change only if its old sample ends in
the one or two samples between the key-on call and the key-on. There the voice now goes into the new sample's loop, as the DSP does.

### 6.5: full screen

I haven't run anything for this one yet. It compiles on every host and renderer: headless, macOS and iOS on Metal, Windows on Vulkan
and Direct3D 12, Android on Vulkan, and Linux on Vulkan.

Linux's full screen follows gamescope's source, which sizes a game's window to the display when it asks for
`_NET_WM_STATE_FULLSCREEN`. I haven't seen it on a desktop or a Steam Deck.

The window is shown once the game's `init` returns, so a game that asks for full screen there opens in it. On macOS the window is
shown first and then moves, because AppKit doesn't reliably give a window that isn't on screen yet its own full-screen space.

### 6.4: `nshvc_pixel()`

I ran `tests/scenes/pixel.c` headless, at the screen's size and letterboxed in a window of another shape. It passes on Metal, Vulkan
on Linux (dzn, AMD), and Direct3D 12 and Vulkan on Windows (AMD).

A game's shader that writes the pixel's place gives each pixel its own place in the list's pixels. That holds for triangles, lines, an
image, a mesh, a mesh cut at the near plane, and lists with a depth or samples of their own or a size that isn't the picture's.

`feature.c`, `depth.c`, `mesh.c` and the 116 feature scenes are unchanged by it.

### 6.3: a list's depth state

I ran `tests/scenes/depth.c` headless, and it passes on Metal, Vulkan on Linux (dzn, AMD), and Direct3D 12 and Vulkan on Windows (AMD).
It covers:

- The faces a cull mode leaves, for both windings, through `nshvc_draw_tris` and `nshvc_draw_mesh`.
- In both depth orders:
  - A coplanar face shown everywhere with a bias of 1 and a slope of 1, while a farther one stays hidden.
  - A see-through face that keeps the depth, letting what's drawn after it and behind it show.
  - The later of equal depths, the near-plane cut, a floor passing behind the eye, and a mesh against a wall of triangles.
- A list between two tile layers with a window, which is composed in its place.

With a depth of its own and 1 nearest, two faces 0.01 apart at Z = 17,000 (z = 256 / Z) are told apart at every point, through
triangles and through meshes, in either drawing order. With 0 nearest the same pair isn't told apart and the later one wins, as the
arithmetic says.

`mesh.c`, `feature.c` and the 116 feature scenes are unchanged by it.

I haven't run the fallback where a Vulkan device has no 32-bit float depth, or measured what a list's own depth costs (a window-sized
pass a picture).

### 6.2: instanced meshes

I ran `tests/scenes/mesh.c` headless, and it passes on Metal, Vulkan on Linux (dzn, AMD), and Direct3D 12 and Vulkan on Windows (AMD):

- The same triangles through `nshvc_draw_mesh`, and through `nshvc_draw_tris` projected by the test, differ in 0 pixels. That's
  straight on, and with a turned camera and an eye off the origin.
- A mesh half behind a wall of triangles is hidden where it's behind.
- A mesh is cut at the near plane, and a floor passing behind the eye shows only its part ahead.
- A rewritten mesh shows its new colors, and an unwritten one is unchanged.
- 4,096 instances go in one call.

The 116 feature scenes are unchanged by it.

I timed the whole picture with `cost.c` on Metal at 5760 x 3240, unpaced:

| Instances | Triangles each | Time |
|---|---|---|
| 1,000 | 100 | 1.3 ms |
| 1,000 | 1,000 | 4.5 ms |
| 3,000 | 1,000 | 10.3 ms |

I haven't run a mesh with an image or a game shader as its material, or a GPU without clip distances (the mesh program is left out
there, and the engine says so). I haven't measured its speed on Vulkan or D3D12.

### 6.0: the renderer

**The feature scenes.** I ran 116 of them headless, with no window shown, at the console's own size. They're drawn through the engine
and compared byte for byte with the same scenes run in bsnes, on four paths: Metal, Vulkan on Linux (dzn, AMD), Direct3D 12 on Windows
(AMD) and Vulkan on Windows (AMD). On each, 112 match, 0 fail and 4 are KNOWN. Those 4 are the Mode 7 scenes that are rotated or
scaled, and the one whose scroll changes by two texels a line. The engine's anti-aliased picture is meant to differ there.

**`m7check`.** On Metal, these are the worst and mean differences a color channel from the exact area mean of the console's lookup, on
random texels. No tolerance is set.

| Scene | Size | Worst | Mean |
|---|---|---|---|
| rot | 256 x 224 | 28 | 2.22 |
| rot | 768 x 672 | 34 | 1.14 |
| clear | 256 | 27 | 0.41 |
| clear | 768 | 29 | 0.15 |
| tile0 | 256 | 21 | 0.39 |
| tile0 | 768 | 23 | 0.14 |

Its reference proof, the console's one-point lookup against bsnes, matches on every pixel of the three rotated or scaled scenes.

**Speed.** I ran `tests/scenes/cost.c` on Metal with the GPU kept busy at 5760 x 3240, before the pixel clean-up, after it, and after
solid sprites. Times are in ms:

| Case | Before | After clean-up | After solid sprites |
|---|---|---|---|
| Four mixed tile layers | 4.08 | 3.39 | 3.41 |
| Four solid tile layers | 1.29 | 1.13 | 1.13 |
| Color math | 2.82 | 2.61 | 2.60 |
| See-through sprites | 1.49 | 1.58 | 1.59 |
| Solid sprites | 1.70 | 1.77 | 1.02 |

See-through sprites came down to 1.00 once each sheet kind had its own program. Solid sprites later came down to 0.68.

**Mode 7 smaller than its texels.** This is plain arithmetic on the plane's levels. The smaller levels are made with the rounding done
in the shader (the mean of four, rounded half up, written as k / 255), so the 8-bit conversion has nothing to decide. Before that, the
GPUs' own rounding of a tie differed by 1 of 255 in about 52,000 bytes of the scroll-by-line scene between Metal and AMD, where their
own filters had differed freely. With it, that scene on Vulkan on Linux (dzn, an RX 7900) differs from Metal's in 24 bytes, each by 1.

On Windows (an RX 6950, Direct3D 12 and Vulkan alike) it still differs from Metal's in 5,015 bytes, 1,713 pixels in pairs along a row,
by up to 14 of 255. That isn't a fault. It comes from the picture's samples a pixel: that GPU has 8, and Metal's and dzn's have 4.

Where Mode 7 smaller than its texels covers a cell with a see-through texel, the pixel's share of the plane is given as a number of the
pixel's samples, and the rest show what's behind. A cell that's 239/255 covered is 4 of 4 samples there and 7 of 8 here. One that's
223/255 covered is 3 of 4 and 7 of 8. Every differing pixel is a cell like that. I worked one pixel by hand, and it's 7/8 of Metal's
color and 1/8 of the backdrop, to the unit.

So that share is exact to within half a sample. With 4 samples that's an eighth of the difference between the plane's color and what's
behind it, and with 8 it's a sixteenth. Blending those pixels after what's behind them is drawn would make it exact on every GPU. I
chose to leave it as it is (2026-11-13).

**iOS Simulator.** The example game runs there. I looked at its picture in both landscape turns, and it's the one the Mac draws of the
same game.

**Android emulator (Vulkan).** I looked at the example game there too. Its picture is the Mac's of the same game, upright and turned a
quarter either way. A turn used to leave the picture stretched about one time in three, because the swapchain was made while the
surface still gave its old size. Now the swapchain is made again until the surface agrees with the window, and 12 turns in a row came
out right.

### What I haven't run

This list was written for 6.0. Some of it has been run since, in the records above: a game in a window on macOS (6.23, 6.34), one on
Windows and Linux (6.31), and one on an iPhone 15 Pro Max (6.28.2).

- A picture shown in a window on Windows or on Linux. The two test machines had no desktop signed in to open one on. The Windows and
  Linux hosts compile, and nothing of them has been seen on a screen.
- A real phone.
- A whole game on 6.0 or later.

The D3D12 shaders (`rr_dxil.h`) are regenerated only where `dxc` exists.

This older record still stands too: I haven't run D3D12 presenting to a window, because the test machine lacks the swap-chain library
it needs under Wine. I haven't run a real phone, iPhone or controller, or touch input.

### What I haven't measured

- The picture's speed on any platform but Metal.
- Hires, interlace and the turned display on Vulkan and D3D12, beyond the scenes above.
- Speed on the minimum-spec machines decision F names.
- Speed per thread on platforms other than macOS.

### What's still open

The four KNOWN Mode 7 scenes have no pass mark. `m7check` measures them, but nothing holds them to a number.

The engine's own shaders are compiled into each backend when the engine is built, so the renderer below `rr.h` isn't built apart from
them. Its kept picture target has had no use since interlaced screens are drawn progressive (6.37).

Nothing in the picture is drawn blended. A see-through pixel of a draw list, of a list placed from its own pass, or of Mode 7 is a
number of the pixel's samples, one step a sample. So a fade is stepped, and two GPUs with different sample counts differ a little
there.

I had real blended drawing designed, written and compiled: a blend setting for a list's draws, and a last blended phase of the same
pass for see-through pixels, Mode 7's included. I shelved it before it was run (2026-11-13), and it isn't in this tree.

### Older results

The results below about speed or whole games are from the renderer 6.0 replaced, and say nothing about this one.

- **Feature scenes:** `tests/scenes/scenes.py` makes each scene twice from one description, a test ROM run in bsnes and a scene file
  the engine plays headless at the console's size. They have to match byte for byte. This is for the console's rules: what a layer, a
  blend, a window or a line change produces. It isn't for the window's resolution, where the engine draws natively and no emulator
  exists to compare with. A scene that differs by design is listed KNOWN and reported that way, never as passing.
- **Feature game:** it passes on Metal, Vulkan, Linux, D3D12 headless, the Windows host on Vulkan under Wine, the Android emulator and
  the iOS Simulator.
- **A full game converted to the API:** it's in `examples/`, with no imitation hardware left. See the conversion guide.
  - Attract frames that line up match the ROM in bsnes byte for byte.
  - Dungeons, the world map, game over, boss scenes and the credits match its previous renderer, apart from the timing of its 3D
    polygons.
  - One scene, save and quit, ended differently from that reference, in the game's logic. I haven't explained it.
  - A run gives the same picture on macOS, Linux, D3D12 headless and the Windows host under Wine, and in real time on macOS, Linux,
    Android and iOS.
- **Sound:** the voices match the old mixer, itself held to bsnes, on 1.28 million samples with echo writes switching, and on 1.9
  million before that. Its music isn't aligned with the ROM's, so it's compared only in loudness.
- **Speed:** at most 7.9 us of engine work a picture on an Apple M4 Pro, against the 30 us target, which was set on another machine.
- **Example and kit:** `examples/comet` builds with one command for every platform. On Linux that needs the shader tools installed.
  `tools/nshvc-check` compares a converted game's sound with its ROM's in bsnes.
- **`dxc`:** Homebrew has none. `tools/nshvc-shaders` and `src/render/shaders/build.sh` use `DXC`, then `dxc` on the PATH, then
  `build/tools/dxc/bin/dxc`. That last one isn't in git. Build it from DirectXShaderCompiler source and place it there with its
  `lib/libdxcompiler`.
- **Rules:** see my standing instructions.
- **Build on Windows:** MSYS2 UCRT64 with GCC, CMake and Ninja, then `tools/nshvc-build windows path/to/game`.

## 1. What nativeshvc is

> nativeshvc is a native engine for decompiled SNES games. It provides what the SNES provided, natively, with zero
> emulation. A game uses it once its C is converted to native code calling nativeshvc's API. Games that are not converted
> can still be played from their original ROM in any emulator.

It is to decompiled SNES games what Unity is to its games: a comprehensive engine. Games are written against one API and build for
every platform it supports.

## 2. My direction (2026-11-06 to 08)

- Native, not emulated: graphics on the GPU, logic on the CPU, memory in RAM, audio on native audio, input native and mapped
  automatically, storage on the drive.
- "a cmprehsensive 'engine' like how Unity is a comprehensive engine."
- "If the games are having to do unique things for each platform, and they don't just work out of the box, then our
  architectur eis wrong."
- True multithreaded. No stops without a reason the game can see.
- "There would be no 'original' or 'enhanced'. It would just be the true native library, and the game would utilize it as
  it chooses too. No faked timing, no hardware emulated."
- No console speed. A game with speed limits in its code fixes its code. Anyone who wants the game as it was has the assembly and
  bsnes.
- The SNES's split stands: the console provides the pipeline, and the cartridge brings its own chips.
- nativeshvc is done first and completely, on a new branch. Then the first game gets done on its own. Old and new never live side by
  side. No shims, no hacks, no shortcuts.

## 3. Principles

1. **The engine does what the console did. The game does what the cartridge did.**
2. **The game says what it means,** through plain calls. It never names a register, address or hardware port.
3. **The engine owns the loop** and calls the game at set points. It never interrupts the game.
4. **No platform code in a game.** If a game needs some, the engine lacks something, and it's added to the engine.
5. **Zero emulation.** No bus, registers, emulated processor, chip model, DMA or HDMA engine, interrupt or console clock. The engine
   follows the SNES's rules for how things look and sound, because those rules are the console's output.
6. **No console speed.** Time is real time and the game's chosen update rate.
7. **No modes.** The SNES's limits are settings a game chooses.
8. **Threads by design.** Work passes between threads as finished results and messages, with no shared clock. The same input gives the
   same state on the same platform. What the game introduces itself is its own responsibility. I don't promise identical results across
   platforms, same as Unity or Unreal. The engine always works this way. It isn't a mode.
9. **The GPU makes every pixel.**
10. **Any platform with a programmable GPU can be added cleanly,** through one host interface and one renderer interface.
11. **Low specs first.** The engine runs correctly on one core and uses more when they're there. Its core picture and sound need no
    compute shaders and little memory. Higher demands come only from features a game chooses (decision F).

## 4. What the engine provides

| Area | Provides | Replaces today's |
|---|---|---|
| **Loop and time** | Calls the game's update at the rate it chooses. Calls the game's draw once per picture, as often as the display allows, and tells it how far it is between two updates, so the game says where things are. The engine interpolates nothing itself, because only the game knows what moved | Coroutines, interrupts, waits, the master clock, the cost profile |
| **Threads** | System, game, render and audio threads, and a job pool for the game's own work, joined in a fixed order | One thread |
| **Picture** | Layers, tiles, maps, palettes, sprites, windows, color math, mosaic, Mode 7, hires, interlace, direct color and offset-per-tile. Any screen size, more layer and sprite space, and high-resolution art. The SNES's limits are settings | PPU registers, VRAM ports, the line record, the extensions |
| **Per-line changes** | A table of values by line, with an optional split at a column | HDMA, raster interrupts, mid-line writes |
| **Drawing pipeline** | How a game's own drawing, such as its chip work or 3D, reaches the screen. It has polygons, lines and images with depth. It has instanced meshes: a model kept on the GPU, drawn at many places and projected in the vertex stage. It has per-list depth state: culling, bias, a kept depth, and a depth of its own with either end nearest. All of it is drawn natively straight into the frame at the window's resolution, in a layer's place among the layers and sprites | The chip connector, the lent GPU device, GPU canvases and handles |
| **Shaders** | Games' own shaders in one engine shading language (decision B), compiled by the engine for every backend. Effects the SNES didn't have, such as water, are the game's, written in that language | Games' own per-platform shaders |
| **Display** | Any window size and shape, sharp scaling and Mode 7 anti-aliasing, on the render thread | Presenting on the game's thread |
| **Sound** | Sample loading. Voices with pitch, volume, envelope, noise, echo and FIR. The SNES's sound rules, mixed at 32 kHz by default (what you hear is made at 96,120 Hz since 6.36). An audio thread that calls the game's music code at the rate it chooses. Output to the system's audio. A one-way queue from the game's logic to its music code. The 8-voice and 64 KB limits as settings. Music code on the audio thread must never wait, lock, allocate or block, or the sound breaks up, and the engine reports any call that would | The SPC700, ports, timers, boot protocol, sound RAM, register-level DSP |
| **Input** | Every device as the device has it: keys, pointer, every finger, and each controller's buttons, sticks and triggers, with each key and button named the way it's labeled. The game maps them to its own controls, on-screen controls included | Ports, latches, bit protocols, SNES buttons and bindings in the engine |
| **Saves** | The game's own save files, stored natively in the system's save folder and written off the game's thread. The game decides what to save, when, and in what form. There are no save states. Rewinding to any instant is an emulator feature, and neither Unity nor Unreal has one | Battery RAM mapping, `.srm` files, `fork` and replay states |
| **Game data** | Packages whatever assets the game's project contains into its build, and loads them on every platform, including inside app bundles. Where the game's data comes from is the game's concern | `rom`, `rom_pages` and `rom_read` |
| **Profiling** | Per-thread timing tools on every platform, so a game can keep to its own budget | |
| **Hosts** | Every supported platform. A game never sees which | |
| **Build** | One command that names a platform builds and packages a game, with its icon and resources | Each game's build and packaging scripts |
| **Integration kit** | A conversion guide, a hardware-touch finder, a checking setup against bsnes, and a complete example (section 6) | The single-prompt integration |

## 5. What the game brings

- **Its logic,** as native C with typed data and plain arguments.
- **Its art, samples and data.**
- **Its music code and songs,** in its own format, running on the audio thread and calling voices.
- **Its chip's logic,** as native C feeding the drawing pipeline.
- **Its choices:** update rate, screen size, which limits to keep, and which parts of the engine to use.

The engine requires a game's hardware-facing code to be converted: hardware access, interrupts, sound driver and chip code. My
zero-emulation rule also requires its internal register style to go. That's the `cpu` register file, flag helpers and data at SNES
addresses.

## 6. Integration

Here's how a decompiled game becomes a native game on the engine:

1. **Find.** The hardware-touch finder lists every register access, DMA, interrupt, wait and port use in the game's C.
2. **Translate.** The conversion guide maps each one to what it meant and the engine call for it. For example:
   - A scroll register write becomes a layer scroll.
   - An HDMA color table becomes a per-line table.
   - An interrupt that blanks and uploads becomes work in the engine's frame call.
   - A DMA to video memory becomes a tile load.
   - Port traffic to the sound driver becomes a message to the game's music code.
3. **Convert sound and chips.** The music code drives voices, and the chip code feeds the drawing pipeline.
4. **Clean up.** The register style goes from the game's internal code.
5. **Check, after every area.** The checking setup compares what the game plays with the original running in bsnes. What it shows is
   looked at, and the feature scenes hold the console's rules for a picture to bsnes.

The first game, once it's converted, is the worked example of every kind of change.

## 7. What goes, and what it costs

These go: the bus, registers, DMA and HDMA engines, modeled interrupts, the master clock, the SPC700 and its ports and boot protocol,
the chip connector, coroutines, the lent GPU device, the cost profile, Original and Enhanced modes, `fork` states, and the checks of
what goes. A tag, `exact-console-3.0`, marks the last register-level console, for history. Nothing builds against it and I'm not
maintaining it.

Here's what that costs:

- No decompiled C runs without converting it. The single-prompt integration goes.
- The claim of matching bsnes read for read, to the clock, goes. bsnes stays the reference for the rules: what a layer, a blend or a
  voice should produce.
- The original's slowdown is gone from native builds.
- No real game runs on the engine until the first game is converted. Recorded game data reduces that risk, but an API gap could still
  show up late. Filling one is a change to the engine's API, made properly.
- The engine pays off only if more than one game uses it.

## 8. The stages

The work is on one branch, `native-engine`, cut from `main`. `main` stays as it is until I approve a merge. Each stage deletes the old
code it replaces in the same change, so the branch never holds two versions of anything. Every test run and push needs my typed
approval, with its length stated first. Approving this plan requests the new tooling in stages 10 and 11, and nothing else.

### 0. Set up

Tag `exact-console-3.0` and cut the branch. Measure today's release-build frame costs for comparison (a run, on approval). Set the
minimum specs and overhead targets in decision F from that baseline.

**Done when:** the branch exists, the baseline is recorded here, and the targets are set.

**Baseline, 2026-11-08.** This is one approved run of `tests/scaling_check` on the register-level console at `9237dd7` (tag
`exact-console-3.0` plus documents only). It's a Release build, GCC 16.2 (MSYS2 UCRT64), headless, with no renderer and the sound
silent, on an Intel Core i7-1280P under Windows 11. The times are per frame, best of 5 batches of 200 frames:

| Scene | Time |
|---|---|
| Idle | 83.1 us |
| Display | 59.0 us |
| NMI and joypads | 59.3 us |
| IRQ masked | 59.6 us |
| IRQ | 56.4 us |
| An HDMA byte each line | 82.6 us (0.119 us a line over the display's) |
| A frame alone, and among 100 | 55.9 us, 57.2 us |

0 checks failed. Idle measured slower than display, which runs more, and this run doesn't say why. The check measures idle first, so a
start-up effect is one possibility, but that isn't established. Drawing and a sound driver aren't included.

**Target, which I approved 2026-11-08 (decision F).** The engine's own CPU work per frame at the original resolution, on the game's
thread, is at most half of today's display figure on this machine (30 us). A machine with about the power decision F names is roughly
30 to 50 times slower per core, and there it should stay well under 2 ms of a 16.7 ms frame. That speed ratio is an estimate, not a
measurement.

### 1. The API

Write every call in section 4 as the contract, from the current feature lists and the first game's measured use (appendix A). No
register name or address appears in it.

Write the API's stability rules with it: version numbers, what a minor release may add, and that only a major release may change or
remove anything a game relies on. I approved those on 2026-11-08.

**Done when:** every current console and extension feature maps to a call, or is listed here as retired with the reason. The stability
rules are written, and I've reviewed both.

### 2. Loop, time and threads

**Build:** the loop, the two rates (the game's update and its draw, as section 4 defines them), interpolation (the draw is told how far
it is between updates), the threads and job pool, and determinism, which is how it always works (principle 8).

**Delete:** `bus.c`, `dma.c`, `dispatch.c`, `coro.c` and its assembly, `jump.h`, `wide.h`, `snes.h`, `snes_internal.h`, `machine.h`,
`spc.h`, `cart.h`, `hw.h`, the cost profile and `tools/nshvc-profile`.

**Done when:** a test game runs at its chosen rate, no game code is entered except at the set points, and repeated runs under varied
thread timing give identical state.

### 3. Picture and display

**I replaced this in 6.0 (2026-11-10).** The first build of this stage drew the console's picture by running its rules per pixel in a
shader, and composed draw lists afterwards per window pixel. That was emulation, and it was slow: 45-60 ms a frame on an iPhone 15 Pro
Max once a draw-list layer existed. It's gone. This is what's in its place:

1. **A native renderer at the bottom** (`src/render/rr.h`). It has textures, render targets, depth, stencil, blend state, instanced
   draws and programs, and it knows nothing of any console. It runs on Metal, Vulkan and D3D12.
2. **The engine's standard capabilities on it** (`src/engine/compose.c`, programs in `src/engine/shaders`). All of it is at the
   window's resolution, with texels sharp and edges smoothed by the picture's samples a pixel (4 where the GPU has them, else fewer; 8
   before 6.20).
   - Tile layers are instanced tile quads, with the map read in the vertex stage. Mosaic is instanced blocks. Sprites are instanced
     quads.
   - Priorities are depth. Windows are stencil, from the window edges.
   - Per-line changes are strips of rows drawn with their own values. A draw list's or the sprites' strips of one state are drawn once
     and kept to them by stencil.
   - Color math, brightness and blanking are done where a layer's color is written, from the other screen's pixel, exactly as the SNES
     defines them. Hires is done by a stencil bit.
   - An interlaced screen is drawn progressive, every row in every picture (6.37), in one pass into the window like any other.
   - Mode 7 is a plane textured through its matrix, and the plane is drawn into a texture from its map. Where it shrinks, it's read from
     the plane's colors and their smaller levels by arithmetic in the fragment stage, with no GPU filter. The shader picks the level
     whose texels the footprint is no longer than, then takes each texel of it by its share of the footprint's area.
   - The Mode 7 plane is kept full size in its most-used palette and in the four other palettes with the nearest rows. Past those, a
     quarter-size plane in the row's palette adds its difference, so only that difference's finest detail is lost.
3. **Custom work through the lower API.** Draw lists, materials and game shaders are drawn straight into the frame in their layer's
   place, with depth.

**Build:** every picture feature in section 4, with video memory held on the GPU and only changes crossing. Also a D3D12 backend beside
Vulkan and Metal (decision D).

**Delete:** the OpenGL backend (`src/render/gl`, decision D), `ppu.c`'s registers, ports, line record, STAT77 and `cgram_target`,
`rr_image`, `rr_mode7`, `host_present`, `rr_m7_plane` and `rr_m7_tables`.

**Done when:** no code in `src` makes a picture pixel on the CPU or works one out per pixel from console state, the display can't hold
up the game, and every capability is drawn natively on every backend (Vulkan, Metal and D3D12).

### 4. Drawing pipeline and shaders

**Build:** the drawing pipeline in section 4, and the shading language (decision B) with its compilers for every backend. Lists are
built with jobs and drawn on the GPU on every backend.

**Delete:** the lent GPU device, GPU canvases, and overlay handles.

**Done when:** the feature check's draw lists, shaders, images and overlays match the values worked out by hand on every backend
(Vulkan, Metal and D3D12) with no CPU pixel.

### 5. Sound

**Build:** everything in section 4's sound row.

**Keep and adapt:** `mixer.c`'s arithmetic, without the read-clock tables, and `resample.c`.

**Delete:** `apu.c`, its ports, timers and boot protocol, sound RAM as an address space, and register-level DSP access.

**Done when:** given the same voice calls, output matches the DSP sample for sample. A test game's music code runs on the audio thread
at its chosen rate with no platform code, and the audio thread never waits on the game's logic.

### 6. Input

**Build:** everything in section 4's input row.

**Delete:** `ports.c`'s latches and bit protocols.

**Done when:** a game with no platform or device code plays with every device on every host.

### 7. Saves and game data

**Build:** everything in section 4's saves and game data rows.

**Delete:** battery RAM mapping, `fork` and replay states, and the ROM reading in `nshvc_cart`. Save states are removed.

**Done when:** a test game's saves write and read back natively on every host, and its packaged data loads on every platform.

### 8. Hosts

Every platform listed in decision C, and headless, runs on the new core, behind one host interface and one renderer interface. A new
platform implements those and nothing else. Linux and Android need new windowed hosts.

**Done when:** the same test game runs unchanged on each, and has been seen to on each.

### 9. Build

**Done when:** one test game's source, with no platform files, builds and packages for every platform with one command.

### 10. Checks

**Delete:** `tests/rom` replay, `ipl`, `waits`, `chip`, `chip_irq`, `hdma_bulk`, `scaling_check`, and every check of what was deleted
above.

**Build:**

- The feature check (`tests/scenes/feature.c`), against values worked out by hand.
- The feature scenes (`tests/scenes/scenes.py`), which compare the engine's picture of each console rule at the console's size with
  bsnes running the same scene, byte for byte. `m7check` and `cost` measure Mode 7's anti-aliasing and what the drawing costs.
- A converted game's sound, against bsnes running its ROM (`tools/nshvc-check`). A game's pictures are looked at, and aren't held to an
  emulator's.

Each check is shown able to fail first.

**Done when:** every check passes, on approved runs, on every backend (Vulkan, Metal and D3D12).

### 11. Integration kit

**Build:**

- The conversion guide, which maps every SNES hardware use to its engine call with examples, and sets out the audio thread's rules for
  music code.
- The hardware-touch finder.
- A reusable checking setup against bsnes for any game.
- A complete example game in `examples/`, using every part and replacing `hello`.

**Done when:** a reader with a decompiled game and the kit knows every change to make and how to check each one, and the finder lists
every hardware touch in the first game's current C.

### 12. Documents

Rewrite the README, contract and `nativeshvc.md` as the engine's, opening with section 1's statement. The preservation standard
becomes: the assembly and proven C are the record, and the native game is built from them on the engine. Remove
`lazy-console-design.md` and `cost-profile.md`, and update the playbook.

**Done when:** the documents describe only what exists.

### 13. Debugging tools

I asked for this to be done last (2026-11-08).

**Build:** tools to inspect a running game, on every platform. They cover each layer, sprite, palette, per-line table and draw list in a
frame, and each voice's sample, pitch and envelope.

**Done when:** each part in section 4 that a game feeds can be inspected while the game runs.

### 14. Finish

Measure release-build speed per thread on each platform. Audit `src` against principles 1 to 11.

**Done when:** the audit is clean, the engine's overhead meets decision F's targets on every minimum-spec machine, the profiling tools
work on every platform, and I approve the merge.

## 9. Decisions needed

I settled all of these on 2026-11-08.

| # | Question | Decision |
|---|---|---|
| A | Does the engine own the loop? Unity (`Update`, `FixedUpdate`), Unreal (`Tick`) and Godot (`_process`, `_physics_process`) all own the main loop and call the game. | **Settled, 2026-11-08.** Yes, the way they do |
| B | May games write GPU programs? Unity, Unreal and Godot all let games write shaders, but only in the engine's own shading language or material system, which the engine compiles for each platform's GPU. A game never writes per-platform GPU code. | **Settled, 2026-11-08.** Yes, the same way: one engine shading language, compiled by the engine for every backend. The SNES picture stays an engine feature. Effects the SNES didn't have, such as water, are the game's |
| C | Which platforms? | **Settled, 2026-11-08.** Windows, macOS, Linux, iOS and Android first, plus headless for checks. Any platform with a programmable GPU has to be cleanly addable, including Xbox, PlayStation and Switch, through one host and renderer interface. That's an architectural requirement. Console SDKs are under NDA, so their backends would be kept privately, as Godot's are, and I accept that |
| D | Does OpenGL need to stay? Vulkan covers Windows, Linux and Android, and Metal covers Apple. Unreal has dropped desktop OpenGL. Godot 4 keeps an OpenGL "Compatibility" renderer for low-end hardware beside its Vulkan one. | **Settled, 2026-11-08.** OpenGL is dropped. The backends are Vulkan (Windows, Linux, Android), Metal (macOS, iOS) and D3D12 (Windows, and the path to Xbox), which I added the same day. Because of decision F, the core picture must not need compute shaders, so a low-end renderer can be added later through the same interface, as Godot's is |
| E | Must a game drop its internal register style in the same conversion as its hardware-facing code? The engine never sees this code, so it's the game's decision. | **Settled, 2026-11-08.** Out of the engine's scope. The integration kit recommends doing it in the same pass. That touches each area once, it's what the zero-emulation rule asks, and shared register state such as `cpu` blocks a game's own use of threads |
| F | What are the minimum specs? | **Settled, 2026-11-08.** Very low for SNES games, roughly the power of a Windows 98-era computer with a programmable GPU, with higher specs only for features a game adds. So the engine has to run correctly on one core, using more when they're there. Its core picture and sound have to fit low-end memory and need no compute shaders. Its own overhead has to be small at the original resolution. Exact targets are set at stage 0, with the engine's profiler for games' own budgets |
| G | License | **Settled, 2026-11-08.** AGPL-3.0 stays |

I also settled on 2026-11-08 that saves are the game's own native files, with no `.srm` compatibility. Where a game's code and data live
is the game's concern, not the engine's.

## 10. After the engine: the first game

The first game gets its own branch, with a plan of its own, only after stage 13. Its record, the assembly and the proven C, stays
untouched, and the native game is converted from it. Where the game keeps that code is its own decision.

It isn't playable on the engine until its conversion is complete enough, so that plan sets out how each area is checked before then.
That includes recording its picture state, voice events and polygons and comparing their replay with bsnes, which I moved from stage 10
on 2026-11-08. Its conversion is the first full use of the integration kit.

## 11. What I don't know

- Whether the API covers a real game before one runs on it.
- Whether the voice calls cover every game's sound driver. The first game's drivers are the first test, and their data hasn't been read.
- How much the threads gain, until stage 14.
- How much of a game's logic can split across threads. That's game work, after this plan.
- How much of a conversion the tools can automate.
- The size of the work. I'm not claiming any duration.

## Appendix A. The evidence

These are read-only findings from 2026-11-06, from four separate reviews of the code, checked directly where cited. Nothing was run.

### My earlier written rules

These are my standing rules, already written down in the game's repository (its plan and hand-over notes, headed "The rules (Jeff's,
all standing)"):

> **Zero emulation when done.** The finished port is the game's own source as native C over native parts:
> no bus (rd8/wr8), no console register files or register-number interfaces, no CPU/SPC700/Super FX
> register state, no DMA/HDMA engines, no chip models [...] Register-shaped steps are allowed one verified
> move at a time and must be removed before the work is done.

> Each native part takes calls that say what the game means (a layer's tiles and scroll, a palette, a
> sprite list; a voice's sample, pitch, envelope; the echo) and does it natively

Two later decisions also stand:

- **Behavior exact, not cycle exact** (2026-10-28, in the game's plan).
- **Fixes go into the decomp's C, with no separate copy** (rule 20 of the game's plan). This one conflicts with the zero-emulation
  rules. Where a game keeps its code is the game's concern, not the engine's.

### Where the code stands

#### The console

| Part | Today | Evidence |
|---|---|---|
| Bus | **A 24-bit bus with regions, timing and open bus** | `machine.h:74-161`, `bus.c` |
| Register interface | **Register numbers, down to the fetch rules** | `bus.c:1127-1135`, `ppu.c:409-568` |
| DMA and HDMA | **Engines, stepped per channel and byte, except for some bulk paths** | `dma.c:203-253`, `:318-405` |
| Interrupts | **Modeled at their clocks, with the hardware's sequence** | `bus.c:846-873`, `dispatch.c:148-175` |
| Clock | **A 21.477 MHz master clock, including refresh** | `bus.c:35`, `:660-673` |
| Chip | **A connector for a chip model, run by coroutine** | `cart.h` |
| Sound | **SPC700 ports, timers and boot protocol, and the DSP's read order** | `apu.c`, `mixer.c` |
| Drawing | Mostly GPU, with CPU work below | Below |
| Threads | **One, for the game, the console, the sound, a chip and the drawing submission** | `console.c:1229-1234` |

This matches what the game's plan set out to remove: "a model of the console under it (bus, PPU, DMA and HDMA, Super FX registers,
sound unit, DSP, coroutines)".

**So by my own definition, today's console is mostly a hardware model.** It has no emulated processor and runs no machine code. Its
internals often compute results directly where bsnes would step through them. But it recreates the hardware's interface and timing,
closely enough that a difference from bsnes counts as a defect.

#### The game

The source is about 140,000 lines. These counts are from the game's source, and the first four rows leave out sound and Enhanced:

| What | Count |
|---|---|
| `rd8`, `wr8`, `rd16`, `wr16`, `rd24` calls | 9,169 |
| `cpu.` register file uses | 16,025 |
| `abi_` routines | 3,225 |
| 65816 instruction helpers (`op_*`) | 3,428 |
| Super FX register state uses (`gsu.`, `R[`, whole tree) | 21,076 |
| Sound driver lines, instruction by instruction | about 17,000 |
| Threads, jobs or atomics in the game | 0 |

**It runs natively, but it isn't native in shape.** The C is compiled and no machine code runs. But much of it carries the original's
registers and flags (`cpu_ops.h:1-5`, `race_frame.c:1150-1185`), and the sound driver is translated line by line from SPC700
instructions (`spc_race_driver.c:495-510`).

Some of it has moved further. `remaster/` is mostly native C. There's also a GPU scene path that makes no pixel on the CPU, but it needs
`SC_GPU`, which nothing in the build sets, and its documents record no run.

#### Drawing

The console's picture is computed per pixel in shaders, from one source. This is the CPU picture work:

1. The Mode 7 plane: 1,048,576 texels each time that VRAM changes (`rr_mode7.h:223`).
2. Sampling tables per window column and row (`rr_mode7.h:162`).
3. One pixel's rules, run on the CPU per mid-line CGRAM access, with a whole VRAM copy each time (`ppu.c:1950-2031`, `:1986`).
4. The 3D in the default build. Polygons become spans on the CPU, the GPU or CPU fills them, and the picture comes back as CPU texels
   (`fullwindow.c:4716-4729`). Without a usable GPU the fill is CPU too.
5. Whole VRAM moved three times a frame on the CPU: live, record, description, then GPU memory (`ppu.c:1377`, `:1812`,
   `rr_vulkan.c:1016`).

#### What the hardware model's exactness actually delivers

The check that holds the console to bsnes "to the clock" (`rom/run.py`) replays **bsnes's own CPU accesses at bsnes's clocks**
(`tests/README.md`). A real game doesn't run that way. Its C makes other accesses at other times. The game's README says it makes 0.70
times the reads, 0.60 the writes and 0.14 the I/O that the weights were fitted to (`README.md:155-160`, a claim I haven't rechecked).

So in play, clock-level exactness is only real just after a wait or an interrupt. Most of what the check proves can't reach a game.

#### What the game needs from the hardware

This is from static reading. Nothing was run:

| Need | Found |
|---|---|
| Interrupts | 3 a frame in a one-player race, 4 in two-player, each at a line and H position. Bit 7 of `$4200` is never set |
| Mid-line writes | After an H interrupt or an H-blank wait. No dot-exact effect found |
| HDMA | Per line, on 7 channels at most: TM, windows, scroll, colors. Tables almost all in work RAM |
| DMA | Channel 0, in blanks, and at load |
| Reads that depend on time | No H counter. No STAT77. One V counter wait, plus one more use its comments call dead. Blank flags as gates only |
| Sound to game | No port value used as game state. Echoes only tested for zero, and equality during uploads |
| Sound timing | Three places rely on it: a word store's tear during reload, fixed settle delays after uploads, and overwriting a port with no acknowledgement. All are load or queue plumbing |
| DSP read-back | ENVX, OUTX and ENDX never read. One read of EDL |
| Plotted pixels | Reach the screen by DMA. Other reads of them: none found, not fully enumerated |
| Pacing | The race loop never waits, so race speed is how long the work took. This is the one real time dependence. Under principle 6 the engine has no console speed, so the game fixes this in its own code |

This is one game. Other games may need more, which the per-line table's column split allows for (section 4).

#### How it got here

- 2026-10-26: the first port's plan was zero emulation, with native parts per game.
- 2026-10-26 to 28: the game moved onto nativeshvc as a cartridge, so every game could share one console.
- 2026-10-28: I decided on behavior exact, not cycle exact. In the same commit that documented this (`56eebdaa`), the zero-emulation
  plan was marked superseded.
- There's no record of me dropping the zero-emulation rules. `HANDOFF.md` still calls them standing.

Sharing a console was a good change. Keeping that console's interface as hardware registers is what carried the hardware model forward.
