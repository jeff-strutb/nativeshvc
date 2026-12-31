/*
 * nshvc.h: nativeshvc, a native engine for decompiled SNES games.
 *
 * The engine owns the loop and calls the game at set points. The game says
 * what it means through plain calls. docs/api.md is the contract; this header
 * holds the parts built so far.
 */
#ifndef NSHVC_H
#define NSHVC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NSHVC_VERSION_MAJOR 6
#define NSHVC_VERSION_MINOR 44
#define NSHVC_VERSION_PATCH 0

/* ---- input ------------------------------------------------------------------- */

/* Each device as the device has it (5.0). The engine maps nothing to a
   game's controls: the game decides what every key, button, stick, pointer
   and finger does. */

/* a controller's buttons as itself, as bits of nshvc_input.controller[].buttons,
   named by their place on an Xbox controller (south, east, west, north...) */
enum {
    NSHVC_CTL_SOUTH = 1u << 0, NSHVC_CTL_EAST = 1u << 1, NSHVC_CTL_WEST = 1u << 2, NSHVC_CTL_NORTH = 1u << 3,
    NSHVC_CTL_LB = 1u << 4, NSHVC_CTL_RB = 1u << 5, NSHVC_CTL_BACK = 1u << 6, NSHVC_CTL_MENU = 1u << 7,
    NSHVC_CTL_LS = 1u << 8, NSHVC_CTL_RS = 1u << 9, NSHVC_CTL_LT = 1u << 10, NSHVC_CTL_RT = 1u << 11,
    NSHVC_CTL_UP = 1u << 12, NSHVC_CTL_RIGHT = 1u << 13, NSHVC_CTL_DOWN = 1u << 14, NSHVC_CTL_LEFT = 1u << 15
};
enum { NSHVC_STYLE_GENERIC, NSHVC_STYLE_XBOX, NSHVC_STYLE_PLAYSTATION, NSHVC_STYLE_NINTENDO };
typedef int nshvc_key;          /* a Windows virtual key code, on every host */

typedef struct nshvc_input {
    /* every key, one bit a key by nshvc_key: held now; gone down since the
       last update (set even when already let go); gone up since the last update */
    uint32_t keys[8], keys_pressed[8], keys_released[8];
    /* the pointer, in window pixels from the top left; dx, dy how far the
       mouse moved since the last update (it moves on at the window's edge);
       buttons bit 0 left, 1 right, 2 middle; the wheel turned since the last
       update, in lines, positive up and right; inside: over the window */
    struct { float x, y, dx, dy, wheel_x, wheel_y; uint8_t buttons, inside; } pointer;
    /* every finger on a touch screen, in window pixels; an id lasts while
       its finger is down; (6.28.1) one lifted again before an update saw it is
       in the next update all the same, and gone in the one after */
    struct { int32_t id; float x, y; } touch[10];
    uint8_t touches;
    /* each controller: on when connected; style NSHVC_STYLE_*; buttons
       NSHVC_CTL_*; sticks -1..1, y positive downward; triggers 0..1;
       (6.11) id: the device's identity, the same whenever that device is
       connected (0 when the host cannot tell devices apart); seq: counts up
       each time a different device or a connection takes this index, so a
       game that keeps a player's controller by id (or by seq between two
       updates) knows when the index is no longer theirs; (6.27) pressed,
       released: the buttons gone down and gone up since the last update, as
       keys_pressed and keys_released: a tap that began and ended between two
       updates is in both and not in buttons. What a controller holds as it
       connects is not pressed */
    struct { uint8_t on, style; uint16_t buttons; float lx, ly, rx, ry, lt, rt; uint32_t seq; uint64_t id; uint16_t pressed, released; } controller[8];
    /* (6.33) 1 in the first update after the game was held in the background (nshvc_background_hold) */
    uint8_t returned;
} nshvc_input;

#define NSHVC_KEY_HELD(in, k)     (((in)->keys[(k) >> 5] >> ((k) & 31)) & 1u)
#define NSHVC_KEY_PRESSED(in, k)  (((in)->keys_pressed[(k) >> 5] >> ((k) & 31)) & 1u)
#define NSHVC_KEY_RELEASED(in, k) (((in)->keys_released[(k) >> 5] >> ((k) & 31)) & 1u)

/* a key's name as a keyboard shows it ("Z", "Return", "F1"...); "" unknown */
const char *nshvc_key_name(nshvc_key key);
/* controller c's product name; "" when none is connected there */
const char *nshvc_controller_name(uint32_t c);
/* button ctl (one NSHVC_CTL_* bit) as controller c shows it ("A", "Cross",
   "L1"...); "" when none is connected there */
const char *nshvc_controller_label(uint32_t c, uint32_t ctl);
/* window pixel (x, y), as the pointer and touches give it, as the picture's
   pixel; 0 when it is outside the picture */
int nshvc_window_to_picture(float x, float y, int32_t *picture_x, int32_t *picture_y);
/* what has been typed since the last read: 'A'-'Z', digits, space, 8, 13 */
uint32_t nshvc_text_read(char *buffer, uint32_t max);
/* (6.29) what has been typed on the system's on-screen keyboard (nshvc_text_input) since the last read of this, as it
   was typed: small and capital letters, digits, signs and space (' ' to '~'), 8, 13. nshvc_text_read has its letters
   and digits too, and each is read on its own. A keyboard of the player's own gives nothing here */
uint32_t nshvc_text_typed(char *buffer, uint32_t max);

/* ---- saves and game data ------------------------------------------------------------- */

int  nshvc_save_write(const char *name, const void *data, uint32_t size);
int  nshvc_save_read(const char *name, void *data, uint32_t size);      /* bytes read, or -1 */
void nshvc_save_delete(const char *name);
int  nshvc_save_in_game_folder(void);   /* (6.12) 1 when saves are in the game's folder now, 0 when in the system's */

