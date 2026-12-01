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
| M2 First frame in a window, with mouse and keyboard: a new pilot, then into space, flying | done |
| M3 Playable: flying, landing, missions, sound, music, movies, pilots, TCs | done on macOS (opening a Mac pilot moved to M5) |
| M4 `EV Nova.app`: the launcher that downloads CE and builds the game on the player's Mac; signed and notarized | now: built and notarized; updates next |
| M5 Plug-ins: the Ambrosia add-on archive converted to `.evn`, `.evo` and `.ev` files and posted; the launcher browses and downloads it | now: Nova's archive converted; EV and EV Override plug-ins being ported for their TCs |

Later: a documented plug-in format, and **EV Edit** ([evedit.net](https://evedit.net)), a plug-in editor for
Windows, macOS and Linux. See *Plug-in files, documented, and EV Edit* in the plan.

What runs today, on macOS:
- The whole of `EV Nova.exe` (CE r4), translated to C. None of its x86 code is run.
- Stand-ins for the Windows APIs it calls, written for this project:
  - kernel32, user32, the registry and files
  - GDI and DirectDraw, in software
  - DirectSound and waveOut sound, over SDL3
  - the parts of GDI+ and QuickTime that it calls (music through AudioToolbox, movies through AVFoundation)
- The game in a window or full screen, with the mouse and keyboard: flying, fighting, landing, trading,
  missions, the bar's race movies, sound and music; EV Override and EV Classic for Nova as editions.
- `EV Nova.app` (M4): the launcher, which gets the game, makes it on the player's Mac and plays it.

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
target/release/ev-recomp recomp --meta meta/EV_Nova.ce-r4.meta.json --image generated/images/ce-r4/EV_Nova.exe --retail generated/images/ce-r4/EV_Nova.exe --out generated/c --all --stats --patches meta/EV_Nova.ce-r4.patches.json
```

This takes about 3 seconds and writes about 190 MB of C, in 13 files.
[meta/EV_Nova.ce-r4.patches.json](meta/EV_Nova.ce-r4.patches.json) holds our few changes to CE's own
instructions, each with its reason (the title's flames at 6 frames a second, not 12); the recompiler
checks each against the bytes it replaces.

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
cd generated/run && EVN_WINDOWED=1 ../../build/boot "EV Nova"
```

The game sets a full-screen mode at the desktop's size. It gets a window of its own shape instead with
`EVN_WINDOWED=1`, and the game isn't told. Alt+Enter, or Cmd+F, switches between a window and full screen.
Quit from the game's menu, or close the window (Cmd+Q). A Windows call that has no stand-in stops the run
and names itself.

| Variable | Effect |
| --- | --- |
| `EVN_WINDOWED=1` | a window instead of full screen (within 90% of the desktop, resizable) |
| `EVN_SCREEN=<w>x<h>` | the screen size the game sees, so it picks that mode (`1024x768`) |
| `EVN_SIDE_PANEL=0` or `1` | the side panel in space, overriding the setting (see *In the game* below) |
| `EVN_HOME=<folder>` | the player's folder (default `~/EV Nova`; `0`: none, and the game's own folders serve) |
| `EVN_EDITION=<name>` | the edition's folder in it (default `EV Nova`) |
| `EVN_SETTINGS=<file>` | the settings file (default `settings.json` in the player's folder) |
| `EVN_TC=<folder or .nplay>` | play a TC (as double-clicking its `.nplay` does); also the second argument |
| `EVN_SEED=<n>` | the game's clock and random numbers start at the same place each run (tests) |
| `EVN_HZ=<n>` | the display's rate that flips wait for (default the mode's, 60) |
| `EVN_INPUT=<file>` | scripted input: clicks, keys, typing and screenshots at set times (see below) |
| `EVN_SHOT=<folder>` | writes frames as PNG files, every `EVN_SHOT_EVERY`-th frame (default 60) |
| `EVN_HEADLESS=1` | draws nothing in the window: the count and the PNG files only |
| `EVN_NOAUDIO=1` | sound plays in silence, at the real rate |
| `EVN_MAC_FONTS=1` | uses CE's `Geneva.ttf` and `Charcoal.ttf` instead of the built-in fonts |
| `EVN_USER=<folder>` | the folder behind the guest's `C:` drive (default `./evn-user`) |
| `EVN_RECOMP_TRACE=1` | logs every Windows call; or a name, to log only calls whose name contains it |
| `EVN_RECOMP_FIRSTCALLS=1` | logs each Windows call the first time it's made |
| `EVN_FILELOG=1` | logs every file the game opens |
| `EVN_MSGLOG=1` | logs the keyboard, mouse and focus messages the game is sent |
| `EVN_STACKSIG=1` | logs the return addresses on the game's stack at each frame, when they change (how the screens were found) |

**Scripted input** makes a run repeatable. Each line is a time in milliseconds from the first frame (`+ms`:
after the line before) and an action, at a point on the game's screen. The actions are `click x y [right]`,
`move`, `down` and `up` (a drag), `key <name> [ms]` (an SDL key name, held 100 ms or as long as given),
`type <text>`, `shot <file>` (the frame as a PNG), `wshot <file>` (what the window shows), `log` and `quit`.
`cclick`, `cmove`, `cdown` and `cup` take a point on the whole canvas instead: the game's screen with the side
panel and the margins around it, where the runtime's own buttons are. A run that restarts the game (a plug-in
change) goes on with `EVN_INPUT_RESTART` (`a;b`: script `a` after the first restart, `b` after the next).
A scripted run leaves the player's screen alone: its window doesn't take the focus, and the real mouse and
keyboard are ignored. [tests/m2-new-pilot.txt](tests/m2-new-pilot.txt) makes a pilot and flies:

