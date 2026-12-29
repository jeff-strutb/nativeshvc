# The native engine's API, version 6.31

**Status: released and in use. `docs/contract.md` holds the stability rules.** `native-engine-plan.md` records how the engine was planned and what has been run.

## 0. Conventions

- **One header,** `nshvc/nshvc.h`, with C11 and no platform types. Everything is prefixed `nshvc_`.
- **The SNES's units, without its limits.** Where a value defines how something looks or sounds, the API uses the SNES's
  own units: 15-bit colour, its tile formats, its pitch and envelope scales, its 8-bit volumes. A converted game's numbers
  carry straight across. Where the SNES had a limit, such as screen size, sprite count or sample memory, the API takes a
  wider type, and the limit becomes a setting.
- **No addresses, registers, ports or clock.** Objects are handles, such as `nshvc_tiles` and `nshvc_map`, made by the
  game. Positions are pixels. Time is the update count and real time.
- **Errors** in a game's use of the API are reported, naming the call and the bad value, and end the run in debug builds.
  Release builds report them once and ignore the call.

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

- **The engine owns the loop** and calls the game only through these functions. Nothing enters game code at any other
  time.
- `update` runs at `update_hz` in real time, as many times as needed to catch up, and then `draw` runs once for each
  picture the display takes. `between` runs from 0 to 1: how far real time is past the last update towards the next. The
  game uses it to place what moved, and the engine never interpolates on its own.
- **`draw` sets the whole picture** (sections 3 to 5). The engine takes what `draw` set when it returns, and the render
  thread draws it while the game goes on. Two pictures are in flight (6.23): the next picture is asked for as soon as the
  render thread takes one, so the game updates and draws it while the one before is recorded and on the GPU, and is never
  more than one picture ahead: a picture is drawn at most one picture longer before it is shown than before 6.23.
- **On a display that refreshes at `update_hz`** (6.34; macOS, a display of one rate, within 1 in 100) each picture is one
  update on from the one before, and `between` is 1. By the clock alone a late picture is followed by one two updates on and
  one none on, which is seen as a jump. The clock keeps this within bounds: an update runs without a picture once it is 2.5
  updates late, and the time a display lost is let go at 1 part in 50 at the most, but not while the game's socket is open
  (section 8.1), as its machines keep to one time. While pictures come late a third drawable is taken, which costs a refresh
  of lag, and it is given back after a minute without a late one.
- A machine too slow for `update_hz` catches up on at most 0.25 s of real time, and older time is dropped: the game runs
  slower instead of falling further behind. Game state depends only on the updates run and their input.
- `nshvc_updates()` returns the number of updates since `init`, and `nshvc_seconds()` returns real time, for a game that
  wants them. Using real time in game logic makes it non-deterministic, which is the game's own choice (principle 8).
- `nshvc_quit()` ends the run once the current call to the game returns.

### 1.1 Run-ahead (6.28)

```c
void nshvc_ahead_keep(void *p, size_t bytes, const char *name);
void nshvc_ahead_keep_calls(void (*save)(void), void (*restore)(void));
void nshvc_ahead_log(void *p, size_t bytes);
void nshvc_ahead_set(uint32_t steps);
uint32_t nshvc_ahead(void);
int nshvc_ahead_stop(void);
```

A game that answers a press some updates after it reads it, or that draws between its last two updates, can show the answer
sooner: once the updates due have run, the engine saves the game's state, steps the game `run_ahead` updates on with the
same devices held, and `draw` draws that world. Before the next real update all of it is put back. The real game is the same
with and without it; only the picture is ahead. A game that sets nothing runs as before 6.28.

**How many.** The updates between a press and the picture that shows it, less one, is the most that helps: count them with
`--input` and `--shots`. A game that answers in the update that reads the press, and draws its newest state, gains nothing.
When the devices change, the steps ahead guessed wrong and the next picture is corrected, by at most `run_ahead` updates:
more steps correct further. `run_ahead` is at most `NSHVC_AHEAD_MOST` (8). `nshvc_ahead_set` changes the number while the game
runs, up to `run_ahead`, from the next update on: a player's setting, say.

**What the game gives.** Only the game knows what its state is, so it says, and what it leaves out goes wrong:

- `nshvc_ahead_keep` names memory its updates change: once for each piece, in `init` or before `nshvc_run`; again with its new
  size when it has grown where it is; with 0 bytes when it is no longer to be kept (before it is freed or moved). It is
  copied out and in around every run of steps, so 1 MB of it is 1 MB copied twice an update.
- `nshvc_ahead_log` is for memory too large to copy whole: called before each write to it, it notes those bytes in a step ahead
  and does nothing in a real update.
- `nshvc_ahead_keep_calls` is for state the game saves and puts back itself. They run after the kept memory is saved, and after
  it and the engine's objects are put back.