typedef struct nshvc_asset { uint32_t id; } nshvc_asset;
nshvc_asset nshvc_asset_open(const char *path);                         /* id 0: not found */
uint32_t    nshvc_asset_read(nshvc_asset a, void *data, uint32_t size);
void        nshvc_asset_close(nshvc_asset a);

/* ---- the local network (6.31): docs/api.md section 8.1 ------------------------------- */

/* packets over UDP and IPv4: a packet may be lost, come twice or late. Addresses are numbers: 192.168.0.1 is 0xC0A80001.
   From the game thread; in a step ahead none of these does anything */
#define NSHVC_NET_PACKET 1200   /* the most bytes of one */
typedef struct nshvc_net_address { uint32_t ip; uint16_t port; } nshvc_net_address;
int      nshvc_net_open(uint16_t port);         /* the game's one socket; port 0: any free one. 0 when the port is taken */
void     nshvc_net_close(void);
int      nshvc_net_send(nshvc_net_address to, const void *data, uint32_t size);    /* ip 0xFFFFFFFF: all on the network. 1 when it left */
uint32_t nshvc_net_receive(nshvc_net_address *from, void *data, uint32_t max);     /* the next packet's size; 0: none has come */
int      nshvc_net_network(uint32_t i, uint32_t *ip, uint32_t *mask);  /* this machine's address on network i; 0: there are no more */

/* ---- the game's music code --------------------------------------------------- */

typedef struct nshvc_music {
    uint32_t hz;                /* how often tick() runs on the audio thread */
    void (*tick)(void);         /* the game's music code */
    uint32_t queue_bytes;       /* room for messages from the game */
    /* (6.24) the game's own sound, plain PCM: called on the audio thread to fill `frames` frames of stereo
       (left, right, left...) in -1 to 1 at NSHVC_SOUND_HZ, mixed with the voices' output; NULL for none */
    void (*mix)(float *lr, uint32_t frames);
    /* (6.36) the same at NSHVC_SOUND_FINE_HZ, for sound that has more to it than NSHVC_SOUND_HZ can hold: `frames` is
       always a multiple of NSHVC_SOUND_FINE, so that a game can keep its time in frames of NSHVC_SOUND_HZ. Either,
       both or neither */
    void (*mix_fine)(float *lr, uint32_t frames);
} nshvc_music;
#define NSHVC_SOUND_HZ 32040    /* (6.24) the console's rate: the time the voices' envelopes and pitches go by, and mix()'s frames */
#define NSHVC_SOUND_FINE 3      /* (6.36) the frames heard in each of those */
#define NSHVC_SOUND_FINE_HZ (NSHVC_SOUND_HZ * NSHVC_SOUND_FINE)

/* (6.36) a sample read at a place between two of its values, for a game's own voices in mix_fine: the weights of
   NSHVC_SOUND_CURVE values, the first that of the value NSHVC_SOUND_CURVE_BEFORE before the place. `between`, 0 to 1,
   is how far on the place is from its value to the next. They add up to 1. From the audio thread */
#define NSHVC_SOUND_CURVE 32
#define NSHVC_SOUND_CURVE_BEFORE 15
/* as the engine's voices: with the console's soft tone, and nothing mirrored or folded. `rate` is how many values the
   voice goes on in a frame of NSHVC_SOUND_HZ */
const float *nshvc_sound_curve(float rate, float between);
const float *nshvc_sound_curve_flat(float between);     /* with nothing taken off: a recording, or noise */

/* ---- the game and the loop ---------------------------------------------------- */

typedef struct nshvc_game {
    const char *title;          /* window and app name */
    const char *id;             /* save folder name: letters, digits, dashes */
    uint32_t    update_hz;      /* the fixed rate of update(), e.g. 60 */
    void (*init)(void);                         /* once, before the first update */
    void (*update)(const nshvc_input *input);   /* game thread, update_hz times a second */
    void (*draw)(float between);                /* game thread, once per picture */
    void (*shutdown)(void);                     /* once, at exit */
    nshvc_music music;          /* the game's music code; zeroed if none */
    float window_aspect;        /* the window's shape when it opens, width over height; 0: 4:3 */
    int   save_in_game_folder;  /* (6.12) 1: keep saves in the game's own folder where the host can (docs/api.md section 8); 0: the system's */
    /* (6.28) run-ahead: the most updates the game may be stepped past the real one for the picture (NSHVC_AHEAD_MOST
       at most), and what it starts with; 0: never. Every state its updates change is then kept (nshvc_ahead_keep) */
    uint32_t run_ahead;
    void (*ahead)(const nshvc_input *input);    /* (6.28) a step ahead; NULL: update */
} nshvc_game;
#define NSHVC_AHEAD_MOST 8

/* Runs the game; returns at exit with the process's status.
 *   --headless       no window and no real time: one update, then one draw
 *   --updates N      end after N updates
 *   --input FILE     the devices by update number (docs/api.md section 4)
 *   --shots DIR      each picture, as DIR/NNNNNN.ppm
 *   --sound FILE     the sound: 16-bit stereo at 32,040 Hz, the voices as the console makes them (headless)
 *   --sound-heard FILE   (6.36) the sound as a player hears it: 16-bit stereo at 48,000 Hz (headless)
 *   --ahead N        (6.28) N steps ahead to start with, no more than the game's run_ahead
 *   --state FILE     (6.28) a hash of the kept memory after each real update
 *   --ahead-check    (6.28) each real update held against the step ahead that guessed it; exits 1 if any differ
 *   --real-time      (6.31) with --headless: the updates at their own rate, for games that play with each other
 *   --net-lag MS[,JITTER[,LOSS]]  (6.31) what comes from the network arrives that much later, up to JITTER ms more,
 *                    and LOSS of a hundred packets never
 *   --inspect FILE   what the game feeds the engine, each time F12 is pressed */
int nshvc_run(const nshvc_game *game, int argc, char **argv);

uint64_t nshvc_updates(void);   /* updates since init */
double   nshvc_seconds(void);   /* real time since init */
void     nshvc_quit(void);      /* end the run after the current call returns */
void     nshvc_pause(int on);   /* the engine stops calling update; draw goes on */
/* (6.33) while the app is in the background on Android, the device asleep or another app in front, there is no update, no
   draw and no sound, and nshvc_input.returned tells of it after; off until turned on. Elsewhere nothing */
