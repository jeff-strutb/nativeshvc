# The native engine's API, version 6.41

**Status: released and in use.** The stability rules are in `docs/contract.md`. How I planned the engine, and what has been run on which platform, is in `native-engine-plan.md`.

## 0. Conventions

- There's one header, `nshvc/nshvc.h`. It's C11 with no platform types, and everything in it starts with `nshvc_`.
- The API uses the SNES's own units wherever a value defines how something looks or sounds: 15-bit color, its tile formats, its pitch and envelope scales, its 8-bit volumes. That way a converted game's numbers carry straight across. Where the SNES had a limit, such as screen size, sprite count or sample memory, the API takes a wider type and the limit becomes a setting.
- There are no addresses, registers, ports or clock. You work with objects you create, and you hold them by handles such as `nshvc_tiles` and `nshvc_map`. Positions are in pixels. Time is the update count and real time.
- If you use the API wrong, the engine reports it and names the call and the bad value. A debug build ends the run there. A release build reports it once and ignores the call. Reports go to stderr: on Windows that's `log.txt` in the save folder, and on Android the system's log, under the tag `nativeshvc`.

## 1. The game and the loop

```c
typedef struct nshvc_game {
    const char *title;          /* window and app name */
    const char *id;             /* save folder name: letters, digits, dashes */
    uint32_t    update_hz;      /* the fixed rate of update(), e.g. 60; at most 1000000000, a nanosecond each */
    void (*init)(void);                         /* once, before the first update */
    void (*update)(const nshvc_input *input);   /* game thread, update_hz times a second */
    void (*draw)(float between);                /* game thread, once per picture */
    void (*shutdown)(void);                     /* once, at exit */
    nshvc_music music;          /* the game's music code (section 6); zeroed if none */
    float window_aspect;        /* the window's shape when it opens, width over height; 0: 4:3 */
    int   save_in_game_folder;  /* (6.12) 1: saves in the game's own folder where the host can (section 8); 0: the system's */
    uint32_t run_ahead;         /* (6.28) the most updates the game may be run ahead for the picture, and what it starts with (section 1.1); 0: never */
    void (*ahead)(const nshvc_input *input);    /* (6.28) a step ahead; NULL: update */
} nshvc_game;

int nshvc_run(const nshvc_game *game, int argc, char **argv);   /* returns at exit */
```

The engine owns the loop. It calls your game only through these functions, and never enters game code at any other time.

`update` runs at `update_hz` in real time, as many times as it needs to catch up. Then `draw` runs once for each picture the display takes. `between` goes from 0 to 1 and tells you how far real time is past the last update towards the next. Use it to place whatever moved, because the engine never interpolates on its own.

**`draw` sets the whole picture** (sections 3 to 5). The engine takes what you set when `draw` returns, and the render thread draws it while your game goes on. Since 6.23 two pictures are in flight. The next one is asked for as soon as the render thread takes one, so your game updates and draws it while the one before is being recorded and is on the GPU. The game is never more than one picture ahead, so a picture is drawn at most one picture longer before it's shown than it was before 6.23.

**Displays that refresh at `update_hz`** (6.34). This is for macOS, on a display with one rate that's within 1 in 100 of yours, and for iPhones, iPads and Android, which always show 60 pictures a second (section 10). Each picture there is one update on from the one before, and `between` is 1. If updates went by the clock alone, a late picture would be followed by one that's two updates on and then one that's none on, and you'd see that as a jump.

The clock still keeps this within bounds. An update runs without a picture once it's 2.5 updates late. Time the display lost is let go at 1 part in 50 at most, but not while the game's socket is open (section 8.1), because networked machines have to keep to one time. While pictures come late the engine takes a third drawable, which costs a refresh of lag. It gives that back after a minute without a late picture.

A machine too slow for `update_hz` catches up on at most 0.25 s of real time and drops anything older. The game runs slower instead of falling further and further behind. Game state depends only on the updates that ran and their input.

`nshvc_updates()` returns the number of updates since `init`, and `nshvc_seconds()` returns real time, if you want them. Using real time in game logic makes it non-deterministic. That's your call (principle 8).

`nshvc_quit()` ends the run once the current call into your game returns.

### 1.1 Run-ahead (6.28)

```c
void nshvc_ahead_keep(void *p, size_t bytes, const char *name);
void nshvc_ahead_keep_calls(void (*save)(void), void (*restore)(void));
void nshvc_ahead_log(void *p, size_t bytes);
void nshvc_ahead_set(uint32_t steps);
uint32_t nshvc_ahead(void);
int nshvc_ahead_stop(void);
```

Some games answer a press a few updates after they read it, or draw between their last two updates. Run-ahead shows the answer sooner. Once the updates that are due have run, the engine saves the game's state, steps the game `run_ahead` updates further with the same devices held, and `draw` draws that world. Before the next real update it's all put back.

The real game is the same with or without it, and only the picture is ahead. A game that sets nothing runs the way it did before 6.28.

**How many steps.** Count the updates between a press and the picture that shows it, then take away one. That's the most that helps, and you can count them with `--input` and `--shots`. A game that answers in the same update that reads the press, and draws its newest state, gains nothing.

When the devices change, the steps ahead guessed wrong and the next picture is corrected, by at most `run_ahead` updates. More steps mean bigger corrections. `run_ahead` can be at most `NSHVC_AHEAD_MOST` (8). `nshvc_ahead_set` changes the number while the game runs, up to `run_ahead`, starting with the next update. You could make that a player setting.

**What you give the engine.** Only your game knows what its state is, so you have to say. Anything you leave out goes wrong.

- `nshvc_ahead_keep` names memory your updates change. Call it once for each piece, in `init` or before `nshvc_run`. Call it again with the new size if the memory has grown in place, and with 0 bytes when it no longer needs keeping (before you free or move it). It's copied out and in around every run of steps, so 1 MB of it is 1 MB copied twice an update.
- `nshvc_ahead_log` is for memory that's too large to copy whole. Call it before each write to that memory. In a step ahead it notes those bytes, and in a real update it does nothing.
- `nshvc_ahead_keep_calls` is for state you save and put back yourself. Your save runs after the kept memory is saved. Your restore runs after the kept memory and the engine's objects are put back.
- Set `ahead` when a step isn't the whole of `update`, for example to leave out menus and settings.
- Call `nshvc_ahead_stop` where a step must not go on, such as loading a level, reading files or freeing memory. In a step ahead it returns 1, your game returns at once, and that picture is the real update's. In a real update it returns 0.

**What the engine does in a step ahead:**

| | |
|---|---|
| The devices | Held the way the real update had them. Nothing is newly pressed or let go, and there's no movement, wheel or typed text |
| Tiles, maps, images, meshes, the palette, overlays, draw lists | Written as usual, then put back with the real world |
| Tiles, maps, images, meshes, lists and samples made in a step | Their ids go back, and the real update's objects get the same ones. The exception is when `draw` made one of that kind in the meantime: its own stays, and so do theirs |
| `nshvc_music_send`, `nshvc_save_write`, `nshvc_save_delete`, `nshvc_quit`, `nshvc_pause`, `nshvc_full_screen`, `nshvc_text_input`, `nshvc_knock`, `nshvc_sound_limits_set` | Do nothing. The real update does them |
| `nshvc_updates()` | The world's own count, in the steps and in `draw`. It's what the real update at that place will see |

Objects on the GPU can't be read back, so for a game with `run_ahead` the engine keeps a copy of each one's contents in memory. No steps run while the game is paused, and `shutdown` gets the real world.

**Rules for your game:**

- `draw` isn't part of run-ahead. What it writes to an object isn't put back, and what it changes in kept memory is lost. So write each object from your updates or from `draw`, never both, and write art that changes now and then in the update that changes it. If you mark art as changed in an update and write it in `draw`, mark it again in your `restore`.
- An update has to wait for the jobs it begins (section 2). A job that's still running would write into memory while it's being saved.
- An image that a list is drawn into (`nshvc_draw_list_to_image`) has to be drawn each picture. Its drawn contents aren't put back.
- A step ahead must not free memory that's kept, or that kept memory points to.

**Checking it.** `--ahead-check` holds each real update against the step ahead that guessed it, wherever the devices didn't change. The kept memory must come out the same. It prints the first byte of each piece that differs, by the name you gave it, and the run exits 1. If you left a variable out, it shows up there once it changes anything kept. So does anything an update reads that isn't game state, such as real time or word from the music code. That's a wrong guess, and it isn't a fault.

`--state FILE` writes a hash of the kept memory after each real update. `--ahead N` starts with N steps, no more than `run_ahead`. Together they let you compare a run with `--ahead 0` against one without it. Memory that holds pointers differs from run to run, so you can't compare that way with it.

`ahead_ms` in `nshvc_profile` is what the save and the steps cost. `tests/scenes/ahead.py` checks the engine's own part.

## 2. Threads and jobs

| Thread | Runs | May call |
|---|---|---|
| Game | `init`, `update`, `draw`, `shutdown` | Everything except sections 6.3 and 6.4 |
| Audio | The music code (section 6) | Sections 6.3 and 6.4 only |
| Job | Job functions | `nshvc_draw_list_*` on lists the job was given, and nothing else |
| Render, system | The engine's own | Never game code |

```c
typedef void (*nshvc_job_fn)(void *context, uint32_t index);
void nshvc_jobs(nshvc_job_fn fn, void *context, uint32_t count);           /* runs fn for 0..count-1; returns when all are done */
nshvc_job_group nshvc_jobs_begin(nshvc_job_fn fn, void *context, uint32_t count);
void nshvc_jobs_wait(nshvc_job_group group);
uint32_t nshvc_cores(void);
```

On one core, jobs run in order on the calling thread, so your game is correct on any machine (principle 11).

The engine never lets timing change game state. A job writes only its own results, and your game reads them after the wait. Nothing from the render or audio threads is ever handed to the game.

## 3. The picture

You set the picture in `draw` with these calls. They're the SNES's capabilities, in its units. The engine draws them natively on the GPU, and nothing is emulated. The picture is drawn at the window's own resolution, except when its layers and sprites are all on whole dots. That one is drawn at its own size and enlarged once (6.33.1):

| Capability | Drawn as |
|---|---|
| Tile layers | One instance for each 8 x 8 texels of a tile the screen shows, placed by the scroll. The vertex stage reads its map entry, and its texels come from the tile set's texture. The engine keeps track of whether each tile written is blank (every texel 0), solid (none) or mixed. It draws solid and mixed tiles separately and skips blank ones, so a layer's cost follows what its tiles hold |
| Mosaic | One instance for each block, of the one texel it shows |
| Mode 7 | A plane textured through the matrix. The plane is drawn into a texture from its map and tiles when they change |
| Sprites | One instance each, or several pieces where the line limits or the wrap cut one. The first in priority order to show a pixel keeps it, by a stencil bit |
| Images as layers, draw lists | A quad for an image, and the list's own triangles and lines |
| Priorities between layers and sprites | Depth and the depth test |
| Windows | Stencil bits, set from rectangles made from the window edges |
| Changes by line | Strips. Rows (and columns) where a capability's values are the same are drawn together, with those values |
| Color math, brightness, blanking | Done where a layer's color is written, on its own pixel and what the other screen shows there. The sub screen is drawn into a target of its own only on pictures whose math needs it. The math is exactly what the SNES defines: each channel in 5-bit steps (eighths of a step for colors past 15 bits) added or taken away, halved and kept to the range, then brightness |
| Hires | The sub screen in the main's even half-columns, by a stencil bit |
| Interlace | Drawn progressive. Every picture has the rows of both of the console's fields, and nothing is kept from the picture before |

Texels are drawn sharp. A pixel that one texel covers takes its color whole, and only a pixel that an edge between texels falls in mixes the two. Where Mode 7's plane is drawn smaller than its texels, the engine reads it from the plane in color and its smaller levels by arithmetic. That's the same on every GPU, so it doesn't shimmer.

Edges of geometry are smoothed by the picture's samples: 4 a pixel where the GPU has them, else fewer (8 before 6.20). Where Mode 7 is smaller than its texels and covers see-through ones, a pixel's share of the plane is a whole number of those samples. It's exact to within half a sample, and two GPUs with different counts differ a little there.

The cost follows what your game draws. A draw list's rows of one setting are drawn once, however the setting changes down the screen, and so are the sprites'.

### 3.1 Screen and settings

```c
typedef struct nshvc_screen {
    int32_t width, height;      /* any size, the game's to set; 0: the original's 256 x 224 */
    int32_t origin_x, origin_y; /* where the original's 256 x 224 sits in it, for layers that wrap */
    uint8_t overscan;           /* lets the console's 239 lines be shown, as the SNES's setting: what the original's
                                   limits and a layer kept to its size cover; it does not change `height`, which a game
                                   that shows 239 lines sets to 239 */
    uint8_t interlace;          /* modes 5 and 6 show their rows twice as fine; drawn progressive, every row in every picture */
    uint8_t brightness;         /* 0-15, the SNES's */
    uint8_t blank;              /* the screen black */
    int32_t show_left, show_right, show_top, show_bottom;   /* the part shown, the rest black; right, bottom 0: to the edge */
    float   aspect;             /* shown shape, width over height: 0 the original's pixels (256 x 224 is 4:3), 8.0f / 7.0f etc; NSHVC_ASPECT_FILL fills the window */
    uint8_t brightness_sub;     /* (6.13) 256ths of the way to the level above: see below */
} nshvc_screen;
void nshvc_screen_set(const nshvc_screen *s);
typedef enum nshvc_picture_shader { NSHVC_SHADER_NONE, NSHVC_SHADER_CATHODE, NSHVC_SHADERS } nshvc_picture_shader;
void nshvc_picture_shader_set(nshvc_picture_shader shader);        /* (6.41) */
const char *nshvc_picture_shader_name(nshvc_picture_shader shader);
void nshvc_cathode_beam_scan(int on);                             /* (6.44) Cathode's beam, off at first */
int  nshvc_cathode_beam_offered(void);                            /* (6.44) 1: this display can show it */

typedef struct nshvc_limits {
    uint16_t sprites_per_line;  /* 32 the SNES's; 0 none */
    uint16_t sprite_tiles_per_line;  /* 34 the SNES's; 0 none */
    uint8_t  sprite_wrap;       /* sprites wrap at 256 rows, as the SNES's */
    uint8_t  layer_clip[5];     /* a layer (BG1-4, sprites) kept to the original's 256 x 224 */
    uint8_t  blank_hides_sprites;   /* (6.7) a line below a blanked one shows no sprites, as the SNES's */
} nshvc_limits;
void nshvc_limits_set(const nshvc_limits *l);   /* the default is no limits */
```

**Picture shaders** (6.41). `nshvc_picture_shader_set` picks what the finished picture is shown through, starting with the next picture. Call it on the game thread, whenever you like, and it lasts until you change it. `NSHVC_SHADER_NONE` is the default. It adds no render passes, and the picture is the same to the byte.

`nshvc_picture_shader_name` gives a shader's name ("Cathode", "None", or NULL past the last). Your settings menu can list them all from 0 to `NSHVC_SHADERS - 1` without knowing any of them. Calls made during a step of run-ahead are ignored. Game coordinates and input mapping don't change. The null renderer produces no image.

| Shader | What it is |
|---|---|
| `NSHVC_SHADER_CATHODE` | **Cathode**: a slot-mask TV, simulated from the game's own dots and layers |

`nshvc_display_filter`, `NSHVC_FILTER_NONE` and `NSHVC_FILTER_CRT` are the names from before 6.41. They're the same call and the same two choices.

A picture shader isn't a pass over a finished window. It says how the scene is to be drawn, and it gets the scene by its dots and layers, including what lies behind each dot. Each one is a file of passes (`src/engine/cathode.c`), a directory of programs (`src/render/shaders/cathode`) and a line in the engine's table. `src/engine/picture_shader.h` has the steps to add another, and the renderers don't need to change for it.

**Cathode: how the scene is drawn.** When every layer and sprite stands on whole dots, the scene is never enlarged. Its dots are kept one texel each, and the beam is worked out from them exactly. An overlay (touch buttons, say) doesn't change that (6.41.3). It's drawn by itself on the tube's own raster and laid over the scene's light, so the scene under it still goes by its dots.