- `ahead`, where a step is not the whole of `update`: a game leaves its menus and settings out of it.
- `nshvc_ahead_stop`, called where a step must not go on (a level's load, reading files, freeing memory): in a step ahead it
  returns 1, the game returns at once, and that picture is the real update's. In a real update it returns 0.

**What the engine does.** In a step ahead:

| | |
|---|---|
| The devices | As the real update had them held; nothing newly pressed or let go, no movement or wheel, no typed text |
| Tiles, maps, images, meshes, the palette, overlays, draw lists | Written as usual, and put back with the real world |
| Tiles, maps, images, meshes, lists and samples made | Their ids go back, and the real update's get the same ones (not where `draw` made one of that kind meanwhile: its own stays, and so do theirs) |
| `nshvc_music_send`, `nshvc_save_write`, `nshvc_save_delete`, `nshvc_quit`, `nshvc_pause`, `nshvc_full_screen`, `nshvc_text_input`, `nshvc_knock`, `nshvc_sound_limits_set` | Do nothing: the real update does them |
| `nshvc_updates()` | The world's own count, in the steps and in `draw`: what the real update at that place will see |

The GPU's objects cannot be read back, so for a game with `run_ahead` the engine keeps a copy in memory of each one's contents.
No steps run while the game is paused, and `shutdown` has the real world.

**What the game keeps to:**

- `draw` is no part of it: what `draw` writes to an object is not put back, and what it changes in kept memory is lost.
  So an object is written by the updates or by `draw`, not both, and art that changes now and then is written in the update that
  changes it. A game that marks art changed in an update and writes it in `draw` marks it again in its `restore`.
- An update waits for the jobs it begins (section 2): a job still running would write into memory being saved.
- An image a list is drawn into (`nshvc_draw_list_to_image`) is drawn each picture; its drawn contents are not put back.
- A step ahead frees no memory that is kept or that kept memory points to.

**Checking it.** `--ahead-check` holds each real update against the step ahead that guessed it, wherever the devices did not
change: the kept memory must come out the same. It prints the first byte of each piece that differs, by the name given, and
the run exits 1. A variable left out shows there once it changes anything kept. So does anything an update reads that is
not the game's state (real time, word from the music code), which is a wrong guess and no fault. `--state FILE` writes a hash of the
kept memory after each real update, and `--ahead N` starts with N steps (no more than `run_ahead`), so a run with `--ahead 0` and one
without it can be compared; memory that holds pointers differs from run to run and cannot be compared so. `nshvc_profile`'s
`ahead_ms` is what the save and the steps cost. `tests/scenes/ahead.py` checks the engine's own part.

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

- On one core, jobs run in order on the calling thread, so a game is correct on any machine (principle 11).
- **Determinism:** the engine never lets timing change game state. A job writes only its own results, and the game reads
  them after the wait. The engine never hands the game anything from the render or audio threads.

## 3. The picture

The game sets the picture in `draw` with these calls: the SNES's capabilities, in its units. The engine draws them
natively on the GPU, at the window's own resolution, with nothing emulated and no picture made at the console's size:

| Capability | Drawn as |
|---|---|
| Tile layers | An instance for each 8 x 8 texels of a tile the screen shows, placed by the scroll, its map entry read by the vertex stage, its texels from the tile set's texture; the engine keeps whether each tile written is blank (every texel 0), solid (none) or mixed, and draws the solid tiles and the mixed tiles separately, a blank tile not at all, so a layer's cost follows what its tiles hold |
| Mosaic | An instance for each block, of the one texel it shows |
| Mode 7 | A plane textured through the matrix: the plane is drawn into a texture from its map and tiles when they change |
| Sprites | An instance each (in pieces where the line limits or the wrap cut one); the first in priority order to show a pixel keeps it, by a stencil bit |
| Images as layers, draw lists | A quad; the list's own triangles and lines |
| Priorities between layers and sprites | Depth and the depth test |
| Windows | Stencil bits, set from rectangles made from the window edges |
| Changes by line | Strips: the rows (and columns) where a capability's values are the same are drawn together, with those values |
| Colour maths, brightness, blanking | Done where a layer's colour is written, on its own pixel and what the other screen shows there (the sub screen, drawn into a target of its own only on pictures whose maths need it), exactly as the SNES defines it: each channel in 5-bit steps (eighths of a step for colours past 15 bits) added or taken away, halved and kept to the range, then brightness |
| Hires | The sub screen in the main's even half-columns, by a stencil bit |
| Interlace | Drawn progressive: every picture has the rows of both of the console's fields, and nothing is kept from the picture before |

Texels are drawn sharp: a pixel a texel covers takes its colour whole, and only the pixel an edge between texels falls in
mixes the two. Where Mode 7's plane is drawn smaller than its texels, it is read from the plane in colour and its
smaller levels by arithmetic, the same on every GPU, so it does not shimmer. Edges of geometry are smoothed by the picture's samples a pixel (4 where the GPU has them, else fewer; 8 before 6.20). Where Mode 7 smaller than its texels covers see-through texels, a pixel's share of the plane is so many of those samples, so it is exact to within half a sample and two GPUs with different counts differ a little there. The cost follows
what the game draws: a draw list's or the sprites' rows of one setting are drawn once, however the setting changes down
the screen.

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

typedef struct nshvc_limits {
    uint16_t sprites_per_line;  /* 32 the SNES's; 0 none */
    uint16_t sprite_tiles_per_line;  /* 34 the SNES's; 0 none */
    uint8_t  sprite_wrap;       /* sprites wrap at 256 rows, as the SNES's */
    uint8_t  layer_clip[5];     /* a layer (BG1-4, sprites) kept to the original's 256 x 224 */
    uint8_t  blank_hides_sprites;   /* (6.7) a line below a blanked one shows no sprites, as the SNES's */
} nshvc_limits;
void nshvc_limits_set(const nshvc_limits *l);   /* the default is no limits */
```

**Picture shaders.** (6.41) `nshvc_picture_shader_set` on the game thread picks what the finished picture is shown through, from the
next picture on; a game may change it at any time, and it lasts until changed. With `NSHVC_SHADER_NONE`, the default, no
render passes are added, and the picture is the same to the byte. `nshvc_picture_shader_name` gives a shader's name
("Cathode"; "None"; NULL past the last), so a game's settings can list them all from 0 to `NSHVC_SHADERS - 1` without knowing
any. Calls during speculative run-ahead are ignored. Game
coordinates and input mapping do not change. The null renderer produces no image.

| Shader | What it is |
|---|---|
| `NSHVC_SHADER_CATHODE` | **Cathode**: a slot-mask television, simulated from the game's own dots and layers |

`nshvc_display_filter`, `NSHVC_FILTER_NONE` and `NSHVC_FILTER_CRT`, the names before 6.41, are the same call and the same two
choices. A picture shader is no pass over a finished window: it says how the scene is to be drawn, and is given it by its dots and
its layers, what lies behind each dot included. One is a file of passes (`src/engine/cathode.c`), a directory of programs
(`src/render/shaders/cathode`) and a line in the engine's table; `src/engine/picture_shader.h` has the steps to add another, and the
renderers need no change for it.

**Cathode.** A scene whose layers
and sprites all stand on whole dots, with no overlay, is never enlarged: its dots are kept a texel each, and the
beam is worked out from them exactly. Any other, overlays and list-only pictures included, is drawn
on the tube's own raster, 1920 samples to a picture height along each line and four rows to each (two, above 300 lines).
Tiles and sprites that only lie between dots have ten rows to a line there, each sample taken from the one dot under it and
none mixed of two, so what scrolls is as bright at every fraction of a dot, and the change to and from whole dots does not
show. The window's size comes in only where the lit tube is shown, and in how finely the beam is spread along its line. What lies round that shape is shown as it is.

Its programs are `src/render/shaders/cathode/*.frag`; what they share, the constants among it, is in `cathode.glsl` there. Run
`sh src/render/shaders/build.sh` with DXC installed to regenerate all four renderers' tables. All but the last work on the
signal, in 16-bit float targets whose size comes from the dots, the raster or the picture's shape and never from the window. The scene is
drawn at that size too. Only `screen` draws at the window's pixels, so there is no reference size, integer scale or switch between resolutions.

| Pass | What it does |
|---|---|
| `lines` | The scene's raster as scanlines, continuous along each, turned from voltage to light (exponent 2.2). The screen's height in game units is the number of lines, twice that when interlaced, and 480 when it is above 576. A picture of draw lists in the window's own pixels (`nshvc_picture_lists`, `NSHVC_ASPECT_FILL`, a list of another size than the screen) has the lines of a 256 x 224 screen at 4:3 in the middle of the window, so that what is laid over it at that size stands on them |
| `../show_peel`, `veil` | A scene of tiles is drawn twice more, for the layer each dot shows and, without it, for what lies behind; then a layer that covers every other dot is evened out over that |
| `dots`, `video` | The set's trap: the light less a narrow band at every other dot, as a composite set takes it out. The first for whole dots, a texel a dot, the second for the raster |
| `gun` | The beam along each line, once for each line however tall the window: the light that lands, from a spot as wide as each gun's own current makes it and the amplifiers' 8 MHz, and how tall that spot is; and the phosphor's glow from the picture before |
| `glass` | Light spread inside the faceplate, near and far (about 3% and 1% of the light). A twentieth of the far part is what the front of the glass reflects whole, which lands no nearer than 1.75 thicknesses of the glass from where it left |
| `screen` | The lines, each as tall as the beam pass says, the slot mask and the glass at the window's own pixels |

- **Scanlines** are Gaussian beams integrated over each window pixel. Each point of a line has the width its own
  light gives it, gun by gun: the gap between lines is dark up to the middle greys and narrows toward white, but stays
  (6.39.1). No light is lost by it below that, the line being as much brighter as it is narrower. White has no room for that in
  a plain window: its lines are flat at the window's white, with steeper sides, their gaps are at about 230 of 255, and white
  and the full colours are left with about 250, the slots' matrix counted. A pale colour gives up the same share in all three channels, so it stays as strong. On a display that goes brighter than white its lines are as any other's. Where the window has too few pixels for a line, a smooth blend of the
  lines takes the beams' place, so they fade out before they could beat with the pixels.
- **Dithering** becomes a tone. The dots themselves say where a dither is (6.41.1): a section of them where two colours change
  places from dot to dot, along the line and from line to line. A dot of that grid is alone, unlike all four beside it, with
  its own colour again across a corner and next but one, and where ten or so of the same two colours stand near each other
  every dot that belongs to them goes to the mean of the two, to the section's very edge and however narrow it gets. Strokes
  of writing go on from dot to dot, and a lone slanted one has no next but one, so neither is taken for a dither.
  What alternates otherwise runs together as on a composite set, from the signal's bandwidth and its trap. As a good set's
  comb does, it holds each line against those next to it (6.40.1): dots that change places from line to line run together,
  however small the patch, and strokes that stand in columns stay apart, so small writing whose strokes are on every other dot
  keeps its holes. Columns that go on for 16 lines or more, as a waterfall's do, run together as well; from 8 lines up, in part. That is the same
  for every dot, whatever is drawn. A checkerboard shadow reads as a see-through one, and its light is kept. A set could only smear the
  finished picture; here a layer is still apart from what it covers, so only its cover is evened out and what lies behind
  stays as sharp as it was drawn. As with a set's trap, a clear dot is evened out only as far as it stands out from the dots on both its sides, so the gap
  between a letter's shadow and the next stroke stays dark (6.38.2). That needs tiles or sprites: not a hires row or a draw list's layer. Where a picture is sent at
  two columns to a dot, a hires row or what an overlay covers (6.37.1), or finer, a row that shows a layer of tiles with more
  than one texel to a dot (6.37.2), the trap is left out: there every other dot is a
  letter's strokes and the gaps between them.
- **Stepped shading is smooth** (6.38.3). A menu's window or a sky is often shaded by a fixed colour that goes by single steps
  of 32, so many lines each (`NSHVC_LINE_FIXED`, with `NSHVC_LINE_SUBTRACT`), and such a step is as strong as the lines are and
  reads as a beat between them. Under Cathode each line has the shade the steps stand for, worked out from the lines' own
  values before anything is drawn: never more than half a step from what the game gave it, for each part of a line by itself.
  A change of more than one step is an edge and stays as sharp as it is, and a picture with its shade cut at more than eight
  columns is left alone. Without it the steps are the game's, exactly, unless it asks for the same there
  (`nshvc_shades_smooth`, 6.39).
- **Dots run together along a line** (6.40), as a beam's brightness slides from one to the next, and the steps of a drawn edge
  turn into a shape. It is done on the dots the console sends, at their boundaries: how far two mix depends on the light of the
  brighter one, gun by gun, and grows gently with it, from about a fifth of a 256-dot line's dot to a third (a standard deviation). Nothing else
  changes it: not the size of the step, nor what is drawn, as edges of different kinds side by side look uneven. Lines do not mix.
  Measured in a picture of 2880 rows, an edge takes about 1.1 of a 256-dot line's dot to rise, a one-dot stroke has about 60%
  of white's light, and a one-dot gap in white about 43% of it.
- **The slot mask** is a lattice of red, green and blue slots, each next triad half a slot lower, written as a Fourier
  series. Each of its waves is left out on its own as it nears what the pixels can hold, so the mask appears by degrees
  as the window grows. The waves have no mean: the mask moves light and loses none. Slots widen as they are driven, but
  never close: the matrix between them shows in white too, more faintly (6.39.1).
- **The phosphor** falls by first and second order decay, solved for the time between two pictures, so the refresh rate
  does not change it. About 2% of red's light and 1% of green's is left after a 60th of a second, and nothing that shows
  after three. A held picture is steady.
- **It surges** (6.40). The high voltage gives when a picture is suddenly brighter: the raster grows, by up to 0.9% from
  black to a white screen, and the spot swells, by up to half, until the supply has caught up, a sixth of a second or so;
  suddenly darker, it shrinks. A walk or a scroll is too small a change to show. The slots are on the glass and stay where they
  are. It follows the scene's own light, and in a picture that is not changing the raster is exactly in its place.
- **Bloom** is light (6.40): what a dot gives to it is taken from the dot, and none is added. A gun driven hard has more electrons
  in its beam than the lens can bring to one spot, so a bright dot flares and a middle tone hardly does. That light, and what
  scatters in the powder and the glass, falls off fast: beside a white block 30 dots wide it is about 2% of white's light two
  dots away, 0.6% at four and 0.2% at ten. It lands on the slots like any other light, so the pattern of the phosphors shows in it. Beyond it is
  a fainter ring about ten lines out, from light that meets the front of the glass too flat to leave and comes back. On a display
  where the beam scans (below) it flares as the beam passes and is dark until the next picture; on a slower one it is
  steady, at the same light.
- **Brightness** is kept: a flat colour from black to near white comes out within 0.5% of its light, and white within 1%.
  Black is 0.
- **Colour** is kept as strong as with no shader. A flat colour holds 98% or more of its strength (Oklab chroma) and
  its hue within a degree. Small things of a strong colour, beside white or black, average to the same colour to well under
  what can be seen. The video stage therefore filters light, where a real set filters voltage and loses some at each
  coloured edge, and it has no narrower band for colour, as composite video has.

**Brighter than white (HDR).** While Cathode is on and the window is on a display that can go brighter than its white,
the window takes light above that white by itself. There is no setting. The picture is as bright and its colours are the
same. The slots stay narrower and their contrast is greater, white included, because brighter phosphor (up to about 1.4
times white) makes up for the darker matrix. How far it goes follows what the display can show at that moment, and at no
headroom it is the plain picture. With it off, or on any other display, the window is the 8-bit one it always was.
`nshvc_picture_read` always gives the plain picture.

| System | When |
|---|---|
| macOS, iOS 16 on | The screen the window is on has headroom (EDR). The colour space is the plain window's own, extended past white |
| Windows, all three renderers | HDR is on for that monitor in Windows' settings. White is put where the player's SDR brightness setting has it, in scRGB. Under Vulkan the surface must offer scRGB too |
| Linux, Android | Never, for now: the engine cannot learn there where the display puts everything else's white |

**Columns drawn to be see-through.** Games drew waterfalls, shadows and lamplight as every other column, for composite
video to blend. A composite set keeps the colour signal out of the brightness with a trap at 3.58 MHz, which also takes
detail that alternates about as fast. `video` has such a trap, narrow and set to every other dot of the picture's own
lines rather than to the colour signal, so that it holds them at 256 dots, at 320 and stretched (`NSHVC_ASPECT_FILL`): by
calculation about 4% of the alternation is left. It is the same on all three guns: it mixes the two columns' colours, and
adds none of composite's rainbows or smeared colour. It is the same everywhere on the screen. Being narrow it leaves a letter's strokes most of themselves. It takes no more from a place than stands out there
from the dots on both its sides, so it draws no faint columns beside a strong edge, as a narrow filter alone does; the outermost few columns of a striped area keep some of their stripes for the same reason.

**The beam (motion).** On a display that shows at least two pictures for each of the tube's, the picture is drawn from the top
down over that many refreshes, as a set's is, so what moves is seen for less long and stays sharp to the eye that follows
it. There is no setting. Each point gives exactly the light it would have had, in one burst no brighter than the window's
white (in HDR twice that at most), all three guns' of one length: brightness and hue stay. A dim point's burst is short; in
SDR full white never goes out, so the brightest things gain least. The method follows Mark Rejhon's (Blur Busters) and
Timothy Lottes's CRT beam simulator (blurbusters.com/crt); the code is this engine's own.

- It takes a whole number of refreshes to a crossing, 2 at 120, 144 and 165 Hz and 4 at 240, as a fraction would pulse. A
  game under 50 updates a second has each picture drawn more than once.
- It starts after about a second of evenly paced pictures. The picture is steady instead below about 1.95 refreshes to a
  crossing (60 and 75 Hz), when the machine cannot keep up (tried again later, less often each time), and for a game that
  places what moves for each refresh with `between`: that is as sharp as the display allows already.
- A 60 Hz tube flickers a little, and so does this. A refresh the machine misses shows as a flash. The crossing's start moves
  on by a refresh about every 16 seconds, so a liquid crystal screen is not driven unevenly and left with a ghost.
- `nshvc_picture_read` gives the steady picture. While the beam is crossing, that is the picture the crossing began with.

**What is documented and what is estimated.** The forms are documented physics: a spot that is close to Gaussian and
grows with beam current, light trapped in the faceplate, red (europium) phosphor that decays slower than the sulphide
green and blue. The numbers are estimates for a large, well kept consumer slot-mask set, tuned by eye and by the checks
below. None was measured from a television, of Toshiba's or of anyone's. How much stronger the mask is in HDR is an
estimate too, not yet judged on such a display. Left out on purpose: the automatic beam limiter (in a window's fixed range it could only darken the picture),
misconvergence, curvature, noise, a beam that wavers from picture to picture (tried: it only looks like a fault), and
a change of primaries (it would wash out the game's colours).

Build `crt_check` and `crt_look` with `NSHVC_TESTS=ON`. From the build directory, at any size from 256x224 on:

```sh
RR_SIZE=1371x893 tests/crt_check --headless --updates 9
RR_SIZE=1371x893 tests/crt_look --headless --updates 126
RR_SIZE=1371x893 RR_HDR=2.2 tests/crt_look --headless --updates 126
RR_SIZE=1371x893 RR_SCAN=4 tests/crt_scan --headless --updates 40
RR_SIZE=1371x893 tests/crt_scroll --headless --updates 140
RR_SIZE=1371x893 tests/crt_surge --headless --updates 130
```

`RR_HDR=N` draws as for a display that shows N times its white, dimmed N times to be read; `crt_check` does not know of it.
`crt_surge` holds the swelling of a picture suddenly brighter to its size, and to nothing in a held picture and once settled; the others run without it (`RR_STEADY=1`, for tests).
`crt_scroll` holds a stroke's light and place, at eleven fractions of a dot in both directions, to those on a whole dot.
`RR_SCAN=N` draws each picture as one of N refreshes of a crossing; `crt_scan` adds them up and holds every pixel's light and hue
to the steady picture's.
`crt_check` holds the energy, the edges, the interlaced path and the unfiltered one. `crt_look` holds tones and
primaries, 56 colours flat and in small squares against what was asked for, evenness, dithering against a letter's stroke and against writing at two columns to a dot (an overlay's, a hires row's, finer tiles'), the halo, the decay of red and green, the two fields and the
picture's shape; `RR_SAY=1` prints its numbers. On a Mac the Vulkan renderer runs them too, through MoltenVK
(`-DNSHVC_HOST=null -DNSHVC_RENDER=vulkan`).

**A brightness between levels** (6.13). For a fade drawn between a game's updates, `brightness_sub` (or the line field
`NSHVC_LINE_BRIGHTNESS_SUB`) takes the picture `brightness_sub` 256ths of the way from level `brightness` to the level
above: each colour is dimmed as the SNES dims it at both levels and the two are mixed, rounded (`maths.glsl`). At 0 the
picture is the console's, exactly; at brightness 15 it does nothing.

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
void nshvc_palette_write_rgb(uint32_t first, uint32_t count, const uint32_t *rgb24); /* colours past 15 bits */
```

Writes are uploads: only what changed crosses to the GPU, and a write in `draw` shows in that picture.

**The palette has no fixed size** (6.8). Entries 0-255 are the SNES's, as always, and read by everything as before. A write
past entry 255 grows the palette to hold it, by whole pages of 256 entries, and those entries are read by sprites alone
(`nshvc_sprite.palette`, 3.5): the layers, Mode 7, direct colour and an indexed image read entries 0-255 only. An entry
never written is 0, black, as the first 256 are. The limit is the GPU's texture size: the palette holds 3,145,984 entries
(12,288 pages, 196,616 sprite palettes), a write past that is reported and ignored, and the rest of a texture's 16,384
rows is the palette's per-line versions and the pages a line change copies. Only a page written since it was last sent crosses to the GPU;
a game that never writes past entry 255 has no page, and nothing of it is sent, kept or read.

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
                                       full-colour background (section 4) */
    nshvc_draw_list draw_list;      /* in place of tiles and map: a game's chip work (section 4) */
    int16_t     scroll_x_sub, scroll_y_sub;     /* (6.10) 256ths of a pixel added to the scroll: see below */
    uint8_t     offset_per_tile_own;            /* (6.14) offset_per_tile is a table of the layer's own: see below */
    uint8_t     draw_list_place;                /* (6.38) NSHVC_LIST_BACK, _FRONT or _OFF: see below */
} nshvc_layer;
void nshvc_mode_set(uint8_t mode, uint8_t bg3_priority, uint8_t hires);   /* modes 0-7: bpp and priority order, as the SNES's */
void nshvc_layer_set(uint8_t layer, const nshvc_layer *l);                /* layers 0-3: BG1-BG4 */
```

**Offset-per-tile from a table of the layer's own** (6.14). With `offset_per_tile_own` 0, `offset_per_tile` is read as
the SNES reads BG3's map: at BG3's scroll and within BG3's map's size. With 1 it is a table the game keeps for the layer:
its row 0 holds the horizontal entries and row 1 the vertical (mode 4: row 0 alone, as the console's one row), and the
screen's offset column c (the console's: the first column takes none) reads the table's column c - 1, wrapping at the
table's width. The entries are the SNES's words (the layer's enable bit, bit 13 for BG1 and 14 for BG2; in mode 4 bit 15
chooses vertical), their values in the layer's own pixels, and they replace the scroll as the console's do. BG3's map and
scroll are not read, so a game whose layers are not the console's 512 or 1,024 pixels, or whose picture has more columns
than the console's 33, gives the offsets in its own terms. 0, the default, is 6.13's picture.

With 2 (6.15) the table is read as with 1, and the screen's first offset column takes an entry too: offset column c
reads the table's column c, wrapping at the table's width. The console's first column has none (it is drawn at the
layer's own scroll), which is right where the picture's first column is the console's; a game whose picture reaches
left of the console's screen gives that column its offsets as it gives the others.

**A draw list and tiles in one layer** (6.38). `draw_list_place` says how deep a layer's draw list lies: `NSHVC_LIST_BACK` (0) as the
layer's tiles of priority 0, `NSHVC_LIST_FRONT` as those of priority 1. With `NSHVC_LIST_OFF` the list is not there and the layer has
its tiles and map, or its image, which it can be given beside the list. The lines can change it (`NSHVC_LINE_DRAW_LIST + layer`,
section 3.7, and inside a line with `nshvc_line_from`), so a list can draw some lines of a tile layer, such as a sky, and its tiles
the rest.

**Places between pixels** (6.10). A game that draws pictures between its updates keeps its places in fractions; these
fields carry them, in 256ths of a pixel, added where the picture is drawn: a layer's `scroll_x_sub`, `scroll_y_sub` (and,
by line, `NSHVC_LINE_SCROLL_X_SUB + layer`, `NSHVC_LINE_SCROLL_Y_SUB + layer`), Mode 7's `scroll_x_sub`, `scroll_y_sub`
(through the matrix, after the console's rounding of the whole scroll's products), a sprite's `x_sub`, `y_sub`. The picture
is drawn at the window's resolution, so a fraction moves the drawing by that share of a window's pixels for a screen pixel
(at four window pixels a screen pixel, 64 moves it one); an edge that falls inside a window pixel mixes the two colours by
the sharp-texel rule above. A sprite's piece is moved by its fraction first and then kept to the strip of lines a per-line value makes (a
brightness step, a window edge), so a piece drawn across a strip's edge shows its whole moved shape, with no bare row or column of the fraction's
width along the strip's edge (6.14.1; before it, a line of the backdrop's colour). What the console decides by the pixel still goes by the whole place: a sprite's lines, its
line's sprite and tile limits and the wrap; offset-per-tile's columns; mosaic's blocks (a layer under mosaic does not take
its fraction); the windows. All 0, the default (a zeroed struct), is the whole place alone, and the picture is the same as
6.8's.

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