void     nshvc_background_hold(int on);
/* (6.35) a short knock that the player feels in the phone in his hand, from 0 to 1 how hard; nothing where the device has no
   such thing or its owner has turned it off, and nothing elsewhere */
void     nshvc_knock(float strength);

/* ---- run-ahead (6.28): docs/api.md section 1.1 --------------------------------------- */

/* memory the game's updates change: saved before the steps ahead and put back before the next real update. Once for each,
   from init or before nshvc_run; again with another size when it has grown; 0 bytes: no longer kept. `name` (kept, not
   copied; or NULL) is for --ahead-check */
void nshvc_ahead_keep(void *p, size_t bytes, const char *name);
/* state the game saves and puts back itself, after the kept memory in both */
void nshvc_ahead_keep_calls(void (*save)(void), void (*restore)(void));
/* before a step ahead writes memory too large to keep whole: these bytes are put back; nothing in a real update */
void nshvc_ahead_log(void *p, size_t bytes);
/* the steps ahead from the next update on, up to nshvc_game.run_ahead; 0: none */
void nshvc_ahead_set(uint32_t steps);
/* the step ahead that is running, from 1; 0 in a real update, and in draw */
uint32_t nshvc_ahead(void);
/* for what must not be run ahead (a level's load): in a step ahead, 1, and the picture is of the real update instead; the
   game returns at once. 0 in a real update */
int nshvc_ahead_stop(void);

/* ---- sound: docs/api.md section 6 --------------------------------------------------- */

typedef struct nshvc_sample { uint32_t id; } nshvc_sample;
typedef enum { NSHVC_SAMPLE_BRR, NSHVC_SAMPLE_PCM16 } nshvc_sample_format;
typedef enum {
    NSHVC_GAIN_DIRECT = 0, NSHVC_GAIN_LINEAR_DOWN = 4, NSHVC_GAIN_EXP_DOWN = 5, NSHVC_GAIN_LINEAR_UP = 6, NSHVC_GAIN_BENT_UP = 7
} nshvc_gain_mode;
typedef struct nshvc_voice_state { uint8_t level; int8_t output; uint8_t ended; } nshvc_voice_state;
typedef struct nshvc_sound_limits { uint16_t voices; uint32_t sample_bytes; } nshvc_sound_limits;

/* game thread; a loop point of 0xFFFFFFFF (PCM) means none */
nshvc_sample nshvc_sample_load(const void *data, uint32_t size, nshvc_sample_format f, uint32_t loop_start);
void nshvc_sound_limits_set(const nshvc_sound_limits *l);
void nshvc_music_send(const void *message, uint32_t size);

/* audio thread: music code must never wait, lock, allocate, do file work or block */
void nshvc_voice_key_on(uint32_t v, nshvc_sample s);
void nshvc_voice_key_off(uint32_t v);
/* (6.6) the voice's sample from now on: key-on starts it, and a voice playing goes on
   into its loop when it next ends the sample it plays, as the SNES's SRCN */
void nshvc_voice_sample(uint32_t v, nshvc_sample s);
void nshvc_voice_pitch(uint32_t v, uint16_t pitch);
void nshvc_voice_volume(uint32_t v, int8_t left, int8_t right);
void nshvc_voice_adsr(uint32_t v, uint8_t attack, uint8_t decay, uint8_t sustain_level, uint8_t sustain_rate);
void nshvc_voice_gain(uint32_t v, nshvc_gain_mode mode, uint8_t value);
void nshvc_voice_options(uint32_t v, uint8_t noise, uint8_t echo, uint8_t pitch_mod);
nshvc_voice_state nshvc_voice_read(uint32_t v);
void nshvc_sound_volume(int8_t left, int8_t right);
void nshvc_sound_noise_rate(uint8_t rate);
void nshvc_echo(uint8_t delay_16ms, int8_t feedback, int8_t left, int8_t right, const int8_t fir[8]);
void nshvc_sound_mute(int on);
/* whether the echo's sum is written back to its buffer; on until turned off */
void nshvc_echo_writes(int on);
uint32_t nshvc_music_receive(void *buffer, uint32_t max);

/* ---- profiling and pictures ---------------------------------------------------------- */

#define NSHVC_PROFILE_ZONES 32
typedef struct nshvc_profile {
    double update_ms, draw_ms;      /* the game thread, in the game's own code */
    double engine_ms;               /* the game thread, in the engine: building the picture */
    double render_ms;               /* the render thread, drawing the last picture */
    double audio_ms;                /* the audio thread over the last second, per second of sound */
    struct { const char *name; double ms; } zones[NSHVC_PROFILE_ZONES];
    uint32_t zone_count;
    double ahead_ms;                /* (6.28) the game thread, running ahead: the save and the steps */
} nshvc_profile;
void nshvc_profile_begin(const char *zone);
void nshvc_profile_end(void);
nshvc_profile nshvc_profile_frame(void);

/* the last finished picture as the renderer drew it, at the window's size
   (with no window, the screen's, a pixel for a pixel) with the overlays:
   0xFFRRGGBB, top row first, read back from the GPU (a stall: call it when
   needed); from update, draw or shutdown; NULL when this renderer keeps none.
   Valid until the next call. */
const uint32_t *nshvc_picture_read(int *width, int *height);

/* ---- jobs --------------------------------------------------------------------- */

typedef void (*nshvc_job_fn)(void *context, uint32_t index);
typedef struct nshvc_job_group { uint32_t id; } nshvc_job_group;

/* runs fn for 0..count-1; returns when all are done */
void nshvc_jobs(nshvc_job_fn fn, void *context, uint32_t count);
nshvc_job_group nshvc_jobs_begin(nshvc_job_fn fn, void *context, uint32_t count);
void nshvc_jobs_wait(nshvc_job_group group);
uint32_t nshvc_cores(void);

