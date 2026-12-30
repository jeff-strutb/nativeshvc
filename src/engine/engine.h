/* engine.h: what the engine's own parts share. */
#ifndef ENGINE_H
#define ENGINE_H

#include "nshvc/nshvc.h"

/* which of the engine's threads this is, as a bit for eng_on */
enum { ENG_SYSTEM = 1, ENG_GAME = 2, ENG_RENDER = 4, ENG_AUDIO = 8, ENG_JOB = 16 };
extern _Thread_local int eng_role;

/* A game's misuse of the API, naming the call and the bad value: ends the run
   in a debug build; in a release build reported once a call. */
void eng_report(const char *call, const char *fmt, ...);

/* 1 if this thread is one of `roles`, else reported */
int eng_on(const char *call, int roles);

/* run-ahead (ahead.c) */
extern int eng_ahead;           /* the step ahead that is running, from 1; 0 none */
void eng_ahead_start(const nshvc_game *g, int asked, const char *state_path, int check);
int eng_ahead_may(void);        /* the game may run ahead: what its writes replace is kept */
void eng_ahead_back(void);      /* before a real update and the end: the real world, if a step ahead stands */
void eng_ahead_updated(const nshvc_input *in, uint64_t update);     /* a real update has run */
void eng_ahead_run(const nshvc_input *real);    /* the steps ahead, after the last real update due */
uint32_t eng_ahead_done(void);  /* how many updates the world is ahead */
double eng_ahead_ms(void);
int eng_ahead_end(void);        /* 1 if --ahead-check found a difference */

/* the job pool (jobs.c) */
void eng_jobs_start(void);
void eng_jobs_stop(void);

/* the input (input.c); the host's event type is opaque here */
struct host_event;
void eng_input_start(const char *replay_path);
void eng_input_event(const struct host_event *e);
void eng_input_look(void);
void eng_input_sample(nshvc_input *in, uint64_t n, int headless);

/* the screen last drawn (picture.c) */
void eng_picture_size(int *w, int *h);
float eng_picture_aspect(void);
void eng_picture_undo(void);    /* what the steps ahead did to the picture's objects */

/* the picture shaders (picture_shader.c) */
void eng_shader_start(unsigned hz);
void eng_shader_at(uint64_t update, float between);    /* when the picture about to be composed is */

/* saves (files.c) */
void eng_files_start(void);
void eng_files_stop(void);

/* settings.txt, for whoever sets something by hand (settings.c) */
typedef enum { ENG_BEAM_AUTO, ENG_BEAM_ON, ENG_BEAM_OFF } eng_beam_asked;
eng_beam_asked eng_settings_beam(void);

/* Cathode's beam (cathode.c), said once as the game starts; until then there is none. ENG_BEAM_AUTO: wherever the display is at
   120 Hz or more, this computer having been tried. ENG_BEAM_ON: wherever a picture has two refreshes. */
void eng_beam_is(eng_beam_asked how);
/* on the game thread, before its first picture: pictures composed meanwhile are Cathode's costliest, each worked out in full */
void eng_shader_try(int on);

/* the network (net.c) */
void eng_net_start(const char *lag);    /* --net-lag's, or NULL */
void eng_net_stop(void);
int eng_net_is_open(void);              /* the game's socket is (its machines each keep to the clock) */

/* the sound (sound.c) */
void eng_sound_start(const nshvc_music *m, int headless, const char *sound_path, const char *heard_path);
void eng_sound_stop(void);
void eng_sound_advance(uint64_t updates, uint32_t update_hz);
double eng_sound_cost_ms(void);
void eng_sound_undo(void);      /* the samples the steps ahead loaded */

#endif
