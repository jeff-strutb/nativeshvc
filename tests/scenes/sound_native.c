/* sound_native.c: the voices heard at native quality (6.36) against what they should be.
 *
 * Voice 0 plays a looped sine wave of 16-bit PCM. NATIVE_CASE says what else is asked of it:
 *   N,PITCH[,fine]  N waves in the sample's 256 values: the tone is 32,040 * N / 256 * PITCH / 4096 Hz. With "fine"
 *            the game makes the same sound itself, in mix_fine, by nshvc_sound_curve
 *   bed      every kind of voice at once: BRR and PCM, slow and fast, noise, pitch bent by another voice, the echo:
 *            for --sound, whose bytes are the console's and may never change
 * The tone and what else is in the output are measured by sound_native.py. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "nshvc/nshvc.h"

static nshvc_sample wave, brr;
static uint32_t ticks;
static int bed, waves = 32, pitch = 0x1000, own;
static int16_t pcm[256];

static void init(void)
{
    uint8_t b[36 * 9];
    uint32_t seed = 11;
    const char *c = getenv("NATIVE_CASE");
    char fine[2];
    int i;
    if (c && !strcmp(c, "bed"))
        bed = 1;
    else if (c)
        own = sscanf(c, "%d,%d,%1[f]", &waves, &pitch, fine) == 3;
    for (i = 0; i < 256; i++)
        pcm[i] = (int16_t)lrint(12000 * sin(2 * 3.14159265358979 * i * waves / 256));
    wave = nshvc_sample_load(pcm, sizeof pcm, NSHVC_SAMPLE_PCM16, 0);
    for (i = 0; i < 36 * 9; i++) {
        seed = seed * 1103515245u + 12345u;
        b[i] = i % 9 ? (uint8_t)(seed >> 16) : (uint8_t)(9 << 4 | (i / 9 % 3) << 2 | (i / 9 == 35 ? 3 : 2));
    }
    b[0] &= 0xF3;
    brr = nshvc_sample_load(b, sizeof b, NSHVC_SAMPLE_BRR, 9 * 6);
}

static void tick(void)
{
    static const int8_t fir[8] = { 12, 33, 43, 43, 19, -2, -13, -7 };
    uint32_t v, t = ticks++;
    if (own)
        return;
    if (t == 0) {
        nshvc_sound_volume(100, 90);
        nshvc_voice_pitch(0, (uint16_t)pitch);
        nshvc_voice_gain(0, NSHVC_GAIN_DIRECT, 0x7F);
        nshvc_voice_volume(0, 100, 100);
        nshvc_voice_key_on(0, wave);
        if (bed) {
            nshvc_echo(3, 60, 50, -50, fir);
            nshvc_sound_noise_rate(29);
        }
    }
    if (!bed || t % 1600)
        return;
    for (v = 1; v < 8; v++) {
        uint32_t k = t / 1600 * 7 + v;
        if (k % 5 == 0) {
            nshvc_voice_key_off(v);
            continue;
        }
        nshvc_voice_pitch(v, (uint16_t)(0x300 + k * 0x5D3 % 0x3C00));
        nshvc_voice_adsr(v, (uint8_t)(8 + k % 8), (uint8_t)(k % 8), (uint8_t)(k % 7 + 1), (uint8_t)(k % 20));
        nshvc_voice_volume(v, (int8_t)(20 + k % 40), (int8_t)(60 - k % 90));
        nshvc_voice_options(v, k % 11 == 0, k & 1, k % 3 == 0);
        nshvc_voice_key_on(v, k % 4 ? brr : wave);
    }
}

/* as voice 0 of a case, at its volume */
static void mix_fine(float *lr, uint32_t frames)
{
    static uint32_t at;     /* in 4096ths of a value, three times over */
    uint32_t f;
    int k;
    for (f = 0; own && f < frames; f++) {
        uint32_t place = at / NSHVC_SOUND_FINE;
        const float *w = nshvc_sound_curve((float)pitch / 4096.0f, (float)(place & 4095) / 4096.0f);
        float sum = 0;
        for (k = 0; k < NSHVC_SOUND_CURVE; k++)
            sum += w[k] * pcm[((place >> 12) + (uint32_t)k - NSHVC_SOUND_CURVE_BEFORE) & 255];
        /* the voice's: its level 0x7F0 of 0x800, volume 100 of 128, the whole's 100 and 90 */
        sum *= 1.0f / 32768.0f * (0x7F0 / 2048.0f) * (100 / 128.0f);
        lr[2 * f] += sum * (100 / 128.0f);
        lr[2 * f + 1] += sum * (90 / 128.0f);
        at = (at + (uint32_t)pitch) % (256u * 4096 * NSHVC_SOUND_FINE);
    }
}

static void update(const nshvc_input *in) { (void)in; }
static void draw(float between) { (void)between; }

int main(int argc, char **argv)
{
    static nshvc_game g;
    g.title = "Native sound";
    g.id = "sound-native";
    g.update_hz = 60;
    g.init = init;
    g.update = update;
    g.draw = draw;
    g.music.hz = NSHVC_SOUND_HZ;
    g.music.tick = tick;
    if (getenv("NATIVE_CASE") && strstr(getenv("NATIVE_CASE"), ",f"))
        g.music.mix_fine = mix_fine;
    return nshvc_run(&g, argc, argv);
}
