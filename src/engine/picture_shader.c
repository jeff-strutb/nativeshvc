/* picture_shader.c: the picture shaders the engine has, which one the game shows its picture through, and what they all go
 * by: the game's time. */
#include "engine.h"
#include "picture_shader.h"

/* in nshvc_picture_shader's order. NULL is the plain window */
static const eng_picture_shader *const shaders[] = {
    [NSHVC_SHADER_NONE] = NULL,
    [NSHVC_SHADER_CATHODE] = &eng_cathode,
};
_Static_assert(sizeof shaders / sizeof *shaders == NSHVC_SHADERS, "a picture shader for each nshvc_picture_shader");

static const eng_picture_shader *chosen, *showed;      /* the game's; and the one the last picture was shown through */
static eng_time now;
int eng_shader_trying;

const eng_picture_shader *eng_shader_now(void) { return eng_shader_trying ? &eng_cathode : chosen; }
int eng_shader_smooths(void) { return chosen && chosen->smooths; }
const eng_time *eng_shader_time(void) { return &now; }

void eng_shader_shown(const eng_picture_shader *d)
{
    if (showed && showed != d)
        showed->stop();
    showed = d;
}

void eng_shader_try(int on)
{
    eng_shader_trying = on;
    eng_shader_shown(NULL);     /* nothing of what was tried stays on the tube */
}

void eng_shader_start(unsigned hz)
{
    int k;
    chosen = showed = NULL;
    now.update = 0;
    now.at = 0;
    now.hz = hz ? hz : 60;
    for (k = 0; k < NSHVC_SHADERS; k++)
        if (shaders[k])
            shaders[k]->start();
}

void eng_shader_at(uint64_t update, float between)
{
    now.update = update;
    now.at = ((double)update + (double)between) / now.hz;
}

static int known(nshvc_picture_shader d) { return (int)d >= 0 && (int)d < NSHVC_SHADERS; }

void nshvc_picture_shader_set(nshvc_picture_shader shader)
{
    if (!eng_on("nshvc_picture_shader_set", ENG_GAME) || eng_ahead)
        return;
    if (!known(shader)) {
        eng_report("nshvc_picture_shader_set", "unknown picture shader %d", (int)shader);
        return;
    }
    chosen = shaders[shader];
}

void nshvc_display_filter(nshvc_filter filter) { nshvc_picture_shader_set(filter); }

const char *nshvc_picture_shader_name(nshvc_picture_shader shader)
{
    return !known(shader) ? NULL : shaders[shader] ? shaders[shader]->name : "None";
}