Anything else, including list-only pictures, is drawn on that raster. Along each line it has as many samples to a picture height as the window has pixels there, from 1344 to 1920, and there are four rows to each line (two above 300 lines). Where the GPU has four samples a pixel, it's drawn with half as many pixels each way, since those samples make up for them. Tiles and sprites that only lie between dots get what their movement needs: something that only moves down the screen keeps one texel to a dot along its lines, and something that only moves across needs no more than one row to a line. When things lie between lines at up to four different fractions, the scene is drawn once for each, at a row to a line. Past that it gets six to ten rows to a line, by how many pixels tall a line is in the window. If the layers all stand on whole dots and only some sprites don't, just the area around those sprites is drawn on the raster. The rest is the picture at one texel to a dot, enlarged, which comes out the same. An all-black picture is worked out like any other, so a phone's GPU doesn't slow down during a fade and then run late on the picture after it. Each sample is taken from the one dot under it and never mixed from two. So whatever scrolls is as bright at every fraction of a dot, and you can't see the change to and from whole dots.

The window's size matters only where the lit tube is shown, and in how finely the beam is spread along its line. What lies around the picture's shape is shown as it is.

The programs are `src/render/shaders/cathode/*.frag`. What they share, constants included, is in `cathode.glsl` there. Run `sh src/render/shaders/build.sh` with DXC installed to regenerate all four renderers' tables.

Every pass but the last two works on the signal, in 16-bit float targets. Their size comes from the dots, the raster or the picture's shape, never from the window, and the scene is drawn at that size too. Only `screen` and `tube` draw at the window's pixels. So there's no reference size, no integer scale and no switch between resolutions.

If the display wants another picture of the same update, and nothing in the scene moved, the signal isn't worked out again. Only `screen` runs. Your `draw` can write the same tiles, colors and images again and it still counts as the same picture (6.41.4).

A scene that stands still from one update to the next isn't worked out again either. The phosphor's glow and the glass still move on in time, so a held picture settles the way it should. A movie at 15 frames a second is the best case, because three of every four updates show the same frame (6.41.4). A paused game keeps its picture for as long as it's paused (6.41.5).

| Pass | What it does |
|---|---|
| `lines` | Turns the scene's raster into scanlines, continuous along each, and from voltage to light (exponent 2.2). The number of lines is the screen's height in game units, twice that when interlaced, and 480 when it's above 576. A picture of draw lists in the window's own pixels (`nshvc_picture_lists`, `NSHVC_ASPECT_FILL`, a list of another size than the screen) gets the lines of a 256 x 224 screen at 4:3 in the middle of the window, so whatever is laid over it at that size stands on them |
| `../show_peel`, `veil` | A scene of tiles is drawn twice more: once for the layer each dot shows, and once without it for what lies behind. Then a layer that covers every other dot is evened out over that |
| `weave`, `wave`, `woven` | What the trap needs to know of each dot: whether it's part of a dither's grid, how much alternates around it, and how much of a dither it's in. They run once for each dot, however large the window is |
| `dots`, `video` | The TV's trap. It takes a narrow band at every other dot out of the light, as a composite set does. `dots` works on the dots, and `video` puts what it found onto the raster when the scene is drawn there |
| `laid` | Puts the overlays over the scene |
| `gun` | The beam along each line, worked out once for each line however tall the window is. It gives the light that lands, from a spot as wide as each gun's own current and the amplifiers' 8 MHz make it, and how tall that spot is. It also adds the phosphor's glow from the picture before |
| `glass` | Light spread inside the faceplate, near and far (about 3% and 1% of the light). A twentieth of the far part is what the front of the glass reflects whole, and it lands no nearer than 1.75 thicknesses of the glass from where it left |
| `screen` | The lines, each as tall as the beam pass says, plus the slot mask and the glass, at the window's own pixels |
| `tube`, `scan` | With the beam scan on (below), the same light, worked out once for each picture and kept while the beam crosses, and how much of it each refresh shows (6.41.4) |

**Scanlines.** These are Gaussian beams integrated over each window pixel. Each point of a line has the width its own light gives it, gun by gun. The gap between lines is dark up to the middle grays and narrows toward white, but it never closes (6.39.1). Below white, no light is lost, because the line is as much brighter as it is narrower.

White has no room for that in a plain window. Its lines are flat at the window's white with steeper sides, and their gaps are at about 230 of 255. That leaves white and the full colors at about 250, with the matrix between the slots counted. A pale color gives up the same share in all three channels, so it stays as strong. On a display that goes brighter than white, white's lines are like any others. Where the window has too few pixels for a line, a smooth blend of the lines replaces the beams, so they fade out before they could beat with the pixels.

**Dithering.** A dither becomes a tone. The dots themselves say where one is (6.41.1): a section where two colors swap from dot to dot, both along the line and from line to line. A dot in that grid is alone. It's unlike all four beside it, and its own color shows up again across a corner and two dots away. Where ten or so of the same two colors stand near each other, every dot that belongs to them goes to the mean of the two, right to the section's edge and however narrow it gets. Strokes of writing go on from dot to dot, and a lone slanted stroke has no matching dot two away, so neither is taken for a dither.

Anything else that alternates runs together the way it does on a composite set, from the signal's bandwidth and its trap. Like a good set's comb, it holds each line against the ones next to it (6.40.1). Dots that change places from line to line run together, however small the patch. Strokes that stand in columns stay apart, so small writing with strokes on every other dot keeps its holes. Columns that go on for 16 lines or more, like a waterfall's, run together too, and from 8 lines up they do in part. It's the same rule for every dot, whatever is drawn.

A checkerboard shadow reads as a see-through one, and its light is kept. A TV could only smear the finished picture. Here a layer is still separate from what it covers, so only the cover is evened out, and what lies behind stays as sharp as it was drawn. As with a TV's trap, a clear dot is evened out only as far as it stands out from the dots on both its sides, so the gap between a letter's shadow and the next stroke stays dark (6.38.2). This needs tiles or sprites. It doesn't work on a hires row or a draw list's layer.

The trap is left out where a picture is sent at two columns to a dot or finer, because there every other dot is a letter's strokes and the gaps between them. That covers hires rows, whatever an overlay covers (6.37.1), and rows that show a tile layer with more than one texel to a dot (6.37.2).

**Stepped shading** (6.38.3). Games often shade a menu window or a sky with a fixed color that goes by single steps of 32, a set number of lines each (`NSHVC_LINE_FIXED`, with `NSHVC_LINE_SUBTRACT`). A step like that is as strong as the scanlines, and you see it as a beat between them. Under Cathode each line gets the smooth shade the steps stand for. It's worked out from the lines' own values before anything is drawn, separately for each part of a line, and it's never more than half a step from what the game gave.

A change of more than one step is an edge and stays as sharp as it is. A picture whose lines are cut into more than 24 parts is left alone. Without Cathode the steps are exactly the game's, unless the game asks for the same smoothing there (`nshvc_shades_smooth`, 6.39).

**Dots along a line** (6.40). They run together the way a beam's brightness slides from one to the next, and that turns the steps of a drawn edge into a shape. It's done on the dots the console sends, at their boundaries. How far two of them mix depends on the light of the brighter one, gun by gun, and grows gently with it, from about a fifth of a 256-dot line's dot to a third (as a standard deviation). Nothing else changes it, including the size of the step and what is drawn, because edges of different kinds side by side look uneven. Lines don't mix with each other.

Measured in a picture of 2880 rows, an edge takes about 1.1 of a 256-dot line's dot to rise. A one-dot stroke has about 60% of white's light, and a one-dot gap in white about 43% of it.

**The slot mask.** It's a lattice of red, green and blue slots, each next triad half a slot lower, written as a Fourier series. Each wave is dropped on its own as it nears what the pixels can hold, so the mask appears by degrees as the window grows. The waves have no mean, so the mask moves light around and loses none. Slots widen as they're driven but never close. You can see the matrix between them in white too, more faintly (6.39.1).

**The phosphor.** It falls by first and second order decay, solved for the time between two pictures, so the refresh rate doesn't change it. After a 60th of a second about 2% of red's light and 1% of green's is left, and nothing visible is left after three. A held picture is steady.

**The surge** (6.40). When a picture is suddenly brighter, the high voltage gives. The raster grows, by up to 0.9% from black to a white screen, and the spot swells by up to half, until the supply catches up in a sixth of a second or so. When it's suddenly darker, it shrinks. Walking or scrolling is too small a change to show. The slots are on the glass and stay where they are. The surge follows the scene's own light, and in a picture that isn't changing the raster is exactly in its place.

**Bloom** (6.40). It's real light: what a dot gives to it is taken from the dot, and none is added. A gun driven hard has more electrons in its beam than the lens can bring to one spot, so a bright dot flares and a middle tone hardly does. That light, along with what scatters in the powder and the glass, falls off fast. Beside a white block 30 dots wide it's about 2% of white's light two dots away, 0.6% at four and 0.2% at ten.

It lands on the slots like any other light, so you see the phosphor pattern in it. Beyond it there's a fainter ring about ten lines out, from light that meets the front of the glass too flat to leave and comes back. With the beam scan on (below), bloom flares as the beam passes and is dark until the next picture. Without it, it's steady, at the same light.

**Brightness and color.** Brightness is kept. A flat color from black to near white comes out within 0.5% of its light, and white within 1%. Black is 0.

Color stays as strong as it is with no shader. A flat color holds 98% or more of its strength (Oklab chroma), and its hue within a degree. Small things of a strong color, next to white or black, average to the same color, with a difference well under what you can see. To get there, the video stage filters light, where a real TV filters voltage and loses some at each colored edge. It also has no narrower band for color, which composite video does.

**HDR.** When Cathode is on and the window is on a display that can go brighter than its white, it uses that light by itself. There's no setting. The picture is as bright and its colors are the same. What changes is that the slots stay narrower with more contrast, in white too, because brighter phosphor (up to about 1.4 times white) makes up for the darker matrix.

How far it goes follows what the display can show at that moment, and with no headroom you get the plain picture. With Cathode off, or on any other display, the window is the 8-bit one it always was. `nshvc_picture_read` always gives the plain picture.

| System | When |
|---|---|
| macOS, iOS 16 on | The screen the window is on has headroom (EDR). The color space is the plain window's own, extended past white |
| Windows, all three renderers | HDR is on for that monitor in Windows' settings. White goes where the player's SDR brightness setting puts it, in scRGB. Under Vulkan the surface has to offer scRGB too |
| Linux, Android | Never, for now. The engine can't find out there where the display puts everything else's white |

**See-through columns.** Games drew waterfalls, shadows and lamplight as every other column and let composite video blend them. A composite set keeps the color signal out of the brightness with a trap at 3.58 MHz, and that also takes out detail that alternates about as fast.

`video` has a trap like that. It's narrow, and it's set to every other dot of the picture's own lines instead of the color signal, so it works at 256 dots, at 320 and stretched (`NSHVC_ASPECT_FILL`). By calculation about 4% of the alternation is left. It's the same on all three guns, so it mixes the two columns' colors and adds none of composite's rainbows or smeared color. It's also the same everywhere on the screen.

Because it's narrow, it leaves most of a letter's strokes alone. It takes no more from a place than stands out there from the dots on both sides, so it doesn't draw faint columns beside a strong edge the way a narrow filter alone does. For the same reason, the outermost few columns of a striped area keep some of their stripes.

**The beam scan (motion).** A real tube draws its picture from the top down, and Cathode can do that too. It's a setting, off until a game turns it on (6.44):

```c
nshvc_cathode_beam_scan(1);                     /* on; 0 is off, the default */
if (nshvc_cathode_beam_offered()) ...           /* it can run on this display */
```

With it on, each picture is spread over the display's refreshes. You see moving things for less long, so they stay sharp as your eye follows them. Off, each picture is held steady.

I made it a choice because it can flicker. It runs apart from the game, so a slow game can't disturb it, but it does need the system to show every refresh on time. One late refresh is a flash, and no system promises there won't be any. So leave it to the player: list "Cathode" and "Cathode (Beam Scan)" in your menu, start with the first, and look at `nshvc_cathode_beam_offered` when they pick the second. It says 1 when the display is at 120 Hz or more, and never on phones and tablets, which run at 60. While it says 0 the setting does nothing, so tell the player why and go back to Cathode. My games put up "120hz+ Display Required" in one of their own windows.

Ask again whenever you draw the menu, because the window can move to another display. You don't have to turn the setting off for a slower one. The beam stops by itself with the next refresh, and it's back when the window is.

Each point gives exactly the light it would have had, in one burst no brighter than the window's white (twice that at most in HDR). All three guns' bursts are the same length, so brightness and hue stay put. A dim point's burst is short. In SDR full white never goes out, so the brightest things gain the least. The method follows the CRT beam simulator by Mark Rejhon (Blur Busters) and Timothy Lottes (blurbusters.com/crt). The code is this engine's own.

- It takes a whole number of refreshes to a crossing, because a fraction would pulse: 2 at 120, 144 and 165 Hz, and 4 at 240. A game under 50 updates a second has each picture drawn more than once.
- The beam doesn't wait for the game. It runs on its own thread, at every refresh, from the last picture the GPU finished. If a picture is late, the one before it gets another whole crossing. You'd see something move a moment late, but the light stays the same. To make room, the screen has one more picture waiting than it would without the beam, which is one refresh of extra lag.
- The rate is the one the system gives for the display. On a Mac with ProMotion it's the most the display can do, or 60 in Low Power Mode. Linux needs RandR (`libXrandr`), and without it the beam isn't offered.
- The beam goes ahead of the game's own drawing on the GPU. Direct3D 12 has a queue for work that comes first, and on Metal it has a queue to itself. Direct3D 11 and Vulkan have no such thing, so there each picture is sent a pass at a time, with at most two waiting. The beam is never behind more than that.
- A game that draws in between its updates with `between` shows one of those pictures for each crossing.
- A 60 Hz tube flickers a little, and so does this. The start of the crossing moves on by a refresh about every 16 seconds, so an LCD isn't driven unevenly and left with a ghost.
- `nshvc_picture_read` gives the steady picture. While the beam is crossing, that's the picture the crossing began with.

**What's documented and what's estimated.** The forms are documented physics: a spot that's close to Gaussian and grows with beam current, light trapped in the faceplate, and red (europium) phosphor that decays slower than the sulfide green and blue. The numbers are estimates for a large, well kept consumer slot-mask set, tuned by eye and by the checks below. None of them was measured from a TV, Toshiba's or anyone's. How much stronger the mask is in HDR is an estimate too, and I haven't judged it on an HDR display yet.

A few things are left out on purpose:

- The automatic beam limiter. In a window's fixed range it could only darken the picture.
- Misconvergence, curvature and noise.
- A beam that wavers from picture to picture. I tried it, and it only looks like a fault.
- A change of primaries, which would wash out the game's colors.

**Cathode's checks.** Build `crt_check` and `crt_look` with `NSHVC_TESTS=ON`. Run them from the build directory, at any size from 256x224 up:

```sh
RR_SIZE=1371x893 tests/crt_check --headless --updates 9
RR_SIZE=1371x893 tests/crt_look --headless --updates 126
RR_SIZE=1371x893 RR_HDR=2.2 tests/crt_look --headless --updates 126
RR_SIZE=1371x893 RR_SCAN=4 tests/crt_scan --headless --updates 40
RR_SIZE=1371x893 RR_SCAN=1 RR_DRAWS=2 tests/crt_headroom --headless --updates 60
RR_SIZE=1371x893 RR_SCAN=2 RR_SCAN_PART=0.3 tests/crt_headroom --headless --updates 100
RR_SIZE=1371x893 tests/crt_scroll --headless --updates 140
RR_SIZE=1371x893 tests/crt_surge --headless --updates 130
RR_SIZE=1371x893 tests/crt_twice --headless --updates 60
RR_SIZE=1371x893 tests/crt_still --headless --updates 460
RR_SIZE=1371x893 RR_SCAN=2 RR_DRAWS=2 tests/crt_still --headless --updates 460
RR_SIZE=1371x893 tests/crt_seldom --headless --updates 120
RR_SIZE=1371x893 tests/crt_paused --headless --updates 30
```