Drawn as a plane at the window's resolution, its texture coordinates from the matrix: the console's own pixel shows
the texel the console shows there, and the window's pixels between show the plane between. Where a pixel covers more than
a texel, the plane in colour is read at the smaller level whose texels are no longer than the pixel's footprint and the texels
that level has under the footprint, each by the share of the footprint's area inside it: the exact area mean wherever the
footprint covers whole texels of that level and the plane is flat inside one where it does not, with no GPU filter in it. A
footprint across the plane's edge mixes the plane and what is outside it by how much of each it covers. An `outside`
other than 0, 1 or 2 is reported and not taken: `nshvc_mode7_set` takes the rest and keeps `outside` as it was; a line
change to it is left out. Each line's own rounding of the matrix, as the console's, holds on every row.
The shares are worked out in closed form from the footprint's four sides (6.28.2; before, the footprint was cut to each texel, which a phone's GPU
took 25 ms a picture for), and a footprint seen from the side counts as 1/256 of a texel thick at least.
A game keeps its own part of the cost down by writing to maps and tile sets only what has changed, in as few calls as it can: each call is a copy
of its own on the GPU, whatever its size, and thousands an update take longer than the drawing.

**A plane of the whole map** (6.26). With `whole_map` 0 the plane is the console's: the map's first 128 x 128 tiles, 1024
texels a side, and scroll less centre is kept to 10 bits as the console keeps it. With 1 the plane is the whole map, so a
picture wider than the console's, or one that looks further, has ground to show where the console's plane would come
round again. The plane is a square whose side is the next power of two of tiles that holds the map (128 at least; tile 0
where the map does not reach), `outside` is what lies past that square, and scroll less centre is taken whole. The limit
is the GPU's largest texture, 16,384 texels a side: 2,048 x 2,048 tiles. A larger map is reported and its first 2,048 x
2,048 tiles are the plane. A picture has one plane, that of the first line that shows Mode 7, as before.

Where it is filtered, the plane in colour is kept full size with its smaller levels: for each layer's (BG1's, and BG2's
two priorities) the most common colouring among its rows drawn smaller than their texels (the base), and the four other colourings (palette, direct colour, tile
set) whose rows are nearest; a row in one of those reads it in one read, exactly. Past those, each colouring has the plane
at a quarter of the size in its own colours, and its rows read the base plus that less the base at the same size, exact
wherever a pixel spans four texels or more, only the finest detail of the difference lost nearer. With tile 0 outside,
tile 0 repeated across the plane is kept beside each of those, so a footprint across the edge mixes the two exactly.
Only colourings drawn smaller than their texels somewhere have planes; each is made again only when its plane, tiles or
colours change, a plane of tile 0 only when tile 0's colours do. GPU memory, for the console's plane (four times as much
for each doubling of a whole map's side): the plane (1 MB); about 5.6 MB for each of
up to three bases and four full-size planes; the quarter-size planes in arrays of 64 layers (about 22.4 MB each, the
first holding the first 57 colourings past the full-size ones, more arrays as more colourings come; they are kept once
made); with tile 0 outside, up to seven planes of tile 0 (about 5.6 MB each).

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

**Sprite palettes** (6.8). A sprite's `palette` is a 32-bit number, so a game has as many sprite palettes as it writes colours for,
where the SNES had 8. Palette p is the 16 entries from 128 + 16 p: p 0-7 are entries 128-255, exactly as before, p 8 is
entries 256-271, p 100 entries 1,728-1,743, and so on (`nshvc_palette_write`, 3.2, with a `first` past 255). A p whose entries
were never written, or whose entry would lie past the palette's 3,145,984 or past 32 bits (p of 268,435,464 and up), reads
as an unwritten palette does, black; it is not an error. Colour maths takes palettes as the SNES's do, 0-3 never and 4 up
always, so palettes 8 and up take it. A game that writes nothing past 255 and uses no p above 7 draws exactly as before
(6.7), the same pictures to the byte. The sprite's own struct changed: `palette` is 32 bits, so a game rebuilds, and one that
sets fields by name needs no change.

**OBJ interlace** (`nshvc_sprites_interlace`, 6.1) is a sprite-wide setting, so it sits with `nshvc_sprites_show` and, like it, is
set in `draw` and off until set. On, each sprite is half as high on screen (`height` tiles cover `height * 4` rows) and two
of its own rows to each. The console shows the even ones in one picture and the odd ones in the next, with screen interlace
(`nshvc_screen.interlace`) or without; the engine draws progressive, so every picture shows them all, each half a row high. The SNES's size selects 6 and 7 give small sprites of 16 x 16, not 16 x 32, under OBJ interlace (a hardware quirk): a game
that wants that gives the 16 x 16 size itself.

### 3.6 Windows, colour maths and brightness

```c
typedef struct nshvc_window { int32_t left, right; } nshvc_window;   /* screen columns */
typedef struct nshvc_windows {
    nshvc_window w[2];
    uint8_t layer_use[6];   /* per BG1-4, sprites, colour: which windows, inverted, and their logic */
    uint8_t mask_main[5], mask_sub[5];
} nshvc_windows;
void nshvc_windows_set(const nshvc_windows *w);

typedef struct nshvc_blend {
    uint8_t  subtract, half, use_fixed;
    uint8_t  layers;                /* which of BG1-4, sprites, backdrop take part */
    uint8_t  clip, prevent;         /* the colour window's regions, as the SNES's */
    uint16_t fixed_bgr15;
} nshvc_blend;
void nshvc_blend_set(const nshvc_blend *b);
```

### 3.7 Changes by line

```c
void nshvc_line(uint32_t line, nshvc_line_field field, int32_t value);
void nshvc_line_from(uint32_t line, int32_t column, nshvc_line_field field, int32_t value);  /* a split inside a line */
void nshvc_lines(uint32_t first, uint32_t count, nshvc_line_field field, const int32_t *values);
#define NSHVC_FADE(r, g, b)     /* (6.38) a colour of a fade: each channel 0 to 992, in 32nds of a 5-bit step */
void nshvc_fixed_fade(uint32_t first, uint32_t count, const uint32_t *colours);   /* (6.38) */
void nshvc_shades_smooth(uint8_t most);                                           /* (6.39) */
```

Any field of sections 3.1 to 3.6 can change from a line on: scroll, palette entries (15-bit colours, as
`nshvc_palette_write` takes, those past entry 255 too, 6.8: a line change to one is copied by the page it lies in, so a
picture's cost is those pages and not the whole palette; the field is `NSHVC_LINE_PALETTE` + entry, and an entry past 3,145,983 is not taken), the fixed colour, window edges, brightness, layer enables, where a layer's draw list lies (`NSHVC_LINE_DRAW_LIST` + layer, 6.38), mode and the Mode 7 matrix. This replaces HDMA and raster interrupts.

`nshvc_fixed_fade` (6.38) gives the fixed colour as a smooth fade, for the haze or the darkness over a distant ground, which with
`NSHVC_LINE_FIXED` lies in bands: that has 32 steps a channel and one colour a line. `colours` has one `NSHVC_FADE(r, g, b)` for each
of `count` lines from `first`, the colour at the line's middle, and each row of the window between two middles has a colour between
theirs. On these lines it is in place of `fixed_bgr15` and `NSHVC_LINE_FIXED`, wherever the colour maths takes the fixed colour, and
halving and brightness are as ever. The first and the last line keep their colour out to their edges. Two lines beside each other
always fade into one another, so a hard edge is where the lines given end.

`nshvc_shades_smooth` (6.39) does the same for all shading that a game gives in steps with `NSHVC_LINE_FIXED` and
`NSHVC_LINE_SUBTRACT`, as a menu's windows have it, and needs no colours: the engine works out the shade the steps stand for, for
each part of a line by itself, never more than half a step from what the game gave, and a shade that goes from added to taken away
goes through nothing. `most` is how many steps of 32 two lines beside each other may be apart in one shade; what is further apart,
or has other colour maths, is an edge and stays sharp. At 0, as at first, the steps are drawn exactly. It holds until the next
call. A picture with such a shade that would show its lines is drawn at the window's resolution, not dot for dot.

### 3.8 A picture of draw lists alone (6.25)

```c
#define NSHVC_PICTURE_LISTS 64
void nshvc_picture_lists(const nshvc_draw_list *lists, uint32_t count, uint32_t over);
```

For a game whose 2D is its own drawing: this picture is `count` of its draw lists (section 4), each drawn over the ones
before, and nothing of sections 3.3 to 3.7. No layers, mode, Mode 7, sprites, windows, colour maths, brightness,
blanking, limits or changes by line are read, whatever was set. Called from `draw`, on each picture that is to be so.

- **The screen.** Of `nshvc_screen_set` it takes `width`, `height`, `aspect` and the part shown (black outside it).
  Overlays are drawn over it as over any picture.
- **Each list** covers the picture with its width x height, at the picture's samples (`nshvc_draw_samples` is not read
  here), with a depth of its own over z's whole range in the list's order, so nothing drawn in one list hides anything
  of another. A list never cleared, or with nothing drawn, is left out. `count` 0 is a black picture.
- **Blending** is the draw's own. A pixel is the vertex colour, the image or the game's shader; its alpha is how much of
  the pixel it covers, as in any list.
- **Fades** are the game's colours. `over`, 0xAARRGGBB, is blended over all the lists by its alpha, under the overlays:
  a fade to black or a flash over the whole picture in one value; 0 is none.
- **Indexed images** read palette entries 0 to 255 as they stand when `draw` returns. No row has a palette of its own.

On the GPU it is one pass into the window: the lists' draws, each list's depth set back to the farthest after the one
before, then `over`, the black outside the part shown and the overlays.

## 4. Images, the drawing pipeline and shaders

```c
nshvc_image nshvc_image_create(uint32_t w, uint32_t h, nshvc_image_format f);  /* indexed or full colour */
void nshvc_image_write(nshvc_image i, const void *texels);   /* a full-colour texel's alpha: how much of it covers
                                                               its place, the same as a layer and in a list */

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
    float w;            /* what x, y and z were divided by in projecting them; 0 or 1 none */
    float u, v;         /* in the material's image's texels */
    uint32_t colour;    /* 0xAARRGGBB, without an image; alpha 0 draws nothing */
} nshvc_vertex;
```

- A draw list is a game's own drawing, such as its 3D, drawn natively straight into the frame at the window's
  resolution: the list's `width` x `height` pixels cover the screen, as an image layer's do.
- It takes its layer's place (`nshvc_layer.draw_list`) among the layers and sprites: its depths lie between those of
  the priorities in front of and behind its layer's, so the layers and sprites in front cover it and those behind are
  covered. Within the list the nearer `z` is drawn, and of equal depths the later, so a flat list draws in the order
  given. `w` makes texture coordinates follow perspective.
- Its pixels take part in windows, colour maths and brightness as its layer's do. A list on a layer that neither screen
  shows is not drawn at all.
- Each of a list's pixels has several samples, 8 unless the game sets otherwise with `nshvc_draw_samples`. Each sample is
  composed as a pixel is (palette, see-through 0, priorities, windows, colour maths) and the colours averaged, so
  polygon edges are smooth and nothing else changes. 1 gives hard edges. A count above what the GPU can fill is capped
  to the most it can; the picture itself has 4 samples a pixel where the GPU has them, else fewer (6.20; 8 before). A list with that many
  or more is drawn in the picture's own pass; one with fewer is drawn into a window-sized target of its own at its
  count and placed where its layer is, which costs one extra window-sized pass for that list, only on pictures where a
  game asks for it (a picture draws at most eight such lists this way; the rest are drawn with the picture's samples
  and the engine reports it). The setting is the list's, kept until changed. The picture `nshvc_picture_read` returns is
  made the same way. A pixel's alpha says how much of it a triangle covers. That share is kept as a whole number of the pixel's samples, so it is exact for an edge and, for a see-through surface, a step a sample: with 4 samples alphas of 0.25, 0.5, 0.75 and 1 are exact, with 8 every eighth, and anything between goes to the nearest. There is no blended drawing: a smooth fade is not available, and a game wanting the same picture on every GPU keeps its alphas to quarters. A line is a list pixel wide at any window size.
- A material's image is full colour, or indexed through the palette with 0 see-through, its texels drawn sharp; without
  one, the vertices' colours, mixed across the triangle.
- Jobs may fill separate lists in parallel.

**A list drawn into an image** (6.16) gives a game its own drawing back as an image on the GPU, for an effect of several
passes (a backdrop blurred across and then down) without showing each pass or reading the picture back:

```c
void nshvc_draw_list_to_image(nshvc_draw_list d, nshvc_image target);   /* from draw: this picture, d into target */
```

- This picture, the list is drawn into `target`, a full-colour image (`NSHVC_IMAGE_RGBA`), which it replaces, and not
  into the picture: nothing of it is shown but what other drawing shows of the image. The list's `width` x `height`
  pixels cover the image, as they cover the screen on a layer, so a list and an image of the same size are a pixel to a
  texel and a smaller list is stretched over it.
- Its pixels are the list's own colours: no layer's place, windows, colour maths or brightness apply, and no palette
  version by row (an indexed image read in it goes through the palette as the picture's first row starts). Everything
  else of the list does: its triangles, lines, images and meshes, a game's shader and `nshvc_pixel()` (in the list's
  pixels), the fill rule, the draw state, and its samples (`nshvc_draw_samples`, as many as the GPU has up to that).
- Its depth is its own, over `z`'s whole range in the list's order, cleared each time: 32-bit float where the device has
  it (as `nshvc_draw_depth_own`, which it does not need), else the device's depth (a Vulkan device without 32-bit float
  depth), with NEAR_1 reversed into it.