/* ---- the picture: set in draw; docs/api.md section 3 ------------------------------ */

typedef struct nshvc_tiles { uint32_t id; } nshvc_tiles;
typedef struct nshvc_map { uint32_t id; } nshvc_map;
typedef struct nshvc_image { uint32_t id; } nshvc_image;
typedef struct nshvc_draw_list { uint32_t id; } nshvc_draw_list;

typedef enum {
    NSHVC_TILES_PLANAR,         /* the SNES's planar format for the tile set's depth */
    NSHVC_TILES_PACKED,         /* a byte a texel */
    NSHVC_TILES_MODE7           /* Mode 7's: a byte a texel, 64 a tile */
} nshvc_tile_format;
typedef enum { NSHVC_IMAGE_INDEXED, NSHVC_IMAGE_RGBA } nshvc_image_format;

typedef struct nshvc_screen {
    int32_t width, height;      /* any size, the game's to set; 0: the original's 256 x 224 */
    int32_t origin_x, origin_y; /* where the original's 256 x 224 sits in it */
    uint8_t overscan;           /* lets the console's 239 lines be shown: what the original's limits and a layer
                                   kept to its size cover; it does not change `height`, which a game that shows
                                   239 lines sets to 239 */
    uint8_t interlace;          /* modes 5 and 6 show their layers' rows twice as fine. Drawn progressive: every picture
                                   has the rows of both of the console's fields */
    uint8_t brightness;         /* 0-15 */
    uint8_t blank;
    float   aspect;             /* the shape the screen is shown at, width over height, whatever the window's:
                                   0 the original's pixels (256 x 224 is 4:3; a wider screen is wider),
                                   8.0f / 7.0f square pixels and so on; NSHVC_ASPECT_FILL fills the window */
    int32_t show_left, show_right, show_top, show_bottom;
                                /* the part of the screen shown, in its columns and rows, the rest black;
                                   right 0 means the whole width, bottom 0 the whole height */
    uint8_t brightness_sub;     /* (6.13) 256ths of the way from `brightness` to the level above, the console's own
                                   dimmed colours mixed: 0 is the console's picture; nothing at brightness 15 */
} nshvc_screen;
#define NSHVC_ASPECT_FILL (-1.0f)
void nshvc_screen_set(const nshvc_screen *s);

/* (6.41) Game thread. The picture shader the finished picture is shown through, overlays included, from the next
   picture on; none by default, and a game may change it at any time. A picture shader has the game's own dots and
   layers to work from, not the finished window. What lies round the screen's shape stays as it is, and the game's
   coordinate space does not change. */
typedef enum nshvc_picture_shader {
    NSHVC_SHADER_NONE,          /* the plain picture */
    NSHVC_SHADER_CATHODE,       /* Cathode: a slot-mask television, at any window size. On a display that can go brighter than
                                   its white (HDR) it uses that by itself */
    NSHVC_SHADERS               /* how many there are */
} nshvc_picture_shader;
void nshvc_picture_shader_set(nshvc_picture_shader shader);
/* its name, for a game that lists them: "None", "Cathode"; NULL past the last. Any thread */
const char *nshvc_picture_shader_name(nshvc_picture_shader shader);
/* (6.44) Game thread. Cathode's beam scan: 1, on a display of 120 Hz or more it draws the picture from the top down over
   the refreshes, as a television's beam does, for sharper motion; 0, the default, it holds the picture steady. From the next
   picture on, and kept while another shader is chosen. For the player to turn on: a display that does not show every
   refresh on time flickers with it. No effect where it is not offered */
void nshvc_cathode_beam_scan(int on);
/* (6.44) Game thread. 1 while the beam scan can run: the display the window is on is at 120 Hz or more, and this is no
   phone or tablet, which are held to 60. Where it is 0, a game tells the player who chooses the beam scan that it needs such a
   display. It can change at any time, as the window goes to another display, so ask each time */
int nshvc_cathode_beam_offered(void);

/* the same by the names it had before 6.41 */
typedef nshvc_picture_shader nshvc_filter;
#define NSHVC_FILTER_NONE NSHVC_SHADER_NONE
#define NSHVC_FILTER_CRT NSHVC_SHADER_CATHODE
void nshvc_display_filter(nshvc_filter filter);

typedef struct nshvc_limits {
    uint16_t sprites_per_line;  /* 32 the SNES's; 0 none */
    uint16_t sprite_tiles_per_line;  /* 34 the SNES's; 0 none */
    uint8_t  sprite_wrap;
    uint8_t  layer_clip[5];
    uint8_t  blank_hides_sprites;   /* (6.7) a line below a blanked one shows no sprites, as the SNES's: it finds a
                                       line's sprites during the line above, and none while the screen is blanked */
} nshvc_limits;
void nshvc_limits_set(const nshvc_limits *l);

nshvc_tiles nshvc_tiles_create(uint8_t bpp, uint32_t count, uint8_t texels_per_pixel);
void nshvc_tiles_write(nshvc_tiles t, uint32_t first, const void *data, uint32_t count, nshvc_tile_format f);
typedef struct nshvc_map_entry { uint16_t tile; uint8_t palette, priority, hflip, vflip; } nshvc_map_entry;
nshvc_map nshvc_map_create(uint32_t width, uint32_t height);
void nshvc_map_write(nshvc_map m, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const nshvc_map_entry *entries);
void nshvc_map_write_snes(nshvc_map m, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *words);
/* The palette has no fixed size (6.8): entries 0-255 are the SNES's, and a write past 255 grows it by whole pages of 256
   entries, which only sprites read (nshvc_sprite.palette 8 and up). A write past what the renderers' textures hold (3,145,984
   entries) is reported and ignored. Unwritten entries are 0, black. */
void nshvc_palette_write(uint32_t first, uint32_t count, const uint16_t *bgr15);
void nshvc_palette_write_rgb(uint32_t first, uint32_t count, const uint32_t *rgb24);

