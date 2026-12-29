# How the engine is built

- `src/engine` has the loop and threads (`loop.c`), run-ahead (`ahead.c`), jobs (`jobs.c`), sound (`sound.c`), input (`input.c`), saves and game data (`files.c`), the local network (`net.c`) and inspection (`inspect.c`). For the picture, `picture.c` has the calls and objects, and `compose.c` turns them into draws for the renderer. The programs those draws use are GLSL, in `shaders/`. `picture_shader.c` handles picture shaders, and `cathode.c` is the first one.
- `src/render` is the renderer (`rr.h`). It does textures, render targets, depth, stencil, blend state, instanced draws and programs, on Metal, Vulkan, Direct3D 12 and Direct3D 11. It doesn't know anything about any console.
- `src/host` is what each operating system provides, behind `host.h`.
- `src/dsp` is the resampler, and the curve samples are read with.

`src/render/shaders/build.sh` compiles the programs from one GLSL source into what each renderer needs: `rr_spv.h`, `rr_msl.h`, `rr_dxil.h` and `rr_hlsl.h`. The last one is HLSL for shader model 5.0, which the Direct3D 11 renderer compiles when it opens.

On Windows, Direct3D 12 and 11 are built into one program (`rr_pick.c`). It tries 12 first and uses 11 if that can't open.

![How the engine is built](architecture.svg)

## Threads

The system thread owns the window and its events. The game thread runs `update` and `draw`. The render thread draws each finished picture. The audio thread mixes voices and runs your music code. Jobs run on a pool.

`update` runs at your game's rate and catches up by at most 0.25 seconds. `draw` runs when the renderer is free.

## Adding a platform

Implement `host.h`, and `rr.h` too if the platform needs a new GPU API. Nothing else changes.

## What goes to the GPU

Tile sets, maps, images and the palette are textures on the GPU, and each picture only sends the texels that changed since the last one. Past entry 255, the palette is sent a page of 256 entries at a time (API 6.8). `draw` sets the whole picture every time. The only things that carry over are those objects, the palette and the overlays.

`compose.c` takes what `draw` set and builds a frame for the renderer: the passes, their draws, the data those draws read, and their uniforms.

Most of the time a picture is one pass into the window. The main screen is drawn into a multisampled target with depth and stencil, at the window's size, and resolved straight into the window. The black margins and the overlays are part of the same pass. Color math, brightness and blanking are done as each layer's color is written, using the other screen's pixel.

Some things need a target of their own first:

- The sub screen, but only when the picture's color math needs it. On hires rows, the main screen by itself needs one too.
- A draw list that asks for fewer samples than the picture has. It's drawn on the side, then placed where its layer is.
- A picture whose layers and sprites are all on whole dots. It's drawn at one pixel per dot and enlarged into the window (6.33.1).
- A picture shown through Cathode, which has its own passes (`docs/api.md` section 3.1).

Interlaced screens are drawn progressive, with every row of both fields in every picture, so nothing has to be kept from the picture before.

The engine holds on to the last frame's description so `rr_read` can run its passes again into a texture. That way nothing gets copied for pictures nobody reads.

If the display is turned from the picture, like a phone held sideways, every window-sized target is drawn turned in the vertex stage.

## The picture's shape

The viewport puts the picture in the window (`rr_view`). It's 4:3 by default, centered with black margins, or whatever shape `nshvc_screen.aspect` asks for. Overlays are placed in window pixels, so they can use the margins.

## Tests stay outside the engine

`tests/` and the bsnes oracle have all the test code, and `src/` has none of it. When a test finds the engine is wrong, I fix the engine for every game. I don't change it for one game.

## Preservation

The assembly and the proven C are the record of the original game. The native game is built from them, on the engine.