- A texel's alpha is how much of it the list covers, its colour the list's there, straight (not multiplied by the alpha),
  as `nshvc_image_write` takes them; a texel the list does not cover is 0x00000000. A texel the list covers partly keeps
  its colour to the precision of the covered share (the samples are averaged in 8 bits, then divided by the alpha): exact
  where it is covered wholly, within about 1 in 255 at half.
- Lists drawn after it in this picture read the result as they read the image (`nshvc_draw_image`, a material's image,
  with or without a game's shader), and so do a layer's image and an overlay. Every list drawn into an image is drawn
  before the picture, in the order the calls were made, so a list into an image a later call reads is drawn first. A list
  may read the image it is drawn into: it reads what the image held before.
- It is the list as it stands when `draw` returns: a list drawn into two images in a picture draws the same into both,
  and may be a layer's list as well. A list that has never been cleared has no size: the image is left as it was, and the
  engine says so.
- It is called from `draw`, each picture the image is to be drawn again; an image keeps what was last drawn into it, or
  written, until either happens again. A write (`nshvc_image_write`) in the same picture is replaced by the drawing.
- It is the GPU's own drawing, a pass at the image's size (multisampled at the list's samples, resolved), and a pass
  copying it into the image: nothing waits, nothing is read back, and it runs whether or not the window is shown. A
  picture draws lists into images of up to 8 different sizes and sample counts (any number of images and calls of
  those); the rest are left as they were and the engine says so once.

**Instanced meshes** (6.2) draw one model many times with its projection done on the GPU, for a game that draws the same few
meshes (flat-shaded triangles, a colour a face, or textured) a thousand times a picture:

```c
typedef struct nshvc_mesh { uint32_t id; } nshvc_mesh;
typedef struct nshvc_mesh_vertex { float x, y, z; float u, v; uint32_t colour; } nshvc_mesh_vertex;   /* model space; 0xAARRGGBB */
nshvc_mesh nshvc_mesh_create(uint32_t max_vertices);                                 /* up to 262,144 */
void nshvc_mesh_write(nshvc_mesh m, const nshvc_mesh_vertex *v, uint32_t count);    /* triangles; kept until written again */
typedef struct nshvc_view {
    float eye[3];                   /* the eye's place in the world */
    float rot[9];                   /* world to view, row major: view = rot * (world - eye) */
    float f, cx, cy;                /* screen x = cx + f * X / Z, y = cy + f * Y / Z, in the list's pixels */
    float near;                     /* nothing nearer than this Z is drawn (above 0) */
    float depth_a, depth_b, depth_max;   /* the list's depth z = depth_a - depth_b / Z, kept from 0 to depth_max */
} nshvc_view;
typedef struct nshvc_instance { float x, y, z, size; } nshvc_instance;               /* world place, uniform scale */
void nshvc_draw_mesh(nshvc_draw_list d, nshvc_mesh m, const nshvc_view *view, const nshvc_instance *instances,
                     uint32_t count, const nshvc_material *mat);
```

- A mesh is kept on the GPU between pictures: one not written in a picture costs nothing to upload, and a write sends that
  mesh's written vertices only (24 bytes a vertex: a mesh of 1,000 triangles written every picture is 72 KB). Each
  `nshvc_draw_mesh` sends only its instances (16 bytes each) and the view (80), in the frame's words, and is one instanced
  draw: the mesh's vertices once for each instance, with no work for the CPU per vertex or per instance but that copy.
- For each vertex of each instance, in the vertex stage: world = instance place + size * model, then view = `rot` * (world -
  `eye`), then the screen position and depth of the view, with `w` = Z for the material's texture coordinates, as for
  `nshvc_draw_tris`. Depth is the list's: a triangle of `nshvc_draw_tris` whose vertices carry `z = depth_a - depth_b / Z` and
  `w = Z`, and a mesh at the same screen point and Z, have the same depth to within float rounding, so each hides the
  other correctly, and of equal depths the later is drawn (within a call, the later instance and the later triangle).
- It is cut on the GPU, by clip distances, so a triangle across a limit is cut and not dropped or wrapped: at Z = `near`,
  and where the list's z would be below 0 or above `depth_max` (what would lie outside is not drawn, not drawn at the
  limit). The list's own rectangle clips as it does the list's other drawing. A vulkan device without `shaderClipDistance`
  does not draw meshes (the engine says so once).
- Back faces are drawn by default, depth deciding; `nshvc_draw_state_set` culls them (below). The material is as `nshvc_draw_tris`'s: no image, the vertex colours; an image
  (full colour, or indexed through the palette) at `u`, `v` with perspective; a game's shader and its inputs. The list's
  samples, windows, colour maths and its layer's place apply as to the rest of the list. The fill rule `NSHVC_FILL_EXACT`
  moves given vertices to whole pixels, so it does not apply to projected ones: a mesh's edges are the smooth rule's.
- `nshvc_mesh_create` and `nshvc_mesh_write` are the game thread's (as the tile and map calls); `nshvc_draw_mesh` is a
  draw list's, so a job may call it for its own list.

**A list's depth state** (6.3) makes a game's own 3D depth tested properly:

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

- **State** is the list's own and applies to the triangles (`nshvc_draw_tris`) and meshes drawn after it, until set again;
  lines and images are not affected. All zero is how a list draws without it. `nshvc_draw_list_clear` sets it back to all
  zero, as it does `nshvc_draw_rule` (a list is rebuilt each picture, and a state left from the last would carry into it
  unseen), while `nshvc_draw_samples` and `nshvc_draw_depth_own`, properties of the list, are kept.
- **Cull** is by the triangle's winding as the game sees its list, x right and y down: a triangle that goes from its
  first vertex to its second to its third clockwise on the screen has the clockwise winding. For a mesh the winding is that
  of the projected triangle. It is the same on every backend and however the display is turned or mirrored.
- **Bias**, positive nearer whatever is stored, is a constant of `depth_bias` of the depth's smallest steps plus
  `depth_slope` times the triangle's greatest depth change a pixel, as a GPU's polygon offset. The step is the format's:
  dependable in a list with a depth of its own (32-bit float, the same on every backend); the picture's depth is 32-bit
  float too on Metal and Direct3D 12 and 11 and on a Vulkan device that has it (since 6.21), else 2^-24 of the range (a
  Vulkan device without it; Vulkan and Direct3D before 6.21), where the same bias is a different amount.
- **`depth_keep`** is for a see-through surface (water): it is tested against the depth and does not write it, so what is
  drawn after it behind it shows through.
- **A depth of its own** is for a list whose 3D needs the precision: it keeps the `z` it is given, unchanged, in 32-bit
  float over the whole range 0 to 1, cleared each picture. The list is drawn into a window-sized target of its own at its
  samples, then placed in its layer's place among the layers (its windows and colour maths as any list's), the way a list with
  fewer samples than the picture's is. A picture has room for 8 such targets together (the rest of the lists draw in the
  picture's passes, with the picture's depth, and the engine says so once), and each costs a target of the window's size at
  the list's samples, with its depth. A device that has no 32-bit float depth attachment (a Vulkan device may lack it; Metal
  and Direct3D 12 and 11 have it) draws the list in the picture's passes the same way, and says so once in the log.
  Since 6.21 one such list a picture costs no target of its own: a `NSHVC_DEPTH_NEAR_1` list at the picture's samples,
  shown on the main screen alone (no sub screen drawn that shows it, no hires row), on one layer and with one setting of
  that layer's (windows, colour maths) over all its rows, is drawn first in the picture's own pass, where the picture's
  depth is 32-bit float. Its `z` is kept as it is there too, scaled by a power of two, which changes no depth's bits but
  the exponent, so its order, equal depths and bias steps are those of a target of its own; the samples it covers then
  take its layer's priority, as a placed list's do. Its colour maths are done on each sample rather than on the pixel
  mixed from them, so the pixels its edges cross can differ from a placed list's by a few levels.