nshvc_image nshvc_image_create(uint32_t w, uint32_t h, nshvc_image_format f);
void nshvc_image_write(nshvc_image i, const void *texels);

/* a layer's draw list (6.38): as its tiles of priority 0 lie, as those of priority 1, or not there: the tiles are */
enum { NSHVC_LIST_BACK = 0, NSHVC_LIST_FRONT = 1, NSHVC_LIST_OFF = 2 };
typedef struct nshvc_layer {
    uint8_t     enabled_main, enabled_sub;
    nshvc_tiles tiles;
    nshvc_map   map;
    uint8_t     tile_size;          /* 8 or 16 */
    int32_t     scroll_x, scroll_y;
    uint8_t     mosaic;             /* 1-16 */
    uint8_t     wrap;
    nshvc_map   offset_per_tile;
    uint8_t     direct_colour;
    nshvc_image image;
    nshvc_draw_list draw_list;
    int16_t     scroll_x_sub, scroll_y_sub;     /* (6.10) 256ths of a pixel added to the scroll where the layer is drawn, so
                                                   a scroll can stand between pixels (a game drawing between its updates);
                                                   0 is the whole scroll alone. Offset-per-tile, mosaic and the lines'
                                                   whole scrolls keep to the whole scroll; under mosaic the fraction is not
                                                   drawn */
    uint8_t     offset_per_tile_own;            /* (6.14) 1: offset_per_tile is a table of its own, not read through BG3: its
                                                   row 0 the horizontal entries, row 1 the vertical (mode 4: row 0 only), its
                                                   column c - 1 for the screen's offset column c (wrapping at its width);
                                                   entries as the SNES's, in the layer's own pixels. 0: the SNES's scheme.
                                                   (6.15) 2: as 1, and every offset column takes an entry, the first
                                                   included: the screen's offset column c reads its column c */
    uint8_t     draw_list_place;                /* (6.38) where draw_list lies among the sprites and the other layers, and
                                                   whether it is there: NSHVC_LIST_BACK, _FRONT or _OFF; the lines can
                                                   change it (NSHVC_LINE_DRAW_LIST) */
} nshvc_layer;
void nshvc_mode_set(uint8_t mode, uint8_t bg3_priority, uint8_t hires);
void nshvc_layer_set(uint8_t layer, const nshvc_layer *l);

typedef struct nshvc_mode7 {
    int16_t a, b, c, d;
    int16_t centre_x, centre_y, scroll_x, scroll_y;
    uint8_t outside;                /* 0 repeat, 1 transparent, 2 tile 0 */
    uint8_t flip_x, flip_y, extbg;
    nshvc_tiles tiles; nshvc_map map;
    int16_t scroll_x_sub, scroll_y_sub;     /* (6.10) 256ths of a pixel added to the scroll, through the matrix, after the
                                               console's rounding of the whole scroll's products; 0 the whole scroll alone */
    uint8_t whole_map;              /* (6.26) 1: the plane is the whole map, of any size: a square of the next power of two of
                                       tiles that holds it (128 at least), and scroll less centre is taken whole. 0: the
                                       console's plane, the map's first 128 x 128 tiles, and scroll less centre kept to
                                       its 10 bits */
} nshvc_mode7;
void nshvc_mode7_set(const nshvc_mode7 *m);

typedef struct nshvc_sprite {
    int32_t x, y;
    uint16_t width, height;         /* in tiles */
    nshvc_tiles tiles; uint16_t tile;
    uint32_t palette;               /* (6.8) any number: palette p is entries 128 + 16 p to 143 + 16 p of the palette, so 0-7 are the
                                       SNES's and 8 is entries 256 to 271 (written past 255, as nshvc_palette_write takes); a p
                                       whose entries were never written reads as an unwritten entry does, black */
    uint8_t priority, hflip, vflip; /* vflip of a sprite twice as high as wide (the SNES's 16 x 32 and 32 x 64)
                                       is the SNES's: each square half flips in place, the halves keep their places */
    int16_t x_sub, y_sub;           /* (6.10) 256ths of a pixel added to x and y where the sprite is drawn (a game drawing
                                       between its updates); the line rules (sprites and tiles a line, the wrap) and the
                                       rows a line strip holds go by the whole x and y. 0: the whole place alone */
} nshvc_sprite;
void nshvc_sprites_set(const nshvc_sprite *list, uint32_t count, uint32_t first_priority);
/* whether the sprites are on the main and the sub screen; until set, main only */
void nshvc_sprites_show(uint8_t main_screen, uint8_t sub_screen);
/* the SNES's OBJ interlace (6.1), per picture like the other sprite-wide settings and off until set: each sprite is
   half as high on screen, a sprite of `height` tiles covering height * 4 rows, two of its own to each. The SNES
   shows the even ones in one picture and the odd ones in the next, with screen interlace or without; here every
   picture shows them all, each half a row high. The SNES's sizes 6 and 7 are 16 x 16 for the small
   sprites under OBJ interlace (a hardware quirk): a game gives that size itself. */
void nshvc_sprites_interlace(uint8_t on);

typedef struct nshvc_window { int32_t left, right; } nshvc_window;

/* a layer's use of the windows */
enum {
    NSHVC_WIN1 = 1, NSHVC_WIN1_INVERT = 2, NSHVC_WIN2 = 4, NSHVC_WIN2_INVERT = 8,
    NSHVC_WIN_OR = 0 << 4, NSHVC_WIN_AND = 1 << 4, NSHVC_WIN_XOR = 2 << 4, NSHVC_WIN_XNOR = 3 << 4
};
typedef struct nshvc_windows {
    nshvc_window w[2];
    uint8_t layer_use[6];           /* BG1-4, sprites, colour */
    uint8_t mask_main[5], mask_sub[5];
} nshvc_windows;
void nshvc_windows_set(const nshvc_windows *w);

typedef struct nshvc_blend {
    uint8_t  subtract, half, use_fixed;
    uint8_t  layers;                /* bits: BG1-4, sprites, backdrop */
    uint8_t  clip, prevent;         /* 0 never, 1 outside, 2 inside, 3 always */
    uint16_t fixed_bgr15;
} nshvc_blend;
void nshvc_blend_set(const nshvc_blend *b);

