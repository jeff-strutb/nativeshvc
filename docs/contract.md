# The contract

`docs/api.md` is the contract between your game and the engine. To see which version you're building with, check `NSHVC_VERSION_MAJOR`, `_MINOR` and `_PATCH` in `nshvc/nshvc.h`. It's currently 6.41.

- Only a **major** release can change or remove something your game uses.
- A **minor** release can add calls and settings. It can also add fields at the end of a struct, as long as leaving them zero turns them off.
- A **patch** release fixes places where the engine doesn't do what `docs/api.md` says.

If you zero a struct before filling it in, everything you don't set gets the default.
