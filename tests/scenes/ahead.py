#!/usr/bin/env python3
"""ahead.py: run-ahead (6.28) against runs without it, with the world of ahead.c.

  ahead.py --program build/tests/ahead [--updates 400] [--out DIR]

The program has a renderer (a build with none makes no pictures). For 1, 2 and 3 steps ahead:
  the real world after every update, the messages to the music code, the save and the end are those of the run without;
  a picture is the run without's so many updates on, wherever the devices did not change in between;
  with every step ahead stopped, each picture is the run without's own: nothing a step did to the engine's objects is left;
  an image draw makes while the steps ahead have made some stays its own;
  --ahead-check finds no update that differs, and with a variable left out of the kept memory it does.
Exits 1 if any of it fails."""
import argparse, os, shutil, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

INPUT = """0
30 key=27
45 key=27 key=5A
46 key=27
80
81 key=5A
82
83 key=28
120 key=27 key=28
121 key=28
178 key=5A
179 key=5A key=27
240
300 key=27
301
302 key=27
303
"""


def main():
    a = argparse.ArgumentParser()
    a.add_argument('--program', required=True)
    a.add_argument('--updates', type=int, default=400)
    a.add_argument('--out')
    a = a.parse_args()
    out = a.out or tempfile.mkdtemp(prefix='nshvc-ahead-')
    os.makedirs(out, exist_ok=True)
    keys = os.path.join(out, 'keys.txt')
    with open(keys, 'w') as f:
        f.write(INPUT)
    changes = [int(line.split()[0]) for line in INPUT.splitlines()]
    bad = []

    def run(name, steps, env=None, check=False):
        d = os.path.join(out, name)
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(d)
        e = dict(os.environ, AHEAD_MUSIC=os.path.join(d, 'music.txt'), PORT_SAVEDIR=d, **(env or {}))
        c = [os.path.abspath(a.program), '--headless', '--updates', str(a.updates), '--input', keys, '--ahead', str(steps),
             '--state', os.path.join(d, 'state.txt'), '--shots', d] + (['--ahead-check'] if check else [])
        r = subprocess.run(c, env=e, capture_output=True, text=True)
        pictures = []
        for i in range(a.updates):
            p = os.path.join(d, f'{i:06d}.ppm')
            pictures.append(open(p, 'rb').read() if os.path.exists(p) else None)
        read = lambda n: open(os.path.join(d, n)).read() if os.path.exists(os.path.join(d, n)) else ''
        return dict(code=r.returncode, end=r.stdout, err=r.stderr, state=read('state.txt'), music=read('music.txt'), pictures=pictures)

    def expect(ok, what):
        print(('ok    ' if ok else 'FAIL  ') + what)
        if not ok:
            bad.append(what)

    # each run has a folder of its own, saves and all, so they go side by side
    pool = ThreadPoolExecutor(max_workers=4)
    base = pool.submit(run, 'off', 0)
    on = {n: pool.submit(run, f'ahead{n}', n, None, True) for n in (1, 2, 3)}
    stopped = {n: pool.submit(run, f'stop{n}', n, {'AHEAD_STOP': str(n)}) for n in (1, 2, 3)}
    drawn = [pool.submit(run, f'draw{n}', n, {'AHEAD_DRAW': '1'}) for n in (0, 1)]
    leak = pool.submit(run, 'leak', 1, {'AHEAD_LEAK': '1'}, True)
    base = base.result()
    expect(base['code'] == 0 and base['end'], 'the run without: ' + (base['end'] or base['err']).strip())
    expect(None not in base['pictures'], f'{a.updates} pictures')
    expect(len(set(base['pictures'])) > a.updates * 0.9, f"{len(set(base['pictures']))} of them different: the world moves")
    for n in (1, 2, 3):
        r = on[n].result()
        expect(r['code'] == 0, f"{n} ahead: exit {r['code']}; {r['err'].strip()}")
        expect(r['end'] == base['end'], f'{n} ahead: the end and the save')
        expect(r['state'] == base['state'] and r['state'].count('\n') == a.updates, f'{n} ahead: the real world after every update')
        expect(r['music'] == base['music'] and r['music'] != '', f'{n} ahead: the messages to the music code')
        # picture i is drawn after update i: run ahead with update i's devices, held
        held = [i for i in range(a.updates - n) if not any(i < c <= i + n for c in changes)]
        same = sum(r['pictures'][i] == base['pictures'][i + n] for i in held)
        expect(same == len(held), f'{n} ahead: {same} of {len(held)} pictures are those {n} updates on')
        s = stopped[n].result()
        same = sum(x == y for x, y in zip(s['pictures'], base['pictures']))
        expect(s['code'] == 0 and same == a.updates, f'{n} ahead, stopped: {same} of {a.updates} pictures are the real updates\'')
    x, y = (d.result()['pictures'] for d in drawn)
    held = [i for i in range(a.updates - 1) if i + 1 not in changes]
    same = sum(y[i] == x[i + 1] for i in held)
    expect(same == len(held) and x[100] != base['pictures'][100], f'an image made in draw: {same} of {len(held)} pictures are those 1 update on')
    r = leak.result()
    expect(r['code'] == 1 and 'updates compared' in r['err'] and r['state'] != base['state'],
           'a variable left out is caught: ' + (r['err'].strip().splitlines() or ['nothing said'])[0])
    print('ahead: ' + ('FAILED' if bad else 'ok') + f' ({out})')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