- `crt_check` checks the energy, the edges, the interlaced path and the unfiltered one. It doesn't know about `RR_HDR`.
- `crt_look` checks tones and primaries, 56 colors flat and in small squares against what was asked for, evenness, the halo, the decay of red and green, the two fields and the picture's shape. It also checks dithering against a letter's stroke and against writing at two columns to a dot (an overlay's, a hires row's, finer tiles'). `RR_SAY=1` prints its numbers.
- `crt_scan` adds up the refreshes of a crossing and holds every pixel's light and hue to the steady picture's. Then it changes the picture and checks that what the beam hasn't reached yet still shows the old one. `RR_SCAN=N` draws each picture as one of N refreshes. It also checks that a point's burst is the same wherever it is on the screen. `RR_SCAN_PART=0.3` starts the crossings that far into a refresh.
- `crt_headroom` changes how much brighter than white the display can go, and checks that no part of a still picture gets brighter or darker for it. The first line above does that to the steady picture, between two refreshes of one update. The second does it to the beam.
- `crt_scroll` holds a stroke's light and place to those on a whole dot, at eleven fractions of a dot in both directions.
- `crt_surge` checks that a picture that's suddenly brighter swells by the right amount, and that a held or settled picture doesn't swell at all. The others run without the surge (`RR_STEADY=1`, for tests).
- `crt_twice` draws every update three times and checks that the picture stays the same to the bit, however much moves from one update to the next, and that a draw that does change something still shows it. `RR_DRAWS=N` draws each update N times with no window.
- `crt_still` shows scenes that stand still for a while, once as the engine draws them and once with every update forced to be worked out whole. The two have to match to the bit.
- `crt_seldom` reads two pictures with none before them read, and holds them to the same ones with every picture read.
- `crt_paused` draws one update 300 times, as a paused game does. The picture has to stay, and settle.

`RR_HDR=N` draws as if for a display that shows N times its white, dimmed N times so it can be read. On a Mac the Vulkan renderer runs these too, through MoltenVK (`-DNSHVC_HOST=null -DNSHVC_RENDER=vulkan`).

**A brightness between levels** (6.13). Use `brightness_sub`, or the line field `NSHVC_LINE_BRIGHTNESS_SUB`, for a fade drawn between your updates. It takes the picture `brightness_sub` 256ths of the way from level `brightness` to the level above. Each color is dimmed as the SNES dims it at both levels, then the two are mixed and rounded (`maths.glsl`). At 0 the picture is exactly the console's. At brightness 15 it does nothing.

### 3.2 Tiles, maps and palettes

```c
nshvc_tiles nshvc_tiles_create(uint8_t bpp, uint32_t count, uint8_t texels_per_pixel);  /* 2, 4 or 8 bpp; texels_per_pixel 1, or more for high-resolution art */
void nshvc_tiles_write(nshvc_tiles t, uint32_t first, const void *data, uint32_t count, nshvc_tile_format f);
                                        /* f: the SNES's planar formats, or packed indices, or Mode 7's;
                                           count 0 writes nothing; a tile never written reads 0 */
typedef struct nshvc_map_entry { uint16_t tile; uint8_t palette, priority, hflip, vflip; } nshvc_map_entry;
nshvc_map nshvc_map_create(uint32_t width, uint32_t height);   /* in tiles, any size */
void nshvc_map_write(nshvc_map m, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const nshvc_map_entry *entries);
void nshvc_map_write_snes(nshvc_map m, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *words);
                                        /* the SNES's 16-bit map words, for converted data */
void nshvc_palette_write(uint32_t first, uint32_t count, const uint16_t *bgr15);   /* entries 0-255 are the SNES's; past them (6.8) see below */
void nshvc_palette_write_rgb(uint32_t first, uint32_t count, const uint32_t *rgb24); /* colors past 15 bits */
```

Writes are uploads. Only what changed crosses to the GPU, and a write in `draw` shows in that picture.

**The palette has no fixed size** (6.8). Entries 0-255 are the SNES's, and everything reads them as before. A write past entry 255 grows the palette to hold it, in whole pages of 256 entries. Only sprites read those entries (`nshvc_sprite.palette`, 3.5). Layers, Mode 7, direct color and indexed images read entries 0-255 only. An entry you never wrote is 0, black, the same as in the first 256.

The limit is the GPU's texture size. The palette holds 3,145,984 entries, which is 12,288 pages or 196,616 sprite palettes. A write past that is reported and ignored. The rest of a texture's 16,384 rows goes to the palette's per-line versions and the pages a line change copies. A page crosses to the GPU only when it's been written since it was last sent. If you never write past entry 255 there are no pages, so nothing extra is sent, kept or read.

### 3.3 Layers

```c
typedef struct nshvc_layer {
    uint8_t     enabled_main, enabled_sub;
    nshvc_tiles tiles;
    nshvc_map   map;
    uint8_t     tile_size;          /* 8 or 16 */
    int32_t     scroll_x, scroll_y;
    uint8_t     mosaic;             /* 1-16 */
    uint8_t     wrap;               /* the map repeats */
    nshvc_map   offset_per_tile;    /* modes 2, 4, 6: the SNES's scheme, or none; a line in another mode draws without it */
    uint8_t     direct_colour;
    nshvc_image image;              /* in place of tiles and map: a whole picture, such as a high-resolution or
                                       full-color background (section 4) */
    nshvc_draw_list draw_list;      /* in place of tiles and map: your own drawing, such as chip work (section 4) */
    int16_t     scroll_x_sub, scroll_y_sub;     /* (6.10) 256ths of a pixel added to the scroll: see below */
    uint8_t     offset_per_tile_own;            /* (6.14) offset_per_tile is a table of the layer's own: see below */
    uint8_t     draw_list_place;                /* (6.38) NSHVC_LIST_BACK, _FRONT or _OFF: see below */
} nshvc_layer;
void nshvc_mode_set(uint8_t mode, uint8_t bg3_priority, uint8_t hires);   /* modes 0-7: bpp and priority order, as the SNES's */
void nshvc_layer_set(uint8_t layer, const nshvc_layer *l);                /* layers 0-3: BG1-BG4 */
```

**Offset-per-tile from the layer's own table** (6.14). With `offset_per_tile_own` at 0, `offset_per_tile` is read the way the SNES reads BG3's map: at BG3's scroll, and within the size of BG3's map. That's the default, and it's 6.13's picture.

At 1 it's a table you keep for the layer. Row 0 holds the horizontal entries and row 1 the vertical ones. In mode 4 there's only row 0, like the console's one row. The screen's offset column c reads the table's column c - 1, wrapping at the table's width. As on the console, the first column takes none.

The entries are the SNES's words: the layer's enable bit is 13 for BG1 and 14 for BG2, and in mode 4 bit 15 chooses vertical. Their values are in the layer's own pixels, and they replace the scroll as the console's do. BG3's map and scroll aren't read. So if your layers aren't the console's 512 or 1,024 pixels, or your picture has more columns than the console's 33, you can give the offsets in your own terms.

At 2 (6.15) the table is read the same way, but the screen's first offset column takes an entry too. Offset column c reads the table's column c, wrapping at the table's width. The console's first column has no entry and is drawn at the layer's own scroll. That's right when your picture's first column is the console's. If your picture reaches further left than the console's screen, use 2 so that column gets its offsets like the others.

**A draw list and tiles in one layer** (6.38). `draw_list_place` says how deep a layer's draw list lies. `NSHVC_LIST_BACK` (0) puts it where the layer's priority 0 tiles are, and `NSHVC_LIST_FRONT` where its priority 1 tiles are. With `NSHVC_LIST_OFF` the list isn't there, and the layer shows its tiles and map, or its image, which you can give it alongside the list.

Lines can change this (`NSHVC_LINE_DRAW_LIST + layer`, section 3.7), and so can part of a line with `nshvc_line_from`. So a list can draw some lines of a tile layer, such as a sky, while the tiles draw the rest.

**Places between pixels** (6.10). If you draw pictures between your updates, you keep places in fractions. These fields carry them, in 256ths of a pixel, added where the picture is drawn:

- A layer's `scroll_x_sub` and `scroll_y_sub`, and by line `NSHVC_LINE_SCROLL_X_SUB + layer` and `NSHVC_LINE_SCROLL_Y_SUB + layer`.
- Mode 7's `scroll_x_sub` and `scroll_y_sub`. They go through the matrix, after the console's rounding of the whole scroll's products.
- A sprite's `x_sub` and `y_sub`.

The picture is drawn at the window's resolution, so a fraction moves the drawing by that share of the window pixels in a screen pixel. At four window pixels to a screen pixel, 64 moves it by one. An edge that falls inside a window pixel mixes the two colors by the sharp-texel rule above.

A sprite's piece is moved by its fraction first, then kept to the strip of lines that a per-line value makes, such as a brightness step or a window edge. So a piece drawn across a strip's edge shows its whole moved shape, with no bare row or column along that edge. Before 6.14.1 you'd see a line of the backdrop's color there.

Whatever the console decides by the pixel still goes by the whole place: a sprite's lines, the sprite and tile limits on its line and the wrap, offset-per-tile's columns, mosaic's blocks and the windows. A layer under mosaic doesn't take its fraction. All 0, which is the default in a zeroed struct, means the whole place alone, and the picture is the same as 6.8's.

### 3.4 Mode 7

```c
typedef struct nshvc_mode7 {
    int16_t a, b, c, d;             /* the matrix, 8.8 fixed point, as the SNES's */
    int16_t centre_x, centre_y, scroll_x, scroll_y;
    uint8_t outside;                /* 0 repeat, 1 transparent, 2 tile 0 */
    uint8_t flip_x, flip_y, extbg;
    nshvc_tiles tiles; nshvc_map map;
    int16_t scroll_x_sub, scroll_y_sub;     /* (6.10) 256ths of a pixel added to the scroll: see section 3.3's note */
    uint8_t whole_map;              /* (6.26) 1: the plane is the whole map, of any size; 0: the console's 1024 x 1024 */
} nshvc_mode7;
void nshvc_mode7_set(const nshvc_mode7 *m);
```

Mode 7 is drawn as a plane at the window's resolution, with its texture coordinates from the matrix. The console's own pixel shows the texel the console shows there, and the window pixels in between show the plane in between.

Where a pixel covers more than a texel, the engine reads the plane in color at a smaller level. It picks the level whose texels are no longer than the pixel's footprint, then takes the texels under the footprint, each by its share of the footprint's area. That's the exact area mean wherever the footprint covers whole texels of that level. Where it doesn't, the plane is flat inside a texel. There's no GPU filter in it.

A footprint across the plane's edge mixes the plane and what's outside it by how much of each it covers. An `outside` other than 0, 1 or 2 is reported and not taken: `nshvc_mode7_set` takes the rest and keeps `outside` as it was, and a line change to it is left out. Each line's own rounding of the matrix, the same as the console's, holds on every row.

The shares are worked out in closed form from the footprint's four sides (6.28.2). Before that the footprint was cut to each texel, and a phone's GPU took 25 ms a picture for it. A footprint seen from the side counts as at least 1/256 of a texel thick.

To keep your own part of the cost down, write only what changed to maps and tile sets, in as few calls as you can. Each call is its own copy on the GPU, whatever its size, and thousands of them an update take longer than the drawing.

**A plane of the whole map** (6.26). With `whole_map` at 0 the plane is the console's: the map's first 128 x 128 tiles, 1024 texels a side. Scroll less center is kept to 10 bits, as the console keeps it.

At 1 the plane is the whole map. A picture that's wider than the console's, or that looks further, then has ground to show where the console's plane would repeat. The plane is a square, and its side is the next power of two of tiles that holds the map (at least 128, with tile 0 where the map doesn't reach). `outside` is what lies past that square, and scroll less center is taken whole.

The limit is the GPU's largest texture, 16,384 texels a side, or 2,048 x 2,048 tiles. A larger map is reported, and its first 2,048 x 2,048 tiles are the plane. A picture has one plane, that of the first line that shows Mode 7, as before.

**How the filtered planes are kept.** Where the plane is filtered, it's kept in color at full size with its smaller levels. A coloring here is a palette, direct color and tile set. Each layer (BG1, and BG2's two priorities) has a base, which is the most common coloring among its rows drawn smaller than their texels. The four other colorings whose rows are nearest are kept too. A row in one of those reads it in one read, exactly.

Past those, each coloring has the plane at a quarter of the size in its own colors. Its rows read the base, plus that plane, less the base at the same size. That's exact wherever a pixel spans four texels or more. Nearer than that, only the finest detail of the difference is lost. With tile 0 outside, tile 0 repeated across the plane is kept next to each of those, so a footprint across the edge mixes the two exactly.

Only colorings that are drawn smaller than their texels somewhere have planes. Each is made again only when its plane, tiles or colors change, and a plane of tile 0 only when tile 0's colors do.

This is the GPU memory for the console's plane. It's four times as much for each doubling of a whole map's side.

- The plane takes 1 MB.
- Each of up to three bases and four full-size planes takes about 5.6 MB.
- The quarter-size planes are in arrays of 64 layers, about 22.4 MB each. The first array holds the first 57 colorings past the full-size ones, and more arrays are added as more colorings come. They're kept once made.
- With tile 0 outside, there are up to seven planes of tile 0, about 5.6 MB each.

### 3.5 Sprites

```c
typedef struct nshvc_sprite {
    int32_t x, y;                   /* any position */
    uint16_t width, height;         /* any size in tiles x 8; the SNES's sizes are 8 to 64 */
    nshvc_tiles tiles; uint16_t tile;
    uint32_t palette;                           /* (6.8) any number, see below */
    uint8_t priority, hflip, vflip;             /* vflip of a sprite twice as high as wide (the SNES's 16 x 32 and 32 x 64)
                                                   is the SNES's: each square half flips in place, the halves keep their places */
    int16_t x_sub, y_sub;                       /* (6.10) 256ths of a pixel added to x and y: see section 3.3's note */
} nshvc_sprite;
void nshvc_sprites_show(uint8_t main_screen, uint8_t sub_screen);   /* which screens the sprites are on; until set, main only */
void nshvc_sprites_interlace(uint8_t on);   /* OBJ interlace (6.1): see below; off until set, each picture */
void nshvc_sprites_set(const nshvc_sprite *list, uint32_t count, uint32_t first_priority);
                                    /* in order; first_priority is the SNES's priority rotation */
```

**Sprite palettes** (6.8). A sprite's `palette` is a 32-bit number, so you have as many sprite palettes as you write colors for, where the SNES had 8. Palette p is the 16 entries from 128 + 16 p. Palettes 0-7 are entries 128-255, exactly as before. Palette 8 is entries 256-271, palette 100 is entries 1,728-1,743, and so on. You write them with `nshvc_palette_write` (3.2) and a `first` past 255.

A palette reads as black, like any unwritten one, if its entries were never written, or if an entry would lie past the palette's 3,145,984 or past 32 bits (p of 268,435,464 and up). It isn't an error. Color math takes palettes the way the SNES does, never 0-3 and always 4 and up, so palettes 8 and up take it.

If you write nothing past 255 and use no palette above 7, your game draws exactly as it did in 6.7, the same to the byte. The sprite struct did change, since `palette` is 32 bits, so you have to rebuild. If you set fields by name you don't have to change anything.

**OBJ interlace** (`nshvc_sprites_interlace`, 6.1). This is a sprite-wide setting. Like `nshvc_sprites_show`, you set it in `draw`, and it's off until you do. When it's on, each sprite is half as high on screen: `height` tiles cover `height * 4` rows, with two of the sprite's own rows to each.

The console shows the even rows in one picture and the odd ones in the next, with screen interlace (`nshvc_screen.interlace`) or without. The engine draws progressive, so every picture shows them all, each half a row high. Under OBJ interlace the SNES's size selects 6 and 7 give small sprites of 16 x 16 instead of 16 x 32, which is a hardware quirk. If you want that, give the 16 x 16 size yourself.

### 3.6 Windows, color math and brightness