- **The depth order** says which end of `z` is nearer, kept until changed. `NSHVC_DEPTH_NEAR_0` (the default): 0 nearest,
  cleared to 1, drawn where less or equal. `NSHVC_DEPTH_NEAR_1`: 1 nearest, cleared to 0, drawn where greater or equal. Of
  equal depths the later in both; a positive bias is nearer in both. `z` of `nshvc_vertex` and the view of `nshvc_draw_mesh`
  (`z = depth_a - depth_b / Z`, kept to 0 up to `depth_max` by cutting) are in the list's order. A view must have, for NEAR_0,
  `depth_b` above 0 so that z rises with Z (a = 0.998, b = 255.488: z is 0 at Z = 256), and for NEAR_1 `depth_b` at or below 0
  so that z falls (a = 0, b = -near: z = near / Z), with `depth_max` not below z at the view's `near`. A list without a depth
  of its own has the picture's shared slice, nearer less, and NEAR_1 is mapped onto it, reversing it: the same occlusion
  with the slice's precision. The order that applies is the list's when the picture is composed (the end of `draw`), to all
  of its drawing, so it may be set before or after the drawing. An image (`nshvc_draw_image`) is at the list's nearest end of
  `z` in that order, 0 in NEAR_0 and 1 in NEAR_1 (so, drawn in order, it covers what was drawn before it and is covered
  by what is drawn after it that is nearer or equal); lines and triangles have the `z` they are given, meshes their view's.
  Nothing else in a list takes a depth of the engine's choosing: overlays are drawn over the picture, outside the list, and
  the exact fill moves a vertex's x and y only.
- **Precision** is a game's choice of order. Float has most of its steps near 0. With NEAR_1 and z = near / Z in float32,
  near = 256, at Z = 17,000: z = 0.01506, in [2^-7, 2^-6), step 2^-30 = 9.3e-10, which in Z is step * Z^2 / near = 0.001 units.
  With NEAR_0 and z = 0.998 - 255.488 / Z = 0.98297, in [0.5, 1), step 2^-24 = 6e-8, in Z 6e-8 * Z^2 / b = 0.07 units (a
  mesh computes a * Z - b in float, a bit worse, about 0.14). The picture's shared slice, one sixteenth of 24 bits, is 1.2
  units. A game that draws far away uses NEAR_1 with a depth that falls with distance, and a depth of its own.
- A pipeline is made for each different cull and front a game draws with (Vulkan, Direct3D 12 and 11) and, on Direct3D 12 and 11
  alone, for each different `depth_bias` and `depth_slope` it uses, since those backends hold them in the pipeline (11 in its
  rasteriser state): a game should use a few fixed
  values, not a value that varies.

```c
nshvc_shader nshvc_shader_load(const char *name);     /* a shader in the engine's shading language, a fragment-only subset
                                                         of GLSL 4.5, compiled at build time for every backend (section 13) */
```

A material names an image, an optional shader, and its inputs. A game's shader takes the place of the fragment stage of
the engine's own draw-list program: `vec4 shade(vec2 uv)` returns the pixel's colour, its alpha how much of the pixel it
covers, and reads `nshvc_image(ivec2)` (the material's image's texel, an indexed one's through the palette, or the
vertices' colour without an image), `nshvc_input(int)` and (6.4) `vec2 nshvc_pixel()`. The core picture needs no shader from the game, and nothing in the core needs compute
(principle 11).

A game's shaders are compiled as the game is built (`tools/nshvc-shaders`, which `nshvc_game` runs): SPIR-V for Vulkan,
DXIL for Direct3D 12, (6.19) HLSL for shader model 5.0 for Direct3D 11 (`NAME.hlsl50`), and (6.17) a Metal library for Metal, for the SDK the game is built for (macOS, iOS or the iOS
simulator) and its deployment target. `nshvc_shader_load` reads the compiled shader, and the renderer makes it as it is:
nothing of a shader is compiled while the game runs, so no picture waits for that. Building for Metal needs Xcode's
Metal toolchain (`xcodebuild -downloadComponent MetalToolchain` where Xcode has not installed it); the build stops if the
shader cannot be compiled. A package made before 6.17 holds only the Metal source: the renderer then compiles it in the
picture after the load, as before, and says so once. What remains for the first picture that draws with a shader, on
every backend, is the GPU pipeline the renderer makes for each way it is drawn (the target's kind, samples and blend):
the driver turns the compiled shader into the GPU's own code then, which the system keeps between runs. Direct3D 11 is
the exception: no tool off Windows makes its DXBC, so its renderer compiles the HLSL itself (Windows' `d3dcompiler_47.dll`),
the engine's own programs as it opens and a game's shader as it is loaded, and keeps what it compiles in
`%LOCALAPPDATA%\nativeshvc\d3d11` by its source's hash: the first run on a computer waits for that (on the test machine
2.9 seconds for the engine's programs, compiled on 8 threads, and 3.9 on one core; most of it Mode 7's), and a later one
compiles nothing (it opens in 0.3).

`nshvc_pixel()` is the place of the pixel being shaded in the draw list's own pixels, the frame the vertices' `x` and `y` are
given in: x to the right, y down, the centre of the list's first pixel at (0.5, 0.5). It is the pixel's centre, not a sample's:
the engine carries the place to the fragment stage as the position in the picture's pixels, interpolated without perspective
(affine in the screen, so exact at the pixel's centre, which is where a shader that runs once a pixel reads it, and
extrapolated, not moved, where the primitive does not cover the centre), and `nshvc_pixel()` divides it by the picture's pixels
a list pixel. So it does not depend on the window's size or shape (a letterbox or a fill), the display's turn or mirror,
the picture's or the list's samples (a list with fewer samples is drawn into a target of its own, the same value), a depth of the
list's own, or the picture read back. It is available to a shader that is the material of `nshvc_draw_tris`, `nshvc_draw_lines`,
`nshvc_draw_image` and `nshvc_draw_mesh` (for a mesh the position is the projection's screen position, interpolated without
perspective, cut correctly at the near plane: the clipper weighs each end by its `w`). A shader that does not call it pays nothing.

## 5. Display and the window

```c
nshvc_display nshvc_display_info(void);   /* window pixels, scale, safe area, refresh rate, keyboard present, full screen */
void nshvc_full_screen(int on);            /* (6.5) the window full screen, or a window */
void nshvc_overlay_set(uint32_t id, nshvc_image i, const float corners[6], float alpha);   /* the game's UI over the picture */
void nshvc_text_input(int on);             /* the system's on-screen keyboard where there is no keyboard */
uint32_t nshvc_text_read(char *buffer, uint32_t max);   /* what has been typed since the last read */
uint32_t nshvc_text_typed(char *buffer, uint32_t max);  /* (6.29) typed on the on-screen keyboard, as it was typed */
void nshvc_pause(int on);                  /* the engine stops calling update; draw goes on */
void nshvc_background_hold(int on);        /* (6.33) in the background on Android nothing goes on */
void nshvc_knock(float strength);          /* (6.35) a short knock of the phone in the player's hand, 0 to 1 */
```

Drawing at any window size and shape, fullscreen and the window itself are the engine's: the picture is drawn at the
window's own pixels, never at the console's size and scaled. A game never sees which platform it is on.

Full screen (6.5) fills the display the window is on; the player switches it as each system has it (macOS's View menu
and Control-Command-F, F11 and Alt+Enter on Windows and Linux, which the game never sees as keys), and so may the game,
for an options menu, with `nshvc_full_screen(1)` or `(0)`. `nshvc_display_info`'s `full_screen` says which the window is
in, or is going to: a switch, the game's or the player's, reads at once, though the system may take a moment to finish
it (macOS animates it). `full_screen_switch` is 1 where the window can be switched: macOS, Windows and Linux with a
window open. On iOS and Android the system sizes the app's window, `full_screen` reads 1 and `nshvc_full_screen` does
nothing; headless, both read 0. On Linux full screen is asked of the window manager (`_NET_WM_STATE_FULLSCREEN`), as
every desktop and SteamOS's Gaming Mode (gamescope) take it; there the manager sizes the window to the display. A switch
the manager refuses still reads as asked. In Gaming Mode, leaving full screen keeps
the window at the display's size: gamescope shrinks only a window of a fixed size, so the two look alike there.

Android lets an app run on while the device sleeps or another app is in front. After `nshvc_background_hold(1)` (6.33) the
engine then calls neither `update` nor `draw`, and the device asks for no sound, so the music code stands still too.
The first `update` after has `returned` set in its `nshvc_input`, and runs before the sound goes on: a game opens its pause
menu there. It is off until turned on, and a game turns it off while it plays with other machines. iOS stops an app in
the background by itself, without `returned`; on the desktop a game runs on.

**A knock** (6.35). `nshvc_knock` has the phone knock once, for a moment, as the system's own controls do: on iOS a heavy
impact of that strength (`UIImpactFeedbackGenerator`; an iPad has none), on Android the view's haptic feedback, harder
from 0.5 on. Whether it is felt is the phone's setting, and no permission is needed. It does nothing on the desktop,
headless, or in a step ahead.

**Scale** (6.9). `nshvc_display.scale` is the window's pixels per system point (logical unit) on the display the window is on
now: 2 on a Retina Mac, 1.5 on Windows at 150%, 1 where the system has no such idea. `nshvc_display_info` reads it as it is
at the call, so it changes when the window moves to a display of another scale or the player changes the setting. Nothing
else changes meaning: `width` and `height` stay the window's pixels, the picture is still drawn at them, and the safe area
stays in them. A game uses it to size what the player reads or touches (text, buttons, a cursor) as the system sizes its
own. Where it comes from, each from the system's own value: macOS the window's `backingScaleFactor`; iOS the view's
`contentScaleFactor`; Windows the window's DPI over 96 (`GetDpiForWindow`; the process is per-monitor DPI aware, version 2);
Linux (X11) `Xft.dpi` over 96 from the root window's `RESOURCE_MANAGER`, 1 where the session sets none (the screen's
physical size is not used: servers report it falsely and it gives fractions the desktops do not use); Android
`DisplayMetrics.density` (the configuration's density over 160); headless 1.

**Turned devices and the safe area** (6.30). On a phone or tablet the window turns with the device, at any time, and `width`,
`height` and the `safe_` edges are those of the shape it has at the call: a game reads them each update and lays itself out
by them. Which ways it may turn is the package's: on iOS `UISupportedInterfaceOrientations` in the app's Info.plist (and
`~ipad`); an app that lists none, as those `nshvc_game()` makes, stays on its side. On Android `android:screenOrientation` in the manifest, every way the system allows
where it is not set; the activity's `configChanges` must have `orientation|screenSize`, or it starts again at each turn. The safe
area is what a notch or camera, rounded corners or the system's bars cover: on iOS the view's `safeAreaInsets`; on Android
the display's cutout and the bars that are shown, whichever reaches farther at an edge, without the on-screen keyboard (0 before
6.30); 0 elsewhere. Fingers that the system takes away as the device turns are lifted.

The window is shown once the game's `init` returns, as `init` left it, and nothing is drawn before. A game that keeps
the player's choice in its save reads it in `init` and calls `nshvc_full_screen` there (with 1 on a first launch, to
open full screen by default): on Windows and Linux the window then opens full screen, with no window seen first; on
macOS it is shown and then moves to full screen, as macOS's own full screen does for every app.

## 6. Sound

### 6.1 Samples and settings (game thread)

```c
nshvc_sample nshvc_sample_load(const void *data, uint32_t size, nshvc_sample_format f, uint32_t loop_start);
                                        /* f: the SNES's BRR, or 16-bit PCM */
typedef struct nshvc_sound_limits { uint16_t voices; uint32_t sample_bytes; } nshvc_sound_limits;  /* 8 and 64 KB the SNES's; 0 none */
void nshvc_sound_limits_set(const nshvc_sound_limits *l);
```

### 6.2 The music code

```c
typedef struct nshvc_music {
    uint32_t hz;                /* how often tick() runs on the audio thread */
    void (*tick)(void);         /* the game's music code */
    uint32_t queue_bytes;       /* room for messages from the game */
    void (*mix)(float *lr, uint32_t frames);    /* (6.24) the game's own sound: plain PCM; NULL for none */
    void (*mix_fine)(float *lr, uint32_t frames);   /* (6.36) the same at NSHVC_SOUND_FINE_HZ */
} nshvc_music;
#define NSHVC_SOUND_HZ 32040    /* (6.24) the console's rate, and mix()'s */
#define NSHVC_SOUND_FINE 3      /* (6.36) the frames heard in each of those */
#define NSHVC_SOUND_FINE_HZ (NSHVC_SOUND_HZ * NSHVC_SOUND_FINE)
const float *nshvc_sound_curve(float rate, float between);  /* (6.36) audio thread: a sample read between two values */
const float *nshvc_sound_curve_flat(float between);
void nshvc_music_send(const void *message, uint32_t size);   /* game thread to music code; one way */
```