/* ---- the drawing pipeline: a game's own drawing, straight into the frame as a layer ---- */

typedef struct nshvc_vertex {
    float x, y;                     /* in the list's pixels, with sub-pixel precision */
    float z;                        /* depth in the list, 0 to 1, nearest at the end nshvc_draw_depth_order says (0 by default);
                                       the nearer is drawn, and of equal depths the later (6.0) */
    float w;                        /* what x, y and z were divided by in projecting them, for texture coordinates that
                                       follow perspective; 0 or 1 none (6.0) */
    float u, v;                     /* in the material's image's texels */
    uint32_t colour;                /* 0xAARRGGBB, without an image; alpha 0 draws nothing (6.0) */
} nshvc_vertex;
typedef struct nshvc_shader { uint32_t id; } nshvc_shader;
typedef struct nshvc_material {
    nshvc_image image;              /* full colour, or indexed through the palette (0 see-through);
                                       no image: the vertices' colour */
    nshvc_shader shader;            /* none: the image's or colour's value as it is */
    float inputs[8];                /* what the shader reads with nshvc_input */
} nshvc_material;
/* a shader the game's build compiled (tools/nshvc-shaders), by its name. Its shade() can read nshvc_image(ivec2),
   (6.42) nshvc_image_between(vec2), the image between texels, the four round the point blended (a texel's middle at a half),
   nshvc_input(int) and (6.4) nshvc_pixel(): the place of the pixel being shaded in the list's own pixels (x right, y down,
   the centre of the first pixel at (0.5, 0.5)) */
nshvc_shader nshvc_shader_load(const char *name);
typedef struct nshvc_rect { float x0, y0, x1, y1; } nshvc_rect;
typedef enum { NSHVC_FILL_SMOOTH, NSHVC_FILL_EXACT } nshvc_fill_rule;

nshvc_draw_list nshvc_draw_list_create(void);
void nshvc_draw_list_clear(nshvc_draw_list d, uint32_t width, uint32_t height);
void nshvc_draw_tris(nshvc_draw_list d, const nshvc_vertex *v, uint32_t count, const nshvc_material *m);
void nshvc_draw_lines(nshvc_draw_list d, const nshvc_vertex *v, uint32_t count, const nshvc_material *m);
void nshvc_draw_image(nshvc_draw_list d, nshvc_image i, const nshvc_rect *to, const nshvc_material *m);
/* smooth: vertices where given; exact: on the list's whole pixels (6.0) */
void nshvc_draw_rule(nshvc_draw_list d, nshvc_fill_rule r);
/* how many samples a pixel of the list has: 1, 2, 4, 8 (the default) or 16.
   Each is composed as a pixel is and the colours averaged, so edges are
   smooth; 1 gives hard edges. A GPU that can't fill so many uses the most it
   can, and no more than the picture's own (4 where the GPU has them, since
   6.20; 8 before); a list with fewer is drawn into a target of its own, a
   window-sized pass for it.
   Kept until changed (6.0) */
void nshvc_draw_samples(nshvc_draw_list d, uint32_t samples);
/* (6.16) this picture, the list is drawn into one of the game's full-colour images on the GPU, which it replaces, and
   not into the picture: its width x height cover the image, at the list's samples a texel, with a depth of its own
   over z's whole range in the list's order, cleared each time; its own colours, none of a layer's windows, colour
   maths or brightness. A texel's alpha is how much of it the list covers, its colour the list's there (straight, as
   nshvc_image_write's); a texel the list does not cover is 0x00000000. Lists drawn after it in this picture (a later
   call, the layers, the overlays) read the result as they read the image. From draw, each picture it is wanted, in
   the order the calls are made, before the picture is drawn; the list as it stands when draw returns, so one list
   drawn into two images draws the same into both. A list may read the image it is drawn into: it reads what the
   image held before. An indexed image read in it goes through the palette as the picture's first row starts.
   docs/api.md section 4 */
void nshvc_draw_list_to_image(nshvc_draw_list d, nshvc_image target);

/* ---- a picture of draw lists alone (6.25) ---- */
/* This picture is `count` of the game's lists, each drawn over the ones before, and nothing of the console's picture:
   no layers, mode, Mode 7, sprites, windows, colour maths, brightness, blanking, limits or changes by line are read,
   whatever was set. Of nshvc_screen_set it takes width, height, aspect and the part shown (black outside it); the
   overlays are drawn over it as over any picture. Each list's width x height cover the picture, at the picture's
   samples, with a depth of its own over z's whole range in the list's order, so nothing of one list hides another's.
   A pixel is what the list draws: the vertex colour, the image or the game's shader, its alpha how much of the pixel
   it covers. Then `over`, 0xAARRGGBB, is blended over all of them by its alpha (a fade or a flash as the game's own
   colour; 0 none), under the overlays. An indexed image reads palette entries 0-255 as they stand when draw returns. A list never cleared or
   with nothing drawn is left out; count 0 is a black picture. At most NSHVC_PICTURE_LISTS. From draw, each picture */
#define NSHVC_PICTURE_LISTS 64
void nshvc_picture_lists(const nshvc_draw_list *lists, uint32_t count, uint32_t over);

/* ---- a list's depth state (6.3): which faces are drawn, and how depth is tested and kept ---- */