```c
typedef struct nshvc_window { int32_t left, right; } nshvc_window;   /* screen columns */
typedef struct nshvc_windows {
    nshvc_window w[2];
    uint8_t layer_use[6];   /* per BG1-4, sprites, color: which windows, inverted, and their logic */
    uint8_t mask_main[5], mask_sub[5];
} nshvc_windows;
void nshvc_windows_set(const nshvc_windows *w);

typedef struct nshvc_blend {
    uint8_t  subtract, half, use_fixed;
    uint8_t  layers;                /* which of BG1-4, sprites, backdrop take part */
    uint8_t  clip, prevent;         /* the color window's regions, as the SNES's */
    uint16_t fixed_bgr15;
} nshvc_blend;
void nshvc_blend_set(const nshvc_blend *b);
```

### 3.7 Changes by line

```c
void nshvc_line(uint32_t line, nshvc_line_field field, int32_t value);
void nshvc_line_from(uint32_t line, int32_t column, nshvc_line_field field, int32_t value);  /* a split inside a line */
void nshvc_lines(uint32_t first, uint32_t count, nshvc_line_field field, const int32_t *values);
#define NSHVC_FADE(r, g, b)     /* (6.38) one color of a fade: each channel 0 to 992, in 32nds of a 5-bit step */
void nshvc_fixed_fade(uint32_t first, uint32_t count, const uint32_t *colours);   /* (6.38) */
void nshvc_shades_smooth(uint8_t most);                                           /* (6.39) */
```

Any field in sections 3.1 to 3.6 can change from a line on. That includes scroll, palette entries, the fixed color, window edges, brightness, layer enables, mode, the Mode 7 matrix, and where a layer's draw list lies (`NSHVC_LINE_DRAW_LIST` + layer, 6.38). This replaces HDMA and raster interrupts.

For a palette entry, the field is `NSHVC_LINE_PALETTE` + entry and the value is a 15-bit color, as `nshvc_palette_write` takes. Entries past 255 work too (6.8). A line change to one of those copies the page it lies in, so a picture's cost is those pages and not the whole palette. An entry past 3,145,983 isn't taken.

**`nshvc_fixed_fade`** (6.38) gives the fixed color as a smooth fade, for haze or darkness over distant ground. With `NSHVC_LINE_FIXED` that comes out in bands, because it has 32 steps a channel and one color a line.

`colours` has one `NSHVC_FADE(r, g, b)` for each of `count` lines from `first`. That's the color at the middle of the line, and each window row between two middles gets a color between theirs. The first and last lines keep their color out to their edges. Two lines next to each other always fade into one another, so if you want a hard edge, that's where the lines you give have to end.

On these lines the fade is used in place of `fixed_bgr15` and `NSHVC_LINE_FIXED`, wherever color math takes the fixed color. Halving and brightness work as always.

**`nshvc_shades_smooth`** (6.39) does the same for any shading you give in steps with `NSHVC_LINE_FIXED` and `NSHVC_LINE_SUBTRACT`, like a menu window's, and it needs no colors. The engine works out the shade the steps stand for, separately for each part of a line, and never more than half a step from what you gave. A shade that goes from added to taken away goes through nothing.

`most` is how many steps of 32 two neighboring lines can be apart and still be one shade. Anything further apart, or with other color math, is an edge and stays sharp. At 0, which is where it starts, the steps are drawn exactly. It holds until the next call. A picture with a shade like this that would show its lines is drawn at the window's resolution, not dot for dot.

### 3.8 A picture of draw lists alone (6.25)

```c
#define NSHVC_PICTURE_LISTS 64
void nshvc_picture_lists(const nshvc_draw_list *lists, uint32_t count, uint32_t over);
```

This is for a game whose 2D is its own drawing. The picture is `count` of your draw lists (section 4), each drawn over the ones before, and nothing from sections 3.3 to 3.7. Layers, mode, Mode 7, sprites, windows, color math, brightness, blanking, limits and changes by line aren't read, whatever you set. Call it from `draw`, on each picture you want drawn this way.

- From `nshvc_screen_set` it takes `width`, `height`, `aspect` and the part shown, with black outside it. Overlays are drawn over it like over any picture.
- Each list covers the picture with its width x height, at the picture's samples (`nshvc_draw_samples` isn't read here). Each has a depth of its own over z's whole range in the list's order, so nothing in one list hides anything in another. A list that was never cleared, or has nothing drawn, is left out. A `count` of 0 is a black picture.
- A pixel is the vertex color, the image or your shader, and its alpha is how much of the pixel it covers, as in any list.
- `over`, 0xAARRGGBB, is blended over all the lists by its alpha, under the overlays. It gives you a fade to black or a flash over the whole picture in one value. 0 is none.
- Indexed images read palette entries 0 to 255 as they stand when `draw` returns. No row has a palette of its own.

On the GPU this is one pass into the window. It draws the lists, with the depth set back to the farthest after each one, then `over`, the black outside the part shown, and the overlays.

## 4. Images, the drawing pipeline and shaders

```c
nshvc_image nshvc_image_create(uint32_t w, uint32_t h, nshvc_image_format f);  /* indexed or full color */
void nshvc_image_write(nshvc_image i, const void *texels);   /* a full-color texel's alpha is how much of its
                                                               place it covers, on a layer or in a list */

nshvc_draw_list nshvc_draw_list_create(void);
void nshvc_draw_list_clear(nshvc_draw_list d, uint32_t width, uint32_t height);   /* its size in pixels */
void nshvc_draw_tris(nshvc_draw_list d, const nshvc_vertex *v, uint32_t count, const nshvc_material *m);
void nshvc_draw_lines(nshvc_draw_list d, const nshvc_vertex *v, uint32_t count, const nshvc_material *m);
void nshvc_draw_image(nshvc_draw_list d, nshvc_image i, const nshvc_rect *to, const nshvc_material *m);
void nshvc_draw_rule(nshvc_draw_list d, nshvc_fill_rule r);   /* smooth, or vertices on the list's whole pixels */
void nshvc_draw_samples(nshvc_draw_list d, uint32_t samples);  /* 1, 2, 4, 8 (the default) or 16 a pixel */

typedef struct nshvc_vertex {
    float x, y;         /* in the list's pixels, with sub-pixel precision */
    float z;            /* depth in the list, 0 to 1, nearest at the end the list's depth order says (0 by default) */
    float w;            /* what you divided x, y and z by to project them; 0 or 1 for none */
    float u, v;         /* in the material's image's texels */
    uint32_t colour;    /* 0xAARRGGBB, without an image; alpha 0 draws nothing */
} nshvc_vertex;
```

A draw list is your game's own drawing, such as its 3D. It's drawn natively, straight into the frame at the window's resolution. The list's `width` x `height` pixels cover the screen, like an image layer's do.

**Its place.** A list takes its layer's place (`nshvc_layer.draw_list`) among the layers and sprites. Its depths lie between the priorities in front of its layer's and the ones behind, so layers and sprites in front cover it, and it covers the ones behind. Within the list the nearer `z` is drawn, and of equal depths the later one, so a flat list draws in the order you give it. `w` makes texture coordinates follow perspective.

Its pixels take part in windows, color math and brightness as its layer's do. A list on a layer that neither screen shows isn't drawn at all.

**Samples.** Each of a list's pixels has several samples, 8 unless you set something else with `nshvc_draw_samples`. Each sample is composed like a pixel is (palette, see-through 0, priorities, windows, color math) and then the colors are averaged. Polygon edges come out smooth and nothing else changes. 1 gives hard edges.

A count above what the GPU can fill is capped to the most it can. The picture itself has 4 samples a pixel where the GPU has them, else fewer (6.20, and 8 before). A list with that many or more is drawn in the picture's own pass. A list with fewer is drawn into its own window-sized target at its count and then placed where its layer is. That costs one extra window-sized pass for that list, only on pictures where you ask for it. A picture draws at most eight lists this way. The rest are drawn with the picture's samples, and the engine reports it.

The setting belongs to the list and is kept until you change it. The picture `nshvc_picture_read` returns is made the same way.

**Alpha.** A pixel's alpha says how much of it a triangle covers. That share is kept as a whole number of the pixel's samples. It's exact for an edge. For a see-through surface it goes a step a sample: with 4 samples, alphas of 0.25, 0.5, 0.75 and 1 are exact, with 8 every eighth is, and anything between goes to the nearest. There's no blended drawing, so you can't get a smooth fade this way. If you want the same picture on every GPU, keep your alphas to quarters.

**Lines and images.** A line is one list pixel wide at any window size. A material's image is full color, or indexed through the palette with 0 see-through, and its texels are drawn sharp. Without an image you get the vertices' colors, mixed across the triangle.

Jobs can fill separate lists in parallel.

### A list drawn into an image (6.16)

This gives you your own drawing back as an image on the GPU. Use it for an effect of several passes, such as a backdrop blurred across and then down, without showing each pass or reading the picture back:

```c
void nshvc_draw_list_to_image(nshvc_draw_list d, nshvc_image target);   /* from draw: this picture, d into target */
```

