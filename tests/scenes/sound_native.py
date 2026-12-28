#!/usr/bin/env python3
"""sound_native.py PROGRAM DIR: the native sound (6.36) measured. Runs PROGRAM (sound_native.c) and checks that

- a voice's tone, at any pitch, is as loud as the DSP's bell makes it, also above the 16 kHz that the console's 32,040
  samples a second can hold, and that nothing else is there: no tone folded back, no mirror image of the sample's own;
- a slow voice keeps what the console gives of the bell's own colour below 16 kHz;
- a game's own voice in mix_fine, read by nshvc_sound_curve, is the same as the engine's.
Exits 1 when one is not so."""
import array, concurrent.futures, math, os, re, subprocess, sys

RATE, HEARD = 32040, 48000
program, folder = sys.argv[1], sys.argv[2]
os.makedirs(folder, exist_ok=True)
text = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../src/engine/sound.c')).read()
gauss = [int(v) for v in re.search(r'gauss\[512\] = \{(.*?)\}', text, re.S).group(1).split(',') if v.strip()]


def bell(f):
    """how much of a tone of f cycles a value the DSP's bell lets through"""
    s = lambda f: sum((1 if i == 0 else 2) * gauss[511 - i] * math.cos(2 * math.pi * f * i / 256) for i in range(512))
    return abs(s(f) / s(0))


def level(x, rate, f):
    """the tone's amplitude in x, by a window that lets nothing past from a few Hz off"""
    n, a, b, w = len(x), 0.0, 0.0, 0.0
    for i, v in enumerate(x):
        u = 2 * math.pi * i / n
        h = 0.35875 - 0.48829 * math.cos(u) + 0.14128 * math.cos(2 * u) - 0.01168 * math.cos(3 * u)
        a += v * h * math.cos(2 * math.pi * f * i / rate)
        b += v * h * math.sin(2 * math.pi * f * i / rate)
        w += h
    return 2 * math.hypot(a, b) / w


def run(case):
    waves, pitch, fine = case
    name = '%d,%d%s' % (waves, pitch, ',f' if fine else '')
    path = os.path.join(folder, name.replace(',', '_'))
    subprocess.run([program, '--headless', '--updates', '60', '--sound', path + '.raw', '--sound-heard', path + '.heard'],
                   env=dict(os.environ, NATIVE_CASE=name), check=True)
    out = []
    for end, rate in (('.heard', HEARD), ('.raw', RATE)):
        a = array.array('h', open(path + end, 'rb').read())[0::2]
        out.append([v / 32768 for v in a[len(a) // 4:len(a) // 4 + 16000]])
    heard, console = out
    own, r = waves / 256, pitch / 4096
    tone, full = own * r * RATE, 12000 / 32768 * (0x7F0 / 2048) * (100 / 128) ** 2
    want = full * bell(own)
    got = level(heard, HEARD, tone)
    said = ['%-14s tone %5.0f Hz: %6.2f dB, should be %6.2f' % (name, tone, 20 * math.log10(got / full), 20 * math.log10(want / full))]
    # past hearing, from 20 kHz on, the way to the device's 48,000 Hz begins to close
    bad = abs(20 * math.log10(got / want)) > (0.5 if tone < 20000 else 3)
    # the sample's mirror images; what the console folds of each and of the tone
    for image in (1 - own, 1 + own):
        f = image * r * RATE
        if f < 15000:           # the console's own colour: kept
            a, b = level(heard, HEARD, f), full * bell(image)
            if b > full * 1e-3:
                said.append('  the bell\'s %5.0f Hz: %6.2f dB, should be %6.2f' % (f, 20 * math.log10(a / full), 20 * math.log10(b / full)))
                bad |= abs(20 * math.log10(a / b)) > 1
        elif f < 23000 and f > 18000:
            a = level(heard, HEARD, f)
            said.append('  mirrored at %5.0f Hz: %6.1f dB' % (f, 20 * math.log10(a / got + 1e-9)))
            bad |= a > got * 10 ** (-45 / 20)
    for f in (tone, (1 - own) * r * RATE):
        folded = abs((f + RATE / 2) % RATE - RATE / 2)
        if f > RATE / 2 and abs(folded - tone) > 50 and folded > 50:
            a, b = level(heard, HEARD, folded), level(console, RATE, folded)
            said.append('  folded to %5.0f Hz: %6.1f dB, the console\'s mix %6.1f' % (folded, 20 * math.log10(a / got + 1e-9), 20 * math.log10(b / got + 1e-9)))
            bad |= a > got * 10 ** (-45 / 20)
    return said + ['  WRONG'] * bad, bad


# waves in 256 values, pitch: low and high tones, slow to four times as fast; then a game's own voice
cases = [(w, p, False) for w, p in ((16, 0x1000), (64, 0x1000), (108, 0x1000), (64, 0x2C00), (100, 0x1C00), (100, 0x1900),
                                    (32, 0x3FFF), (43, 0x3F00), (64, 0x0800), (100, 0x0D00), (90, 0x0600))]
cases += [(w, p, True) for w, p in ((64, 0x1000), (64, 0x2C00), (64, 0x0800))]
if __name__ == '__main__':
    with concurrent.futures.ProcessPoolExecutor(6) as pool:
        results = list(pool.map(run, cases))
    for said, _ in results:
        print('\n'.join(said))
    wrong = sum(bad for _, bad in results)
    print('%d cases, %d wrong' % (len(cases), wrong))
    sys.exit(wrong != 0)
