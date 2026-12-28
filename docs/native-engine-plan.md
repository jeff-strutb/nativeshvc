# The native engine: architecture and plan

**Status: decisions A to G settled; approved and under way (the maintainer, 2026-11-08).** The evidence the plan rests on is in appendix A.

## Where the work stands (2026-11-17)

API 6.9 (6.0 replaced the renderer; 6.1 added OBJ interlace; 6.2 instanced meshes; 6.3 a list's depth state; 6.4 `nshvc_pixel()` in a game's shader; 6.5 a game's own switch between full screen and a window, and full screen on Linux; 6.6 a voice's sample changed without a key-on, `nshvc_voice_sample`; 6.7 `blank_hides_sprites` in `nshvc_limits`, and offset-per-tile kept to the lines in modes 2, 4 and 6; 6.8 any number of sprite palettes: the palette grows past entry 255 and `nshvc_sprite.palette` is 32 bits; 6.9 `scale` in `nshvc_display`, the window's pixels per system point). Every stage is built. 6.0 replaced the renderer (stage 3, below): the picture is native geometry and GPU state
at the window's resolution, and nothing of the earlier per-pixel renderer remains.

- **6.0's renderer, what has been run.** Headless (no window shown), at the console's own size, 116 feature scenes
  (`tests/scenes`) are drawn through the engine and compared byte for byte with the same scenes run in bsnes, on four
  paths: Metal; Vulkan on Linux (dzn, AMD); Direct3D 12 on Windows (AMD); Vulkan on Windows (AMD). On each, 112 match, 0 fail
  and 4 are KNOWN (the Mode 7 scenes that are rotated or scaled, and the one whose scroll changes by two texels a line,
  where the engine's anti-aliased picture is meant to differ). `m7check` on Metal, worst / mean difference a colour channel
  from the exact area mean of the console's lookup on random texels (no tolerance is set): rot 256 x 224 28 / 2.22; rot
  768 x 672 34 / 1.14; clear 256 27 / 0.41; clear 768 29 / 0.15; tile0 256 21 / 0.39; tile0 768
  23 / 0.14; its reference proof (the console's one-point lookup against bsnes) matches on every pixel of the three rotated
  or scaled scenes. `tests/scenes/cost.c`, Metal with the GPU kept busy at 5760 x 3240, before the pixel clean-up, after
  it, after solid sprites: four mixed tile layers 4.08, 3.39, 3.41 ms; four solid 1.29, 1.13, 1.13; colour maths 2.82,
  2.61, 2.60; see-through sprites 1.49, 1.58, 1.59, and 1.00 once each sheet kind has its own program; solid sprites 1.70, 1.77, 1.02,
  then 0.68. Mode 7 smaller than its texels is plain arithmetic on the plane's levels: the plane's smaller levels are made
  with the rounding done in the shader (the mean of four rounded half up, written as k / 255), so that the 8-bit
  conversion has nothing to decide; before that the GPUs' own rounding of a tie differed by 1 of 255 in about 52,000
  bytes of the scroll-by-line scene between Metal and AMD, where their own filters had differed freely. With it, that scene on
  Vulkan on Linux (dzn, an RX 7900) differs from Metal's in 24 bytes, each by 1. On Windows (an RX 6950, Direct3D 12 and
  Vulkan alike) it still differs from Metal's in 5,015 bytes, 1,713 pixels in pairs along a row, by up to 14 of 255, and
  that is the picture's samples a pixel, not a fault: that GPU has 8, Metal's and dzn's have 4. Where Mode 7 smaller than
  its texels covers a cell with a see-through texel, the pixel's share of the plane is given as so many of the pixel's
  samples, the rest showing what is behind: a cell 239/255 covered is 4 of 4 samples there and 7 of 8 here, one 223/255
  covered 3 of 4 and 7 of 8, and every differing pixel is such a cell (a pixel worked by hand is 7/8 of Metal's colour and
  1/8 of the backdrop, to the unit). So that share is exact to within half a sample: an eighth of the difference between
  the plane's colour and what is behind it with 4 samples, a sixteenth with 8. Blending those pixels after what is behind
  them is drawn would make it exact on every GPU; the maintainer chose to leave it as it is (2026-11-13). On the iOS Simulator the example game runs and its picture, looked at in both
  landscape turns, is the one the Mac draws of the same game.
- **Android emulator (Vulkan), looked at:** the example game's picture is the Mac's of the same game, upright and turned a
  quarter either way. A turn used to leave the picture stretched about one time in three (the swapchain made while the
  surface still gave its old size); with the swapchain made again until the surface agrees with the window, 12 turns in a
  row came out right.
- **6.2's instanced meshes, what has been run.** `tests/scenes/mesh.c`, headless, on Metal, Vulkan on Linux (dzn, AMD),
  Direct3D 12 and Vulkan on Windows (AMD), passes on each: the same triangles through `nshvc_draw_mesh` and through
  `nshvc_draw_tris` projected by the test differ in 0 pixels (straight on, and with a turned camera and an eye off the
  origin); a mesh half behind a wall of triangles is hidden where it is behind; a mesh is cut at the near plane; a floor
  passing behind the eye shows only its part ahead; a rewritten mesh shows its new colours and an unwritten one is
  unchanged; 4,096 instances go in one call. The 116 feature scenes are unchanged by it. `cost.c` on Metal at
  5760 x 3240, unpaced, the whole picture: 1,000 instances of 100 triangles 1.3 ms; 1,000 of 1,000 4.5 ms; 3,000 of 1,000
  10.3 ms. Not run: a mesh with an image or a game shader as its material; its speed on Vulkan or D3D12; a GPU without
  clip distances, where the mesh program is left out and the engine says so.
- **6.34's one update a picture, what has been run.** An M4 Pro, a 60 Hz display of 5760 x 3240, full screen, a converted game played
  while another program trained on the GPU: of 1,534 pictures 3 were not one update on from the one before and 7 were on screen a
  refresh or more too long; with 6.33.1, 90 and 86 of 1,582. With its window covered the game draws 60 pictures a second, as before.
  `tests/scenes/pace.c`: the rule on made-up displays, with late pictures, long stalls, 59.94 Hz and 60.06 Hz. Headless: 5,400
  pictures of that game and its sound the same byte for byte as 6.33.1's; the 121 feature scenes on Metal 117 match, 0 fail, 4 KNOWN,
  as before; `ahead.py`, `net`, `depth`, `palettes`, `subpixel`, `whole_map`, `brightness_sub` and `sprite_y_sub` pass.
- **6.33.1's picture of whole dots, what has been run.** On an M4 Pro, 5760 x 3240, a converted game's map with a sub screen: the GPU's
  time a picture from 4.75 ms to 0.47 at the least, and from 22.4 ms to 3.6 in the median with another program keeping the GPU busy.
  The 121 feature scenes on Metal: 117 match, 0 fail, 4 KNOWN, as before; `subpixel`, `depth`, `palettes`, `brightness_sub`,
  `sprite_y_sub` and `whole_map` pass. The game's title, opening, names, flight and first map, 5,400 updates: the same sound, and where
  a dot is a whole number of window pixels every one of 235 pictures the same byte for byte; at 5760 x 3240, where it is not, the
  pixels that an edge between dots crosses differ, 3 in 1,000 of them by more than 16 of 255. A picture with Mode 7, hires rows, draw
  lists, finer tiles or a fraction of a dot is drawn at the window's resolution as before.
- **6.3's depth state, what has been run.** `tests/scenes/depth.c`, headless, on Metal, Vulkan on Linux (dzn, AMD),
  Direct3D 12 and Vulkan on Windows (AMD), passes on each: the faces a cull mode leaves, for both windings, through
  `nshvc_draw_tris` and `nshvc_draw_mesh`; and, in both depth orders, a coplanar face shown everywhere with a bias of 1
  and a slope of 1 while a farther one stays hidden, a see-through face that keeps the depth letting what is drawn after
  it behind it show, the later of equal depths, the near-plane cut, a floor passing behind the eye, and a mesh against a
  wall of triangles. With a depth of its own and 1 nearest, two faces 0.01 apart at Z = 17,000 (z = 256 / Z) are told
  apart at every point, through triangles and through meshes, in either drawing order; with 0 nearest the same pair is
  not (the later wins), as the arithmetic says. A list between two tile layers with a window is composed in its place.
  `mesh.c`, `feature.c` and the 116 feature scenes are unchanged by it. Not run: the fallback where a Vulkan device has
  no 32-bit float depth; what a list's own depth costs (a window-sized pass a picture).
- **6.4's `nshvc_pixel()`, what has been run.** `tests/scenes/pixel.c`, headless, at the screen's size and letterboxed
  in a window of another shape, on Metal, Vulkan on Linux (dzn, AMD), Direct3D 12 and Vulkan on Windows (AMD), passes on
  each: a game's shader that writes the pixel's place gives each pixel its own place in the list's pixels, for
  triangles, lines, an image, a mesh, a mesh cut at the near plane, and lists with a depth or samples of their own or a
  size not the picture's. `feature.c`, `depth.c`, `mesh.c` and the 116 feature scenes are unchanged by it.
- **6.5's full screen, what has been run.** Nothing yet. It compiles on every host and renderer: headless, macOS and
  iOS on Metal, Windows on Vulkan and Direct3D 12, Android on Vulkan, Linux on Vulkan. Linux's full screen follows
  gamescope's source, which sizes a game's window to the display when it asks for `_NET_WM_STATE_FULLSCREEN`; it has
  not been seen on a desktop or a Steam Deck. The window is shown once the game's `init` returns, so a game that asks
  for full screen there opens in it; on macOS the window is shown first, then moves (AppKit does not reliably give a
  window not yet on screen its own full-screen space).
- **6.6's `nshvc_voice_sample`, what has been run.** `tests/scenes/voice_sample.c`, headless on Linux: a voice given a
  second sample while it plays its first is the same, level, output and end flag in each of 64,079 samples, as one
  sample made of the first's blocks and the second's looped ones; a control voice left on the first differs in 58,016,
  and the run's left and right (the two voices) are the same in all 64,080 samples. The first game needing it is
  Aladdin, whose driver sets a voice's source about 8 ms before its key-on. Not run: the other examples' sound before
  and after (a game that only keys on sees a change only if its old sample ends in the one or two samples between the
  key-on call and the key-on, where the voice now goes into the new sample's loop, as the DSP does).
- **6.19's Direct3D 11 renderer, what has been run.** Cross-built with mingw-w64 on macOS (the engine's tests and Stunt
  Race FX, each one program holding both Direct3D renderers) and run headless on Windows 11 in a virtual machine given part
  of an AMD RX 6950 XT, once with `NSHVC_D3D=11` and once with `NSHVC_D3D=12`: the 121 scenes against bsnes (117 match, the
  4 KNOWN differ as before) and `mesh.c`, `depth.c`, `feature.c`, `to_image.c` and `sprite_y_sub.c` pass on each. Every
  engine program's two stages and every game and example shader (`NAME.hlsl50`: Stunt Race FX's seven, comet's moon,
  the scenes' pixel, texel and tint) compile with Windows' own `D3DCompile` (`d3dcompiler_47.dll`). Two things in
  `mode7.frag` failed there and were changed: an array in a struct written at an index known only as it runs (fxc:
  "not natively addressable"), and, once the arrays were gathered apart and copied in whole, weights read back as 0 in
  some pixels of `mode7-line-matrix`, different ones each run; the cover is now kept in the shader's own variables.
  With that change Metal and Vulkan through MoltenVK pass the 121 scenes as before (117, the 4 KNOWN) and `m7check`
  measures the same on Metal as the build without it. Stunt Race FX, headless, 3600 updates (the title and the attract
  mode's race) with every picture kept: each renderer gives the same pictures run after run; Direct3D 11 and 12 give the
  same first 1457, then the race's 3D differs at polygon edges and in textured objects, as Metal's and Direct3D 12's do
  (frame 2400: Direct3D 11 differs from Metal in 779 pixels, 56 of them by more than 8 levels; Direct3D 12 from Metal
  in 2734 and 1662). The first run compiles the engine's programs in 2.9 seconds on 8 threads (3.9 on one core); a later
  one opens in 0.3. Not run: Direct3D 11 presenting to a window (the swap chain), the
  fall-back from 12 to 11 on a computer without Direct3D 12 (the test machine has it, so only `NSHVC_D3D=11` chose 11),
  a GPU of feature level 11_0, and Vulkan on Linux, Android or Windows with the new `mode7.frag`.
- **6.20's 4 samples and bare sub screens, what has been run.** Headless on Metal at 960 x 540, Stunt Race FX's title and
  courses 0, 3, 8 and 12, 500 pictures each, hashed before and after: the title and courses 0, 3 and 12 are identical
  (Apple's GPUs had no 8x, and the bare sub screen's maths are the fixed colour's own); course 8 differs between two runs
  of the same engine, so says nothing. The 121 scenes drawn by 6.19 and 6.20 on Metal: identical, all 121. Stunt Race
  FX for Windows (Direct3D 12 and 11 in one program) compiles and links. Not run: Windows, any
  Intel or other GPU that had 8x, where the change is meant to be seen (Stunt Race FX at about 20 pictures a second at
  2560 x 1440 on an i7-1280P's Iris Xe on battery, from three 8x window-sized targets a race picture to two 4x ones).
- **6.22's cheaper fragment stages, what has been run.** A game's shader (`tools/nshvc-shaders`) works out the pixel's
  palette version once in `main`, where its image is indexed, not in each `nshvc_image` call: Stunt Race FX's ocean
  reads its header texel by texel, about 20 calls a pixel, each with a copy of the row's lookup. `list_fs.glsl` does it
  once a pixel, not once a texel, and `maths.glsl` takes a short path, the same values, where no hires row, no dimming and
  no other screen's pixel is involved (a race picture's every 3D draw: the fixed colour, prevented inside the colour
  window). Measured before the change, on an M4 Pro at 5120 x 2880 with other programs on the GPU (`RR_DRAW=1`, the
  GPU's time a picture, noisy by about 0.3 ms): course 8, 3.4 ms a picture before, about 2.7 ms with the palette's
  version worked out once; the colour maths is about 0.5 ms of what is left, which the short path was not seen to cut
  on this GPU. Run after the change: one macOS build of Stunt Race FX against it (the engine and the game's shaders
  compile). Not run, by the maintainer's order: the 121 scenes against 6.21, the courses' pictures, the GPU's time
  after the change, the Windows cross-build, the Iris Xe.
- **6.23's two pictures in flight, what has been run.** The game updates and draws picture N+1 while N is recorded and
  on the GPU; Metal, Vulkan and Direct3D 12 keep two frames' buffers (Direct3D 12 its command allocators and
  shader-visible heaps too, Vulkan its command buffers, fences, acquire semaphores and descriptor sets) and let go of a
  target or texture only once the GPU is past every frame that could use it, Metal's texture writes are blits in the
  frame's command buffer, and Direct3D 11 with no window waits for the frame two before. Headless on Metal and on Vulkan
  through MoltenVK, against 6.21 built from the same tree: the 121 scenes (`scene_player`, as many pictures as each has
  references) and Stunt Race FX courses 0 and 12, 500 pictures each at 960 x 540, identical, all 1146 pictures on each;
  the two courses again on Metal, identical. Stunt Race FX in a window on an M4 Pro (`SRFX_PROFILE=1`, full screen at
  5760 x 3240): 60 pictures a second before and after, the render thread's time a picture 14.8 ms before and 16.7 after
  (it no longer waits for the game's 1.9 ms of draw and build); headless at 2560 x 1440 with `RR_DRAW=1`, about 600
  pictures a second before and 750 after (1.67 ms to 1.32 ms a picture). The engine's tests (but `m7check.c`, as before)
  and Stunt Race FX for Windows (Direct3D 12 and 11 in one program), and the engine for Windows on Vulkan, compile and
  link with mingw. Not run: Windows, Direct3D 12 and 11 at all, Vulkan under the validation layers or on a GPU of its
  own, and the GPU it is for (an i7-1280P's Iris Xe on battery).
- **6.28's run-ahead (docs/api.md section 1.1), what has been run.** `tests/scenes/ahead.py`, headless on Metal, 400 updates of
  a made-up world that changes every kind of object, with 1, 2 and 3 steps ahead: the real world after every update, the
  messages to the music code and the save as without it; the pictures those of so many updates on wherever the devices did
  not change; every step stopped, the pictures those without it; the same under the address and undefined-behaviour
  sanitizers. Each undo taken out in turn (tiles, maps, images, meshes, palette, overlays, lists, ids, messages) fails it. The
  real-time loop on the null host, 400 updates, 0, 1 and 3 ahead: the same real world. Without run-ahead: the 121 feature
  scenes, 6 pictures each, and the engine's other checks but `m7check` and `cost`, the same as 6.27's on Metal. The engine compiles for
  Windows with mingw. Not run: a converted game, a window, the other renderers and hosts.
- **6.31's local network (docs/api.md section 8.1), what has been run.** `tests/scenes/net.c` on macOS and Windows: packets of 1 to
  1,200 bytes to the machine itself, as they come and held back by `--net-lag`; packets lost are missed. A converted game with a
  copy each on macOS, Windows and Linux on one network, found by asking, in several short games. The game's builds for iOS and Android link.
  Not run: an iPhone or an Android phone on a network, and the systems' questions for leave.
- **Android's on-screen keyboard (after 6.30), what has been run.** `nshvc_text_input(1)` never showed it: the system shows a keyboard only for
  the view with the focus, and the activity's content view could not take it. The host now gives that view the focus, on the thread that made it,
  and asks again where the system hides the keyboard as the window turns or comes back; one the player closed stays closed. A converted game's
  name entry in Android's emulator, on API 35 (Google's keyboard, gesture navigation) and API 36 (Android's own keyboard, three-button bar), 1080 x 2400: opened by the
  game and by a tap, letters, Backspace and Return typed on it, closed by the game and with Back, turned to both sides and back, at once after opening and three
  times within a second, left with Home and come back to; the name in sight above the keyboard each way. On API 35 also the characters handed on for
  `nshvc_text_typed`: a capital, a small letter, digits, signs and Backspace. Before the change the same steps showed no keyboard on API 35. Not run: a real
  phone or tablet, Android 14 or older (before 11 the host cannot see whether the player closed the keyboard, and shows it again after a turn), a
  keyboard that writes a language other than English, a keyboard of the player's own beside it.
- **6.30's turned phones and Android's safe area, what has been run.** A converted game that fills any shape. In the iOS Simulator
  (iPhone 17e, iOS 26.5): begun upright, turned both ways on its title, in its menus, on a map, with a menu open over it, while held, and with
  the on-screen keyboard shown. In Android's emulator (API 35, 1080 x 2400, three-button bar, a tall cutout): begun upright, turned to both
  sides, from one side to the other and back, also with a finger down; the safe area keeps clear of the bar and the cutout each time. Not run:
  a real phone or a tablet, gesture navigation, a version of Android before 15. Found there and not 6.30's: `nshvc_text_input(1)` showed no keyboard on
  Android 15 (mended since, see above).
- **6.29's characters as they were typed (`nshvc_text_typed`), what has been run.** The engine's input on its own with made-up
  keys, under the address and undefined-behaviour sanitizers: small and capital letters, digits, signs, Backspace and Return, a
  read of part of them, more than are kept, and `nshvc_text_read` the same as before beside them; Android's table of keys the
  same way. The iOS host compiles in a converted game, the Android host on its own. Not run: a real phone's keyboard, on either.
- **6.28.2's cheaper Mode 7, what has been run.** An iPhone 15 Pro Max, a flight over a turned ground with run-ahead, 2796 x 1290:
  the GPU's time a picture from 25 ms to 6, the pictures from 40 a second to 120. The 121 feature scenes on Metal: 117 match, 0 fail,
  4 KNOWN, as before; of all of them only two differ from 6.28.1's pictures, by 1 of 255 in 47 bytes and 39. `m7check`'s
  numbers are 6.28.1's to the last digit it prints; `palettes`, `subpixel` and `whole_map` pass. A converted game's flight, its globe and its
  flat map, 16 pictures in both orientations: at most 125 of 3.6 million pixels differ, by 2 of 255 at most. The program is written for all four backends, and only this one of their 22 changed.
  On Windows (AMD), Direct3D 11 and 12: the rotated, clear and tile 0 scenes within 1 of 255 of Metal's, but 3 pixels of the last, and `palettes`,
  `subpixel` and `whole_map` pass. Not run: Vulkan.
- **6.28.1's short taps of a finger, what has been run.** The engine's input on its own with made-up fingers, under the address
  and undefined-behaviour sanitizers: a tap between two updates, one beside a finger that stays, one that lands again
  under the same id, four at once, a finger that lasts. The input before it loses the first, the second and the last. Not
  run: a real touch screen.
- **6.27's short taps on a controller (`nshvc_input.controller[].pressed`, `.released`), what has been run.** The engine's
  input on its own with a made-up controller: a tap between two updates, a press that lasts, one let go and pressed again,
  a controller that holds a button as it connects, one that goes and comes back, and another device at its index. Secret
  of Mana headless, its name screen driven by presses in the engine's input as a controller gives them. The engine
  compiles on macOS. Not run: a real controller on any host, and the other hosts, whose own code is unchanged but is now
  called from the system thread too.
- **6.26's plane of the whole map (`nshvc_mode7.whole_map`), what has been run.** Headless on Metal: `tests/scenes/whole_map.c`
  (a map of 256 x 256 tiles seen past the console's plane, repeating at its own size, drawn smaller than its texels, and
  changing to the console's plane and back); the 121 scenes at 512 x 448, and those of Mode 7 at the console's size and
  at three times it, drawn by the test build of 16 December and by this one, identical; `m7check`'s numbers the same.
  The Vulkan, Direct3D 12 and Direct3D 11 programs are made from the same sources, and those renderers compile; not run.
- **6.25's picture of draw lists alone (`nshvc_picture_lists`), what has been run.** A game's lists into the window one
  over another, with none of the console's picture model (`docs/api.md` section 3.8), for Stunt Race FX, whose 2D is its
  own drawing. A renderer gained one depth state (written without a test) to give each list the whole of the depth.
  Compiled on macOS (Metal); the Vulkan, Direct3D 12 and Direct3D 11 renderers compiled with mingw. Not run.
- **6.24's plain PCM (`nshvc_music.mix`), what has been run.** Stunt Race FX with its sound made by the game (its own
  voices in PCM, `src/audio/synth.c`) through `mix` alone, no voice call and no tick: headless on Metal, `--sound`
  captures of the attract demo (4,000 updates), a race and a Battle Trax race with the throttle held (3,600 and 2,400)
  and the title's menus (2,400), against the same game on 6.21's voices: the same sounds at the same times, the
  spectrum within 0.3 dB on average a 2 s window. Not run: a device's output (the same mixing, then the resampler that
  carries the voices), Windows, Linux, iOS and Android, and a game using voices and `mix` together. A game without
  `mix` is untouched: the same game's earlier build (all voices) on 6.24, its attract capture byte for byte 6.21's. Merged over 6.22 and 6.23, which do not touch the sound; the merge compiled, not run.
- **6.21's own depth in the picture's pass, what has been run.** A reversed list with a depth of its own, at the picture's
  samples and on the main screen alone, is drawn first in the picture's pass, not in a window-sized target of its own:
  a one-player race picture of Stunt Race FX, its 3D such a list, goes from two 4x window-sized targets to one. Headless
  on Metal at 960 x 540: the 121 scenes drawn by 6.20 and 6.21, identical, all 121, and the same on Vulkan through
  MoltenVK; `depth.c` and `mesh.c` pass on both, their pictures identical to 6.20's (one of `depth.c`'s pictures takes the
  new path). `to_image.c` and `feature.c` fail on this machine as they do with 6.20, the same lines. Stunt Race FX courses
  0 and 12, 500 pictures each: 496 of them take the new path; against 6.20, 0.39% and 0.08% of pixels differ, by 5 levels
  at most, at the 3D's edges (its colour maths now on each sample, not on the pixel the samples were mixed into). At 2560
  x 1440 on an M4 Pro (`RR_DRAW=1`), the GPU's time a picture is the same within its noise (1.0 to 1.8 ms either
  way): Apple's GPUs resolve on chip. Stunt Race FX and the engine's tests for Windows (Direct3D 12 and 11 in one
  program) compile and link; `m7check.c` does not build with mingw, as before. Not run: Windows, Vulkan on a device whose
  depth was 24 bits before (MoltenVK on Apple's GPUs has none), and the GPU it is for (an i7-1280P's Iris Xe on battery).
- **6.8, what has been run.** `tests/scenes/palettes.c` (sprite palettes 8, 100, 70000, the palette's last entry, unwritten
  palettes, colour maths, line changes past entry 255, incremental page writes) passes on macOS Metal and on Vulkan
  through MoltenVK, and on Direct3D 12 on Windows 11 (AMD RX 6950 XT, cross-built with mingw), all eight pictures
  identical on the three; `depth` also passes on Direct3D 12. Against 6.7, the shots of comet, depth and mesh are
  byte-identical on Metal, as are the palette 0-7 regions of the new check (with colour maths and a base-palette line
  change). The sprite programs' DXIL was rebuilt with a newer dxc than the rest's, and runs. Not run: the scene suite
  against bsnes, and Aladdin.
- **6.7, what has been run.** Found by the Aladdin conversion's replay of its recordings (its
  `docs/aladdin/native/CHECK.md`), headless on Linux (Vulkan, dzn). Offset-per-tile was applied on lines a line change
  had put in a mode without it (`compose.c` `opt_on` did not look at the line's mode): Aladdin's act 7 shows its HUD in
  mode 1 and switches to mode 2 at line 44, and BG1 took BG3's HUD words as offsets in 25 of 145 pictures; it now
  applies only in modes 2, 4 and 6. `blank_hides_sprites` in `nshvc_limits`: the console finds a line's sprites during
  the line above and none while blanked; the title's first line after forced blank showed a sprite's row in 2 of 198
  pictures. Two scenes added, `line-blank-sprites` and `offset-per-tile-line-mode`: on 6.6 they differ by 19 and 23,980
  pixels, on 6.7 they match. All 118 scenes on 6.7: 114 match, the 4 KNOWN differ as before, no other picture changed
  (compared through the core's gamma, as that run's core, the Aladdin project's bsnes, draws its colours through a
  gamma of 1.5; through the gamma 6.6 gave 112 match and the same 4). Aladdin's replays on 6.7: act 7 145 of 145,
  the title 196 of 198 (the 2 are Mode 7 drawn smaller than its texels, filtered by design). Not run: the scenes on
  Metal, Direct3D 12 and Vulkan on Windows; Stunt Race FX (it does not set the new limit, so 6.7 changes nothing it
  draws unless a line change puts a layer with an offset map in a mode without offsets).
- **Not run:** a picture shown in a window on Windows or on Linux (the two test machines had no desktop signed in to open
  one on; the Windows host and the Linux host compile, and nothing of them has been seen on a screen); a real phone; a
  whole game on 6.0 or later. The D3D12 shaders (`rr_dxil.h`) are regenerated only where `dxc` exists.
- **Open:** the four KNOWN Mode 7 scenes have no pass mark (`m7check` measures them, nothing holds them to a number). The
  engine's own shaders are compiled into each backend when the engine is built, so the renderer below `rr.h` is not built
  apart from them, and its kept picture target has had no use since interlaced screens are drawn progressive (6.37). Nothing in the picture is drawn blended: a
  see-through pixel of a draw list, of a list placed from its own pass, or of Mode 7 is so many of the pixel's samples,
  a step a sample, so a fade is stepped and two GPUs with different sample counts differ a little there. Real blended
  drawing (a blend setting for a list's draws, and a last blended phase of the same pass for see-through pixels, Mode 7's
  included) was designed, written and compiled, and shelved by the maintainer before it was run (2026-11-13); it is not in
  this tree.
- **Not measured:** the picture's speed on any platform but Metal, and hires, interlace and the turned display on Vulkan and
  D3D12 beyond the scenes above. Results below about speed or about whole games were of the renderer 6.0 replaced and say
  nothing of this one.

- **Not run (older record):** D3D12 presenting to a window, because the test machine lacks the swap-chain library it needs under Wine. A real phone, iPhone or controller. Touch input.
- **Not measured:** speed on the minimum-spec machines decision F names, and speed per thread on platforms other than macOS.
- **Feature scenes:** `tests/scenes/scenes.py` makes each scene twice from one description, a test ROM run in bsnes and
  a scene file the engine plays headless at the console's size; they must match byte for byte. This is for the console's
  rules (what a layer, a blend, a window or a line change produces), not for the window's resolution, where the engine
  draws natively and no emulator exists to compare with. A scene that differs by design is listed KNOWN and reported so,
  never as passing.
- **Feature game:** passes on Metal, Vulkan, Linux, D3D12 headless, the Windows host on Vulkan under Wine, the Android emulator and the iOS Simulator.
- **A full game converted to the API** (in `examples/`) with no imitation hardware left. See the conversion guide. Attract frames that line up match the ROM in bsnes byte for byte; dungeons, the world map, game over, boss scenes and the credits match its previous renderer apart from the timing of its 3D polygons. One scene, save and quit, ended differently from that reference, in the game's logic, and was not explained. A run gives the same picture on macOS, Linux, D3D12 headless and the Windows host under Wine, and in real time on macOS, Linux, Android and iOS.
- **Sound:** the voices match the old mixer, itself held to bsnes, on 1.28 million samples with echo writes switching, and on 1.9 million before that. Its music is not aligned with the ROM's, so it is compared only in loudness.
- **Speed:** at most 7.9 us of engine work a picture on an Apple M4 Pro, against the 30 us target, which was set on another machine.
- **Example and kit:** `examples/comet` builds with one command for every platform; on Linux that needs the shader tools installed. `tools/nshvc-check` compares a converted game's sound with its ROM's in bsnes.
- **`dxc`:** Homebrew has none. `tools/nshvc-shaders` and `src/render/shaders/build.sh` use `DXC`, else `dxc` on the PATH, else `build/tools/dxc/bin/dxc` (not in git; build it from DirectXShaderCompiler source and place it there with its `lib/libdxcompiler`).
- **Rules:** see the maintainer's standing instructions.
- **Build on Windows:** MSYS2 UCRT64 with GCC, CMake and Ninja; `tools/nshvc-build windows path/to/game`.

## 1. What nativeshvc is

> nativeshvc is a native engine for decompiled SNES games. It provides what the SNES provided, natively, with zero
> emulation. A game uses it once its C is converted to native code calling nativeshvc's API. Games that are not converted
> can still be played from their original ROM in any emulator.

It is to decompiled SNES games what Unity is to its games: a comprehensive engine. Games write against one API and build
for every platform it supports.

## 2. The maintainer's direction (2026-11-06 to 08)

- Native, not emulated: graphics on the GPU, logic on the CPU, memory in RAM, audio on native audio, input native and mapped
  automatically, storage on the drive.
- "a cmprehsensive 'engine' like how Unity is a comprehensive engine."
- "If the games are having to do unique things for each platform, and they don't just work out of the box, then our
  architectur eis wrong."
- True multithreaded. No stops without a reason the game can see.
- "There would be no 'original' or 'enhanced'. It would just be the true native library, and the game would utilize it as
  it chooses too. No faked timing, no hardware emulated."
- No console speed: a game with speed limits in its code fixes its code. Anyone who wants the game as it was has the
  assembly and bsnes.
- The SNES's split stands: the console provides the pipeline, and the cartridge brings its own chips.
- nativeshvc is done first and completely, on a new branch, then the first game on its own. Old and new never live side by side. No
  shims, no hacks, no shortcuts.

## 3. Principles

1. **The engine does what the console did. The game does what the cartridge did.**
2. **The game says what it means,** through plain calls. It never names a register, address or hardware port.
3. **The engine owns the loop** and calls the game at set points. It never interrupts the game.
4. **No platform code in a game.** If a game needs some, the engine lacks something, and it is added to the engine.
5. **Zero emulation.** No bus, registers, emulated processor, chip model, DMA or HDMA engine, interrupt or console clock.
   The engine follows the SNES's rules for how things look and sound, because those rules are the console's output.
6. **No console speed.** Time is real time and the game's chosen update rate.
7. **No modes.** The SNES's limits are settings a game chooses.
8. **Threads by design.** Work passes between threads as finished results and messages, with no shared clock. The same input
   gives the same state on the same platform. What the game introduces itself is its own responsibility, and identical
   results across platforms are not promised, as in Unity or Unreal. This is how the engine always works, not a mode.
9. **The GPU makes every pixel.**
10. **Any platform with a programmable GPU can be added cleanly,** through one host interface and one renderer interface.
11. **Low specs first.** The engine runs correctly on one core, using more when present. Its core picture and sound need no
    compute shaders and little memory, and higher demands come only from features a game chooses (decision F).

## 4. What the engine provides

| Area | Provides | Replaces today's |
|---|---|---|
| **Loop and time** | Calls the game's update at the rate it chooses. Calls the game's draw once per picture, as often as the display allows, telling it how far it is between two updates, so the game says where things are. The engine interpolates nothing itself, because only the game knows what moved | Coroutines, interrupts, waits, the master clock, the cost profile |
| **Threads** | System, game, render and audio threads, and a job pool for the game's own work, joined in a fixed order | One thread |
| **Picture** | Layers, tiles, maps, palettes, sprites, windows, colour maths, mosaic, Mode 7, hires, interlace, direct colour, offset-per-tile; any screen size; more layer and sprite space; high-resolution art; the SNES's limits as settings | PPU registers, VRAM ports, the line record, the extensions |
| **Per-line changes** | A table of values by line, with an optional split at a column | HDMA, raster interrupts, mid-line writes |
| **Drawing pipeline** | The way a game's own drawing, such as its chip work or 3D, reaches the screen: polygons, lines and images with depth, instanced meshes (a model kept on the GPU, drawn at many places, projected in the vertex stage) and per-list depth state (culling, bias, a kept depth, a depth of its own with either end nearest), drawn natively straight into the frame at the window's resolution, in a layer's place among the layers and sprites | The chip connector, the lent GPU device, GPU canvases and handles |
| **Shaders** | Games' own shaders in one engine shading language (decision B), compiled by the engine for every backend. Effects the SNES did not have, such as water, are the game's, written in that language | Games' own per-platform shaders |
| **Display** | Any window size and shape, sharp scaling, Mode 7 anti-aliasing, on the render thread | Presenting on the game's thread |
| **Sound** | Sample loading; voices with pitch, volume, envelope, noise, echo and FIR; the SNES's sound rules, mixed at 32 kHz by default; an audio thread that calls the game's music code at the rate it chooses; output to the system's audio; a one-way queue from the game's logic to its music code; the 8-voice and 64 KB limits as settings. Music code on the audio thread must never wait, lock, allocate or block, or the sound breaks up, and the engine reports any call that would |  The SPC700, ports, timers, boot protocol, sound RAM, register-level DSP |
| **Input** | Every device as the device has it: keys, pointer, every finger, each controller's buttons, sticks and triggers, with each key and button named as it is labelled. The game maps them to its own controls, on-screen controls included | Ports, latches, bit protocols, SNES buttons and bindings in the engine |
| **Saves** | The game's own save files, stored natively in the system's save folder, written off the game's thread. The game decides what to save, when, and in what form. There are no save states: rewinding to any instant is an emulator feature, and neither Unity nor Unreal has one | Battery RAM mapping, `.srm` files, `fork` and replay states |
| **Game data** | Packages whatever assets the game's project contains into its build, and loads them on every platform, including inside app bundles. Where the game's data comes from is the game's concern | `rom`, `rom_pages` and `rom_read` |
| **Profiling** | Per-thread timing tools on every platform, so a game can keep to its own budget | |
| **Hosts** | Every supported platform. A game never sees which | |
| **Build** | One command naming a platform builds and packages a game, with its icon and resources | Each game's build and packaging scripts |
| **Integration kit** | A conversion guide, a hardware-touch finder, a checking setup against bsnes, and a complete example (section 6) | The single-prompt integration |

## 5. What the game brings

- **Its logic,** as native C with typed data and plain arguments.
- **Its art, samples and data.**
- **Its music code and songs,** in its own format, running on the audio thread and calling voices.
- **Its chip's logic,** as native C feeding the drawing pipeline.
- **Its choices:** update rate, screen size, which limits to keep, and which parts of the engine to use.

The engine requires a game's hardware-facing code to be converted: hardware access, interrupts, sound driver and chip code.
The maintainer's zero-emulation rule also requires its internal register style to go: the `cpu` register file, flag
helpers and data at SNES addresses.

## 6. Integration

How a decompiled game becomes a native game on the engine:

1. **Find:** the hardware-touch finder lists every register access, DMA, interrupt, wait and port use in the game's C.
2. **Translate:** the conversion guide maps each to what it meant and the engine call for it. For example: a scroll register
   write becomes a layer scroll; an HDMA colour table becomes a per-line table; an interrupt that blanks and uploads becomes
   work in the engine's frame call; a DMA to video memory becomes a tile load; port traffic to the sound driver becomes a
   message to the game's music code.
3. **Convert sound and chips:** the music code drives voices, and the chip code feeds the drawing pipeline.
4. **Clean up:** the register style goes from the game's internal code.
5. **Check, after every area:** the checking setup compares what the game plays with the original running in bsnes; what
   it shows is looked at, and the console's rules for a picture are held to bsnes by the feature scenes.

The first game, once converted, is the worked example of every kind of change.

## 7. What goes, and what it costs

**Goes:** the bus, registers, DMA and HDMA engines, modelled interrupts, the master clock, the SPC700 and its ports and boot
protocol, the chip connector, coroutines, the lent GPU device, the cost profile, Original and Enhanced modes, `fork`
states, and the checks of what goes. A tag, `exact-console-3.0`, marks the last register-level console, for history. Nothing
builds against it and it is not maintained.

**Costs:**

- No decompiled C runs without converting it. The single-prompt integration goes.
- The claim of matching bsnes read for read, to the clock, goes. bsnes stays the reference for the rules: what a layer, a
  blend or a voice should produce.
- The original's slowdown is gone from native builds.
- No real game runs on the engine until the first game is converted. Recorded game data reduces that risk, but an API gap could still
  show up late. Filling one is a change to the engine's API, made properly.
- The engine pays off only if more than one game uses it.

## 8. The stages

On one branch, `native-engine`, cut from `main`. `main` stays as it is until the maintainer approves a merge. Each stage
deletes the old code it replaces in the same change, so the branch never holds two versions of anything. Every test run and
push needs the maintainer's typed approval, with its length stated first. Approving this plan requests the new tooling in
stages 10 and 11, and nothing else.

### 0. Set up

Tag `exact-console-3.0` and cut the branch. Measure today's release-build frame costs for comparison (a run, on approval).
Set the minimum specs and overhead targets in decision F from that baseline.

**Done when:** the branch exists, the baseline is recorded here, and the targets are set.

**Baseline, 2026-11-08.** `tests/scaling_check`, one approved run, on the register-level console at `9237dd7` (tag
`exact-console-3.0` plus documents only): Release build, GCC 16.2 (MSYS2 UCRT64), headless, no renderer, sound silent, on
an Intel Core i7-1280P under Windows 11. Best of 5 batches of 200 frames, per frame:

| Scene | Time |
|---|---|
| Idle | 83.1 us |
| Display | 59.0 us |
| NMI and joypads | 59.3 us |
| IRQ masked | 59.6 us |
| IRQ | 56.4 us |
| An HDMA byte each line | 82.6 us (0.119 us a line over the display's) |
| A frame alone, and among 100 | 55.9 us, 57.2 us |

0 checks failed. Idle measured slower than display, which runs more. The cause is not known from this run: the check
measures idle first, so a start-up effect is one possibility, but that is not established. Drawing and a sound driver are
not included.

**Target, approved by the maintainer 2026-11-08 (decision F):** the engine's own CPU work per frame at the original resolution,
on the game's thread, at most half of today's display figure on this machine (30 us), so that on a machine roughly 30 to 50
times slower per core, about the power decision F names, it stays well under 2 ms of a 16.7 ms frame. That speed ratio is an
estimate, not a measurement.

### 1. The API

Write every call in section 4 as the contract, from the current feature lists and the first game's measured use (appendix A). No register name or address appears in it.

Write the API's stability rules with it: version numbers, what a minor release may add, and that only a major release may
change or remove anything a game relies on (approved by the maintainer, 2026-11-08).

**Done when:** every current console and extension feature maps to a call, or is listed here as retired with the reason; the
stability rules are written; and the maintainer has reviewed both.

### 2. Loop, time and threads

**Build:** the loop, the two rates (the game's update and its draw, as section 4 defines them), interpolation (the draw
told how far it is between updates), the threads and job pool, and determinism, which is how it always works (principle 8).

**Delete:** `bus.c`, `dma.c`, `dispatch.c`, `coro.c` and its assembly, `jump.h`, `wide.h`, `snes.h`, `snes_internal.h`,
`machine.h`, `spc.h`, `cart.h`, `hw.h`, the cost profile and `tools/nshvc-profile`.

**Done when:** a test game runs at its chosen rate, no game code is entered except at the set points, and repeated runs under
varied thread timing give identical state.

### 3. Picture and display

**Replaced in 6.0 (the maintainer, 2026-11-10).** The first build of this stage drew the console's picture by running its
rules per pixel in a shader, and composed draw lists afterwards per window pixel: emulation, and slow (45-60 ms a frame on
an iPhone 15 Pro Max once a draw-list layer existed). It is gone. In its place:

1. **A native renderer at the bottom** (`src/render/rr.h`): textures, render targets, depth, stencil, blend state,
   instanced draws and programs, knowing nothing of any console, on Metal, Vulkan and D3D12.
2. **The engine's standard capabilities on it** (`src/engine/compose.c`, programs in `src/engine/shaders`): tile layers as
   instanced tile quads with the map read in the vertex stage; mosaic as instanced blocks; Mode 7 as a plane textured
   through its matrix, the plane drawn into a texture from its map; sprites as instanced quads; priorities as depth;
   windows as stencil from the window edges; per-line changes as strips of rows drawn with their own values (a draw list's
   or the sprites' strips of one state drawn once, kept to them by stencil); colour maths, brightness and blanking done where a layer's
   colour is written, from the other screen's pixel, exactly as the SNES defines them; hires by a stencil bit; an interlaced
   screen drawn progressive, every row in every picture (6.37), in one pass into the window like any other. Mode 7 is read from the plane's colours and their smaller levels where it
   shrinks, by arithmetic in the fragment stage (the level whose texels the footprint is no longer than, then each texel of it by its share of the footprint's area; no GPU filter): the plane in its most-used palette, and in the four other
   palettes with the nearest rows, full size; past those, a quarter-size plane in the row's palette adds its difference,
   so only that difference's finest detail is lost. All at the window's resolution, texels sharp, edges smoothed by the picture's samples a pixel (4 where the GPU has them, else fewer; 8 before 6.20).
3. **Custom work through the lower API:** draw lists, materials and game shaders, drawn straight into the frame in their
   layer's place, with depth.

**Build:** every picture feature in section 4, video memory held on the GPU with only changes crossing.

**Build also:** a D3D12 backend beside Vulkan and Metal (decision D).

**Delete:** the OpenGL backend (`src/render/gl`, decision D); `ppu.c`'s registers, ports, line record, STAT77 and
`cgram_target`; `rr_image`, `rr_mode7`, `host_present`;
`rr_m7_plane` and `rr_m7_tables`.

**Done when:** no code in `src` makes a picture pixel on the CPU or works one out per pixel from console state, the display
cannot hold up the game, and every capability is drawn natively on every backend (Vulkan, Metal and D3D12).

### 4. Drawing pipeline and shaders

**Build:** the drawing pipeline in section 4 and the shading language (decision B) and its
compilers for every backend. Lists are built with jobs and drawn on the
GPU on every backend.

**Delete:** the lent GPU device, GPU canvases, and overlay handles.

**Done when:** the feature check's draw lists, shaders, images and overlays match the values worked out by hand on every
backend (Vulkan, Metal and D3D12) with no CPU pixel.

### 5. Sound

**Build:** everything in section 4's sound row.

**Keep and adapt:** `mixer.c`'s arithmetic, without the read-clock tables; `resample.c`.

**Delete:** `apu.c`, its ports, timers and boot protocol, sound RAM as an address space, and register-level DSP access.

**Done when:** given the same voice calls, output matches the DSP sample for sample; a test game's music code runs on the audio
thread at its chosen rate with no platform code; and the audio thread never waits on the game's logic.

### 6. Input

**Build:** everything in section 4's input row.

**Delete:** `ports.c`'s latches and bit protocols.

**Done when:** a game with no platform or device code plays with every device on every host.

### 7. Saves and game data

**Build:** everything in section 4's saves and game data rows.

**Delete:** battery RAM mapping, `fork` and replay states, and the ROM reading in `nshvc_cart`. Save states are removed.

**Done when:** a test game's saves write and read back natively on every host, and its packaged data loads on every platform.

### 8. Hosts

Every platform listed in decision C, and headless, on the new core, behind one host interface and one renderer interface
that a new platform implements and nothing else. Linux and Android need new windowed hosts.

**Done when:** the same test game runs unchanged on each, and has been seen to on each.

### 9. Build

**Done when:** one test game's source, with no platform files, builds and packages for every platform with one command.

### 10. Checks

**Delete:** `tests/rom` replay, `ipl`, `waits`, `chip`, `chip_irq`, `hdma_bulk`, `scaling_check`, and every check of what was
deleted above.

**Build:**

- The feature check (`tests/scenes/feature.c`), against values worked out by hand.
- The feature scenes (`tests/scenes/scenes.py`), the engine's picture of each console rule at the console's size against
  bsnes running the same scene, byte for byte; `m7check` and `cost` measure Mode 7's anti-aliasing and the drawing's cost.
- A converted game's sound, against bsnes running its ROM (`tools/nshvc-check`). A game's pictures are looked at, not held to an emulator's.

Each check is shown able to fail first.

**Done when:** every check passes, on approved runs, on every backend (Vulkan, Metal and D3D12).

### 11. Integration kit

**Build:** the conversion guide, mapping every SNES hardware use to its engine call with examples, and setting out the audio
thread's rules for music code; the hardware-touch finder; a
reusable checking setup against bsnes for any game; and a complete example game in `examples/`, using every part and replacing
`hello`.

**Done when:** a reader with a decompiled game and the kit knows every change to make and how to check each one, and the
finder lists every hardware touch in the first game's current C.

### 12. Documents

Rewrite the README, contract and `nativeshvc.md` as the engine's, opening with section 1's statement. The preservation
standard becomes: the assembly and proven C are the record, and the native game is built from them on the engine. Remove
`lazy-console-design.md` and `cost-profile.md`, and update the playbook.

**Done when:** the documents describe only what exists.

### 13. Debugging tools

Done last, as the maintainer asked (2026-11-08).

**Build:** tools to inspect a running game: each layer, sprite, palette, per-line table and draw list in a frame, and each
voice's sample, pitch and envelope, on every platform.

**Done when:** each part in section 4 that a game feeds can be inspected while the game runs.

### 14. Finish

Measure release-build speed per thread on each platform. Audit `src` against principles 1 to 11.

**Done when:** the audit is clean, the engine's overhead meets decision F's targets on every minimum-spec machine, the profiling
tools work on every platform, and the maintainer approves the merge.

## 9. Decisions needed

| # | Question | Recommendation |
|---|---|---|
| A | Does the engine own the loop? Unity (`Update`, `FixedUpdate`), Unreal (`Tick`) and Godot (`_process`, `_physics_process`) all own the main loop and call the game. | **Settled, 2026-11-08:** yes, as they do |
| B | May games write GPU programs? Unity, Unreal and Godot all let games write shaders, but only in the engine's own shading language or material system, which the engine compiles for each platform's GPU. A game never writes per-platform GPU code. | **Settled, 2026-11-08:** yes, the same way: one engine shading language, compiled by the engine for every backend. The SNES picture stays an engine feature. Effects the SNES did not have, such as water, are the game's (the maintainer, 2026-11-08) |
| C | Which platforms? | **Settled by the maintainer, 2026-11-08:** Windows, macOS, Linux, iOS and Android first, plus headless for checks. Any platform with a programmable GPU must be cleanly addable, including Xbox, PlayStation and Switch, through one host and renderer interface. This is an architectural requirement; console SDKs being under NDA, with their backends kept privately as Godot's are, is accepted |
| D | Does OpenGL need to stay? Vulkan covers Windows, Linux and Android, and Metal covers Apple. Unreal has dropped desktop OpenGL. Godot 4 keeps an OpenGL "Compatibility" renderer for low-end hardware beside its Vulkan one. | **Settled, 2026-11-08:** OpenGL is dropped. The backends are Vulkan (Windows, Linux, Android), Metal (macOS, iOS) and
D3D12 (Windows, and the path to Xbox), which the maintainer added the same day. Because of decision F, the core picture must not need compute shaders, so a low-end renderer can be added later through the same interface, as Godot's is |
| E | Must a game drop its internal register style in the same conversion as its hardware-facing code? This is code the engine never sees, so it is the game's decision, not the engine's. | Out of the engine's scope. The integration kit recommends the same pass: it touches each area once, it is what the zero-emulation rule asks, and shared register state such as `cpu` blocks a game's own use of threads. **Settled, 2026-11-08** |
| F | What are the minimum specs? | **Settled by the maintainer, 2026-11-08:** very low for SNES games, roughly the power of a Windows 98-era computer with a programmable GPU, with higher specs only for features a game adds. So the engine must run correctly on one core, using more cores when present; its core picture and sound must fit low-end memory and need no compute shaders; and its own overhead must be small at the original resolution. Exact targets are set at stage 0, with the engine's profiler for games' own budgets |
| G | Licence | **Settled by the maintainer, 2026-11-08:** AGPL-3.0 stays |

Settled, 2026-11-08: saves are the game's own native files, with no `.srm` compatibility. Where a game's code and data live
is the game's concern, not the engine's.

## 10. After the engine: the first game

The first game gets its own branch, with a plan of its own, only after stage 13. Its record, the assembly and the proven C, stays
untouched, and the native game is converted from it. Where the game keeps that code is its own decision. It is not playable on the engine
until its conversion is complete enough, so that plan sets out how each area is checked before then, including recording
its picture state, voice events and polygons and comparing their replay with bsnes (moved from stage 10 by the maintainer,
2026-11-08). Its conversion is the
first full use of the integration kit.

## 11. What is not known

- Whether the API covers a real game before one runs on it.
- Whether the voice calls cover every game's sound driver. The first game's drivers are the first test, and their data has not been read.
- How much the threads gain, until stage 14.
- How much of a game's logic can split across threads. That is game work, after this plan.
- How much of a conversion the tools can automate.
- The size of the work. No duration is claimed.

## Appendix A. The evidence

Read-only findings from 2026-11-06, from four separate reviews of the code and checked directly where cited. Nothing was
run.

### The maintainer's earlier written rules

The maintainer's standing rules, already written down in the game's repository
(its plan and hand-over notes, headed "The rules (Jeff's, all standing)"):

> **Zero emulation when done.** The finished port is the game's own source as native C over native parts:
> no bus (rd8/wr8), no console register files or register-number interfaces, no CPU/SPC700/Super FX
> register state, no DMA/HDMA engines, no chip models [...] Register-shaped steps are allowed one verified
> move at a time and must be removed before the work is done.

> Each native part takes calls that say what the game means (a layer's tiles and scroll, a palette, a
> sprite list; a voice's sample, pitch, envelope; the echo) and does it natively

Two later decisions also stand:

- **Behaviour exact, not cycle exact** (2026-10-28, in the game's plan).
- **Fixes go into the decomp's C, with no separate copy** (rule 20 of the game's plan). This
  one conflicts with the zero-emulation rules. Where a game keeps its code is the game's concern, not the engine's.

### Where the code stands

#### The console

| Part | Today | Evidence |
|---|---|---|
| Bus | **A 24-bit bus with regions, timing and open bus** | `machine.h:74-161`, `bus.c` |
| Register interface | **Register numbers, down to the fetch rules** | `bus.c:1127-1135`, `ppu.c:409-568` |
| DMA and HDMA | **Engines, stepped per channel and byte, except for some bulk paths** | `dma.c:203-253`, `:318-405` |
| Interrupts | **Modelled at their clocks, with the hardware's sequence** | `bus.c:846-873`, `dispatch.c:148-175` |
| Clock | **A 21.477 MHz master clock, including refresh** | `bus.c:35`, `:660-673` |
| Chip | **A connector for a chip model, run by coroutine** | `cart.h` |
| Sound | **SPC700 ports, timers and boot protocol, and the DSP's read order** | `apu.c`, `mixer.c` |
| Drawing | Mostly GPU, with CPU work below | Below |
| Threads | **One, for the game, the console, the sound, a chip and the drawing submission** | `console.c:1229-1234` |

This matches what the game's plan set out to remove: "a model of the console under it
(bus, PPU, DMA and HDMA, Super FX registers, sound unit, DSP, coroutines)".

**So by the maintainer's own definition, today's console is mostly a hardware model.** It has no emulated
processor and runs no machine code. Its internals often compute results directly where bsnes would step
through them. But it recreates the hardware's interface and timing, closely enough that a difference from
bsnes counts as a defect.

#### The game

The source is about 140,000 lines. Recounted from the game's source, leaving out sound and Enhanced for the
first four rows:

| What | Count |
|---|---|
| `rd8`, `wr8`, `rd16`, `wr16`, `rd24` calls | 9,169 |
| `cpu.` register file uses | 16,025 |
| `abi_` routines | 3,225 |
| 65816 instruction helpers (`op_*`) | 3,428 |
| Super FX register state uses (`gsu.`, `R[`, whole tree) | 21,076 |
| Sound driver lines, instruction by instruction | about 17,000 |
| Threads, jobs or atomics in the game | 0 |

**Runs natively, but is not native in shape.** The C is compiled and no machine code runs, but much of it
carries the original's registers and flags (`cpu_ops.h:1-5`, `race_frame.c:1150-1185`), and the sound
driver is translated line by line from SPC700 instructions (`spc_race_driver.c:495-510`).

Some of it has moved further. `remaster/` is mostly native C. A GPU scene path also exists that makes no
pixel on the CPU, but it needs `SC_GPU`, which nothing in the build sets, and its documents record no run.

#### Drawing

The console's picture is computed per pixel in shaders, from one source. These are CPU picture work:

1. The Mode 7 plane: 1,048,576 texels each time that VRAM changes (`rr_mode7.h:223`).
2. Sampling tables per window column and row (`rr_mode7.h:162`).
3. One pixel's rules, run on the CPU per mid-line CGRAM access, with a whole VRAM copy each time
   (`ppu.c:1950-2031`, `:1986`).
4. The 3D in the default build: polygons become spans on the CPU, the GPU or CPU fills them, and the picture
   comes back as CPU texels (`fullwindow.c:4716-4729`). Without a usable GPU the fill is CPU too.
5. Whole VRAM moved three times a frame on the CPU: live, record, description, then GPU memory
   (`ppu.c:1377`, `:1812`, `rr_vulkan.c:1016`).

#### What the hardware model's exactness actually delivers

The check that holds the console to bsnes "to the clock" (`rom/run.py`) replays **bsnes's own CPU accesses at
bsnes's clocks** (`tests/README.md`). A real game does not run that way. Its C makes other accesses at
other times. The game's README says it makes 0.70 times the reads, 0.60 the writes and 0.14 the I/O that the
weights were fitted to (`README.md:155-160`, a claim not rechecked). So in play, clock-level exactness is only
real just after a wait or an interrupt. Most of what the check proves cannot reach a game.

#### What the game needs from the hardware

Static reading, nothing run:

| Need | Found |
|---|---|
| Interrupts | 3 a frame in a one-player race, 4 in two-player, each at a line and H position. Bit 7 of `$4200` is never set |
| Mid-line writes | After an H interrupt or an H-blank wait. No dot-exact effect found |
| HDMA | Per line, on 7 channels at most: TM, windows, scroll, colours. Tables almost all in work RAM |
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
- 2026-10-28: the maintainer decided behaviour exact, not cycle exact. In the same commit that documented this
  (`56eebdaa`), the zero-emulation plan was marked superseded.
- No record was found of the maintainer dropping the zero-emulation rules. `HANDOFF.md` still calls them
  standing.

Sharing a console was a good change. Keeping that console's interface as hardware registers is what carried
the hardware model forward.