typedef enum { NSHVC_CULL_NONE, NSHVC_CULL_BACK, NSHVC_CULL_FRONT } nshvc_cull;
typedef struct nshvc_draw_state {
    uint8_t cull;               /* nshvc_cull: the triangles left out, by their winding as the list draws them (x right, y down) */
    uint8_t front_ccw;          /* 0: a front face is clockwise on the screen, as the list is drawn; 1: counter-clockwise */
    uint8_t depth_keep;         /* 1: tested against the depth (nearer or equal is drawn) and not written to it */
    float depth_bias;           /* nearer by this many (rounded to a whole number) of the depth's smallest steps at that depth */
    float depth_slope;          /* and by this times the triangle's depth slope a pixel (as a GPU's polygon offset) */
} nshvc_draw_state;
/* the state of the triangles (nshvc_draw_tris) and meshes (nshvc_draw_mesh) drawn after it in this list, until set again.
   All zero is how a list draws without it. Lines and images are not affected. nshvc_draw_list_clear sets it back to all
   zero (as it does nshvc_draw_rule), so a list sets what it needs each picture, as it draws. The bias is dependable only
   in a list with a depth of its own (below), and in the picture's depth where it is float (Metal and Direct3D 12 and 11,
   a Vulkan device that has it; since 6.21: 24 bits before on Vulkan and Direct3D) */
void nshvc_draw_state_set(nshvc_draw_list d, const nshvc_draw_state *s);
/* the list keeps a depth of its own: the z it is given (nshvc_vertex.z, nshvc_view's depth), unchanged, in 32-bit float
   over the whole range 0 to 1, cleared each picture, and drawn into a target of its own, a window-sized pass at the list's
   samples, then placed in its layer's place among the layers, with the layer's windows and colour maths, like a list with
   fewer samples than the picture's. Kept until changed (6.3). A picture has room for 8 such targets (and lists with fewer
   samples): the rest draw in the picture's passes with the picture's depth, as does a list where the device has no 32-bit
   float depth (the engine says so once). (6.21) A NEAR_1 list at the picture's samples shown on the main screen alone (no
   sub screen drawn that shows it, no hires row), on one layer with one setting, is drawn in the picture's own pass instead,
   first, its z as exact as in a target of its own: no window-sized target for it. One such list a picture */
void nshvc_draw_depth_own(nshvc_draw_list d, uint32_t on);
/* which end of the list's z is nearer, kept until changed (6.3): NEAR_0 (the default) z = 0 nearest, cleared to 1 and drawn
   where less or equal; NEAR_1 z = 1 nearest, cleared to 0 and drawn where greater or equal. Of equal depths the later in
   both. A game that wants the precision far away gives z that falls with distance, such as near / Z, with NEAR_1: float
   has most of its steps near 0. The order applies to z everywhere in the list (vertices, a mesh's view). In a list
   without a depth of its own the order is mapped onto the picture's slice, reversing it for NEAR_1: the same occlusion
   with the slice's precision. The order a list has when it is composed (the picture's end of draw) is the one that applies
   to all of it, so it may be set before or after the list's drawing in a picture. An image (nshvc_draw_image) is at the
   list's nearest end of z in that order (0 in NEAR_0, 1 in NEAR_1), over what was drawn before it and under what is drawn
   after it that is nearer or equal; lines have the z they are given */
typedef enum { NSHVC_DEPTH_NEAR_0, NSHVC_DEPTH_NEAR_1 } nshvc_depth_order;
void nshvc_draw_depth_order(nshvc_draw_list d, nshvc_depth_order order);

/* ---- instanced meshes (6.2): one model drawn many times, projected on the GPU ---- */

/* a mesh: triangles in model space, three vertices each, kept on the GPU between pictures */
typedef struct nshvc_mesh { uint32_t id; } nshvc_mesh;
typedef struct nshvc_mesh_vertex {
    float x, y, z;                  /* model space */
    float u, v;                     /* in the material's image's texels */
    uint32_t colour;                /* 0xAARRGGBB, without an image; alpha 0 draws nothing */
} nshvc_mesh_vertex;
/* room for max_vertices (up to 262,144); none made is id 0 */
nshvc_mesh nshvc_mesh_create(uint32_t max_vertices);
/* the mesh's triangles, count a multiple of 3 up to its room: kept until written again. Only a mesh written is
   sent to the GPU, only the vertices written. From the game thread */
void nshvc_mesh_write(nshvc_mesh m, const nshvc_mesh_vertex *v, uint32_t count);

typedef struct nshvc_view {
    float eye[3];                   /* the eye's place in the world */
    float rot[9];                   /* world to view, row major: view = rot * (world - eye); Z is view[2], ahead */
    float f, cx, cy;                /* screen x = cx + f * X / Z, y = cy + f * Y / Z, in the list's pixels */
    float near;                     /* nothing nearer than this Z is drawn: a triangle across it is cut (above 0) */
    float depth_a, depth_b, depth_max;   /* the list's depth, as nshvc_vertex.z, in the list's order: z = depth_a - depth_b / Z,
                                       for z from 0 up to depth_max; what would lie outside that is not drawn. NEAR_0: depth_b
                                       above 0, z rising with Z (depth_a 0.998, depth_b 255.488); NEAR_1: depth_b at or below 0, z
                                       falling with Z (depth_a 0, depth_b = -near: z = near / Z) and depth_max at least the z at
                                       the view's near, depth_a - depth_b / near */
} nshvc_view;
typedef struct nshvc_instance { float x, y, z, size; } nshvc_instance;   /* world place, uniform scale */
/* the mesh at each instance, one instanced draw: world = instance.xyz + size * model, then the view's projection,
   done on the GPU, and the material as nshvc_draw_tris has it (no image: the vertex colour; w for texture
   coordinates is Z). Depth is the list's, so meshes and nshvc_draw_tris hide each other by it, of equal depths the
   later; back faces are culled only as nshvc_draw_state says (by default not). The fill rule (nshvc_draw_rule) does not apply: it moves given vertices
   to whole pixels, and a mesh's vertices are projected on the GPU, so its edges are the smooth rule's */
void nshvc_draw_mesh(nshvc_draw_list d, nshvc_mesh m, const nshvc_view *view, const nshvc_instance *instances,
                     uint32_t count, const nshvc_material *mat);

