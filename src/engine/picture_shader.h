/* picture_shader.h: the picture shaders, which show the finished picture some other way than plain
 * (nshvc_picture_shader_set), and what the engine gives them. No pass over a finished window: a picture shader says how the
 * scene is to be drawn, and has it by its dots and its layers.
 *
 * To add one:
 *   its programs    in render/shaders, a directory of its own, named in build.sh after the last one there
 *   their numbers   in render/rr.h, RR_PROGRAMS and the two functions under them with them
 *   its passes      in a file here (and in CMakeLists.txt), as an eng_picture_shader
 *   its name        in nshvc.h's nshvc_picture_shader, before NSHVC_SHADERS, and at the same place in picture_shader.c's table
 * The renderers and the rest of the engine need no change. */
#ifndef ENG_PICTURE_SHADER_H
#define ENG_PICTURE_SHADER_H

#include "picture.h"

typedef struct eng_picture_shader {
    const char *name;           /* as a player is told it */
    int smooths;                /* shades a game gives in steps are drawn smooth for it (picture.c shades_smooth) */
    void (*start)(void);        /* the game's run begins */
    /* the game thread, for each picture shown through it */
    void (*plan)(rr_frame *f, const eng_picture *p);    /* before the scene is drawn: says how it is to be (eng_scene_raster, eng_scene_dots_only) */
    void (*show)(rr_frame *f, const eng_picture *p);    /* after: takes it from the window (eng_scene_divert), and draws the window (eng_shader_pass) */
    void (*stop)(void);         /* the picture after its last is shown some other way */
} eng_picture_shader;
extern const eng_picture_shader eng_cathode;
extern int eng_shader_trying;   /* eng_shader_try */

/* picture_shader.c */
typedef struct { uint64_t update; double at, hz; } eng_time;    /* the game's update, its time in seconds, and its updates a second */
const eng_picture_shader *eng_shader_now(void);     /* the game's, NULL for none */
void eng_shader_shown(const eng_picture_shader *d); /* the picture was shown through d */
const eng_time *eng_shader_time(void);              /* when the picture being composed is */

/* compose.c: the scene. In plan */
int eng_scene_between(void);    /* 0 every layer and sprite is on whole dots; else some lie between them, or are finer: 1 along the rows, 2 down them, 3 both */
int eng_scene_points(void);     /* tiles and sprites, some of them between dots, and nothing else */
void eng_scene_dots_only(void); /* the scene a texel a dot, never enlarged: only where eng_scene_between() is 0 */
void eng_scene_raster(int w, int h, int points);    /* else on a raster of w x h, the picture's view alone; points: a sample a pixel, only where eng_scene_points() */
/* The scene has a line to each row, and what is between lines makes of a line a few stretches, each the same all through. It is then
   drawn once for each, a row a line, one drawing below another; and as few places have many, in pieces: the first is the whole
   picture, with the stretches its layers make, and each other a part of it with more. `rows`: how many equal parts to take where there
   are more than ENG_PARTS stretches, at most ENG_STRETCHES. Last in plan, for points; eng_scene_raster's h is then the lines */
#define ENG_STRETCHES 10
#define ENG_PARTS 8
typedef struct {
    int first, n;               /* its drawings: the one its first stretch is, and how many */
    int equal;                  /* each is as much of the line, else as much as: */
    float part[ENG_PARTS];
} eng_piece;
void eng_scene_stretches(int rows);
/* and in show. The textures they give are for a draw's `tex` */
void eng_scene_divert(int fresh, int keep); /* the scene into a target of its own, and what lies over the window round the picture into another, at the
                                       window's pixels. fresh 0: the scene is not drawn, and the one before is still there. keep: which of RR_KEEPS targets
                                       the second is (rr_pass.keep; else 0) */
int32_t eng_scene_picture(void);    /* the first: the scene */
/* with eng_scene_stretches: where its layers cut a dot along the line into few stretches as well, the first piece is not drawn on the
   raster, but a texel a dot, once for each of those (a: where they end, in 256ths of a dot) in each stretch of its lines, one below
   another; else 0 */
typedef struct { int n, at[3]; } eng_across;
int32_t eng_scene_dots(eng_across *a);
const eng_piece *eng_scene_piece(int k, int w, int h, int only[4]);     /* and the pieces: each one's stretches, and its part of the lines on w x h. NULL past the last */
int32_t eng_scene_round(int keep);  /* the second */
typedef struct { int32_t who, under, behind; } eng_behind;      /* which layer each dot shows (alpha, from 1, in eighths), which lies behind it, and the scene there */
int eng_scene_behind(int wide, eng_behind *b);      /* the scene without the layer each dot shows, `wide` pixels along each row; 0 where it is not one of rows of tiles */
int32_t eng_scene_over(int w, int h);   /* what the game lays over the picture (its overlays, which the scene is without), premultiplied over nothing, on w x h of it; 0 nothing */
int32_t eng_scene_finer(int light, int w, int h);   /* where the picture is finer than its dots (a hires row, finer tiles), into light target `light`; 0 nowhere */
/* a pass of one draw that covers its target: light target `light`, of w x h, or the window (light < 0). Its other uniforms are 0 */
rr_cmd *eng_shader_pass(int program, int light, int w, int h, rr_uniform **u);
rr_cmd *eng_shader_more(rr_uniform **u);        /* the last pass's draw once more in it, all as it has been set so far */

#endif