```bash
cd generated/run && EVN_HOME=../home-test EVN_SCREEN=1024x768 EVN_WINDOWED=1 EVN_NOAUDIO=1 \
  EVN_INPUT=../../tests/m2-new-pilot.txt ../../build/boot "EV Nova"
```

It needs no pilot called "Test Pilot" in the edition's `Pilots` (`~/EV Nova/EV Nova/Pilots`); the game asks
before replacing one. A test run keeps out of the player's folder with `EVN_HOME=../home-test`.

## In the game

The runtime adds a few things to Nova, drawn in the game's own art, fonts and colors (a TC's or a plug-in's
own win):
- **A side panel on a wide screen** (when there is room for 1024 + the status bar): in space, the game's
  picture moves right and the status bar's art fills the left, mirrored, so your ship is at the screen's
  center. It has shortcuts that press the keys you bound. On the menus the picture is centered.
- **Settings and Controls**, at the bottom of the status bar and the main menu's bottom right: window or full
  screen, the side panel, sound; and the keys as you've bound them. The game pauses while they're up.
- **Plug-ins** beside Open Pilot: what's loaded, **Load Plug-ins** to pick from the edition's `Plugins`
  folder, and **Unload**. A change restarts the game, which comes back with the same pilot.

Each edition (EV Nova, or a TC: EV Classic, EV Override) has its own folder in the player's folder, with
`Plugins/`, `Pilots/` and `edition.json` (the plug-ins chosen). A TC sits inside its edition's folder as
downloaded (`~/EV Nova/EV Classic/EV Classic for Nova/`); `EVN_EDITION="EV Classic"` plays it.

Plug-ins and TCs can stay zipped: a `.zip` reads as a folder (`runtime/portable/vfile.c`, with its own
inflate), so `Plugins/Orange Menu.zip` is a plug-in and `EV Classic/EV Classic for Nova.zip` a TC, as
downloaded. Nothing is unpacked; a member is decoded into memory when the game opens it. A Mac plug-in
whose data is in resource forks still needs converting first (see *Plug-in files*). The chosen plug-ins
are mounted into the game's `Nova Plug-ins` one by one, from wherever they are (no links), and a folder
lists in the order NTFS gives, which is the order Nova loads plug-ins in, on every host. [tests/shell-wide.txt](tests/shell-wide.txt),
[tests/shell-plugins-1.txt](tests/shell-plugins-1.txt) (with `python3 tools/test_plugins.py`) and
[tests/shell-1080.txt](tests/shell-1080.txt) check them; [tests/m3-ev-classic.txt](tests/m3-ev-classic.txt)
plays EV Classic for Nova, [tests/m3-ev-override.txt](tests/m3-ev-override.txt) EV Override for Nova,
[tests/m3-nova.txt](tests/m3-nova.txt) lands in Nova, and [tests/m3-combat.txt](tests/m3-combat.txt)
and [tests/m3-fight.txt](tests/m3-fight.txt) fight, [tests/m3-board.txt](tests/m3-board.txt) boards a
disabled ship, [tests/m3-gamble.txt](tests/m3-gamble.txt) bets on a race in the bar and plays its
movie, and [tests/m3-mission.txt](tests/m3-mission.txt)
plays Nova's first mission from offer to completion: `python3 tools/traffic_plugin.py` makes them a
test plug-in that starts a new pilot in a system with only one kind of ship about (each script's
header gives the options).