/* what a line can change; those with a layer add it (0-3), the palette an entry */
typedef enum {
    NSHVC_LINE_SCROLL_X = 0, NSHVC_LINE_SCROLL_Y = 4, NSHVC_LINE_MAIN = 8, NSHVC_LINE_SUB = 12,
    NSHVC_LINE_WIN1_LEFT = 16, NSHVC_LINE_WIN1_RIGHT, NSHVC_LINE_WIN2_LEFT, NSHVC_LINE_WIN2_RIGHT,
    NSHVC_LINE_FIXED, NSHVC_LINE_BRIGHTNESS, NSHVC_LINE_MODE,
    NSHVC_LINE_M7_A, NSHVC_LINE_M7_B, NSHVC_LINE_M7_C, NSHVC_LINE_M7_D,
    NSHVC_LINE_M7_CENTRE_X, NSHVC_LINE_M7_CENTRE_Y, NSHVC_LINE_M7_SCROLL_X, NSHVC_LINE_M7_SCROLL_Y,
    NSHVC_LINE_M7_OUTSIDE, NSHVC_LINE_M7_FLIP_X, NSHVC_LINE_M7_FLIP_Y, NSHVC_LINE_M7_EXTBG,
    NSHVC_LINE_BLANK, NSHVC_LINE_BG3_PRIORITY, NSHVC_LINE_HIRES,
    NSHVC_LINE_SUBTRACT, NSHVC_LINE_HALF, NSHVC_LINE_USE_FIXED, NSHVC_LINE_BLEND_LAYERS, NSHVC_LINE_CLIP, NSHVC_LINE_PREVENT,
    NSHVC_LINE_MOSAIC = 64,         /* + layer */
    NSHVC_LINE_TILE_SIZE = 68,      /* + layer */
    NSHVC_LINE_WIN_USE = 72,        /* + BG1-4, sprites, colour */
    NSHVC_LINE_MASK_MAIN = 80,      /* + BG1-4, sprites */
    NSHVC_LINE_MASK_SUB = 88,       /* + BG1-4, sprites */
    NSHVC_LINE_SPRITES_MAIN = 96, NSHVC_LINE_SPRITES_SUB = 97,
    NSHVC_LINE_SCROLL_X_SUB = 100,  /* (6.10) + layer: nshvc_layer.scroll_x_sub from the line */
    NSHVC_LINE_SCROLL_Y_SUB = 104,  /* (6.10) + layer: nshvc_layer.scroll_y_sub from the line */
    NSHVC_LINE_BRIGHTNESS_SUB = 108,    /* (6.13) nshvc_screen.brightness_sub from the line */
    NSHVC_LINE_DRAW_LIST = 112,     /* (6.38) + layer: nshvc_layer.draw_list_place from the line */
    NSHVC_LINE_PALETTE = 256        /* + entry: a 15-bit BGR colour, as nshvc_palette_write's; entries past 255 too (6.8) */
} nshvc_line_field;
void nshvc_line(uint32_t line, nshvc_line_field field, int32_t value);
void nshvc_line_from(uint32_t line, int32_t column, nshvc_line_field field, int32_t value);
void nshvc_lines(uint32_t first, uint32_t count, nshvc_line_field field, const int32_t *values);
/* (6.38) the fixed colour as a smooth fade down the picture, in place of fixed_bgr15 and NSHVC_LINE_FIXED on these
   lines: a colour a line, that of the line's middle, and between two middles the window's own pixels go from one to the
   other. Each channel is in 32nds of a 5-bit step, 0 to 992 (31 whole steps). Two lines beside each other always fade
   into one another; a hard edge is where the lines given end. */
#define NSHVC_FADE(r, g, b) ((uint32_t)(r) | (uint32_t)(g) << 10 | (uint32_t)(b) << 20)
void nshvc_fixed_fade(uint32_t first, uint32_t count, const uint32_t *colours);
/* (6.39) a fixed colour that goes by steps from line to line (NSHVC_LINE_FIXED, with NSHVC_LINE_SUBTRACT), as the shade of a
   menu's window, drawn as the smooth shade the steps stand for, at the window's own pixels: never more than half a step from
   what the game gave. `most`: how many steps of 32 two lines beside each other may be apart in one shade; what is further
   apart is an edge and stays one. 0, as it is at first: the steps are drawn as they are, but under Cathode, which
   has shades of single steps smooth in any case. Kept until the next call. */
void nshvc_shades_smooth(uint8_t most);

/* ---- display and the window ------------------------------------------------------- */

typedef struct nshvc_display {
    int32_t width, height;          /* the window's pixels */
    float   safe_left, safe_top, safe_right, safe_bottom;   /* in pixels */
    float   refresh_hz;             /* 0: not known */
    float   scale;                  /* (6.9) the window's pixels per system point on the display it is on now: 2 on a Retina Mac;
                                       1 where the system has no such idea. Changes when the window moves to a display of
                                       another scale or the player changes the setting; the window's pixels, the picture and
                                       the safe area keep their meaning */
    uint8_t keyboard;               /* the player has a hardware keyboard */
    uint8_t full_screen;            /* (6.5) the window fills its display, or is going to */
    uint8_t full_screen_switch;     /* (6.5) nshvc_full_screen can switch it (the desktop hosts) */
} nshvc_display;
nshvc_display nshvc_display_info(void);
/* (6.5) the window full screen (on) or a window (off), as the player's own
   switch does it (macOS's View menu, F11 and Alt+Enter on Windows and Linux).
   It reads in nshvc_display_info at once; the system may take a moment to
   finish it. Nothing where full_screen_switch is 0. The window is shown once
   init returns: called in init, the game opens full screen (macOS shows the
   window, then moves it to full screen, its own way). */
void nshvc_full_screen(int on);
/* the game's UI over the picture: its image's corners top left, top right and
   bottom left, in window pixels; alpha 0-1; no image: off. RGBA images only. */
#define NSHVC_OVERLAYS 32
void nshvc_overlay_set(uint32_t id, nshvc_image i, const float corners[6], float alpha);
/* the game takes text: the system's on-screen keyboard where there is no
   keyboard; what is typed reads with nshvc_text_read, and as it was typed with
   nshvc_text_typed */
void nshvc_text_input(int on);

#ifdef __cplusplus
}
#endif
#endif