`mix` (6.24) is a game's own sound, made by the game as plain PCM. The engine calls it on the audio thread with a
buffer of `frames` stereo frames (left, right, left...) set to 0, at most 128 at a time, at `NSHVC_SOUND_HZ`, for the
game to add its sound to, in -1 to 1. It is mixed with the voices' output after their main and echo volumes, clipped,
resampled to the device and written by a headless `--sound` with the rest; `nshvc_sound_mute` silences it too. It runs
under the audio thread's rules below, after the `tick` calls due in the same frames. A game with `mix` that makes all of its
sound this way calls none of the voice calls, and the engine then runs no voices at all: they start the first time a
voice is keyed on or the echo is given a volume.

`mix_fine` (6.36) is `mix` at 96,120 Hz, for a game whose sound has more to it than 32,040 Hz can hold. `frames` is always a
multiple of `NSHVC_SOUND_FINE`, at most 384, so a game can go on keeping its time in frames of `NSHVC_SOUND_HZ` and make
three frames of sound in each. A game may have either, both or neither. A headless `--sound` has it brought down to 32,040 Hz,
under a millisecond late.

A game with voices of its own reads its samples there by `nshvc_sound_curve`, as the engine does: it gives the weights of
`NSHVC_SOUND_CURVE` (32) values round the place, the first that of the value `NSHVC_SOUND_CURVE_BEFORE` (15) before it.
`rate` is how many values the voice goes on in a frame of `NSHVC_SOUND_HZ`, `between` (0 to 1) how far the place is from its
value to the next. The curve is the console's Gaussian one, ended where the sample's own sound ends (or at 16 kHz, where that
is higher). `nshvc_sound_curve_flat` takes nothing off, for a recording or noise.

### 6.3 Voices (audio thread)

```c
void nshvc_voice_key_on(uint32_t v, nshvc_sample s);
void nshvc_voice_key_off(uint32_t v);
void nshvc_voice_sample(uint32_t v, nshvc_sample s);         /* (6.6) the voice's sample from now on: a playing voice goes into it at its next end */
void nshvc_voice_pitch(uint32_t v, uint16_t pitch);          /* 0x1000 the sample's own rate, as the SNES's */
void nshvc_voice_volume(uint32_t v, int8_t left, int8_t right);
void nshvc_voice_adsr(uint32_t v, uint8_t attack, uint8_t decay, uint8_t sustain_level, uint8_t sustain_rate);
void nshvc_voice_gain(uint32_t v, nshvc_gain_mode mode, uint8_t value);   /* direct, linear or bent rise, linear or exponential fall */
void nshvc_voice_options(uint32_t v, uint8_t noise, uint8_t echo, uint8_t pitch_mod);
nshvc_voice_state nshvc_voice_read(uint32_t v);               /* envelope level, last output, ended: what drivers read */
```

There are 1,024 voices (6.32; 64 before), mixed in order from 0.

`nshvc_voice_sample` (6.6) is the SNES's source number: the sample a voice takes from now on. Key-on starts it (as
`nshvc_voice_key_on` with that sample), and a voice already playing goes on into it when it next ends the sample it
plays: at the end of the block with the end flag it continues at the new sample's loop point, its filter history kept,
as the console's DSP does when a driver changes a voice's source before its next key-on. Nothing else about the voice
changes. `nshvc_voice_key_on` sets the voice's sample too.

### 6.4 The whole mix (audio thread)

```c
void nshvc_sound_volume(int8_t left, int8_t right);
void nshvc_sound_noise_rate(uint8_t rate);
void nshvc_echo_writes(int on);                 /* whether the echo is written back to its buffer; on until turned off */
void nshvc_echo(uint8_t delay_16ms, int8_t feedback, int8_t left, int8_t right, const int8_t fir[8]);
void nshvc_sound_mute(int on);
uint32_t nshvc_music_receive(void *buffer, uint32_t max);    /* the next message from the game, or 0 */
```

- Mixed by the SNES's rules: BRR decoding, Gaussian interpolation, envelopes, noise, pitch modulation, echo and its filter.
  All of it goes by the console's 32,040 samples a second: envelopes, pitches, key-ons, the echo's length.
- (6.36) What is heard is made at 96,120 Hz, three frames for each of those. A voice's place in its sample is known between
  two of the console's samples as well, and it is read there: a note played faster than its sample was made keeps what it has
  above 16 kHz, which the console lost or folded back down as false tones. Up to there the tone is the console's. The console's
  own mix, in its whole numbers, still runs beside it: `nshvc_voice_read` and pitch modulation go by it, and a headless
  `--sound` writes it, byte for byte as before. `--sound-heard FILE` writes what a player hears, at 48,000 Hz.
- **Audio thread rules:** music code must never wait, lock, allocate, do file work or block. The engine reports any call
  that would, naming it.

## 7. Input

```c
typedef struct nshvc_input {
    uint32_t keys[8], keys_pressed[8], keys_released[8];   /* every key, one bit each, by nshvc_key */
    struct { float x, y, dx, dy, wheel_x, wheel_y; uint8_t buttons, inside; } pointer;   /* window pixels; wheel in lines */
    struct { int32_t id; float x, y; } touch[10];          /* every finger, in window pixels */
    uint8_t touches;
    struct { uint8_t on, style; uint16_t buttons; float lx, ly, rx, ry, lt, rt; uint32_t seq; uint64_t id; uint16_t pressed, released; } controller[8];   /* seq, id: 6.11; pressed, released: 6.27 */
} nshvc_input;

const char *nshvc_key_name(nshvc_key key);                        /* "Z", "Return", "F1"... */
const char *nshvc_controller_name(uint32_t c);                    /* the controller's product name */
const char *nshvc_controller_label(uint32_t c, uint32_t ctl);     /* an NSHVC_CTL_* bit as that controller shows it */
int nshvc_window_to_picture(float x, float y, int32_t *picture_x, int32_t *picture_y);   /* 0 outside the picture */
```

- The engine reports each device as the device has it, and maps nothing to a game's controls. There are no SNES
  buttons, bindings or on-screen controls in the engine: the game decides what every key, button, stick, pointer and
  finger does, as a Unity or Godot game does.
- Every key is reported by its `nshvc_key` (a Windows virtual key code on every host): held, gone down and gone up since
  the last update (`NSHVC_KEY_HELD`, `_PRESSED`, `_RELEASED`). The pointer is in window pixels, with how far the mouse
  moved since the last update, its buttons and its wheel. Every finger on a touch screen has an id that lasts while it is
  down; one that landed and was lifted between two updates is in one update all the same (6.28.1; it was lost before). Each controller gives its buttons (`NSHVC_CTL_*`, by their place, south being the bottom face button on every
  family), both sticks and both triggers.
- **A controller's short taps** (6.27). `pressed` and `released` are the buttons gone down and gone up since the last
  update, as a key's are: a tap that began and ended between two updates is in both and not in `buttons`, and one let go
  and pressed again is in all three. The engine looks at the connected controllers between updates too, about every 3 to
  4 ms, on the thread that takes the window's events, so a tap is missed only when it is shorter than that. What a
  controller holds as it connects is held and not pressed. The sticks have no presses.