- For this picture, the list is drawn into `target`, a full-color image (`NSHVC_IMAGE_RGBA`), and replaces what was in it. It isn't drawn into the picture, so you only see it where other drawing shows the image. The list's `width` x `height` pixels cover the image the way they cover the screen on a layer. A list and an image of the same size are a pixel to a texel, and a smaller list is stretched over it.
- Its pixels are the list's own colors. No layer's place, windows, color math or brightness apply, and there's no palette version by row, so an indexed image read in it goes through the palette as the picture's first row starts. Everything else about the list does apply: its triangles, lines, images and meshes, your shader and `nshvc_pixel()` (in the list's pixels), the fill rule, the draw state, and its samples (`nshvc_draw_samples`, as many as the GPU has up to that).
- It has its own depth, over `z`'s whole range in the list's order, cleared each time. That's 32-bit float where the device has it, like `nshvc_draw_depth_own` gives, though you don't need to call that. A Vulkan device without 32-bit float depth uses the depth it has, with NEAR_1 reversed into it.
- A texel's alpha is how much of it the list covers. Its color is the list's color there, straight (not multiplied by the alpha), as `nshvc_image_write` takes them. A texel the list doesn't cover is 0x00000000. A partly covered texel keeps its color to the precision of the covered share, because the samples are averaged in 8 bits and then divided by the alpha. That's exact where it's wholly covered, and within about 1 in 255 at half.
- Lists drawn after it in this picture read the result like they read any image (`nshvc_draw_image`, or a material's image, with or without your shader). So do a layer's image and an overlay. Every list that goes into an image is drawn before the picture, in the order you made the calls, so a list into an image that a later call reads is drawn first. A list can read the image it's being drawn into, and it gets what the image held before.
- It uses the list as it stands when `draw` returns. A list drawn into two images in one picture draws the same into both, and it can be a layer's list as well. A list that's never been cleared has no size, so the image is left as it was and the engine says so.
- Call it from `draw`, on each picture you want the image drawn again. The image keeps what was last drawn into it or written until one of those happens again. If you also write it (`nshvc_image_write`) in the same picture, the drawing replaces the write.
- It's the GPU's own drawing: a pass at the image's size (multisampled at the list's samples, then resolved) and a pass that copies it into the image. Nothing waits and nothing is read back, and it runs whether or not the window is shown. A picture can draw lists into images of up to 8 different sizes and sample counts, with any number of images and calls of those. The rest are left as they were, and the engine says so once.

### Instanced meshes (6.2)

These draw one model many times, with its projection done on the GPU. They're for a game that draws the same few meshes a thousand times a picture, whether they're flat-shaded triangles with a color a face, or textured:

```c
typedef struct nshvc_mesh { uint32_t id; } nshvc_mesh;
typedef struct nshvc_mesh_vertex { float x, y, z; float u, v; uint32_t colour; } nshvc_mesh_vertex;   /* model space; 0xAARRGGBB */
nshvc_mesh nshvc_mesh_create(uint32_t max_vertices);                                 /* up to 262,144 */
void nshvc_mesh_write(nshvc_mesh m, const nshvc_mesh_vertex *v, uint32_t count);    /* triangles; kept until written again */
typedef struct nshvc_view {
    float eye[3];                   /* where the eye is in the world */
    float rot[9];                   /* world to view, row major: view = rot * (world - eye) */
    float f, cx, cy;                /* screen x = cx + f * X / Z, y = cy + f * Y / Z, in the list's pixels */
    float near;                     /* nothing nearer than this Z is drawn (above 0) */
    float depth_a, depth_b, depth_max;   /* the list's depth z = depth_a - depth_b / Z, kept from 0 to depth_max */
} nshvc_view;
typedef struct nshvc_instance { float x, y, z, size; } nshvc_instance;               /* world place, uniform scale */
void nshvc_draw_mesh(nshvc_draw_list d, nshvc_mesh m, const nshvc_view *view, const nshvc_instance *instances,
                     uint32_t count, const nshvc_material *mat);
```

- A mesh stays on the GPU between pictures, so one you don't write in a picture costs nothing to upload. A write sends only that mesh's written vertices, at 24 bytes each. A mesh of 1,000 triangles written every picture is 72 KB. Each `nshvc_draw_mesh` sends only its instances (16 bytes each) and the view (80), in the frame's words. It's one instanced draw, the mesh's vertices once for each instance, and that copy is all the CPU does per vertex or per instance.
- The vertex stage does this for each vertex of each instance: world = instance place + size * model, then view = `rot` * (world - `eye`), then the view's screen position and depth. `w` = Z for the material's texture coordinates, as for `nshvc_draw_tris`.
- Depth is the list's. Say a `nshvc_draw_tris` triangle has vertices with `z = depth_a - depth_b / Z` and `w = Z`, and a mesh is at the same screen point and Z. They have the same depth to within float rounding, so each hides the other correctly. Of equal depths the later is drawn, and within a call that's the later instance and the later triangle.
- Meshes are cut on the GPU by clip distances, so a triangle across a limit is cut, never dropped or wrapped. The limits are Z = `near`, and where the list's z would be below 0 or above `depth_max`. What would lie outside isn't drawn, and it isn't drawn at the limit either. The list's own rectangle clips as it does the list's other drawing. A Vulkan device without `shaderClipDistance` doesn't draw meshes, and the engine says so once.
- Back faces are drawn by default, with depth deciding. `nshvc_draw_state_set` culls them (below).
- The material works as in `nshvc_draw_tris`: no image and you get the vertex colors, or an image (full color, or indexed through the palette) at `u`, `v` with perspective, or your shader and its inputs. The list's samples, windows, color math and layer's place apply like they do to the rest of the list. `NSHVC_FILL_EXACT` moves given vertices to whole pixels, so it doesn't apply to projected ones. A mesh's edges always follow the smooth rule.
- `nshvc_mesh_create` and `nshvc_mesh_write` belong to the game thread, like the tile and map calls. `nshvc_draw_mesh` is a draw list call, so a job can make it for its own list.

### A list's depth state (6.3)

This gets your own 3D depth tested properly:

```c
typedef enum { NSHVC_CULL_NONE, NSHVC_CULL_BACK, NSHVC_CULL_FRONT } nshvc_cull;
typedef struct nshvc_draw_state {
    uint8_t cull;            /* by winding on the screen as the list draws it (x right, y down) */
    uint8_t front_ccw;       /* 0: a front face is clockwise on the screen; 1: counter-clockwise */
    uint8_t depth_keep;      /* 1: tested against the depth and not written to it */
    float depth_bias;        /* nearer by this many (rounded to whole) of the depth's smallest steps at that depth */
    float depth_slope;       /* and by this times the triangle's depth slope a pixel */
} nshvc_draw_state;
void nshvc_draw_state_set(nshvc_draw_list d, const nshvc_draw_state *s);   /* for the triangles and meshes drawn after it */
void nshvc_draw_depth_own(nshvc_draw_list d, uint32_t on);                  /* the list keeps a depth of its own */
typedef enum { NSHVC_DEPTH_NEAR_0, NSHVC_DEPTH_NEAR_1 } nshvc_depth_order;
void nshvc_draw_depth_order(nshvc_draw_list d, nshvc_depth_order order);    /* which end of z is nearer; kept until changed */
```

**State.** It belongs to the list and applies to the triangles (`nshvc_draw_tris`) and meshes drawn after it, until you set it again. Lines and images aren't affected. All zero is how a list draws without it. `nshvc_draw_list_clear` sets it back to all zero, and does the same for `nshvc_draw_rule`. A list is rebuilt each picture, and otherwise a state left over from the last one would carry in without you seeing it. `nshvc_draw_samples` and `nshvc_draw_depth_own` are properties of the list, so they're kept.

**Cull.** This goes by the triangle's winding as you see your list, x right and y down. If going from the first vertex to the second to the third is clockwise on the screen, the triangle has the clockwise winding. For a mesh it's the winding of the projected triangle. It's the same on every backend, however the display is turned or mirrored.

**Bias.** Positive is nearer, whatever is stored. It's `depth_bias` of the depth's smallest steps, plus `depth_slope` times the triangle's greatest depth change a pixel, like a GPU's polygon offset. The size of a step comes from the format. You can depend on it in a list with a depth of its own, which is 32-bit float and the same on every backend. Since 6.21 the picture's depth is 32-bit float too on Metal, on Direct3D 12 and 11, and on a Vulkan device that has it. On a Vulkan device without it, and on Vulkan and Direct3D before 6.21, a step is 2^-24 of the range, so the same bias is a different amount.

**`depth_keep`.** This is for a see-through surface such as water. It's tested against the depth but doesn't write it, so whatever you draw after it, behind it, shows through.

**A depth of its own.** This is for a list whose 3D needs the precision. The list keeps the `z` you give it, unchanged, in 32-bit float over the whole range 0 to 1, cleared each picture. It's drawn into its own window-sized target at its samples, then put in its layer's place among the layers, with windows and color math like any list. That's the same way a list with fewer samples than the picture's is drawn.

A picture has room for 8 of those targets in all. The rest of the lists draw in the picture's passes with the picture's depth, and the engine says so once. Each target costs the window's size at the list's samples, plus its depth. A device with no 32-bit float depth attachment draws the list in the picture's passes too, and says so once in the log. A Vulkan device may lack it, but Metal and Direct3D 12 and 11 have it.

Since 6.21 one such list a picture needs no target of its own. It's drawn first in the picture's own pass, where the picture's depth is 32-bit float. It has to be a `NSHVC_DEPTH_NEAR_1` list at the picture's samples, shown on the main screen alone (no sub screen drawn that shows it, no hires row), on one layer, and with one setting of that layer's windows and color math over all its rows.

Its `z` is kept as it is there too, scaled by a power of two. That changes only the exponent bits, so its order, equal depths and bias steps are the ones it would have in its own target. The samples it covers then take its layer's priority, as a placed list's do. Its color math is done on each sample instead of on the pixel mixed from them, so pixels that its edges cross can differ from a placed list's by a few levels.

**Depth order.** This says which end of `z` is nearer, and it's kept until you change it.

| Order | Nearest | Cleared to | Drawn where |
|---|---|---|---|
| `NSHVC_DEPTH_NEAR_0` (the default) | 0 | 1 | less or equal |
| `NSHVC_DEPTH_NEAR_1` | 1 | 0 | greater or equal |

In both, the later of equal depths is drawn, and a positive bias is nearer. The `z` in `nshvc_vertex` and in the view of `nshvc_draw_mesh` (`z = depth_a - depth_b / Z`, kept to 0 up to `depth_max` by cutting) is in the list's order. A view has to follow it:

- For NEAR_0, `depth_b` is above 0 so that z rises with Z. With a = 0.998 and b = 255.488, z is 0 at Z = 256.
- For NEAR_1, `depth_b` is at or below 0 so that z falls. With a = 0 and b = -near, z = near / Z. `depth_max` can't be below z at the view's `near`.

A list without its own depth uses the picture's shared slice, where less is nearer. NEAR_1 is mapped onto it in reverse, so you get the same occlusion with the slice's precision. The order that applies is the one the list has when the picture is composed, at the end of `draw`. It applies to all of the list's drawing, so you can set it before or after you draw.

An image (`nshvc_draw_image`) sits at the list's nearest end of `z` in that order, 0 in NEAR_0 and 1 in NEAR_1. So it covers what was drawn before it, and what's drawn after it covers it if it's nearer or equal. Lines and triangles have the `z` you give them, and meshes have their view's. Nothing else in a list takes a depth that the engine chose. Overlays are drawn over the picture, outside the list, and the exact fill moves only a vertex's x and y.

**Precision.** The order you choose decides this, because float has most of its steps near 0. These are the numbers at Z = 17,000:

- NEAR_1 with z = near / Z in float32 and near = 256: z = 0.01506, in [2^-7, 2^-6). The step is 2^-30 = 9.3e-10, which in Z is step * Z^2 / near = 0.001 units.
- NEAR_0 with z = 0.998 - 255.488 / Z = 0.98297, in [0.5, 1). The step is 2^-24 = 6e-8, which in Z is 6e-8 * Z^2 / b = 0.07 units. A mesh computes a * Z - b in float, so it's a bit worse, about 0.14.
- The picture's shared slice, one sixteenth of 24 bits: 1.2 units.

If you draw far away, use NEAR_1 with a depth that falls with distance, and a depth of its own.

**Pipelines.** Vulkan and Direct3D 12 and 11 make a pipeline for each different cull and front you draw with. Direct3D 12 and 11 also make one for each different `depth_bias` and `depth_slope`, because they hold those in the pipeline (11 in its rasterizer state). Use a few fixed values, not one that varies.

### Game shaders

```c
nshvc_shader nshvc_shader_load(const char *name);     /* a shader in the engine's shading language, a fragment-only subset
                                                         of GLSL 4.5, compiled at build time for every backend (section 13) */
```

A material names an image, an optional shader, and its inputs. Your shader takes the place of the fragment stage of the engine's own draw-list program. `vec4 shade(vec2 uv)` returns the pixel's color, and its alpha is how much of the pixel it covers. It can read:

- `nshvc_image(ivec2)`: the texel of the material's image. An indexed image's goes through the palette, and without an image you get the vertices' color.
- `nshvc_image_between(vec2)` (6.42): the image at a point between texels, with the four texels around it blended. A texel's middle is at a half, so `vec2(3.5, 0.5)` is texel 3 of the first row exactly. It's one read for an `NSHVC_IMAGE_RGBA` image and four for an indexed one, so it's worth having a full-color copy of anything you shrink a lot. The values are blended as they're stored, alpha included.
- `nshvc_input(int)`: the material's inputs.
- `vec2 nshvc_pixel()` (6.4): the place of the pixel, described below.

The core picture needs no shader from your game, and nothing in the core needs compute (principle 11).

**When shaders are compiled.** Your shaders are compiled as the game is built, by `tools/nshvc-shaders`, which `nshvc_game` runs. It makes SPIR-V for Vulkan, DXIL for Direct3D 12, HLSL for shader model 5.0 for Direct3D 11 (`NAME.hlsl50`, 6.19), and a Metal library for Metal (6.17). The Metal library is for the SDK you're building for (macOS, iOS or the iOS simulator) and its deployment target.

`nshvc_shader_load` reads the compiled shader and the renderer uses it as it is. Nothing in a shader is compiled while the game runs, so no picture waits for that. Building for Metal needs Xcode's Metal toolchain. Run `xcodebuild -downloadComponent MetalToolchain` if Xcode hasn't installed it. The build stops if a shader can't be compiled.

A package made before 6.17 holds only the Metal source. The renderer then compiles it in the picture after the load, as before, and says so once.

On every backend, the first picture that draws with a shader still has one thing to do. The renderer makes a GPU pipeline for each way the shader is drawn (the target's kind, samples and blend). The driver turns the compiled shader into the GPU's own code then, and the system keeps that between runs. On Metal, the renderer makes the usual ones in the background as the game starts and as a shader loads, so a picture rarely waits for one.

**Direct3D 11 is the exception.** No tool off Windows makes its DXBC, so its renderer compiles the HLSL itself with Windows' `d3dcompiler_47.dll`. It compiles the engine's own programs as it opens, and your shader as it's loaded. It keeps the results in `%LOCALAPPDATA%\nativeshvc\d3d11`, by the hash of the source. The first run on a computer waits for that. On the test machine the engine's programs took 2.9 seconds on 8 threads and 3.9 on one core, most of it for Mode 7's. A later run compiles nothing and opens in 0.3.

**`nshvc_pixel()`** gives you the place of the pixel being shaded, in the draw list's own pixels. That's the same frame as your vertices' `x` and `y`: x to the right, y down, with the center of the list's first pixel at (0.5, 0.5). It's the pixel's center, not a sample's.

The engine carries the place to the fragment stage as the position in the picture's pixels, interpolated without perspective. That's affine in the screen, so it's exact at the pixel's center, which is where a shader that runs once a pixel reads it. Where the primitive doesn't cover the center it's extrapolated, not moved. `nshvc_pixel()` then divides it by the number of picture pixels in a list pixel.

So the value doesn't depend on any of these:

- the window's size or shape, letterboxed or filled
- how the display is turned or mirrored
- the picture's samples or the list's (a list with fewer samples is drawn into its own target and gets the same value)
- a depth of the list's own
- the picture being read back

You can use it in a shader that's the material of `nshvc_draw_tris`, `nshvc_draw_lines`, `nshvc_draw_image` or `nshvc_draw_mesh`. For a mesh the position is the projection's screen position, interpolated without perspective and cut correctly at the near plane, because the clipper weighs each end by its `w`. A shader that doesn't call it pays nothing.

## 5. Display and the window

```c
nshvc_display nshvc_display_info(void);   /* window pixels, scale, safe area, refresh rate, keyboard present, full screen */
void nshvc_full_screen(int on);            /* (6.5) switch to full screen, or back to a window */
void nshvc_overlay_set(uint32_t id, nshvc_image i, const float corners[6], float alpha);   /* your game's UI over the picture */
void nshvc_text_input(int on);             /* the system's on-screen keyboard, where there's no keyboard */
uint32_t nshvc_text_read(char *buffer, uint32_t max);   /* what's been typed since the last read */
uint32_t nshvc_text_typed(char *buffer, uint32_t max);  /* (6.29) what was typed on the on-screen keyboard, exactly as typed */
void nshvc_pause(int on);                  /* the engine stops calling update, but draw keeps going */
void nshvc_background_hold(int on);        /* (6.33) stop everything while the game is in the background on Android */
void nshvc_knock(float strength);          /* (6.35) a short haptic tap on a phone, 0 to 1 */
```

The engine takes care of the window, full screen, and drawing at any window size and shape (section 3 says at what
resolution). Your game never sees which platform it's on.

### Full screen (6.5)

Full screen fills the display the window is on. The player switches it the way each system does it: the View menu or
Control-Command-F on macOS, F11 or Alt+Enter on Windows and Linux. Your game never sees those as keys. You can also
switch it yourself, from an options menu for example, with `nshvc_full_screen(1)` or `(0)`.

`full_screen` in `nshvc_display_info` says which one the window is in, or is on its way to. It changes right away whether
the game or the player made the switch, even though the system may take a moment to finish (macOS animates it).
`full_screen_switch` is 1 where the window can be switched, which is macOS, Windows and Linux with a window open. On iOS
and Android the system sizes the app's window, so `full_screen` reads 1 and `nshvc_full_screen` does nothing. Headless,
both read 0.

On Linux the engine asks the window manager for full screen (`_NET_WM_STATE_FULLSCREEN`), which every desktop and
SteamOS's Gaming Mode (gamescope) accept. The manager then sizes the window to the display. If the manager refuses, it
still reads as you asked for it. In Gaming Mode, leaving full screen keeps the window at the display's size, because
gamescope only shrinks a window that has a fixed size. The two look the same there.

The window is shown once your `init` returns, in whatever state `init` left it, and nothing is drawn before that. If you
save the player's choice, read it in `init` and call `nshvc_full_screen` there. Call it with 1 on a first launch if you
want full screen by default. On Windows and Linux the window then opens in full screen, with no window seen first. On
macOS it's shown and then moves to full screen, the way macOS does it for every app.

### In the background on Android (6.33)

Android lets an app keep running while the device sleeps or another app is in front. After `nshvc_background_hold(1)` the
engine calls neither `update` nor `draw` while that's happening, and the device asks for no sound, so your music code
stops too.

The first `update` afterwards has `returned` set in its `nshvc_input`, and it runs before the sound starts again. That's
the place to open your pause menu. The hold is off until you turn it on, and you should turn it off while the game is
playing with other machines. iOS stops a background app by itself, without `returned`. On the desktop the game keeps
running.

### Haptics (6.35)

`nshvc_knock` gives one short haptic tap, like the system's own controls do. On iOS it's a heavy impact of that strength
(`UIImpactFeedbackGenerator`), and an iPad has none. On Android it's the view's haptic feedback, stronger from 0.5 up. The
phone's own setting decides whether the player feels it, and no permission is needed. It does nothing on the desktop,
headless, or in a step ahead.

### Scale (6.9)

`nshvc_display.scale` is the window's pixels per system point (logical unit) on the display the window is on now. It's 2 on
a Retina Mac, 1.5 on Windows at 150%, and 1 where the system has no such idea. `nshvc_display_info` reads it when you call,
so it changes when the window moves to a display with another scale or the player changes the setting.

Nothing else changes meaning. `width` and `height` are still the window's pixels, the picture is still drawn at them, and
so is the safe area. Use the scale to size what the player reads or touches (text, buttons, a cursor) the way the system
sizes its own.

It comes from each system's own value:

| System | Where the scale comes from |
|---|---|
| macOS | The window's `backingScaleFactor` |
| iOS | The view's `contentScaleFactor` |
| Windows | The window's DPI over 96 (`GetDpiForWindow`). The process is per-monitor DPI aware, version 2 |
| Linux (X11) | `Xft.dpi` over 96, from the root window's `RESOURCE_MANAGER`. It's 1 where the session sets none. The screen's physical size isn't used, because servers report it wrong and it gives fractions the desktops don't use |
| Android | `DisplayMetrics.density` (the configuration's density over 160) |
| Headless | 1 |

### Turned devices and the safe area (6.30)

On a phone or tablet the window turns with the device, at any time. `width`, `height` and the `safe_` edges are for the
shape it has when you call, so read them each update and lay your game out from them.

Your package decides which ways it can turn:

- On iOS it's `UISupportedInterfaceOrientations` in the app's Info.plist (and `~ipad`). An app that lists none stays on its
  side, and the apps `nshvc_game()` makes list none.
- On Android it's `android:screenOrientation` in the manifest. If you don't set it, the game turns every way the system
  allows. The activity's `configChanges` must have `orientation|screenSize`, or the activity restarts at each turn.

The safe area keeps you clear of whatever covers the edges: a notch or camera, rounded corners, or the system's bars. On
iOS it's the view's `safeAreaInsets`. On Android it's the display's cutout or the bars that are showing, whichever reaches
farther at an edge, and it leaves out the on-screen keyboard (it was 0 before 6.30). It's 0 everywhere else. If the system
takes fingers away as the device turns, they're lifted.

## 6. Sound

### 6.1 Samples and settings (game thread)

```c
nshvc_sample nshvc_sample_load(const void *data, uint32_t size, nshvc_sample_format f, uint32_t loop_start);
                                        /* f: the SNES's BRR, or 16-bit PCM */
typedef struct nshvc_sound_limits { uint16_t voices; uint32_t sample_bytes; } nshvc_sound_limits;  /* the SNES had 8 and 64 KB; 0 means no limit */
void nshvc_sound_limits_set(const nshvc_sound_limits *l);
```

### 6.2 The music code

```c
typedef struct nshvc_music {
    uint32_t hz;                /* how often tick() runs on the audio thread */
    void (*tick)(void);         /* your music code */
    uint32_t queue_bytes;       /* room for messages from the game */
    void (*mix)(float *lr, uint32_t frames);    /* (6.24) your own sound as plain PCM; NULL for none */
    void (*mix_fine)(float *lr, uint32_t frames);   /* (6.36) the same at NSHVC_SOUND_FINE_HZ */
} nshvc_music;
#define NSHVC_SOUND_HZ 32040    /* (6.24) the console's rate, and mix()'s */
#define NSHVC_SOUND_FINE 3      /* (6.36) how many frames you hear for each of those */
#define NSHVC_SOUND_FINE_HZ (NSHVC_SOUND_HZ * NSHVC_SOUND_FINE)
const float *nshvc_sound_curve(float rate, float between);  /* (6.36) audio thread: read a sample between two values */
const float *nshvc_sound_curve_flat(float between);
void nshvc_music_send(const void *message, uint32_t size);   /* game thread to music code, one way */
```

Use `mix` (6.24) if your game makes its own sound as plain PCM. The engine calls it on the audio thread at `NSHVC_SOUND_HZ`
with a buffer of `frames` stereo frames (left, right, left...), at most 128 at a time. The buffer starts at 0, and you add
your sound to it, from -1 to 1.

That gets mixed with the voices after their main and echo volumes. Then it's clipped, resampled to the device, and written
by a headless `--sound` with everything else. `nshvc_sound_mute` silences it too. `mix` runs under the audio thread's rules
below, after the `tick` calls due in the same frames.

If you make all of your sound this way, you don't call any of the voice calls, and the engine runs no voices at all. They
start the first time you key one on or give the echo a volume.

`mix_fine` (6.36) is `mix` at 96,120 Hz, for sound with more in it than 32,040 Hz can hold. `frames` is always a multiple of
`NSHVC_SOUND_FINE`, at most 384, so you can keep your time in frames of `NSHVC_SOUND_HZ` and make three frames of sound in
each. You can have either one, both or neither. A headless `--sound` brings it down to 32,040 Hz, under a millisecond late.

If you have your own voices there, read their samples with `nshvc_sound_curve`, like the engine does. It gives you the
weights of `NSHVC_SOUND_CURVE` (32) values around the place you're reading. The first weight is for the value
`NSHVC_SOUND_CURVE_BEFORE` (15) before it. `rate` is how many values the voice moves in a frame of `NSHVC_SOUND_HZ`, and
`between` (0 to 1) is how far you are from this value to the next.

The curve is the console's Gaussian one, cut off where the sample's own sound ends, or at 16 kHz if that's higher.
`nshvc_sound_curve_flat` takes nothing off, so use it for a recording or noise.

### 6.3 Voices (audio thread)

```c
void nshvc_voice_key_on(uint32_t v, nshvc_sample s);
void nshvc_voice_key_off(uint32_t v);
void nshvc_voice_sample(uint32_t v, nshvc_sample s);         /* (6.6) the voice's sample from now on; a playing voice switches at its next end */
void nshvc_voice_pitch(uint32_t v, uint16_t pitch);          /* 0x1000 is the sample's own rate, as on the SNES */
void nshvc_voice_volume(uint32_t v, int8_t left, int8_t right);
void nshvc_voice_adsr(uint32_t v, uint8_t attack, uint8_t decay, uint8_t sustain_level, uint8_t sustain_rate);
void nshvc_voice_gain(uint32_t v, nshvc_gain_mode mode, uint8_t value);   /* direct, linear or bent rise, linear or exponential fall */
void nshvc_voice_options(uint32_t v, uint8_t noise, uint8_t echo, uint8_t pitch_mod);
nshvc_voice_state nshvc_voice_read(uint32_t v);               /* envelope level, last output, ended: what drivers read */
```

There are 1,024 voices (6.32; there were 64 before), mixed in order from 0.

`nshvc_voice_sample` (6.6) is the SNES's source number, the sample a voice uses from now on. Key-on starts it, the same as
`nshvc_voice_key_on` with that sample. A voice that's already playing switches when it next reaches the end of its current
sample. At the end of the block with the end flag, it continues at the new sample's loop point and keeps its filter
history. The console's DSP does the same thing when a driver changes a voice's source before its next key-on. Nothing else
about the voice changes. `nshvc_voice_key_on` sets the voice's sample too.

### 6.4 The whole mix (audio thread)

```c
void nshvc_sound_volume(int8_t left, int8_t right);
void nshvc_sound_noise_rate(uint8_t rate);
void nshvc_echo_writes(int on);                 /* whether the echo is written back to its buffer; on until you turn it off */
void nshvc_echo(uint8_t delay_16ms, int8_t feedback, int8_t left, int8_t right, const int8_t fir[8]);
void nshvc_sound_mute(int on);
uint32_t nshvc_music_receive(void *buffer, uint32_t max);    /* the next message from the game, or 0 */
```

The voices are mixed by the SNES's rules: BRR decoding, Gaussian interpolation, envelopes, noise, pitch modulation, and echo
with its filter. All of the timing runs on the console's 32,040 samples a second, including envelopes, pitches, key-ons and
the echo's length.

What you hear is made at 96,120 Hz (6.36), three frames for each of the console's. The engine also knows where a voice is
between two of the console's samples, and reads it there. A note played faster than its sample was recorded keeps what it
has above 16 kHz, which the console either lost or folded back down as false tones. Below that, the tone is the console's.

The console's own mix, in whole numbers, still runs beside it. `nshvc_voice_read` and pitch modulation use it, and a
headless `--sound` writes it, byte for byte as before. `--sound-heard FILE` writes what a player hears, at 48,000 Hz.

**Audio thread rules:** music code must never wait, lock, allocate, do file work or block. The engine reports any call that
would, by name.

## 7. Input

```c
typedef struct nshvc_input {
    uint32_t keys[8], keys_pressed[8], keys_released[8];   /* every key, one bit each, by nshvc_key */
    struct { float x, y, dx, dy, wheel_x, wheel_y; uint8_t buttons, inside; } pointer;   /* window pixels; wheel in lines */
    struct { int32_t id; float x, y; } touch[10];          /* every finger, in window pixels */
    uint8_t touches;
    struct { uint8_t on, style; uint16_t buttons; float lx, ly, rx, ry, lt, rt; uint32_t seq; uint64_t id; uint16_t pressed, released; } controller[8];   /* seq, id: 6.11; pressed, released: 6.27 */
    uint8_t returned;           /* (6.33) 1 in the first update after the game was held in the background (section 5) */
} nshvc_input;

const char *nshvc_key_name(nshvc_key key);                        /* "Z", "Return", "F1"... */
const char *nshvc_controller_name(uint32_t c);                    /* the controller's product name */
const char *nshvc_controller_label(uint32_t c, uint32_t ctl);     /* an NSHVC_CTL_* bit, as that controller labels it */
int nshvc_window_to_picture(float x, float y, int32_t *picture_x, int32_t *picture_y);   /* 0 outside the picture */
```

The engine reports each device as it is and maps nothing to your game's controls. There are no SNES buttons, bindings or
on-screen controls in the engine. You decide what every key, button, stick, pointer and finger does, the same as in a Unity
or Godot game.

`update` gets the input sampled for that update, so a recorded run replays exactly.

### Keys, pointer and touch

Every key is reported by its `nshvc_key`, which is a Windows virtual key code on every host. You get whether it's held, and
whether it went down or up since the last update (`NSHVC_KEY_HELD`, `_PRESSED`, `_RELEASED`).

The pointer is in window pixels. It also gives you how far the mouse moved since the last update, its buttons and its wheel.

Every finger on a touch screen has an id that lasts while it's down. A finger that lands and lifts between two updates still
shows up in one update (6.28.1; it was lost before). On a touch screen you draw your own controls with `nshvc_overlay_set`
and read the fingers yourself.

`nshvc_window_to_picture` gives you the picture's pixel under a window pixel, for a light gun's aim or a tap on the picture.

### Controllers

Each controller gives you its buttons, both sticks and both triggers. Buttons (`NSHVC_CTL_*`) are named by where they are,
so south is the bottom face button on every family.

`pressed` and `released` (6.27) are the buttons that went down and up since the last update, like a key's. A tap that starts
and ends between two updates is in both of them and not in `buttons`. A button that's let go and pressed again is in all
three. The engine also looks at the connected controllers between updates, about every 3 to 4 ms, on the thread that takes
the window's events, so a tap is only missed if it's shorter than that. A button that's already down when a controller
connects counts as held, not pressed. The sticks have no presses.

A controller keeps its index (0-7) while it stays connected (6.11). Another one coming or going doesn't renumber it, and a
freed index goes to the next controller that connects.

- `id` names the device itself, from its vendor, product and serial or port. The same pad has the same `id` on a later run
  and at another index. It's 0 where the host can't tell devices apart, which is XInput pads on Windows and all pads on the
  Apple hosts.
- `seq` counts up each time the device at an index changes or connects. If you've given a controller to a player, compare
  `id` (when it's not 0) and `seq` with what you saw before, and you'll know if that index now holds another device.

Each host sees these controllers:

| Host | Controllers |
|---|---|
| macOS, iOS | Every controller GameController lists with a full gamepad |
| Android | Every device with gamepad or joystick sources, one index each |
| Windows, indices 0-3 | XInput pads, by the system's slot |
| Windows, indices 4-7 | The DualShock 4 and the DualSense, read from the device itself (6.36.1). Also, through Windows.Gaming.Input, other pads that SDL_GameControllerDB lists: Switch Pro, 8BitDo in D or S mode and other HID pads |
| Linux | evdev nodes with a known gamepad driver (xpad, playstation, sony, nintendo), and others SDL_GameControllerDB lists |

On Windows, `log.txt` in the save folder says which controllers were found at 4-7, and which were left out and why. A pad
that no table lists, or that no host API shows, gives you nothing. The engine never guesses a layout.

### Names and typed text

`nshvc_key_name` and `nshvc_controller_label` name a key or button the way the player sees it, in the controller family's own
terms (A, Cross...). Your prompts and your "press the button you want" screen will then match what the player is holding. If
you offer rebinding, keep the bindings in your own save.

While `nshvc_text_input(1)` is on, a touch screen with no keyboard shows the system's keyboard, and you read what's typed with
`nshvc_text_read`. Keys are still reported, and it's up to you what they do in the meantime.

- `nshvc_text_read` gives you keys, from any keyboard: `A` to `Z` whatever their case, digits, space, Backspace (8) and
  Return (13).
- `nshvc_text_typed` (6.29) gives you what was typed on the on-screen keyboard exactly as typed: small and capital letters,
  digits, signs and space (` ` to `~`), 8 and 13. Other characters are left out. The player's own keyboard gives nothing
  here, so read that one's keys, with Shift held or not.

Each keeps up to 64 characters until you read it, whether or not you read the other one. If you only use one, you can ignore
the other.

### Replaying input

A headless `--input FILE` gives the devices by update number. Each line is the update, then what's held from it on, until
the next line. A key held on one line and not on the next reads as gone up. `#` starts a comment.

| Entry | What it sets |
|---|---|
| `key=VK` | A key, in hex |
| `controller=N,BUTTONS` | A controller's buttons, in hex |
| `stick=N,LX,LY,RX,RY` | Both sticks |
| `trigger=N,LT,RT` | Both triggers |
| `pointer=X,Y[,BUTTONS]` | The pointer |
| `touch=ID,X,Y` | A finger |
| `returned` | (6.33) Sets `returned`, in that line's own update alone |

## 8. Saves and game data

```c
int  nshvc_save_write(const char *name, const void *data, uint32_t size);   /* written off the game thread */
int  nshvc_save_read(const char *name, void *data, uint32_t size);          /* returns bytes read, or -1 */
void nshvc_save_delete(const char *name);
int  nshvc_save_in_game_folder(void);   /* (6.12) 1 when saves are in the game's folder now, 0 when in the system's */

nshvc_asset nshvc_asset_open(const char *path);   /* from the game's package, on every platform */
uint32_t    nshvc_asset_read(nshvc_asset a, void *data, uint32_t size);
void        nshvc_asset_close(nshvc_asset a);
```

What you save, what you package and where your data comes from are all up to you.

### Where saves live (6.12)

By default, saves go in the system's save folder for the game's `id`. Set `save_in_game_folder` to 1 in `nshvc_game` to ask
for them in the game's own folder instead, so a game copied to another machine or drive brings its records and settings
along. `nshvc_save_in_game_folder()` tells you which folder is in use, in case you want to tell the player.

Zero is the default and works the way it did before 6.12. The save's name, its file, and `nshvc_save_read`, `_write` and
`_delete` are the same either way.

| Host | With `save_in_game_folder` | Without |
|---|---|---|
| Windows | `save` beside the program | `%APPDATA%\<id>` |
| Linux | `save` beside the program (the folder `/proc/self/exe` is in) | `$XDG_DATA_HOME/<id>` or `~/.local/share/<id>` |
| macOS | `<id>-save` beside the `.app` (for a bare executable, `save` beside it) | `~/Library/Application Support/<id>` |
| iOS, Android | No choice. The app's container is the only place the system lets an app write, and it goes with the app's own data. The flag is ignored and `nshvc_save_in_game_folder()` is 0 | The container (on Android, the app's internal storage) |
| headless (host/null) | Ignored: `build/<id>/save`, so tests don't change | The same |

**On macOS the folder is beside the `.app`, not inside it.** Writing into a signed bundle breaks its seal. The signature then
fails to verify, and updates and notarized copies get replaced or flagged. Beside the app, the signature is untouched and the
folder still travels with the app when you copy the two together. Some places can't be written to: a disk image, a quarantined
app that Gatekeeper runs from a read-only translocated copy (until the player moves it), a sandboxed app, and
`/Applications` for a player who isn't an administrator. Those use the fallback.

**The fallback.** The host makes the folder, then writes and removes a test file in it. If that fails (a read-only disk,
Program Files, a package-owned folder, an AppImage), saves go to the system's folder as if you hadn't set the flag. The host
writes one line to the log to say so, on stderr, or in `log.txt` in the save folder on Windows. Saves are never dropped, the
game keeps working, and `nshvc_save_in_game_folder()` reads 0. If a game moves between a place that can be written and one that
can't, it shows the records of whichever folder it can use, and each folder stays as it was left.

**Carrying saves over.** The first time the game's folder is used, the files in the system's folder are copied into it. Only
flat files are copied, never over a file that's already there, and never a name starting with a dot, `log.txt` or a
half-written `.new`. A `.carried-over` file marks it as done, so it only happens once. The originals are never deleted or
changed. If a copy fails, the marker isn't written and the next start tries again.

**`PORT_SAVEDIR`**, where a host has it, names the save folder outright and wins over all of this. Nothing is chosen, carried
over or reported.

**If you package a game**, keep its save folder when you replace a build. That's `save` beside the program on Windows and
Linux, and `<id>-save` beside the `.app` on macOS. A rebuild or update that clears the output folder deletes the player's
records. Ship the game without that folder, since it's made on the first start, and never ship one with your own saves in it.

### 8.1 The local network (6.31)

```c
#define NSHVC_NET_PACKET 1200   /* the most bytes in one packet */
typedef struct nshvc_net_address { uint32_t ip; uint16_t port; } nshvc_net_address;
int      nshvc_net_open(uint16_t port);         /* your game's one socket; port 0: any free one. 0 when the port is taken */
void     nshvc_net_close(void);
int      nshvc_net_send(nshvc_net_address to, const void *data, uint32_t size);    /* 1 when it left */
uint32_t nshvc_net_receive(nshvc_net_address *from, void *data, uint32_t max);     /* the next packet's size; 0: none has come */
int      nshvc_net_network(uint32_t i, uint32_t *ip, uint32_t *mask);  /* this machine's address on network i; 0: there are no more */
```

This sends packets between copies of a game on one network, over UDP and IPv4, and that's all it does. A packet may be lost,
arrive twice, or arrive after a later one. What you make of them, and who you trust, is up to you.

Addresses are numbers, so 192.168.0.1 is `0xC0A80001`. To reach everybody on the network, use `0xFFFFFFFF`, or the network's
address with all the bits outside `mask` set.

Nothing waits. `_send` hands the packet on, and `_receive` gives you what has come. `max` must be at least
`NSHVC_NET_PACKET`. Call all of it from the game thread. It does nothing in a step ahead (section 1.1), because a step gets
taken back and a packet can't be. A game that opens no socket asks nothing of the system or the player.

**On phones**, iOS won't let an app send to everybody without an entitlement from Apple, and neither system passes those
packets on to a phone all of the time. If your game looks for others, have it ask each address on its network one by one as
well. `nshvc_net_network` gives you what you need for that.

**Permission.** iOS and macOS ask the player once whether the game can use the local network, with the words you give as
`NETWORK` to `nshvc_game()`. Android needs the `INTERNET` permission, which `NETWORK` adds. If you package the game some other
way, write `NSLocalNetworkUsageDescription` and the permission yourself. Windows asks through its firewall when others first
contact the game.

**Testing.** `--net-lag MS[,JITTER[,LOSS]]` holds back what arrives and loses some of it. `--real-time` runs a headless game at
its own rate, so two of them can play each other. `tests/scenes/net.c` checks the packets.

## 9. Profiling

```c
void nshvc_profile_begin(const char *zone);
void nshvc_profile_end(void);
nshvc_profile nshvc_profile_frame(void);   /* each thread's time in the last frame, the engine's and the game's */
```

## 10. Testing and headless runs

The same game runs headless, with no window or audio device: `--headless --updates N --input FILE --shots DIR --sound
FILE`. The devices are replayed by update number (section 7), so a run repeats exactly.

### Reading pictures back

`nshvc_picture_read()` returns the last finished picture as the renderer drew it, at the window's size and with its overlays.
Headless, it's at the screen's size, a pixel for a pixel. Use it for checks and screenshots, or for anything else your game
needs, from `update`, `draw` or shutdown. `--shots` writes the same picture.

It reads back from the GPU, so only call it when you need one. It waits for a picture being drawn to finish. A picture that's
been sent but not drawn yet waits for the read, whether or not the run is ending.

A headless picture is only drawn when it's read. Set the environment variable `RR_DRAW=1` to make a run with no window draw
every picture, into a texture nothing reads, so you can time the drawing without a display. `RR_SIZE=WxH` sets the size.

### When a picture reaches the screen

In a window, pictures wait one at a time behind the one on screen, so a picture is on screen about two refreshes after it's
drawn. Metal on macOS does this with two drawables, Vulkan with the surface's fewest images (at least two), and Direct3D 12
and 11 with a frame latency of 1 through the swap chain's waitable object.

Metal on iOS keeps three drawables, CAMetalLayer's own number. A picture there is on screen two refreshes after it's handed
on, so with two drawables the pictures came half as often as the display refreshed.

iPhones, iPads and Android show 60 pictures a second, however fast the screen is (6.43). Phones don't like
to keep a game at 120, and an even 60 looks better than a 120 that comes and goes. The engine asks the system to
run the screen at 60. If Android leaves it faster, a picture still goes out only every 60th of a second. On a 120 Hz phone
this costs some lag, because each of those two refreshes is twice as long.

If the display isn't showing any of the pictures, because the window is covered, the engine draws once an update at most, the
same as for a minimized window. It can tell from Metal's presented time being 0 three times in a row, or from Direct3D 12's
and 11's `DXGI_STATUS_OCCLUDED`.

Two environment variables help here:

- `NSHVC_DEV_PRESENT_LOG=FILE` (Metal, Direct3D 12 and 11) writes a line for each picture shown: the update it was drawn
  after, its `between`, when it was handed on and when it was on screen, in nanoseconds.
- `NSHVC_DEV_FRAME_LATENCY=N` (Direct3D 12 and 11) queues N pictures in place of 1, to compare.

## 11. Stability rules

`NSHVC_VERSION_MAJOR`, `_MINOR` and `_PATCH` say which version a build is. This version is 6.44.0.

- **Major (7.0):** the only release that may change or remove anything a game uses.
- **Minor (6.1):** may only add calls, settings, or fields at the end of a struct that a zeroed struct leaves off. A 6.0 game
  builds and plays the same.
- **Patch (6.0.1):** fixes where the engine differs from what this document describes.

Zero every struct you fill in, and you get the defaults. Every default is the SNES's own look and sound, with no limits.

### Version history

Everything added since 6.0 is off or unchanged until you use it, so a game that doesn't is drawn and played as before. Where
a version did change something for every game, its entry says so. Entries marked "no API change" only touch the engine.
Before 6.41, Cathode was called the display filter.

- 6.44.0: Cathode's beam scan is a setting now, `nshvc_cathode_beam_scan`, and it's off until your game turns it on. Before,
  it came on by itself on any computer that could do it. `nshvc_cathode_beam_offered` says whether the display can show it, so
  your menu can tell the player when it can't. This version also fixes two ways it flickered on MacBook Pros: the picture before was
  lit wrong whenever the display changed how bright it could go, and a slow band crept up the screen. The test at launch is gone,
  and so is `settings.txt`: the engine no longer writes or reads it, and one that's already there does nothing.
- 6.43.2: Meant to fix sprites that were cut off, missing or flickering on some Intel GPUs, outside the top left quarter of the
  picture, whenever anything in it lay between dots. Since 6.42.2 those pictures were drawn through a viewport twice the size of their
  target, and going by reports from Intel's own forum, their driver cuts that down as soon as a draw uses the stencil, which only sprites
  do. Now the viewport is exactly the target on every GPU, and the shader does the moving. I don't have an Intel GPU here, so I haven't run
  it on one. Pictures are the same as before, but for a few pixels here and there with Cathode on. No API change.
- 6.43.1: Mode 7's shader adds up a pixel's texels in another way, meant to end the dark grid that a phone with an Adreno 740 drew
  along the texels' edges. Not tried on such a phone yet. The picture is the same elsewhere. No API change.
- 6.43.0: iPhones, iPads and Android are held to 60 pictures a second, each exactly one update on from the last, and Cathode's beam
  is off there. Everywhere else the engine tests once, as the game starts and out of sight, whether the display and the GPU
  can do the beam at 120 Hz, and that settles it until the game is closed. `settings.txt` in the save folder can force the beam on or
  off. `nshvc_game` doesn't write `CADisableMinimumFrameDurationOnPhone` any more. No API change.
- 6.42.2: Cathode's beam no longer depends on how fast the game draws. It has its own thread and shows every refresh of a 120 Hz
  or faster display from the last finished picture, so a late picture isn't a flash any more. That needs one more refresh of lag. It works
  that way on Metal, Direct3D 11, Direct3D 12 and Vulkan, and it's off on Android until I've tested it there. If the display
  drops under 120 Hz the beam goes off with the next refresh.
  Cathode also takes a lot less work for the same picture everywhere. Each line's light is now worked out once
  for each column of the window instead of at every pixel, and a scene with anything between dots is drawn at the size it needs instead of a larger one.
  With Cathode off, a picture whose layers move by parts of a dot takes a lot less work too. Most of the pixels in a dot
  are the same, so each part of a dot that differs is drawn once and the window is filled from those, and finding a tile no longer
  uses slow whole-number division. On my Mac, Chrono Trigger's world map went from 2 ms of GPU time to a quarter of one, and the
  pixels are identical.
  Sprites between scanlines are placed exactly now, where they used to be placed to a sixth of a line. With the beam's light
  added up, colors are within a step or two of 255 of where they were, and five at the very most. No API change.
- 6.42.1: Every GPU draws a picture the same way: nothing asks whose it is any more. A tile layer is a rectangle for each
  stretch of tiles that show, in place of an instance for every tile: a world map of 95,000 vertices takes about 2,000. A picture
  of tiles and sprites that lies between dots is drawn once at a whole number of pixels to a dot, one sample each, and enlarged,
  in place of twice at the window's size with four. Its places are within a pixel of the window of where they were. No API change.
- 6.42.0: Adds `nshvc_image_between`. Fixes Cathode's beam flickering on a phone when pictures came late. A few sprites between
  dots no longer have the whole picture drawn finely, only the area they're in. An all-black picture is worked out like any other,
  so a fade doesn't slow the GPU down. Metal reuses its targets and makes its pipelines ahead of time. The beam is on when the
  display runs at 120 Hz or more and off below that, and nothing else decides it. What lies between dots is drawn with as many
  samples as the window needs, up to the 1920 it always had.
- 6.41.5: Fixes two faults 6.41.4 brought to Cathode. A game that stayed paused went black after about 120 pictures, a second or
  two, because nothing drew into the tube's light and the renderer let it go. Now the picture stays, and after 60 pictures the tube
  goes on in time, so whatever was moving settles. And with no window, a scene that stood still came out wrong or black
  unless every picture before it had been read, because its light was never drawn. Light targets are now drawn for
  every picture, window or not. No API change.
- 6.41.4: Fixes a flicker in Cathode on displays that refresh faster than the game updates, a 120 Hz phone for one. Whatever
  moved left its trail on the first refresh of an update and not on the second, so the light jumped up and down 60 times a
  second. You'd see it whenever the beam wasn't scanning, such as for the first second after you turn Cathode on. 6.41.3
  meant to show the same picture twice there, but the palette is sent with every picture, so none ever counted as the same.
  Now a picture is the same when what it writes to its textures is already in them. A machine that couldn't keep up with the
  scan also keeps resting from it when you turn Cathode off and on. Cathode is faster too, with the same picture. A scene that
  stands still for a few updates, as a movie's frame does, isn't worked out again, and while the beam scans the tube's light is
  worked out once for each picture and not at every refresh. At a phone's size on an M4 Pro, a refresh now takes the GPU about
  0.4 ms where it took 1.2. No API change.
- 6.41.3: Cathode is much faster, and its picture is the same. The search for dithers runs once for each dot in place of once
  for each sample, an overlay no longer sends the whole scene to the raster, and Metal uses 16-bit numbers where they're
  enough. On an iPhone 15 Pro Max, Chrono Trigger with its touch buttons up went from 38 pictures a second to 120 in a room,
  from 34 to 120 in a battle, and from 16 to about 90 on the overworld (about 60 there once the phone is warm). No API change.
- 6.41.2: On phones with a PowerVR GPU (Pixel 10 and 11), tile layers, mosaic and Mode 7's plane are drawn as rectangles in
  place of an instance a tile, which their driver lost or hung on. No API change.
- 6.41.1: Cathode blends a dither all the way, to the edges of its patches and in thin slivers. Those used to keep their
  checkerboard.
- 6.41.0: Picture shaders, any number of them. You pick one with `nshvc_picture_shader_set`, and
  `nshvc_picture_shader_name` names it. The television is the first and is now called Cathode (`NSHVC_SHADER_CATHODE`). Its
  picture is the same, and `nshvc_display_filter` still works.
- 6.40.3: The Vulkan renderer makes no depth for a target that never uses one. With the display filter on, that depth
  lost the GPU on NVIDIA cards.
- 6.40.2: The Vulkan renderer orders its passes the way Vulkan allows, which it didn't before.
- 6.40.1: The display filter keeps the holes in small writing whose strokes are on every other dot. It was taking them
  for a dither.
- 6.40.0: The display filter runs the dots of a line together as a beam does, lets bright areas bloom onto the phosphors
  around them, and swells the picture for a moment when it's suddenly brighter.
- 6.39.1: The display filter keeps the gaps between its scanlines and between its phosphors in white and in full colors,
  which used to fill them. No API change.
- 6.39.0: `nshvc_shades_smooth` draws shading given in steps as smooth without the display filter too, at the window's own
  pixels.
- 6.38.3: The display filter's beam is focused better and less light spreads in its glass, so writing is sharper on a
  blacker background. Under the filter, shading that a game gives in steps is drawn smooth from line to line. No API change.
- 6.38.2: The display filter keeps the gaps dark in letters drawn with a shadow, which it had been lighting as if they
  were part of a dither. The glow in its glass that reaches farthest is fainter. No API change.
- 6.38.1: The display filter draws tiles and sprites that scroll between dots steadily, each as bright and as sharp
  wherever it is. It works the beam out once for each line instead of for each window pixel, which takes less of the GPU. Light
  trapped in its glass has the wider, fainter reach it has in a real one. No API change.
- 6.38: `nshvc_fixed_fade` and `NSHVC_FADE` (section 3.7) give you the fixed color as a smooth fade down the picture.
  `draw_list_place` in `nshvc_layer`, with `NSHVC_LINE_DRAW_LIST` (section 3.3), lets each line of a layer have its tiles or
  its draw list.
- 6.37.3: The display filter's beam draws a scene of whole dots from the dots themselves, evens out a layer drawn on every
  other dot over what's behind it, and has a stronger bloom. No API change.
- 6.37.2: Does what 6.37.1 did for the letters of tiles made with `texels_per_pixel` above 1 too.
- 6.37.1: Keeps the display filter from running together the strokes of writing at two columns to a dot.
- 6.37: `nshvc_display_filter` (section 3.1) shows the picture on a simulated consumer television. It's off until you turn
  it on. Interlaced screens and OBJ interlace are now drawn progressive, with every row in every picture, where each picture
  used to draw one field. A game that uses neither is as before.
- 6.36.1: On Windows, Direct3D 11 opens where Direct3D 12 opens but its driver doesn't run shader model 6.0, which used to
  leave the window black. The DualShock 4 and the DualSense are read there from the device itself (section 7). No API change.
- 6.36: Sound is made at 96,120 Hz where it was 32,040 (section 6.4), for every game. Adds `mix_fine` and
  `nshvc_sound_curve` for a game's own voices (section 6.2), and `--sound-heard`. `mix` and `--sound` are as before.
- 6.35.1: Vulkan does the writes to one place of a tile set, map or image in the order you made them. A GPU could show the
  earlier of two made between two pictures. No API change.
- 6.35: `nshvc_knock` (section 5), a short haptic tap on a phone.
- 6.34: Shows one update a picture on a display that refreshes at the game's own rate, and keeps one more picture ready
  while pictures come late (section 1; macOS). No API change.
- 6.33.1: A picture whose layers and sprites are all on whole dots is drawn at its own size and enlarged once, for a tenth
  of the GPU's time in a large window. No API change.
- 6.33: `nshvc_background_hold`, and `returned` in `nshvc_input` (section 5), let a game stop while it's in the background
  on Android. A game that doesn't call it keeps running there.
- 6.32: There are 1,024 voices where there were 64 (section 6.3). Voices past the highest one ever keyed on cost nothing.
  Sound also keeps going when the device fails it. No API change.
  - A device that's unplugged, changed or interrupted is opened again on Windows, Linux, Android and iOS, and the music keeps
    going at its own rate in the meantime.
  - An underrun on Linux skips nothing, and Android's buffer grows when it runs dry.
  - The sound's thread has priority over the game's on Windows and, where the system allows it, on Linux.
- 6.31: The local network (section 8.1): `nshvc_net_open`, `_close`, `_send`, `_receive` and `_network`, `NETWORK` in
  `nshvc_game()` of the CMake build, and `--real-time` and `--net-lag` for tests. A game that doesn't call them opens no
  socket.
- 6.30: An iPhone or iPad app turns every way its Info.plist lists, upright too, where it only worked on its side before.
  Android gives you the safe area (section 5). No API change.
- 6.29: `nshvc_text_typed` (section 7) gives you what's typed on the on-screen keyboard exactly as typed.
  `nshvc_text_read` and the keys are as before.
- 6.28.2: Mode 7 takes a quarter of the GPU's time on a phone, for the same picture (section 3.4).
- 6.28.1: Fixes a finger's shortest taps, which were lost when they started and ended between two updates (section 7).
- 6.28: Run-ahead (section 1.1): `run_ahead` and `ahead` in `nshvc_game`, the `nshvc_ahead_*` calls, `ahead_ms` in
  `nshvc_profile`, and `--ahead`, `--state` and `--ahead-check`. A game that doesn't set `run_ahead` runs as before.
- 6.27: `pressed` and `released` in `nshvc_input.controller[]` (section 7), the buttons that went down and up since the
  last update, however short the tap.
- 6.26: `whole_map` in `nshvc_mode7` (section 3.4) makes Mode 7's plane the whole map, of any size. At 0 it's the first
  128 x 128 tiles, as before.
- 6.25: `nshvc_picture_lists` and `NSHVC_PICTURE_LISTS` (section 3.8) make a picture out of your own draw lists alone, each
  drawn over the one before, with nothing of the console's picture model.
- 6.24: `mix` in `nshvc_music`, and `NSHVC_SOUND_HZ` (section 6.2), for your own sound as plain PCM mixed with the voices'
  output. The voices don't run until one is keyed on or the echo is heard.
- 6.23: Two pictures are in flight. The render thread asks for the next picture as it takes one, so your update and draw of
  picture N+1 run while N is recorded and on the GPU. Headless runs give the same pictures as before. No API change.
  - Each renderer keeps two frames' buffers where it kept one. Metal writes a texture with a blit from the frame's own upload
    buffer, in order on the GPU. Direct3D 12 waits for the frame two before, where it waited for the last.
  - `nshvc_picture_read` waits for every picture sent to be drawn.
- 6.22: The fragment stages are cheaper, with the same pictures. No API change.
  - A game's shader (section 4) works out the pixel's palette version once, where its image is indexed, instead of in each
    `nshvc_image` call. A shader that read a header of words texel by texel was copying that lookup for each read.
  - The engine's draw-list program does the same once a pixel instead of once a texel.
  - The color math takes a short path where no hires row, no dimming and no other screen's pixel is involved.
- 6.21: A reversed (`NSHVC_DEPTH_NEAR_1`) list with a depth of its own is drawn in the picture's own pass, where it's shown
  on the main screen alone at the picture's samples. It used to need a window-sized target of its own (section 4). The
  picture's depth is now 32-bit float on Vulkan (where the device has it) and Direct3D 12 and 11, as it is on Metal. No API
  change.
- 6.20: The picture has 4 samples a pixel where the GPU has them, instead of 8. An integrated GPU on battery spent most of
  a picture moving 8x samples. A sub screen that shows only its backdrop, the fixed color (no layers or sprites on it, not
  hires), isn't drawn. The fixed color is taken unhalved there, as the SNES does. No API change.
- 6.19: A Direct3D 11 renderer on Windows, built into the same program as Direct3D 12. It opens where Direct3D 12 can't,
  because the system has no Direct3D 12 or no GPU of feature level 11_0 for it. `NSHVC_D3D=11` opens it alone, and
  `NSHVC_D3D=12` opens Direct3D 12 alone. A game's compiled shaders now include `NAME.hlsl50` (section 4). No API change.
- 6.17: A game's Metal shaders are compiled as the game is built, into a Metal library, `NAME.metallib`, beside the source
  (section 4). The Metal renderer loads it with nothing compiled at run time. A package with only the source is compiled as
  before.
- 6.16: `nshvc_draw_list_to_image` draws a draw list into a full-color image on the GPU (section 4). Every full-color image
  is now one the GPU can draw into.
- 6.15: `offset_per_tile_own` can be 2. That's offset-per-tile from a table of the layer's own where the screen's first
  offset column takes an entry too, so offset column c reads the table's column c. 1 and 0 are as before.
- 6.14.1: Fixes a sprite's `y_sub` and `x_sub` where a per-line value cuts the picture into strips. A sprite of several
  pieces showed a line of dark pixels along the first row of each strip, as strong as the fraction. The piece was moved by its
  fraction after it was kept to the strip's rectangle, and now it's moved first.
- 6.14: `offset_per_tile_own` in `nshvc_layer`, offset-per-tile from a table of the layer's own, not read through BG3. 0 is
  the scheme as before.
- 6.13: A brightness between levels (`brightness_sub` in `nshvc_screen`, `NSHVC_LINE_BRIGHTNESS_SUB`). 0 is the brightness
  as before.
- 6.12: `save_in_game_folder` in `nshvc_game`, and `nshvc_save_in_game_folder`, for saves in the game's own folder
  (section 8). 0 is the system's folder as before.
- 6.11: `seq` and `id` for each controller in `nshvc_input`. An index stays with a controller while it's connected, and
  Windows and Linux see the controllers beyond XInput and the xpad driver.
- 6.10: Places between pixels: `x_sub`, `y_sub` in `nshvc_sprite`, `scroll_x_sub`, `scroll_y_sub` in `nshvc_layer` and
  `nshvc_mode7`, `NSHVC_LINE_SCROLL_X_SUB` and `NSHVC_LINE_SCROLL_Y_SUB`. At 0 each is the place as before.
- 6.9: `scale` in `nshvc_display`.
- 6.8: `nshvc_sprite.palette` is 32 bits, and the palette can grow past entry 255 (`nshvc_palette_write`,
  `nshvc_palette_write_rgb`, `NSHVC_LINE_PALETTE` + entry), for sprite palettes 8 and up.
- 6.7: `blank_hides_sprites` in `nshvc_limits`. Also fixes offset-per-tile, which was applied on lines that a line change
  had put in a mode without it (0, 1, 3, 5, 7).
- 6.6: `nshvc_voice_sample`.
- 6.5: `nshvc_full_screen`, and `full_screen` and `full_screen_switch` in `nshvc_display`.
- 6.4: `nshvc_pixel()` in a game's shader.
- 6.3: A draw list's depth state (`nshvc_draw_state_set`, `nshvc_draw_depth_own`).
- 6.2: Instanced meshes (`nshvc_mesh_create`, `nshvc_mesh_write`, `nshvc_draw_mesh`).
- 6.1: `nshvc_sprites_interlace`.
- 6.0: The picture is drawn natively (section 3) by a new renderer, and these calls changed:
  - `nshvc_vertex` has `z` and `w`, and its `colour` is 0xAARRGGBB, no longer a palette index.
  - `nshvc_draw_samples` is kept as 4.7 had it. A list with fewer samples than the picture's has the cost section 4 describes.
  - `NSHVC_FILL_EXACT` puts vertices on the list's whole pixels.
  - A game's shader returns alpha as coverage.
  - `nshvc_picture_read` and `--shots` give the picture at the window's size.
- 5.0: Each input device is reported as itself and nothing more.
  - Gone: the SNES pad, mouse and gun fields of `nshvc_input`, `nshvc_players`, the `nshvc_control_*` calls, `nshvc_source` and
    the engine's on-screen touch controls.
  - New: `pointer.dx` and `dy`, `nshvc_key_name`, `nshvc_controller_name`, `nshvc_controller_label` and
    `nshvc_window_to_picture`. `--input` replays devices.
- 4.7: `nshvc_draw_samples`, and draw lists are smooth at their edges by default.
- 4.6: Controller bindings.
- 4.5: The devices themselves in `nshvc_input`.
- 4.4: `nshvc_echo_writes`.
- 4.3: The `show_*` fields, and `window_aspect` in `nshvc_game`.
- 4.2: `aspect` in `nshvc_screen`.
- 4.1: `nshvc_sprites_show` and its two line fields.

## 12. Every current feature, mapped

### Kept, as these calls

| Before | Now |
|---|---|
| `nshvc_main`, `nshvc_power`, `nshvc_run_frame` | `nshvc_run` and `nshvc_game` |
| Picture modes 0-7, 16x16 tiles, offset-per-tile, direct color, mosaic, hires, pseudo-hires, overscan, interlace, OBJ interlace | Section 3 |
| Mode 7, EXTBG, Mode 7 at the window's resolution | Section 3.4 |
| Sprites, every size, flips, priority rotation, line limits | Section 3.5, `nshvc_limits` |
| Windows, color math, brightness | Section 3.6 |
| HDMA's per-line changes | Section 3.7 |
| `nshvc_ext_screen`, `_screen_origin` | `nshvc_screen` |
| `nshvc_ext_sprite_page`, `_sprite_x`, `_sprite_y` | 32-bit sprite positions |
| `nshvc_ext_layer_outside`, `nshvc_ext_vram`, `_vram_page`, `_layer_page`, `_vram_copy`, `_vram_direct` | Maps and tile sets of any size, with no pages |
| `nshvc_ext_layer_clip`, `_sprite_wrap`, `_sprite_limits` | `nshvc_limits` |
| `nshvc_ext_window_edges`, `_window_map`, `_window_columns` | Windows in screen columns |
| `nshvc_ext_canvas_chars`, `_canvas_scale`, `_canvas_presented` | High-resolution tiles (`texels_per_pixel`) and `nshvc_display_info` |
| `nshvc_ext_canvas_screen`, `_screen32` | A layer from an `nshvc_image` |
| `nshvc_overlay_image`, `_place`, `_update` | `nshvc_overlay_set` |
| `nshvc_ext_pause`, `_paused` | `nshvc_pause` |
| `nshvc_ext_key_for`, `_key_bind`, `_key_name`, `nshvc_player_label`, `nshvc_player_source` | Your own controls, with `nshvc_key_name` and `nshvc_controller_label` (section 7) |
| `nshvc_ext_text_input`, `nshvc_keyboard_attached`, `nshvc_safe_area`, `nshvc_window_size` | `nshvc_text_input`, `nshvc_display_info` |
| `nshvc_plug`, `nshvc_plugged`, the seven `NSHVC_PORT_*` devices | Your game's own: it reads the devices in `nshvc_input` as its players' joypads, mice, guns or multitap |
| `nshvc_set_joypad`, `_mouse`, `_gun`, `nshvc_game_buttons` | `nshvc_input`, and headless replay |
| `nshvc_save_dir`, battery saves | Section 8 |
| `nshvc_audio_take`, `nshvc_audio_queued` | The engine's audio output, or `--sound` when headless |
| `nshvc_picture` | `nshvc_picture_read` |
| `nshvc_frames` | `nshvc_updates` |
| `nshvc_fatal` | The engine's error report |
| The DSP: BRR, Gaussian, ADSR and gain, noise, pitch modulation, echo and FIR, key on and off, mute, ENVX, OUTX and ENDX | Section 6 |

### Added, with no earlier counterpart

| Call | What it is | Since |
|---|---|---|
| `nshvc_draw_samples` | A draw list's own samples a pixel | 4.7, kept in 6.0 |
| `nshvc_sprites_interlace` | OBJ interlace as its own setting, where it was a register bit | 6.1 |
| `nshvc_mesh_create`, `nshvc_mesh_write`, `nshvc_draw_mesh` | Instanced meshes: a model kept on the GPU and drawn at many places under one view | 6.2 |
| `nshvc_draw_state_set` | A draw's face culling, depth bias and kept depth | 6.3 |
| `nshvc_draw_depth_own`, `nshvc_draw_depth_order` | A list's own 32-bit float depth, and which end of it is nearest | 6.3 |
| `nshvc_pixel()` in a game's shader | Where the pixel being shaded is, in the list's own pixels | 6.4 |
| `nshvc_full_screen`, `nshvc_display`'s `full_screen` and `full_screen_switch` | Switches the window between full screen and a window, and says which it's in | 6.5 |
| `nshvc_voice_sample` | Changes a voice's sample without a key-on, taken at its next end, like SRCN | 6.6 |
| `nshvc_limits`' `blank_hides_sprites` | A line below a blanked one shows no sprites. The SNES finds a line's sprites during the line above, and finds none while blanked | 6.7 |
| `nshvc_sprite`'s 32-bit `palette`, palette writes and line changes past entry 255 | Any number of sprite palettes. Palette p is entries 128 + 16 p, and the palette grows by pages as you write it, with no fixed size | 6.8 |
| `nshvc_display`'s `scale` | The window's pixels per system point on its display, from the system's own value | 6.9 |
| `x_sub`, `y_sub`, `scroll_x_sub`, `scroll_y_sub`, `NSHVC_LINE_SCROLL_X_SUB`, `_Y_SUB` | Places between pixels, in 256ths, for pictures drawn between updates. The console's rules go by the whole place | 6.10 |
| `nshvc_input.controller[].seq`, `.id` | Which controller is at an index: its identity, and a count of changes there. An index stays with a controller while it's connected | 6.11 |
| `save_in_game_folder`, `nshvc_save_in_game_folder` | Saves in the game's own folder, so a copied game brings its records along. The system's folder is the default and the fallback | 6.12 |
| `brightness_sub`, `NSHVC_LINE_BRIGHTNESS_SUB` | A brightness between the 16 levels, in 256ths, for fades drawn between updates. It mixes the console's dimming at each level | 6.13 |
| `nshvc_draw_list_to_image` | Draws a draw list into one of your full-color images on the GPU, which later drawing can read, for effects that take several passes | 6.16 |
| `nshvc_music.mix`, `NSHVC_SOUND_HZ` | Your own sound as plain PCM, mixed with the voices' output. No voices run until you use one | 6.24 |
| `nshvc_picture_lists`, `NSHVC_PICTURE_LISTS` | A picture made of your own draw lists alone, each over the one before, with nothing of the console's picture model | 6.25 |
| `nshvc_mode7`'s `whole_map` | A plane as large as the map, for pictures wider than the console's. The default is the console's 1024 x 1024 | 6.26 |
| `nshvc_input.controller[].pressed`, `.released` | A controller's buttons that went down and up since the last update, however short the tap | 6.27 |
| `nshvc_game`'s `run_ahead` and `ahead`, `nshvc_ahead_keep`, `_keep_calls`, `_log`, `_set`, `_stop`, `nshvc_ahead` | Steps the game past the real update for the picture and puts it back, so a press is seen sooner. Off unless you ask for it | 6.28 |
| `nshvc_text_typed` | What's typed on a phone's or tablet's on-screen keyboard exactly as typed, small letters and signs too, where `nshvc_text_read` gives keys | 6.29 |
| `nshvc_net_open`, `_close`, `_send`, `_receive`, `_network` | Packets between copies of a game on the local network | 6.31 |
| `nshvc_music.mix_fine`, `NSHVC_SOUND_FINE`, `nshvc_sound_curve`, `nshvc_sound_curve_flat` | Your own sound at 96,120 Hz, with its samples read the way the engine reads them | 6.36 |
| `nshvc_fixed_fade`, `NSHVC_FADE` | The fixed color as a smooth fade down the picture, finer than its 32 steps and one color a line | 6.38 |
| `nshvc_layer`'s `draw_list_place`, `NSHVC_LINE_DRAW_LIST` | For a layer with both tiles and a draw list: which of them each line has, and whether the list is at the back or the front | 6.38 |
| `nshvc_shades_smooth` | Draws shading given in steps from line to line as the smooth shade it stands for, and keeps the edges | 6.39 |

### Retired, and why

| Before | Why it's gone |
|---|---|
| `machine.h`: `rd8`, `wr8` and the bus, `cpu`, `abi_` routines, `call_routine`, `cpu_wai`, `nshvc_wait_*` | The bus, processor state and waits are hardware (principle 5) |
| `spc.h`: `spc_rd`, `spc_wr`, the SPC700's state, the boot ROM | There's no SPC700 anymore. Your music code calls voices |
| `cart.h`: the chip connector, `nshvc_coro_*` | A chip's logic belongs to the game, and feeds a draw list |
| `hw.h`: register names | There are no registers |
| `nshvc_cart`: mappings, ROM, routine tables, `nshvc_access_kind` | There's no address space. Data comes from the game's package |
| `nshvc_set_cpu_costs`, the cost profile | There's no console speed (principle 6) |
| `nshvc_hold_interrupts` | There are no interrupts |
| `nshvc_set_frame_hook`, `nshvc_set_hooks` | Use `draw`, and your own mapping of the devices (section 7) |
| `nshvc_set_write_hook`, `_read_hook`, `_register_write_hook`, `nshvc_peek` | There's no bus to watch |
| `nshvc_wram`, `nshvc_sram`, `nshvc_aram`, `nshvc_vram`, `nshvc_cgram`, `nshvc_oam` | There are no console memories. A game's data is its own |
| `nshvc_ext_gpu_device`, `_canvas_screen_gpu`, `_canvas_chars_gpu`, `_overlay_gpu`, the GPU handles and fences | They were per-platform GPU code in a game (principle 4). Shaders take their place |
| `nshvc_game_main` | `nshvc_run` |
| STAT77, the H and V counters, open bus, the multiplier and divider | They're hardware state a game read. A converted game does its own math |
| Script `save` and `load`, `fork` states | There are no save states |
| `NSHVC_SCALE`, `NSHVC_STATES`, `NSHVC_SCRIPT_NOFORK`, `NSHVC_SPCLOG` | They were options for retired parts |

## 13. What I settled on review (2026-11-08)

1. The shading language is a fragment-only subset of GLSL 4.5. The engine's tools compile it at build time to SPIR-V for
   Vulkan, Metal Shading Language for Metal, and DXIL for D3D12. Since 6.19 they also make HLSL for shader model 5.0, for
   Direct3D 11. Its renderer compiles that on the player's computer, because nothing off Windows makes DXBC.
2. `draw` sets the whole picture each time. The settings in sections 3.1 and 3.3 to 3.7 apply to the picture being drawn, and
   nothing carries over. Tile sets, maps, palettes, images and samples are objects that stay until you change them.
3. The mouse's speed setting and the guns' extra buttons belong to the game. The engine reports each device as it is
   (section 7), so a game that read those makes them from the devices it gets.
