# EVN-Native

Escape Velocity Nova as a native program on macOS first, then Windows, Linux, iOS and Android, with no Wine, no
emulator and no internet connection. The Windows game, EV Nova Community Edition, is statically recompiled from 32-bit
x86 to C. It runs on a portable stand-in for the Windows APIs it calls.

The plan, platform by platform, is in [docs/PLAN.md](docs/PLAN.md). That file also records where each milestone
stands and what's next.

## Status

| Milestone | State |
| --- | --- |
| M0 Discovery: metadata for CE r4 with clean gates; the whole exe translates and compiles | done |
| M1 Boot: the translated game runs with no window and reaches the main menu, saved as PNG frames | done |
| M2 First frame in a window, with mouse and keyboard | next |
| M3 Playable: flying, landing, missions, sound, music, movies, pilots, TCs | |
| M4 `EV Nova.app`: the launcher that downloads CE and builds the game on the player's Mac; signed and notarized | |
| M5 Plug-ins: the Ambrosia add-on archive converted to `.evn`, `.evo` and `.ev` files and posted; the launcher browses and downloads it | |

Later: a documented plug-in format, and **EV Edit** ([evedit.net](https://evedit.net)), a plug-in editor for
Windows, macOS and Linux. See *Plug-in files, documented, and EV Edit* in the plan.

What runs today, on macOS:
- The whole of `EV Nova.exe` (CE r4), translated to C. None of its x86 code is run.
- Stand-ins for the Windows APIs it calls, written for this project:
  - kernel32, user32, the registry and files
  - GDI and DirectDraw, in software
  - waveOut sound, over SDL3
  - the parts of GDI+ and QuickTime that it calls
- Starting up, loading the data files and drawing the main menu, with its animation. Frames go to PNG files.

## How it works

1. **Discovery.** Ghidra finds every function, switch table and jump in the exe. The result is a metadata file:
   addresses and shapes only, for one exact build of the exe.
2. **Translation.** `ev-recomp` turns each function into C that works on a 4 GB guest memory window. The game's own
   memory layout is kept as it is.
3. **The runtime.** It loads the exe into that window. Each Windows function the game imports becomes a call into
   the runtime, written for this project in C over SDL3. The game believes it is on Windows.
4. **Fonts and plug-ins.** The game names its fonts, and plug-ins and total conversions can name their own. A font
   file in `Nova Plug-ins` or `Nova Files` comes first. The classic names (Geneva, Charcoal, Times...) get open
   fonts built into the engine, so nothing needs installing. See *Fonts* in [docs/PLAN.md](docs/PLAN.md).

## Rules

- **No game bytes in this repository, ever.** No exe, no `.rez`, no music or movies, and **no generated C**:
  generated code is derived from the game. `.gitignore` covers `inputs/`, `generated/` and `build/`.
- What is committed:
  - the recompiler, the discovery scripts and the runtime
  - tests
  - open fonts
  - per-build **metadata** (addresses and shapes only), keyed by the exe's PE timestamp and SHA-256

| Build | `EV Nova.exe` SHA-256 | What it is |
| --- | --- | --- |
| `ce-r4` | `4fd5d9b4b98a0ea8ae479a582e0c353f30d75cb86816d1435cedaf591ceaef32` | EV Nova Community Edition r4: EV Nova 1.0.10 plus CE's patches, linked 2024-10-16 |

## What you need

- macOS. Development so far is on Apple silicon.
- Xcode's clang, a version with `#embed`. Apple clang 21 is what's used.
- Rust (stable), Python 3, and SDL3 from Homebrew (`brew install sdl3`).
- For discovery only: Ghidra 11.3.x (it needs Jython; Ghidra 12 has only PyGhidra) and JDK 21.
- EV Nova Community Edition: the full game,
  <https://download.escape-velocity.games/EV_Nova_Community_Edition.zip> (about 88 MB). Unzip it under `inputs/`
  (gitignored).

## Discovery

```bash
JAVA_HOME=/opt/homebrew/opt/openjdk@21/libexec/openjdk.jdk/Contents/Home python3 tools/discover.py --game "<EV Nova folder>"
```

What it does:
- Copies `EV Nova.exe` to `generated/images/<build>/EV_Nova.exe`.
- Writes `meta/EV_Nova.<build>.meta.json`.
- Leaves its reports in `generated/discovery/<build>/ev_nova/`.

If a gate fails (decode conflicts, data decoded as code, unaudited switches), read the reports, add verdicts to
`discovery/verdicts.py`, and rerun with `--reuse`. The CE r4 metadata is already committed, so this step is needed
only for a new build of the exe.

The CE exe has two code sections: the original game's `.text`, and CE's `.p_text` (petool links the patches' code
there, at `0x871000`). `discovery/codeblocks.py` gives the scripts both, and the metadata's `code` list carries both
to the recompiler.

## Translating

```bash
cargo build --release -p ev-recomp
target/release/ev-recomp recomp --meta meta/EV_Nova.ce-r4.meta.json --image generated/images/ce-r4/EV_Nova.exe --retail generated/images/ce-r4/EV_Nova.exe --out generated/c --all --stats
```

This takes about 3 seconds and writes about 190 MB of C, in 13 files.

## Building and running the boot test

```bash
python3 tools/build.py boot
```

This compiles the generated C (3 files at a time; set `EV_JOBS` to change it) and the runtime, and links
`build/boot`. The largest generated file needs about 1.6 GB of RAM to compile.

The game writes into its folder (preferences, pilots), so run it on a copy:

```bash
mkdir -p generated/run && cp -R "<EV Nova folder>" "generated/run/EV Nova"
```

```bash
cd generated/run && EVN_NOAUDIO=1 EVN_SHOT=../shots ../../build/boot "EV Nova"
```

| Variable | Effect |
| --- | --- |
| `EVN_SHOT=<folder>` | writes frames as PNG files, every `EVN_SHOT_EVERY`-th frame (default 60) |
| `EVN_NOAUDIO=1` | sound plays in silence, at the real rate |
| `EVN_MAC_FONTS=1` | uses CE's `Geneva.ttf` and `Charcoal.ttf` instead of the built-in fonts |
| `EVN_USER=<folder>` | the folder behind the guest's `C:` drive (default `./evn-user`) |
| `EVN_TRACE=1` | logs every Windows call |
| `EVN_FILELOG=1` | logs every file the game opens |

There is no window yet (M2), so the run doesn't end on its own, and Ctrl-C doesn't stop it yet. End it with
`kill -9`, or run it under `timeout -s KILL <seconds>` (GNU coreutils, `brew install coreutils`). A Windows call
that has no stand-in stops the run and names itself.

`python3 tools/build.py fonts-test` checks the font lookup on its own.

## Layout

```
crates/recomp/     the recompiler, x86 -> C
crates/evfiles/    plug-in files: .rez, resource forks, BinHex, MacBinary, AppleDouble, .evn
crates/evn-convert/ the batch converter: a folder of add-on downloads to .evn files and index.json
discovery/         Ghidra (Jython) post-scripts, codeblocks.py, verdicts.py
tools/             discover.py, build.py, imports.py, ce_names.py, nova_types.py
runtime/           what the generated C includes (guest.h, runtime.h, sse.h) and runtime.c
runtime/portable/  the Windows stand-ins: kernel32, user32, GDI, fonts, DirectDraw, waveOut, GDI+, QuickTime...
tests/             boot.c (the boot test), fonts_test.c
meta/              per-build metadata (addresses only)
third_party/       stb_truetype; the built-in fonts and their licenses
docs/              PLAN.md; plugin-format.md and plugin-types-nova.md (how plug-in files are built)
inputs/            (gitignored) downloads: the CE game folder, the CE repository
generated/         (gitignored) images, Ghidra projects, reports, generated C, test runs
```

## Credits and license

MIT-licensed; see [LICENSE](LICENSE). [NOTICE.md](NOTICE.md) covers where the code comes from and the third-party
parts. In short:
- The recompiler and discovery pipeline come from **xi-on-mac** by rubymatrix (MIT, used with its author's
  permission), by way of ffxi-native and xivlegacy-launcher.
- The game is EV Nova by ATMOS, published by Ambrosia Software.
- Its Windows fixes come from **EV Nova Community Edition** by andrews05 and FunkyFr3sh.

This project isn't affiliated with or endorsed by any of them, and it contains none of their game code or data.
