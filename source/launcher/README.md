# V2N Launcher

A 640×480 SDL2 + LVGL launcher for vita2native. It scans a games directory,
downloads and installs titles from the NoPayStation catalog, edits per-game
settings and serves a browser-based management UI.

## Design

- Vercel-style dark system: `#000` canvas, `#050505`/`#0a0a0a` surfaces,
  `#1f1f1f` borders, white accent, gray type, 4–8 px radii.
- Tuned for the 3.5" 640×480 panel (~229 PPI): 24 px page margins, 16 px body
  text, 60–86 px rows and 20×18 px keycaps rather than desktop-sized controls.
- Geist and Geist Mono, embedded from `assets/` under the SIL Open Font License
  (`GEIST-LICENSE.txt`).
- The loader's presentation mark (`source/host/overlay-landscape.png`) is
  cropped into `loader-mark.png` with the black background converted to alpha
  and the mark tinted white. The splash shows only the mark; the bottom bar
  pairs it with the screen title.
- Screens: **home** (`VITA2NATIVE`), **download**, **options**.
- Modals: game options, game settings, download progress, delete and quit
  confirmations, about.

## Build

Initialize the submodules with `git submodule update --init --recursive`.

### macOS

SDL2 and OpenSSL 3 must be installed (`brew install sdl2 openssl@3`):

```sh
cmake -S source/launcher --preset macos
cmake --build build/launcher-macos
```

The result is `build/launcher-macos/launcher`.

### ARM64 Linux from macOS

```sh
tools/debian-sysroot.py --arch arm64   # once; --verify checks the lock
cmake -S source/launcher --preset arm64-cross
cmake --build build/launcher-arm64-cross
```

The result is `build/launcher-arm64-cross/launcher`, an aarch64 ELF for glibc
2.36. The preset links with `-s`; use a separate build directory and an empty
`CMAKE_EXE_LINKER_FLAGS` for a symbolized binary.

## Run

Run from the directory containing `launcher.toml` and `games/`:

```sh
cd ~/vita2native
./launcher
```

`launcher.toml` sets `paths.games`, `paths.loader` and `paths.storage`. Relative
paths resolve against the directory containing the file, or the working
directory when it is absent. Any `games/<TITLE_ID>/eboot.bin` is a title; an
optional `v2n.toml` supplies metadata, media and per-game settings.

`--demo` loads the sample library and catalog without touching the real games
directory. `--screenshots <dir>` renders the mockup states to PNG and exits.

### Download

The Download screen browses the shared NoPayStation `PSV_GAMES.tsv` catalog,
cached at `storage/cache/PSV_GAMES.tsv`. A installs the selected title through
the shared package pipeline into `games/<TITLE_ID>/`. A blocking modal shows
real progress; B cancels while downloading or verifying, and asks the pipeline
to finish once extraction has started. Failures and cancellations report in the
modal, and the library refreshes when an install finishes.

### Web UI

Enable it from Options. The launcher starts an HTTP server on port 8080 and
shows the URL. It serves library metadata/artwork, package import, metadata
editing and delete. Imports run in a background worker.

### Per-game settings

The game menu opens a settings modal for frame skip, render scaling, MSAA and
the bottom overlay variant (`modern`, `simple`, `none` or `stats`, cycled with
left/right or accept). Values are stored in the title's `v2n.toml` and passed to
the loader as environment flags. Deleting a game removes its directory and
`storage/savedata/<TITLE_ID>`.

## Controls

| Input | Keyboard | Controller |
| --- | --- | --- |
| Move in a list | Up, Down | d-pad up/down, left stick |
| Fast scroll | Left, Right | d-pad left/right, left stick |
| Previous / next screen | PageUp, Q, [ / PageDown, E, ] | L1, L2 / R1, R2 |
| Accept | Enter, Space | A |
| Back | Escape, Backspace | B |
| Game menu | X, Tab | X / Y |
| Jump List / Search | — | Start |
| Search text | type on the keyboard | A opens the on-screen keyboard |

B returns to home from Download and Options; on home it opens the quit
confirmation. While a download is active, B cancels it (or lets an in-progress
extraction finish).

L1/L2 and R1/R2 move to the previous/next screen from any main screen. D-pad
left/right (and the keyboard arrows) fast-scroll the focused list. On Download,
Start jumps between the list and the search field.

On Download, Up from the first list row moves focus to Sync; Up again moves to
Region, then Search. Down reverses the order and ends on the list. A on Search
opens the on-screen keyboard; arrows or the d-pad move, A types the selected
key, and the DEL/CLEAR/DONE action keys are in the bottom row. B or DONE closes
it. Physical typing still updates the query directly. A changes the region,
refreshes the catalog or installs when another control has focus.

Only SDL game controllers are accepted. A raw joystick without an SDL mapping
is ignored, so unusual pads need a game-controller mapping string.

### Input debug log

Set `V2N_LAUNCHER_DEBUG_INPUT=1` to log every recognized keyboard/controller
action and text-input event:

```sh
V2N_LAUNCHER_DEBUG_INPUT=1 ./launcher
```

Lines look like:

```text
launcher: input: keyboard Right -> Right
launcher: input: controller A -> Accept
launcher: input: controller axis 0 + -> Right
```

## Mockups

```sh
./build/launcher-macos/launcher \
  --screenshots build/launcher-macos/mockups
```

The PNGs and an `index.html` gallery are written to the output directory.

## Source layout

- `app/main.cpp` — SDL window, event loop and loader exec.
- `app/model.*` — screens, navigation, library data and download state.
- `app/download_service.*` — catalog fetch and install worker.
- `app/web_service.*` — Web UI server callbacks and import worker.
- `app/ui.*`, `app/screen_*.cpp`, `app/modals.cpp` — LVGL presentation.
- `app/theme.*`, `app/widgets.*`, `app/images.*` — design tokens and helpers.
- `config.cpp` — `launcher.toml`; `library.cpp` — title scan and metadata.
- `web_server.cpp` — HTTP routes and embedded browser assets.
- `../package/` and `../download/` — shared extraction and catalog/install core.

The launcher is excluded from the project test suite.