The game is told a screen width that's a multiple of 4 (it draws its picture sheared otherwise, at 1366 for
one); the columns left over go to the side panel, or the margins.

`python3 tools/build.py fonts-test` checks the font lookup on its own, and `python3 tools/build.py vfs-test`
the guest's paths, mounts and zips (it writes a test zip with Python's `zipfile`). With
`EVN_CS_DIR` set to a folder on a case-sensitive disk, it also checks that names match in any case,
as on Windows.

## The app (M4)

`EV Nova.app` is the launcher (`launcher/`, Tauri 2). It holds no game code: it gets EV Nova (the player's own
folder, or Community Edition downloaded from the list in `launcher/mirror.json`, checked by SHA-256), identifies
its `EV Nova.exe` against [meta/builds.json](meta/builds.json), translates it in process, and compiles the
game module (`ev_game.dylib`, [runtime/xi_game.h](runtime/xi_game.h)) with the Mac's clang, or zig, which it
downloads when there's no compiler. On this Mac that takes about 75 seconds. Then it plays: the game host
(`ev-host`, inside the app as `EV Nova Game.app`) loads the module. The Play screen picks the edition (EV Nova,
EV Override, EV Classic, downloaded when first picked, or any other TC in `~/EV Nova`) and its plug-ins.

```bash
python3 tools/build.py host       # the host for this Mac (build/ev-host), linked against Homebrew's SDL3
python3 tools/build.py module     # the module from build/gen's objects (build/ev_game.dylib)
EVN_MODULE=../../build/ev_game.dylib ../../build/ev-host "EV Nova"    # from generated/run, like build/boot
```

The launcher, from a terminal, without its window (`EV_LAUNCHER_DATA` keeps a test away from the app's own
data folder):

```bash
cd launcher/src-tauri && CARGO_TARGET_DIR=../../build/launcher-target cargo build --offline
EV_LAUNCHER_DATA=generated/launcher-data build/launcher-target/debug/ev-nova --make-game "generated/run/EV Nova"
```

The app, Universal (Apple silicon and Intel, macOS 11 and later), signed with a Developer ID; `--notarize
<profile>` sends it to Apple's notary service and staples it:

```bash
python3 tools/package_mac.py --sdl-framework build/deps
```

`build/deps` holds `SDL3.framework` from SDL's own macOS release (the `macos-arm64_x86_64` folder of
`SDL3-3.4.x.xcframework`). `launcher/icon.swift` draws the icon (original art).

## Layout

```
crates/recomp/     the recompiler, x86 -> C (also a library: the launcher translates in process)
crates/evfiles/    plug-in files: .rez, resource forks, BinHex, MacBinary, AppleDouble, .evn
crates/evn-convert/ the batch converter: a folder of add-on downloads to .evn files and index.json
launcher/          EV Nova.app: the Tauri launcher (src-tauri/), its window (ui/), mirror.json, icon.swift
discovery/         Ghidra (Jython) post-scripts, codeblocks.py, verdicts.py
tools/             discover.py, build.py (boot, host, module), package_mac.py (the app), imports.py, ce_names.py,
                   nova_types.py, test_plugins.py
runtime/           what the generated C includes (guest.h, runtime.h, sse.h), runtime.c, and the game as a module
                   (xi_game.h, xi_module.c; portable/xi_load.c is the host's side)
runtime/portable/  the Windows stand-ins: kernel32, user32, GDI, fonts, DirectDraw, waveOut, GDI+, QuickTime...;
                   shell.c, what the runtime adds in the game (side panel, Settings, Controls, plug-ins)
tests/             boot.c (the boot test), fonts_test.c, vfs_test.c; m2-new-pilot.txt, m3-*.txt and shell-*.txt
                   (scripted input)
meta/              per-build metadata (addresses only), builds.json (the exes the launcher knows), patches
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
- The game is EV Nova by Matt Burch and ATMOS, published by Ambrosia Software: first for Mac OS 9 and Mac OS X,
  then for Windows, which ATMOS helped bring it to.
- Its Windows fixes come from **EV Nova Community Edition** by andrews05 and FunkyFr3sh.

This project isn't affiliated with or endorsed by any of them, and it contains none of their game code or data.