- **Which controller is which** (6.11). A controller keeps its index (0-7) while it stays connected: another one
  coming or going does not renumber it, and a freed index goes to the next controller that connects. `id` names the
  device itself (from its vendor, product and serial or port, so the same pad has the same `id` on a later run and
  on another index; 0 on a host that cannot tell devices apart: XInput pads on Windows and the Apple hosts' pads). `seq`
  counts up each time the device at an index changes or connects, so a game that gave a controller to a player can see
  that the index now holds another device: it compares `id` (when not 0) and `seq` with what it saw.
- Which controllers each host sees. macOS and iOS: every controller GameController lists with a full gamepad. Android:
  every device with gamepad or joystick sources, one index each. Windows: XInput pads (indices 0-3, by the system's
  slot) and at indices 4-7 the DualShock 4 and the DualSense, read from the device itself (6.36.1), and, through
  Windows.Gaming.Input, other pads that SDL_GameControllerDB lists (Switch Pro, 8BitDo in D or S mode and other HID
  pads). Which controllers were found there, and which left out and why, is in `log.txt` in the save folder. Linux: evdev nodes with a known gamepad
  driver (xpad, playstation, sony, nintendo) and others SDL_GameControllerDB lists. A pad no table lists, or one
  that no host API shows, gives nothing: the engine never guesses a layout.
- `nshvc_key_name` and `nshvc_controller_label` name a key or button as the player sees it (a controller's in its
  family's terms: A, Cross...), so a game's prompts and its "press the button you want" match the device in hand. A
  game that offers rebinding keeps the bindings in its own save.
- On a touch screen the game draws its own controls, with `nshvc_overlay_set`, and reads the fingers itself.
  `nshvc_window_to_picture` gives the picture's pixel under a window pixel, for a light gun's aim or a tap on the
  picture.
- While `nshvc_text_input(1)` is on, a touch screen with no keyboard shows the system's keyboard, and what is typed
  reads with `nshvc_text_read`. The keys are still reported; the game decides what they do meanwhile.
- `nshvc_text_read` gives keys: `A` to `Z` whatever their case, digits, space, Backspace (8) and Return (13), from any
  keyboard. `nshvc_text_typed` (6.29) gives what was typed on the on-screen keyboard as it was typed: small and capital
  letters, digits, signs and space (` ` to `~`), 8 and 13; other characters are left out. A keyboard of the player's own
  gives nothing there: a game reads that one's keys, with Shift held or not. Each of the two keeps up to 64 characters
  until it is read, whether the other is read or not, so a game that uses one need not read the other.
- `update` receives the input sampled for that update, so a recorded run replays exactly. A headless `--input FILE`
  gives the devices by update number: each line is the update, then what is held from it on, until the next line.
  `key=VK` (hex), `controller=N,BUTTONS` (hex), `stick=N,LX,LY,RX,RY`, `trigger=N,LT,RT`, `pointer=X,Y[,BUTTONS]` and
  `touch=ID,X,Y`; `returned` (6.33) sets that in the line's own update alone; `#` begins a comment. A key held on one line and not the next reads as gone up.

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

What a game saves and packages, and where its data comes from, is the game's.

**Where saves live** (6.12). By default in the system's save folder for the game's `id` (Application Support on macOS
and iOS, AppData on Windows, `$XDG_DATA_HOME` or `~/.local/share` on Linux, the app's internal storage on Android). A
game that sets `save_in_game_folder` to 1 in `nshvc_game` asks for its saves in its own folder, so that a built game
copied to another machine or drive carries its records and settings. `nshvc_save_in_game_folder()` says which
folder is in use, for a game that wants to tell the player. Zero, the default, is the behaviour before 6.12; the name of a save,
its file and `nshvc_save_read`, `_write` and `_delete` are the same either way.

| Host | With `save_in_game_folder` | Without |
|---|---|---|
| Windows | `save` beside the program | `%APPDATA%\<id>` |
| Linux | `save` beside the program (the folder `/proc/self/exe` is in) | `$XDG_DATA_HOME/<id>` or `~/.local/share/<id>` |
| macOS | `<id>-save` beside the `.app` (a bare executable: `save` beside it) | `~/Library/Application Support/<id>` |
| iOS, Android | no choice: the app's container is the only place the system lets an app write, and it goes with the app's own data, so the flag is ignored and `nshvc_save_in_game_folder()` is 0 | the container |
| headless (host/null) | ignored: `build/<id>/save`, so tests do not change | the same |

- **macOS: beside the `.app`, not inside it.** Writing into the bundle changes a sealed, signed bundle: the signature
  then fails to verify, and updates and notarised copies are replaced or flagged. Beside it, the signature is untouched
  and the folder travels with the app when the two are copied together. Where that place cannot be written, which
  includes a disk image, a quarantined app that Gatekeeper runs from a read-only translocated copy (until the player
  moves it), a sandboxed app and `/Applications` for a player who is not an administrator, the fallback below applies.
- **The fallback.** The host makes the folder and writes and removes a test file in it. If that fails (a read-only disk,
  Program Files, a package-owned folder, an AppImage), the saves go to the system's folder, as without the flag, and the
  host writes one line to the log saying so (stderr; `log.txt` in the save folder on Windows). Saves are never dropped
  and the game keeps working; `nshvc_save_in_game_folder()` reads 0. A game moved between a place that can be written
  and one that cannot shows the records of whichever folder it can use, each kept as it was left.
- **Carrying over.** The first time the game's folder is used, the files in the system's folder are copied into it (flat
  files only; never over a file already there; never a name beginning with a dot, `log.txt` or a half-written `.new`),
  and the file `.carried-over` is left to say it is done, so it happens once. The originals are never deleted or
  changed. If a copy fails the marker is not written and the next start tries again.
- **`PORT_SAVEDIR`**, where a host has it, names the save folder outright and wins over all of this: nothing is chosen,
  carried or reported.
- **A packager** keeps the game's folder when it replaces a build: Windows and Linux `save` beside the program, macOS
  `<id>-save` beside the `.app`. A rebuild or update that clears the output folder deletes the player's records. It
  ships a game without that folder (it is made on the first start) and never ships one holding a developer's saves.

### 8.1 The local network (6.31)

```c
#define NSHVC_NET_PACKET 1200   /* the most bytes of one */
typedef struct nshvc_net_address { uint32_t ip; uint16_t port; } nshvc_net_address;
int      nshvc_net_open(uint16_t port);         /* the game's one socket; port 0: any free one. 0 when the port is taken */
void     nshvc_net_close(void);
int      nshvc_net_send(nshvc_net_address to, const void *data, uint32_t size);    /* 1 when it left */
uint32_t nshvc_net_receive(nshvc_net_address *from, void *data, uint32_t max);     /* the next packet's size; 0: none has come */
int      nshvc_net_network(uint32_t i, uint32_t *ip, uint32_t *mask);  /* this machine's address on network i; 0: there are no more */
```

Packets between copies of a game on one network, over UDP and IPv4: no more than that. A packet may be lost, come twice or come after a later
one; what the game makes of them, and whom it believes, is its own. Addresses are numbers, 192.168.0.1 being `0xC0A80001`; `0xFFFFFFFF`, or a
network's address with all the bits outside `mask` set, is everybody on it. Nothing waits: `_send` hands the packet on, `_receive` gives what has
come. `max` is at least `NSHVC_NET_PACKET`. All of it is for the game thread, and does nothing in a step ahead (section 1.1), which is taken
back as a packet cannot be. A game that opens no socket asks nothing of the system or the player.

- **Phones.** iOS lets no app send to everybody without an entitlement from Apple, and neither system passes such packets on to a phone at all
  times. A game that looks for others therefore also asks each address of its network by itself: `nshvc_net_network` gives what it needs.
- **Leave.** iOS and macOS ask the player once whether the game may use the local network, with the words given as `NETWORK` to `nshvc_game()`;
  Android needs the `INTERNET` permission, which `NETWORK` adds. A game packaged by other means writes `NSLocalNetworkUsageDescription` and the
  permission itself. Windows asks through its firewall when others first call on the game.
- **Tests.** `--net-lag MS[,JITTER[,LOSS]]` holds back what arrives and loses some of it; `--real-time` runs a headless game at its own rate, so
  that two can play with each other. `tests/scenes/net.c` checks the packets.

## 9. Profiling

```c
void nshvc_profile_begin(const char *zone);
void nshvc_profile_end(void);
nshvc_profile nshvc_profile_frame(void);   /* each thread's time in the last frame, the engine's and the game's */
```

## 10. Testing and headless runs

The same game runs headless with no window or audio device: `--headless --updates N --input FILE --shots DIR --sound
FILE`. The devices are replayed by update number (section 7), so a run repeats exactly. `nshvc_picture_read()` returns the last finished picture as the
renderer drew it, at the window's size with its overlays (headless, at the screen's size, a pixel for a pixel), read
back from the GPU, for checks and screenshots, or for a game's own use (from `update`, `draw` or shutdown; it waits for
a picture being drawn to finish, a picture sent and not yet drawn waits for it, the run ending or not, and it costs a
readback, so a game calls it when it needs one). `--shots` writes the same. A headless picture is drawn only when it is read; the environment variable `RR_DRAW=1` makes a run with no window draw every picture, into a texture nothing reads, to time the drawing without a display (`RR_SIZE=WxH` sets the size). A window's pictures wait to be shown one at a time
behind the one on screen (Metal on macOS two drawables, Vulkan the surface's fewest images, at least two, Direct3D 12 and 11 a
frame latency of 1 through the swap chain's waitable object), so a picture is on screen about two refreshes after it is drawn. Metal
on iOS keeps three drawables, CAMetalLayer's own: a picture there is on screen two refreshes after it is handed on, so
with two the pictures came half as often as the display refreshed. An iPhone's app may refresh above 60 Hz
(`CADisableMinimumFrameDurationOnPhone` in its Info.plist, which `nshvc_game` writes). While the
display shows none of them (a covered window: Metal's presented time 0 three times running, Direct3D 12's
and 11's `DXGI_STATUS_OCCLUDED`) the engine draws once an update at most, as for a minimised window. `NSHVC_DEV_PRESENT_LOG=FILE`
(Metal, Direct3D 12 and 11) writes a line a picture shown: the update it was drawn after, its between, the time it was handed
on and the time it was on screen, in nanoseconds; `NSHVC_DEV_FRAME_LATENCY=N` (Direct3D 12 and 11) queues N in place of 1, to
compare.

## 11. Stability rules

- `NSHVC_VERSION_MAJOR`, `_MINOR` and `_PATCH` say which version a build is. This version is 6.41.1: 6.41.1 has Cathode blend a dither all the way, to the edges of its patches and in thin slivers, which kept their checkerboard; 6.41.0 has picture shaders, any number of them, picked with `nshvc_picture_shader_set` and named by `nshvc_picture_shader_name`; the television is the first and is called Cathode (`NSHVC_SHADER_CATHODE`), its picture is the same, and `nshvc_display_filter` still works; 6.40.3 has the Vulkan renderer make no depth for a target that never uses one, which lost the GPU on NVIDIA cards with the display filter on; 6.40.2 has the Vulkan renderer order its passes as Vulkan allows, which it did not; 6.40.1 keeps the holes in small writing whose strokes are on every other dot, under the display filter, which took them for a dither; 6.40.0 has the display filter run the dots of a line together as a beam does, lets what is bright bloom onto the phosphors round it, and has its picture swell for a moment when it is suddenly brighter; 6.39.1 keeps the gaps between the display filter's scanlines, and those between its phosphors, in white and in full colours, which filled them; nothing of the API changes. 6.39.0 has `nshvc_shades_smooth`, which draws shading given in steps smooth without the display filter too, at the window's own pixels. 6.38.3 focuses the display filter's beam better and has less light spread in its glass, so that writing is sharper on a blacker ground, and draws shading that a game gives in steps smooth from line to line under the filter; nothing of the API changes. 6.38.2 keeps the gaps dark in letters drawn with a shadow, which the display filter lit as if they were a dither's, and makes the glow in its glass that reaches furthest fainter; nothing of the API changes. 6.38.1 has the display filter draw tiles and sprites that scroll between dots steadily, each as bright and as sharp wherever it lies, work the beam out once for each line instead of for each window pixel, which takes less of the graphics processor, and give light trapped in its glass the wider, fainter reach it has in a real one; nothing of the API changes. 6.38 adds `nshvc_fixed_fade` and `NSHVC_FADE` (section 3.7), the fixed colour as a smooth fade down the picture, and `draw_list_place` in `nshvc_layer` with `NSHVC_LINE_DRAW_LIST` (section 3.3), a layer whose lines have its tiles or its draw list; a game that does not use them is drawn as before. 6.37.3 has the display filter's beam draw a scene of whole dots from the dots themselves, evens out a layer drawn on every other dot over what lies behind it, and makes its bloom stronger; nothing of the API changes. 6.37.2 does what 6.37.1 did for the letters of tiles made with `texels_per_pixel` above 1 too, 6.37.1 keeps the display filter from running together the strokes of writing at two columns to a dot, and 6.37 adds `nshvc_display_filter` (section 3.1), which shows the picture on a simulated consumer television, off until a game turns it on, and draws interlaced screens and OBJ interlace progressive, every row in every picture, where each picture drew one field; a game that uses neither is as before. 6.36.1 opens Direct3D 11 on Windows where Direct3D 12 opens but its driver does not run shader model 6.0, which left the window black, and reads the DualShock 4 and the DualSense there from the device itself (section 7); nothing of the API changes. 6.36 makes the sound at 96,120 Hz where it was 32,040 (section 6.4), for every game, and adds `mix_fine` and `nshvc_sound_curve` for a game's own voices (section 6.2) and `--sound-heard`; `mix` and `--sound` are as before. 6.35.1 has Vulkan do the writes to one place of a tile set, map or image in the order the game made them, where a GPU could show the earlier of two made between two pictures; nothing in the API changes. 6.35 adds `nshvc_knock` (section 5), a knock of the phone in the player's hand; a game that does not call it is as before. 6.34 shows one update a picture on a display that refreshes at the game's own rate, and keeps one more picture ready while pictures come late (section 1; macOS); nothing in the API changes. 6.33.1 draws a picture whose layers and sprites all lie on whole dots at its own size and enlarges it once, for a tenth of the GPU's time in a large window; nothing in the API changes. 6.33 adds `nshvc_background_hold` and `returned` in `nshvc_input` (section 5), with which a game stands still in the background on Android; a game that does not call it runs on there as before. 6.32 has 1,024 voices where it had 64 (section 6.3; those past the highest ever keyed on cost nothing), and keeps the sound going where the device fails it: a device that is unplugged, changed or interrupted is opened again on Windows, Linux, Android and iOS, the music going on at its own rate meanwhile, an underrun on Linux skips nothing, Android's buffer grows when it ran dry, and the sound's thread runs before the game's on Windows and, where the system allows it, on Linux; nothing of the API changes. 6.31 adds the local network (section 8.1): `nshvc_net_open`, `_close`, `_send`, `_receive` and `_network`, `NETWORK` in `nshvc_game()` of the CMake build, and `--real-time` and `--net-lag` for tests; a game that does not call them opens no socket. 6.30 lets an iPhone or iPad app turn to every way its Info.plist lists, upright too, where it was on its side only, and gives the safe area on Android (section 5); nothing of the API changes. 6.29 adds `nshvc_text_typed` (section 7), what is typed on the on-screen keyboard as it was typed; `nshvc_text_read` and the keys are as before. 6.28.2 draws Mode 7 for a quarter of the GPU's time on a phone, the same picture (section 3.4). 6.28.1 fixes a finger's shortest taps, which were lost when they began and ended between two updates (section 7). 6.28 adds run-ahead (section 1.1): `run_ahead` and `ahead` in `nshvc_game`, the `nshvc_ahead_*` calls, `ahead_ms` in `nshvc_profile`, and `--ahead`, `--state` and `--ahead-check`; a game that does not set `run_ahead` runs as before. 6.27 adds `pressed` and `released` to `nshvc_input.controller[]` (section 7): the buttons gone down and gone up since the last update, however short the tap. 6.26 adds `whole_map` to `nshvc_mode7` (section 3.4): Mode 7's plane is the whole map, of any size, where it was the first 128 x 128 tiles; 0 the plane as before. 6.25 adds `nshvc_picture_lists` and `NSHVC_PICTURE_LISTS` (section 3.8): a picture of a game's own draw lists alone, each drawn over the one before, with nothing of the console's picture model; a picture that does not call it is drawn as before. 6.24 adds `mix` to `nshvc_music` and `NSHVC_SOUND_HZ` (section 6.2): a game's own sound as plain PCM, mixed with the voices' output, the voices not run until one is keyed on or the echo is heard. 6.23 keeps two pictures in flight: the render thread asks for the next picture as it takes one, so the game's update and draw of picture N+1 run while N is recorded and on the GPU, and each renderer keeps two frames' buffers (and on Metal writes a texture with a blit from the frame's own upload buffer, in order on the GPU) where it kept one, Direct3D 12 waiting for the frame two before rather than the last; `nshvc_picture_read` waits for every picture sent to be drawn, and headless runs give the same pictures as before; nothing of the API changes. 6.22 makes the fragment stages cheaper with the same pictures: a game's shader (section 4) works out the pixel's palette version once, where its image is indexed, not in each `nshvc_image` call (a shader that reads a header of words texel by texel made a copy of that lookup for each read), the engine's draw-list program does the same once a pixel rather than once a texel, and the colour maths takes a short path where no hires row, no dimming and no other screen's pixel is involved; nothing of the API changes. 6.21 draws a reversed (`NSHVC_DEPTH_NEAR_1`) list with a depth of its own in the picture's own pass where it is shown on the main screen alone at the picture's samples, not in a window-sized target of its own (section 4), and makes the picture's depth 32-bit float on Vulkan (where the device has it) and Direct3D 12 and 11 as it is on Metal; nothing of the API changes. 6.20 gives the picture 4 samples a pixel where the GPU has them, not 8 (an integrated GPU on battery spent most of a picture moving 8x samples), and does not draw a sub screen that shows only its backdrop, the fixed colour (no layer or sprites on it, not hires), taking the fixed colour unhalved as the SNES does there; nothing of the API changes. 6.19 adds a Direct3D 11 renderer on Windows, built into the same program as Direct3D 12, which opens where Direct3D 12 cannot (no Direct3D 12 on the system, or no GPU of feature level 11_0 for it; `NSHVC_D3D=11` opens it alone, `NSHVC_D3D=12` Direct3D 12 alone), and `NAME.hlsl50` among a game's compiled shaders (section 4); nothing of the API changes. 6.17 compiles a game's Metal shaders as the game is built (a Metal library, `NAME.metallib`, beside the source; section 4), which the Metal renderer loads with nothing compiled at run time; a package with the source only is compiled as before. 6.16 added `nshvc_draw_list_to_image` (a draw list drawn into a full-colour image on the GPU, section 4), and made every full-colour image one the GPU can draw into. 6.15 added `offset_per_tile_own` 2 (offset-per-tile from a table of the layer's own, the screen's first offset column taking an entry too, from the table's column c for offset column c), 1 and 0 as before. 6.14.1 fixed a sprite's `y_sub` and `x_sub` where a per-line value cuts the picture into strips (a line of dark pixels along the first row of each strip, the fraction's share of it, across a sprite of several pieces: the piece was moved by its fraction after it was kept to the strip's rectangle, and is now moved first). 6.14 added `offset_per_tile_own` in `nshvc_layer` (offset-per-tile from a table of the layer's own, not read through BG3), 0 the scheme as before. 6.13 added a brightness between levels (`brightness_sub` in `nshvc_screen`, `NSHVC_LINE_BRIGHTNESS_SUB`), 0 the brightness as before. 6.12 added `save_in_game_folder` in `nshvc_game` and `nshvc_save_in_game_folder` (saves in the game's own folder; section 8), 0 the system's folder as before. 6.11 added `seq` and `id` to each controller in `nshvc_input`, with indices that stay with a controller while it is connected and, on Windows and Linux, the controllers beyond XInput and the xpad driver. 6.10 added places between pixels (`x_sub`, `y_sub` in `nshvc_sprite`, `scroll_x_sub`, `scroll_y_sub` in `nshvc_layer` and `nshvc_mode7`, `NSHVC_LINE_SCROLL_X_SUB`, `NSHVC_LINE_SCROLL_Y_SUB`), each 0 the place as before. 6.9 added `scale` to `nshvc_display`. 6.8 widened `nshvc_sprite.palette` to 32 bits and let the palette grow past entry 255 (`nshvc_palette_write`, `nshvc_palette_write_rgb`, `NSHVC_LINE_PALETTE` + entry), for sprite palettes 8 and up. 6.7 added `blank_hides_sprites` in `nshvc_limits`, and fixed offset-per-tile, which was applied on lines a line change had put in a mode without it (0, 1, 3, 5, 7). 6.6 added `nshvc_voice_sample`. 6.5 added `nshvc_full_screen` and `full_screen`, `full_screen_switch` in `nshvc_display`. 6.4 added `nshvc_pixel()` to a game's shader. 6.1 added `nshvc_sprites_interlace`, 6.2 instanced meshes (`nshvc_mesh_create`, `nshvc_mesh_write`, `nshvc_draw_mesh`), 6.3 a draw list's depth state (`nshvc_draw_state_set`, `nshvc_draw_depth_own`). 6.0 draws the picture
natively (section 3): the renderer is new, and these calls change. `nshvc_vertex` has `z` and `w`, and its `colour` is
0xAARRGGBB, no longer a palette index; `nshvc_draw_samples` is kept, as 4.7 had it, with the cost above for a list with fewer samples than the picture's; `NSHVC_FILL_EXACT` puts vertices on the list's whole pixels; a game's shader returns alpha as
coverage; `nshvc_picture_read` and `--shots` give the picture at the window's size. 5.0 reported each input device as itself and nothing more: `nshvc_input` lost the SNES pad, mouse and gun fields, and `nshvc_players`, the `nshvc_control_*` calls, `nshvc_source` and the engine's on-screen touch controls are gone; `pointer.dx` and `dy`, `nshvc_key_name`, `nshvc_controller_name`, `nshvc_controller_label` and `nshvc_window_to_picture` are new, and `--input` replays devices. Within 4: 4.1 added `nshvc_sprites_show` and its two line fields; 4.2 `aspect` in `nshvc_screen`; 4.3 the `show_*` fields and `window_aspect` in `nshvc_game`; 4.4 `nshvc_echo_writes`; 4.5 the devices themselves in `nshvc_input`; 4.6 controller bindings; 4.7 `nshvc_draw_samples`, and draw lists smooth at their edges by default.
- **Major (7.0):** the only release that may change or remove anything a game uses.
- **Minor (6.1):** may only add calls, settings, or fields at the end of a struct that a zeroed struct leaves off. A 6.0 game
  builds and plays the same.
- **Patch (6.0.1):** fixes where the engine differs from what this document describes.
- Every struct a game fills is zeroed to mean "the default". Every default is the SNES's own look and sound, with no limits.

## 12. Every current feature, mapped

### Kept, as these calls

| Today | Becomes |
|---|---|
| `nshvc_main`, `nshvc_power`, `nshvc_run_frame` | `nshvc_run` and `nshvc_game` |
| Picture modes 0-7, 16x16 tiles, offset-per-tile, direct colour, mosaic, hires, pseudo-hires, overscan, interlace, OBJ interlace | Section 3 |
| Mode 7, EXTBG, Mode 7 at the window's resolution | Section 3.4 |
| Sprites, every size, flips, priority rotation, line limits | Section 3.5, `nshvc_limits` |
| Windows, colour maths, brightness | Section 3.6 |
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
| `nshvc_ext_key_for`, `_key_bind`, `_key_name`, `nshvc_player_label`, `nshvc_player_source` | The game's own controls, with `nshvc_key_name` and `nshvc_controller_label` (section 7) |
| `nshvc_ext_text_input`, `nshvc_keyboard_attached`, `nshvc_safe_area`, `nshvc_window_size` | `nshvc_text_input`, `nshvc_display_info` |
| `nshvc_plug`, `nshvc_plugged`, the seven `NSHVC_PORT_*` devices | The game's own: it reads the devices in `nshvc_input` as its players' joypads, mice, guns or multitap |
| `nshvc_set_joypad`, `_mouse`, `_gun`, `nshvc_game_buttons` | `nshvc_input`, and headless replay |
| `nshvc_save_dir`, battery saves | Section 8 |
| `nshvc_audio_take`, `nshvc_audio_queued` | The engine's audio output; headless `--sound` |
| `nshvc_picture` | `nshvc_picture_read` |
| `nshvc_frames` | `nshvc_updates` |
| `nshvc_fatal` | The engine's error report |
| The DSP: BRR, Gaussian, ADSR and gain, noise, pitch modulation, echo and FIR, key on and off, mute, ENVX, OUTX and ENDX | Section 6 |

### Added, with no earlier counterpart

| Call | What it is | Since |
|---|---|---|
| `nshvc_draw_samples` | A draw list's own samples a pixel | 4.7, kept in 6.0 |
| `nshvc_sprites_interlace` | OBJ interlace as a setting of its own, where it was a register bit | 6.1 |
| `nshvc_mesh_create`, `nshvc_mesh_write`, `nshvc_draw_mesh` | Instanced meshes: a model kept on the GPU, drawn at many places under one view | 6.2 |
| `nshvc_draw_state_set` | A draw's face culling, depth bias and kept depth | 6.3 |
| `nshvc_draw_depth_own`, `nshvc_draw_depth_order` | A list's own 32-bit float depth, and which end of it is nearest | 6.3 |
| `nshvc_pixel()` in a game's shader | The place of the pixel being shaded in the list's own pixels | 6.4 |
| `nshvc_full_screen`, `nshvc_display`'s `full_screen` and `full_screen_switch` | The game switches the window between full screen and a window, and reads which it is in | 6.5 |
| `nshvc_voice_sample` | A voice's sample changed without a key-on, taken at its next end, as SRCN | 6.6 |
| `nshvc_music.mix`, `NSHVC_SOUND_HZ` | A game's own sound as plain PCM, mixed with the voices' output; no voices run until one is used | 6.24 |
| `nshvc_music.mix_fine`, `NSHVC_SOUND_FINE`, `nshvc_sound_curve`, `nshvc_sound_curve_flat` | A game's own sound at 96,120 Hz, and its samples read as the engine reads them | 6.36 |
| `nshvc_picture_lists`, `NSHVC_PICTURE_LISTS` | A picture of a game's own draw lists alone, each over the one before, with nothing of the console's picture model | 6.25 |
| `nshvc_mode7`'s `whole_map` | A plane as large as the map, for pictures wider than the console's; the console's 1024 x 1024 by default | 6.26 |
| `nshvc_limits`' `blank_hides_sprites` | A line below a blanked one shows no sprites, as the SNES's: it finds a line's sprites during the line above, and none while blanked | 6.7 |
| `nshvc_sprite`'s 32-bit `palette`, palette writes and line changes past entry 255 | Any number of sprite palettes: palette p is entries 128 + 16 p; the palette grows by pages as written, with no fixed size | 6.8 |
| `nshvc_fixed_fade`, `NSHVC_FADE` | The fixed colour as a smooth fade down the picture, finer than its 32 steps and one colour a line | 6.38 |
| `nshvc_shades_smooth` | Shading given in steps from line to line drawn as the smooth shade they stand for, edges kept | 6.39 |
| `nshvc_layer`'s `draw_list_place`, `NSHVC_LINE_DRAW_LIST` | A layer with both tiles and a draw list: which of them each line has, and whether the list lies at the back or the front | 6.38 |
| `nshvc_display`'s `scale` | The window's pixels per system point on its display, from the system's own value | 6.9 |
| `x_sub`, `y_sub`, `scroll_x_sub`, `scroll_y_sub`, `NSHVC_LINE_SCROLL_X_SUB`, `_Y_SUB` | Places between pixels, in 256ths, for pictures drawn between updates; the console's rules by the whole place | 6.10 |
| `nshvc_input.controller[].seq`, `.id` | Which controller is at an index: its identity and a count of changes there; indices stay with a controller while it is connected | 6.11 |
| `nshvc_input.controller[].pressed`, `.released` | A controller's buttons gone down and gone up since the last update, however short the tap | 6.27 |
| `nshvc_game`'s `run_ahead` and `ahead`, `nshvc_ahead_keep`, `_keep_calls`, `_log`, `_set`, `_stop`, `nshvc_ahead` | The game stepped past the real update for the picture and put back, so a press is seen sooner; off unless asked for | 6.28 |
| `nshvc_text_typed` | What is typed on a phone's or tablet's on-screen keyboard as it was typed, small letters and signs too, where `nshvc_text_read` gives keys | 6.29 |
| `nshvc_net_open`, `_close`, `_send`, `_receive`, `_network` | Packets between copies of a game on the local network | 6.31 |
| `save_in_game_folder`, `nshvc_save_in_game_folder` | Saves in the game's own folder, so a copied game carries its records; the system's folder is the default and the fallback | 6.12 |
| `brightness_sub`, `NSHVC_LINE_BRIGHTNESS_SUB` | A brightness between the 16 levels, in 256ths, for fades drawn between updates; the console's dimming at each level, mixed | 6.13 |
| `nshvc_draw_list_to_image` | A draw list drawn into one of the game's full-colour images on the GPU, which later drawing reads, for effects of several passes | 6.16 |

### Retired, and why

| Today | Why |
|---|---|
| `machine.h`: `rd8`, `wr8` and the bus, `cpu`, `abi_` routines, `call_routine`, `cpu_wai`, `nshvc_wait_*` | The bus, processor state and waits are hardware (principle 5) |
| `spc.h`: `spc_rd`, `spc_wr`, the SPC700's state, the boot ROM | The SPC700 is gone. The game's music code calls voices |
| `cart.h`: the chip connector, `nshvc_coro_*` | A chip's logic is the game's, feeding a draw list |
| `hw.h`: register names | There are no registers |
| `nshvc_cart`: mappings, ROM, routine tables, `nshvc_access_kind` | No address space. Data comes from the game's package |
| `nshvc_set_cpu_costs`, the cost profile | No console speed (principle 6) |
| `nshvc_hold_interrupts` | No interrupts |
| `nshvc_set_frame_hook`, `nshvc_set_hooks` | `draw`, and the game's own mapping of the devices (section 7) |
| `nshvc_set_write_hook`, `_read_hook`, `_register_write_hook`, `nshvc_peek` | No bus to watch |
| `nshvc_wram`, `nshvc_sram`, `nshvc_aram`, `nshvc_vram`, `nshvc_cgram`, `nshvc_oam` | No console memories. A game's data is its own |
| `nshvc_ext_gpu_device`, `_canvas_screen_gpu`, `_canvas_chars_gpu`, `_overlay_gpu`, the GPU handles and fences | Per-platform GPU code in a game (principle 4). Shaders take their place |
| `nshvc_game_main` | `nshvc_run` |
| STAT77, the H and V counters, open bus, the multiplier and divider | Hardware state a game read. A converted game does its own maths |
| Script `save` and `load`, `fork` states | No save states |
| `NSHVC_SCALE`, `NSHVC_STATES`, `NSHVC_SCRIPT_NOFORK`, `NSHVC_SPCLOG` | Options for retired parts |

## 13. Settled on review (the maintainer, 2026-11-08)

1. **The shading language** is a fragment-only subset of GLSL 4.5. The engine's tools compile it at build time to SPIR-V for
   Vulkan, Metal Shading Language for Metal, and DXIL for D3D12 (6.19: and HLSL for shader model 5.0, for Direct3D 11, which
   its renderer compiles on the player's computer: nothing off Windows makes DXBC).
2. **`draw` sets the whole picture each time.** The settings of sections 3.1 and 3.3 to 3.7 apply to the picture being
   drawn and nothing carries over. Tile sets, maps, palettes, images and samples are objects that persist until changed.
3. **The mouse's speed setting and the guns' extra buttons are the game's own.** The engine reports each device as it is
   (section 7); a game that read those makes them from the devices it gets.
