# zelda3 on nativeshvc

This is a complete game converted to run natively on the engine. It's a copy of [zelda3](https://github.com/snesrev/zelda3), a decompilation of The Legend of Zelda: A Link to the Past in about 80,000 lines of C. It's here so you can see what a real game looks like on nativeshvc and how it uses the API.

## Credit

The C code, data tools and decompilation are all the work of **[snesrev](https://github.com/snesrev)** and the contributors to [snesrev/zelda3](https://github.com/snesrev/zelda3). This copy is based on commit `45a149d` and keeps that project's MIT license, in [LICENSE.txt](LICENSE.txt). That license covers this folder. The engine itself is AGPL-3.0.

The game is Nintendo's. There's no ROM or game data in here.

## What was changed

The game logic is the same. I took out its imitation SNES hardware (PPU, DMA, DSP and APU), SDL front end, OpenGL code, snapshots and MSU audio, and it calls the engine directly now:

| File | What it does |
|---|---|
| `src/game.c` | The entry point: `nshvc_game`, the update and the draw |
| `src/controls.c` | The game's controls, read from the devices the engine reports |
| `src/video.c` | Tile sets, maps, and the description of each picture |
| `src/spc_player.c`, `src/audio.c` | The sound driver, on engine voices from the audio thread |
| `tests/check.c` | Hooks for checks: a picture hash, and starting a section of the game |

Section 8 of `docs/conversion-guide.md` explains how it was done.

## Build and run

You need your own USA ROM, and Python 3 with Pillow and PyYAML (`requirements.txt`). Put the ROM at `assets/zelda3.sfc`, then run this from `assets` to extract the game's data:

```bash
python3 restool.py --extract-from-rom --rom "$PWD/zelda3.sfc"
```

Move the `zelda3_assets.dat` it makes into `data/`, then run this from the root of the repository:

```bash
tools/nshvc-build macos examples/zelda3
```

You can also build for `linux`, `windows` (Direct3D 12), `windows-vulkan`, `android` and `ios`. Set `ZELDA3_ASPECT=16:9` when you run it if you want widescreen.

## Controls

The engine reports each device as it is and leaves the rest to the game. `src/controls.c` turns them into the joypad word the game reads:

| SNES | Keyboard | Controller |
|---|---|---|
| D-pad | Arrow keys | D-pad or left stick |
| B, A, Y, X | Z, X, A, S | The face buttons by place: bottom, right, left, top |
| L, R | Q, W | The shoulder buttons |
| Start, Select | Return; Shift or Tab | Menu; View |

On a touch screen, the game draws its own on-screen buttons the first time you touch it.

## What has been tested

It compiles for every platform on the engine's 6.0 renderer, but I haven't run it there yet or looked at a picture of it.

Before 6.0, I built and played it on macOS. Linux, Android, iOS (in the Simulator) and Windows (under Wine) all ran the same check and drew the same pictures. That was on the old renderer, which 6.0 replaced. `docs/native-engine-plan.md` covers what has and hasn't been run.
