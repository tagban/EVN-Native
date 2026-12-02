# EV Nova, native everywhere: the plan

Escape Velocity Nova running as a native program on **macOS**, **Windows**, **Linux**, **iOS/iPadOS**
and **Android**: no Wine, no emulator, no internet connection, no ads. One codebase for all five.

## What already exists

| Piece | What it is | What we take from it |
| --- | --- | --- |
| **EV Nova Community Edition r4** ([andrews05/EV-Nova-CE](https://github.com/andrews05/EV-Nova-CE), andrews05 and FunkyFr3sh) | Patches to Windows EV Nova 1.0.10, built with petool. Registration removed, any resolution, UI scaling, GDI+ image scaling, map borders up to 1920×1080, particle cap 100,000, Wine fixes, unencrypted pilots, TC folders (`.nplay`), debug mode. | The program we translate is CE's `EV Nova.exe`, so every CE fix comes along. Its `sym.cpp` names 27 game functions, 33 globals and the 293 import slots, and `inc/nova.h` describes the drawing structures. These become labels for debugging; discovery doesn't need them. |
| **WineNova** (escape-velocity.games) | The Windows game inside Wine, for Macs. | Nothing. This project replaces it. |
| **Our recompiler and runtime** (xivlegacy-launcher, ffxi-native, from xi-on-mac) | Ghidra discovery → per-build metadata → 32-bit x86 to C → a portable Win32 runtime. It runs FFXI and FFXIV 1.0 natively on macOS. | The recompiler (`crates/recomp`), the discovery scripts, and the runtime's kernel32, files, registry, threads, user32 and input pieces. xivlegacy-launcher is the template because it translates an `.exe`, as we need here. |

Registration and high resolutions are already solved by CE. What's missing is a native build. The
work below delivers that, then adds smoothness and the new platforms.

## The approach

```
EV Nova.exe (CE r4)                                   a native program per platform
   │                                                    ▲
   ├─ Ghidra discovery                                  │ compiled with clang / MSVC / NDK
   │      → meta/EV_Nova.<build>.meta.json              │
   │        (addresses and shapes only, no game bytes)  │
   └─ recompiler: every function → C  ─────────────────┤
                                                        │
      runtime: guest memory, x87, Win32 stand-ins  ─────┤
      platform layer: SDL3 (window, GPU, audio, input) ─┘
```

- The translation is done ahead of time, and the device runs ordinary compiled C. There's no JIT,
  which is what makes iOS possible, and no x86 emulation at run time.
- EV Nova is a 2D game. It draws each frame in memory (DirectDraw surfaces, plus GDI onto DIB
  sections), and the GPU only shows and scales that frame. So one renderer is enough: SDL3's GPU
  API, which runs on Metal (Apple), Direct3D 12 or Vulkan (Windows), Vulkan (Linux, Android). FFXI
  needed a translated 3D pipeline for each back end. Nova doesn't.
- SDL3 already runs on all five platforms and is installed here (3.4.16). The FFXI runtime uses it
  for audio and input.

## What the runtime has to provide

From the CE r4 import table (13 DLLs, about 420 functions), plus the libraries the game loads by
name while it runs:

| Area | What the game uses | Replacement | New or reused |
| --- | --- | --- | --- |
| Kernel, registry, C library | kernel32 (152), advapi32 (13), msvcrt (50, CE's code) | k32, kobj, vfs, reg, gthread | reused; msvcrt is new and small |
| Screen | DirectDraw, loaded by name: `DirectDrawCreate`, surfaces, `Blt`, `Lock`, `Flip` | surfaces in memory; the finished frame goes to an SDL3 GPU texture | new, simple |
| Drawing and text | GDI (72): DIB sections, `BitBlt`/`StretchBlt`, regions, clipping, paths, palettes, `TextOutA`/`DrawTextA`, fonts | a software GDI; text drawn with stb_truetype from open fonts built into the engine, so every platform draws identical pixels (see *Fonts*) | **new, the largest piece** |
| Image scaling (CE) | GDI+ (11): `GdipDrawImageRectRectI`, interpolation modes | a scaled draw with filtering and dithering | new, small |
| Windows and messages | user32 (87): window, message loop, cursor, hooks, timers, `DialogBoxIndirectParamA` | user32 on SDL3 | reused, with dialogs added |
| Sound | winmm `waveOut*` (11), DirectSound loaded by name | SDL3 audio | partly reused |
| Keys and mouse | DirectInput loaded by name, `GetKeyState`/`GetAsyncKeyState` | dinput and input on SDL3 | reused |
| Music and movies | QuickTime for Windows (`QuickTime.qts`, loaded by name): `Nova Music.mp3` (7.8 min) and `Race 1–4.mov` (MPEG-4 Video, 768×384, about 4.5 s each, the bar's Gamble) | music: dr_mp3 on every platform. Movies: the platform's decoder (AVFoundation, Media Foundation, MediaCodec, libavcodec). macOS decodes both (AudioToolbox, AVFoundation). | new |
| Open pilot | comdlg32 `GetOpenFileNameA` | SDL3 file dialog on desktop; the document picker on mobile | new, small |
| Network | wsock32 (19, by ordinal) | always off | stubbed |
| Still to check | RichEdit (`RICHED20.DLL`), `MSIMG32.DLL`, `opengl32`, `iconv.dll` | find what calls them during discovery; most are likely unused | to check |

## Platforms, in order

### 1. macOS (first)

| Milestone | Done when |
| --- | --- |
| M0 Discovery | metadata for CE r4 with the gates clean: no decode conflicts, no data mistaken for code, every switch audited |
| M1 Boot | the whole program translated, running with no window, reaches the title screen and writes it to a PNG |
| M2 First frame | DirectDraw and GDI draw the title screen in a window, with the fonts right |
| M3 Playable (done, the owner's call, 2026-12-01; opening a Mac pilot moves to M5, with the other Mac files) | new pilot, fly, fight, land, trade, outfit, missions, hyperspace, save and load; sound, music, intro movies; an existing Windows or Mac pilot opens; a TC runs through `.nplay` |
| M4 The app (now, alongside M5: built and notarized; updates open: *Where M4 stands*) | `EV Nova.app` is the launcher (see *The launcher*): first run gets the game and builds it, later runs play it and update it; pick your EV and its plug-ins, read from zips in place. Universal (Apple silicon and Intel); Retina, full screen, Cmd-Q; Developer ID signed and notarized |
| M5 Plug-ins (now, alongside M4; the porting tracker is on evedit.net, from the converter's `porting.json`) | the Ambrosia add-on archive converted to `.evn`, `.evo` and `.ev` files (Mac Nova plug-ins and original EV and EV Override plug-ins included) and posted with an index, replacing `Convert Plug-ins.exe`; the launcher browses and downloads it, and converts the simple formats players bring; drag a plug-in or TC onto the app to install it |

### 2. Smoothness (every platform, measured on the Mac first)

1. **Measure before changing anything.** Measure the game's tick rate, the spread in frame times, and
   where its own pacing (`Sleep`, `timeGetTime`) jitters. FFXI's lesson: `Sleep(1)` loops and macOS
   thread priorities caused most of its stutter.
2. **Frame pacing.** Present on the display's refresh (vsync) and use high-resolution waits.
3. **More frames than ticks.** Draw at 60/120 Hz and interpolate ships, shots and the starfield
   between game ticks. This needs the simulation loop mapped (CE's names help). It ships as a
   setting until it's proven.
4. **Scaling.** Sharp whole-number scaling, or a smooth filter. Any resolution and aspect ratio
   (CE's dynamic resolution stays).
5. **Input delay.** Read input right before each game tick.

### 3. Windows

- The same native code, built as a 64-bit Windows program. There's no `ddraw.dll`, no
  `QuickTime.qts`, and no 32-bit cracked exe, which should end most of the Windows Defender false
  positives. Signing the exe would end the rest.
- Rendering through SDL3 GPU: Direct3D 12, falling back to Vulkan.
- An installer and a portable zip.
- Today's CE build stays the 32-bit option. Any pacing fixes we find could also be offered to CE as
  patches, if andrews05 and FunkyFr3sh want them.
- **Started (2026-12-01).** The runtime's Windows platform layer is `plat_win.c` (the author's own, from
  their FFXI client), beside `plat_posix.c`; `tools/build.py host|module --target x86_64-windows-gnu`
  cross-builds `ev-host.exe` and `ev_game.dll` with zig on the Mac, against SDL3 3.4.16's mingw
  package in `build/deps/` (not in git). The host's crash report on Windows is a vectored handler
  (a doomed guest thread ends there, as `SIGSEGV` does on POSIX) and an unhandled-exception filter.
  - **Checked under Wine** (Apple's Game Porting Toolkit, Wine 7.7, SDL's offscreen video): it
    boots, draws the main menu at 60 frames a second, takes clicks and keys, enters the ship and
    flies (Ryll, with its fight; the landing clearance answers), runs a minute and more, and quits
    cleanly (`ExitProcess(0)`, exit 0). Under Wine and Rosetta it draws 46 frames a second in
    space, so `m3-gamble.txt`'s timings don't fit it. The host's log is unbuffered on Windows,
    whose C library has no line buffering. A real Windows machine is the next check.
  - **Editions and plug-ins on Windows** (2026-12-01): the shell's editions were POSIX only; now
    they're everywhere, with `USERPROFILE\EV Nova` when there's no `HOME`. Windows has no exec, so
    a restart with new plug-ins is a new process: the host the launcher starts runs the game in a
    child process (a job object ends it with the host) and starts it again when it ends with
    `SHELL_RESTART_EXIT` (75), moving a scripted run on to its next script. Under Wine,
    `shell-plugins-1.txt` to `-3.txt` pass: Orange Menu chosen, the game restarted with it loaded
    (the menu orange), unloaded, restarted again, exit 0. The host's manifest
    (`runtime/portable/ev-host.manifest`) makes its code page UTF-8, so the environment, the
    command line and `fopen` speak UTF-8 as `plat_win.c` does (a `C:\Users\José` works), and
    marks it DPI aware. Checked under Wine: EV Override, the TC edition, from a home folder named
    `home-wüñ1`, shows its own main menu with its font (Sillycon), pilot and two plug-ins.
  - The launcher builds for Windows (`cargo check --target x86_64-pc-windows-gnu`, with zig as its
    C compiler and `zig rc` for the icon): Explorer for folders, the browser for pages, `%APPDATA%`
    for its data, `USERPROFILE` for `EV Nova`, no console windows for the compiler and the game,
    and the computer's memory from PowerShell for how many files compile at once.
  - The launcher's Windows `.exe` cross-builds and links here too (`cargo zigbuild --target
    x86_64-pc-windows-gnu`). Its window needs WebView2, which Wine hasn't, but its terminal mode
    runs under Wine: `--identify` knows CE r4 by its SHA-256, `--invoke archive` reads the live
    archive, and `--invoke archive_install {"id":"1170"}` put the plug-in in
    `EV Nova\Plugins` and turned it on; the Windows game then started with it chosen (the game
    itself read its files only once plug-ins were laid flat: see "Folders inside `Nova Plug-ins`").
    Checked again after that fix: the Windows launcher installed item 1229 (`good cheats.evn`, three
    `.rez` files) from the live archive, and the Windows game opened all three. `tauri.windows.conf.json` makes an NSIS installer (per user, no
    administrator) with `ev-host.exe` and `SDL3.dll` beside the launcher; `tauri.linux.conf.json`
    an AppImage and a `.deb`, with `ev-host` and `libSDL3.so.0` in its resources, where the
    launcher now also looks for the host.
  - **Music and movies on Windows** (2026-12-01): Media Foundation's Source Reader, which Windows
    has (`music.c`'s Windows decoder, `movie_win.c`, and `mf_common.h` for what they share). The
    music is decoded to 16-bit PCM and resampled by SDL; a movie's frames come as RGB32 from the
    reader's own video processing. A file inside a zip is copied to the temporary folder first.
    Checked under Wine (GStreamer behind its Media Foundation): `Nova Music.mp3` decodes (469.0 s),
    and the bar's race (`Race 4.mov`, 768 × 384, 4.53 s) plays with its result after it.
  - **Scripted runs under Wine** lost their script a second in, now and then: `EVN_INPUT` was kept
    as `getenv`'s pointer, which goes stale when anything in the process sets a variable (it began
    with Media Foundation's music). It's copied now (`EVN_SHOT` too), and the script is loaded once and run by one
    thread at a time. Six runs in a row pass where every other one failed.
  - **Installers built by GitHub Actions** (2026-12-01, `.github/workflows/desktop.yml`, run by
    hand or by a `v*` tag). Its `release` job (a `v*` tag's run, or one by hand with `release`
    set) adds them to that GitHub release as `EV-Nova-<version>-windows-setup.exe`, `-linux.AppImage`
    and `-linux.deb`, the names the launcher's update check looks for; v0.1.1 has them (run
    46792549582), with its notes calling them previews. Windows `EV Nova_0.1.1_x64-setup.exe` (NSIS, 6.1 MiB,
    not code-signed, so SmartScreen warns), Linux `EV Nova_0.1.1_amd64.AppImage` (84 MiB) and
    `.deb` (8.5 MiB), in run 46787197957. zig on GitHub's Windows machines can't find Windows'
    import libraries for synchronization, mfplat, mfreadwrite and ole32, so the host loads
    WaitOnAddress and Media Foundation when first used and imports only kernel32, SDL3 and the C
    runtime (rechecked under Wine: music and the race movie).
  - **Works on real Windows** (2026-12-02): the owner installed v0.1.2 on their Windows PC, and Make
    the game (zig downloaded by the launcher) and play worked ("Working on Windows well for the
    0.1.2"), and so did plug-ins and all three editions, EV Nova, EV Override and EV Classic
    ("Tested plugins, loading all 3 versions"). 0.1.1 had stopped at Make the game's Mac wording.
  - Still to do: a test on a real Linux desktop.

### 4. Linux

- x86_64 and aarch64 builds on SDL3 (Vulkan, falling back to OpenGL), for Wayland and X11.
- File names match in any case, as on Windows (done in `vfile.c`; see *Names in any case*).
- Flatpak, AppImage and `.deb`. On the Steam Deck: a controller layout, and Game Mode through
  "Add a Non-Steam Game".
- **Started (2026-12-01).** The runtime compiles for x86_64 and aarch64 Linux, and
  `tools/build.py host --target x86_64-linux-gnu` links `ev-host` against SDL3 3.4.16 (from
  `build/deps/`, with `libSDL3.so.0` beside it, found through `$ORIGIN`). The launcher opens
  folders and pages with `xdg-open` and keeps its data in `$XDG_DATA_HOME` (else
  `~/.local/share`). Not run yet: this Mac has no Linux machine; a Lima VM would need an image
  download (ask first).
- **Music and movies on Linux** (2026-12-01): GStreamer, loaded when first needed (`dlopen`, so
  nothing to vendor or download, and the game runs silent without it, saying so in its log):
  `music.c`'s Linux decoder and `movie_gst.c`, sharing `gst_common.h`. Decodebin does the work, so
  it plays what the system's GStreamer can: MP3 with the "good" plug-ins, the movies' MPEG-4 with
  `gstreamer1.0-libav`, which the `.deb` recommends. Checked on this Mac, compiled for x86_64
  against the GStreamer that Apple's Game Porting Toolkit carries (`EVN_GST_DIR`): `Nova
  Music.mp3` decodes (469.0 s), each race movie gives its frames (768 × 384, about 113, colours
  right), a movie that goes back to its start plays again, a movie and the music read from inside
  a zip (in another case) play and their temporary copies are removed, and with no GStreamer
  there's one line in the log and no crash. dr_mp3 isn't needed after all.

### 5. iOS/iPadOS and Android (planned now, built once desktop is playable)

**Offline by construction:**

- No network code is linked.
- The Android manifest has no `INTERNET` permission, so being offline can be checked, not just
  promised.
- iOS privacy label: "Data Not Collected".
- No ads, analytics, accounts or in-app purchases.

| Topic | Plan |
| --- | --- |
| Code | The same translated C, runtime and SDL3 layer. Phones have no compiler, so mobile builds ship prebuilt (see *Rights*). |
| Memory | The runtime reserves a 32-bit guest address window. On phones we shrink it to what Nova actually uses (the program image ends near `0x00BF0000`, plus the heap), measured on desktop first. |
| Screen | Nova's dialogs are sized for a mouse and 640×480 or more. iPad first, since it fits as is. Phones get CE's UI scaling plus zoomable dialogs. |
| Controls | Touch: steering stick or tap-to-turn, plus thrust, fire, secondary, target, land, jump and map buttons, all movable. In dialogs, a tap is a click and a long press shows info. The on-screen keyboard is used for names. Full gamepad support (MFi, Xbox, PlayStation), and hardware keyboards on iPad. |
| Data | The game files are bundled in the app (about 150 MB). Plug-ins and TCs come in through Files (iOS document picker, Android Storage Access Framework). Pilots live in app storage and show in Files for backup. |
| Life cycle | Pause when sent to the background, and save safely if the OS ends the app. |
| Stores | Apple and Google both require rights to all content (see *Rights*). Outside the stores: TestFlight or sideloading on iOS, a direct APK on Android. |

## The launcher (desktop: macOS, Windows, Linux)

What players download is a launcher, as with ffxi-native's FFXI Launcher and XIVLegacy. It holds
no game code. It gets the game, builds the native version on the player's machine, plays it, and
keeps both itself and the game up to date. EV Nova is small (a 2 MB exe and about 150 MB of data),
so getting a fresh copy and rebuilding it costs little.

**What ships in the launcher:**
- The **host**, prebuilt: the runtime, the Win32 stand-ins and the SDL3 platform layer, built with
  `XI_SPLIT`, so it loads the game as a module (`runtime/xi_game.h`, as ffxi-native does).
- The **translator** (`ev-recomp`, linked in as a library), the **metadata** for every CE build we
  support (`meta/`), and the few headers the generated C includes.
- The app itself: Tauri 2, like the FFXI launcher. It reuses that launcher's setup code: finding
  clang, or downloading zig and checking it against its published SHA-256, plus progress and logging.

**First run:**
1. **Get the game.** Use an `EV Nova` folder the player already has, or download Community
   Edition (`download.escape-velocity.games/EV_Nova_Community_Edition.zip`, 88 MB). Either way,
   `EV Nova.exe` must match a SHA-256 in `meta/`. When the player has their own folder, its
   plug-ins and pilots are copied into the player's folders, never moved (see *Plug-ins and TCs*).
   - **A mirror on our R2** (asked for 2026-12-01): CE's zip and the TCs (*EV Classic for Nova*,
     *EV Override for Nova*), byte for byte, at
     `files.evedit.net/mirror/<id>/<first 12 hex digits of the SHA-256>/<file name>`, so an address
     never changes its bytes and a new release gets a new one. The list is `mirror.json`
     (`{"format": 1, "files": [{"id", "name", "kind": "game" | "tc", "file", "size", "sha256",
     "urls"}]}`, `urls` in the order to try: download.escape-velocity.games first, then the mirror),
     published at `evedit.net/archive/mirror.json` and `files.evedit.net/mirror/mirror.json`. The
     launcher ships its own copy as the fallback when both are down, refreshes it with index.json,
     tries each URL in turn, and checks size and SHA-256 whichever one answers. The website
     session's `tools/mirror.py` writes the list and uploads (not yet: it waits on rclone, the R2
     token and the DreamHost SSH key).
2. **Make the game.** Translate the exe (seconds), then compile the C into a module
   (`ev_game.dylib`, `.dll` or `.so`) with clang, or with zig if the machine has no compiler. The
   module goes in `<app data>/games/<build>/`. This is about 190 MB of C. Expect a minute or two,
   and about 1.6 GB of RAM per file, so it compiles three files at a time.
3. **Play.** The host loads the module and runs the game against the data folder.

**Updates:**
- **The launcher** updates itself from our GitHub releases, signed (Tauri's updater). Each update
  can bring a new host, translator fixes, and metadata for new CE builds.
- **The game.** The launcher checks the CE download (its ETag and Last-Modified). When it has
  changed, it downloads the zip again and identifies the new exe.
  - It rebuilds the module whenever the exe or the engine changed. The engine is the translator plus
    the headers, kept as a hash, as ffxi-native does. Unchanged object files are reused.
  - A CE build with no metadata yet keeps the old build playable. The launcher says a launcher
    update will add the new one, once we've run discovery on it.
- **The player's things:** pilots, plug-ins and settings are never touched by an update. New CE
  data files replace old ones only after the player agrees.

**Offline:** after the first run, playing needs no connection. Update checks are a setting and
can be turned off. Mobile builds have no launcher (see *5. iOS/iPadOS and Android*).

## Plug-ins and TCs: pick your edition, each with its own folders

Plug-ins and total conversions are a large part of why people still play Nova. They have to keep
working, and the launcher should make them easier to use than on Windows.

**How the game finds them today** (CE's read-me, CE's `paths.c`, and strings in the exe):
- The game loads `Nova Files`, `Nova Plug-ins` and `Pilots` from one data folder. That's normally
  the `EV Nova` folder, but CE also takes a folder path as its first argument, or from a `.nplay`
  file the player double-clicks. That's how TCs are played.
  - With no `Nova Files` in that folder, it uses the main game's.
  - With no `Nova Plug-ins`, it tries `Plug-ins` (the Mac name).
- It loads every `.rez` file in `Nova Files`, then every `.rez` in `Nova Plug-ins`. A plug-in's
  resource replaces the same-numbered one loaded before it, so load order decides conflicts.
- Shipyard and description movies (`.mov`) and music (`.mp3`) are looked up beside them, by name.

**Pick your edition** (decided 2026-11-30). The launcher app's Play screen picks the edition, the
game the player wants to run:
- **The editions:** EV Nova, EV Override, Escape Velocity, or any other TC. EV and EV Override run
  on the Nova engine as TCs: *EV Override for Nova* and *EV Classic for Nova* (1.1.6, October 2024,
  each with a `.nplay` launcher), from andrews05's site.
- **Downloaded when first picked:** a TC that isn't on the machine yet is downloaded the first time
  it's picked, then kept.
- **Each edition remembers its own:** its plug-ins and its pilots are its own, since a pilot made
  with plug-ins can break without them. Picking EV Override again starts it with the plug-ins last
  used with it, and the game opens its last pilot (Nova's own `Last Pilot` file, in that edition's
  `Pilots`).
- **Changed in the game too:** the main menu shows the plug-ins loaded and can load or unload them
  (see *In the game*).

**The player's folders.** `EV Nova` in the player's home folder: `~/EV Nova` on macOS and Linux,
`C:\Users\<name>\EV Nova` on Windows. One folder per edition:

```
EV Nova/
  EV Nova/        Plugins/, Pilots/, edition.json
  EV Override/    the TC as downloaded, Plugins/, Pilots/, edition.json
  EV Classic/     the TC as downloaded, Plugins/, Pilots/, edition.json
  settings.json
```

- `Plugins/` holds that edition's plug-ins, kept zipped.
- `Pilots/` holds its pilots, and the game's `Last Pilot`.
- `edition.json` keeps the plug-ins last chosen for it, in order.
- `settings.json` keeps the launcher's and the game's own settings (window or full screen, the side
  panel, sound).

The home folder rather than Documents: on macOS, an app has to ask before it reads Documents,
Desktop or Downloads, but not the home folder. On Windows, OneDrive's folder backup can move
Documents into OneDrive, where files may be online-only until opened. CE's own download stays in
the launcher's data folder: the launcher's copy, replaced on updates, never edited. The launcher
can point at another location (a synced folder, an old `EV Nova` folder).

**One extension per game.** A plug-in file says by its extension which game it's for, so one
dropped in the wrong edition's `Plugins/` goes to the right one:

| Extension | Game |
| --- | --- |
| `.evn` | EV Nova |
| `.evo` | EV Override (*EV Override for Nova*) |
| `.ev` | Escape Velocity (*EV Classic for Nova*) |
| its own | any other TC |

- **What's inside:** each is a zip under another name, holding all of the plug-in's files:
  - one or more `.rez` files, in Nova's Windows format. Some plug-ins are one file; others keep
    their graphics and sounds in files of their own.
  - its movies, music and fonts
  - a small `plugin.json`:
    - its name and version
    - the game it needs, by exact name, and the lowest version of that game it works with
    - what it was converted from (the format and the original's SHA-256) and by which converter
- **Why a zip:** many plug-ins are more than one file, and the launcher reads a zip in place, with
  no unpacking.
- **Nothing is locked in:** renamed to `.zip` and unpacked, the `.rez` inside works in CE on
  Windows, alongside the matching TC for `.ev` and `.evo`.
- **Future TCs:** a TC names its extension in a `tc.json` in its own folder or zip. The launcher
  keeps a table for the well-known ones. The extension sorts files for people; the game named in
  `plugin.json` is what the launcher goes by, so two TCs that chose the same extension still don't
  mix.
- **Opening one:** the launcher registers the extensions, so double-clicking a `.evo` opens it on
  EV Override with that plug-in selected. `.evo` is also the HD DVD video extension, so on some
  machines a media player may already claim it for double-clicks. The launcher reads the file
  either way.

**The converter and the converted archive** (M5). We convert the whole Ambrosia add-on archive
ahead of time and post the results, so players download plug-ins already in the form the game
expects. The source is Ambrosia's add-on site, saved before it closed. Cythera Guides keeps a copy
too: [EV](https://www.cytheraguides.com/archives/ambrosia_addons/ev/),
[EV Override](https://www.cytheraguides.com/archives/ambrosia_addons/evo/),
[EV Nova](https://www.cytheraguides.com/archives/ambrosia_addons/evn/).

- **The batch tool** (ours, run on a desktop): takes a folder of downloads and writes one `.evn`,
  `.evo` or `.ev` per plug-in, plus the archive's index. It's run again whenever it gets better, and
  every file records the converter version that made it. It needs neither the window nor the
  launcher, so it can be built alongside M2 to M4.
- **What it does with each kind:**
  - **A Windows Nova `.rez`**, alone or in a zip: packed as `.evn`.
  - **A Mac Nova plug-in** (a resource fork, in a `.sit`, `.hqx`, `.bin` or `.dmg`, or a Mac zip
    with `._` files): each file's resource fork is converted to a `.rez`, and all of them are packed
    together as one `.evn`. This replaces
    `Convert Plug-ins.exe`. andrews05's *Plug-in Converter* (`plugconvert.c`) and `rleduce` already
    do this conversion, with their source published.
  - **An original EV or EV Override plug-in** (Mac only): ported to the Nova engine, then packed as
    `.ev` or `.evo`. **SpacePort** 1.3.2 does this port. It's by Michael Hewitt, Brian Norwood and
    andrews05, its source is published, and it was updated in April 2025. The community ported the
    EV Override plug-in library with it (about 300 files, on archive.org) and EV Classic's too.
    - We write our own porter (the owner, 2026-12-01), not on SpacePort's code: from the EV and
      EV Override Bibles' layouts, with the numbering read off *EV Override for Nova* and *EV
      Classic for Nova* by comparing their records with the originals'. A port has to match how
      those TCs numbered everything, so the plug-ins play with them.
    - Porting isn't fully automatic. SpacePort comes with a porting guide. It writes music as AIFF,
      which Nova can't play, so the batch tool converts it to MP3. And the EVO library warns its
      plug-ins aren't fully debugged.
  - **Which game an original is for:** a Mac plug-in's Finder type says it: `Npïf` for Nova,
    `Opïf` for EV Override, `Mpïf` for EV (all seen in the archive). A `.rez` file has no Finder
    type, which is why our files carry `plugin.json`.
  - **A Nova-format `.rez` made for a TC**, like those in the EVO library: the file looks like any
    Nova plug-in, so its game can't be read from it. The batch tool goes by the folder it came from,
    or we say which game by hand, once.
- **The posted archive** (hosted by the project's author): two files per plug-in, ours and the
  original, plus `index.json` (asked for 2026-12-01):
  - **Ours:** the converted `.evn`, `.evo` or `.ev`. It's the only one the launcher's Archive and
    the game's plug-in list show.
  - **The original,** byte for byte as Ambrosia served it (`.sit.hqx`, `.bin`, `.zip`...), for
    people playing the original games on old Macs and PCs. Only the website offers it: each
    plug-in's page has both downloads, ours first, then "Original file" with its format and size.
    A plug-in with nothing to convert (status *missing*) still offers its original when there's
    anything in it, so it can be looked at; an empty download isn't offered.
  - Both live on R2 (files.evedit.net), each at an address that includes the start of its SHA-256,
    as the game's mirror does. The originals measure 1.71 GB in 2,020 files (Plugins 1.40 GB,
    Utilities 213 MB, Cheats 45 MB, Guides 43 MB, Misc 2 MB); with ours, made from 1.45 GB of them,
    the bucket should come to about 3-4 GB, within R2's free 10 GB.

  For each plug-in, the index gives:
  - its Ambrosia add-on number, name, author, description and version
  - the game it needs
  - its size and SHA-256, and the original file's name, size, SHA-256 and address
  - the converter version, and a status:
    - *converted*: only the format changed (a `.rez` repacked, or a Mac resource fork turned into
      a `.rez`)
    - *ported*: EV or EVO data moved onto the Nova engine; nobody has played it yet
    - *tested*: it loads, and someone has played it
    - *missing*: the original is broken, so there's nothing to convert
- **An automatic check before posting:** the headless boot from M1 loads `Nova Files` and every
  plug-in at startup. Booting once with each converted plug-in, and checking it reaches the main
  menu with no error, catches files the game can't open. It can't catch bugs that only show up in
  play.
- **Credits and rights:** the plug-ins belong to their authors. Ambrosia hosted them, and its
  closing didn't change who owns them. Community archives (Cythera Guides, the EVO library) already
  repost them; ours also converts them, so:
  - Each file keeps its author's readme, and `plugin.json` names the author and the original file.
  - The archive's page says the files are converted, by what, and where the originals are.
  - Any plug-in is taken down when its author asks, and the page says how to ask.
- **Not in git:** neither the source archive nor the converted files go into EVN-Native, like the
  game itself.
- **Plug-ins players bring themselves** go through the launcher's own, smaller converter: `.rez`,
  zip, BinHex, MacBinary and `._` files. If its SHA-256 is in the archive's index, the launcher
  offers the converted copy instead. A StuffIt file that isn't in the archive has to be unpacked
  first; the launcher says so.
- **The original** of anything a player converts is kept in `Plugins/Originals/`, so nothing is
  lost, and conversion can be done again with a better converter.

**What's in those archives** (a local copy, surveyed 2026-11-30 from names, sizes and file
headers, nothing unpacked):

| `Plugins/` | EV | EV Override | EV Nova |
| --- | --- | --- | --- |
| Files | 397 (308 MB) | 60 (75 MB) | 890 (959 MB) |
| BinHex (`.hqx`) | 252 | 30 | 256 |
| StuffIt (`.sit`, `.sea`) | 71 | 17 | 174, plus 29 StuffIt X (`.sitx`) |
| MacBinary (`.bin`) | 64 | 10 | 97 |
| Zip | 4 | 0 | 286 |
| Empty (failed downloads) | 3 | 1 | 10 |

- **EV and EV Override plug-ins are all Mac archives:** mostly StuffIt inside BinHex or MacBinary,
  with some self-extracting (`.sea`) and a few Compact Pro (`.cpt`). The converter has to unpack
  StuffIt before SpacePort's part can start.
- **EV Nova's zips:**
  - 167 already hold Windows `.rez` files, so they only need packing as `.evn`.
  - 38 hold Mac files with their resource forks kept as `._` files (AppleDouble).
  - 61 hold another Mac archive.
- **Some can't be converted:** 7 EV Nova zips hold Mac plug-ins whose resource fork was lost when
  they were zipped (the files are 0 bytes), and 14 downloads are empty. The index lists them as
  missing, so intact copies can be looked for.
- **Each file name starts with its Ambrosia add-on number** (`1558_Desc_Fixer.zip`). Saved index
  pages (about 1,200 EV Nova entries with descriptions, and pages for EV and EV Override) map the
  numbers to names and descriptions. They seed the list of known plug-ins (hashes, names and
  descriptions only).
- `Cheats/` holds plug-ins too, and goes through the same converter.

**Unpacking.** Zip, BinHex, MacBinary and AppleDouble are simple formats, written into both the
batch tool and the launcher. StuffIt (classic, 5, self-extracting and StuffIt X) and Compact Pro
need real decompressors. The batch tool runs The Unarchiver's command-line `unar` (LGPL, from
Homebrew) as a separate program on our machine. The archive is converted ahead of time, so the
launcher never needs `unar`, our code stays MIT, and phones get the same files as desktops.

**The logical pointer: mounts.** The game always sees one Windows layout, a folder with
`Nova Files`, `Nova Plug-ins` and `Pilots`. The runtime's file layer (`vfs`) maps each part to the
real files when the game starts:
- `C:\EV Nova` is CE's copy. A TC is mounted as its own folder (from a folder or a zip) and passed
  as the first argument, the way `.nplay` does it. The game's own fallbacks do the rest.
- `Nova Plug-ins` holds only the plug-ins chosen for this game: each plug-in's `.rez` files under
  their own names, with its movies and music beside them, where the game looks for them. The game
  never sees `.evn`, `.evo` or `.ev`.
  - Two plug-ins can both have a file with the same name (`Graphics.rez`), and the game doesn't
    read folders inside `Nova Plug-ins` (checked 2026-12-01, below). So the shell mounts each
    `.rez` of a plug-in that is a folder or a zip (`.evn`, `.evo`, `.ev`) at the top, named
    `<plug-in> - <its path>`; a zip's one folder named like the plug-in isn't said twice. Files
    under an `Optional` folder are left out, for the player to choose. A plug-in that is a lone
    `.rez` keeps its name.
- `Nova Plug-ins` is filled from the edition's `Plugins/`, and `Pilots` is the edition's
  `Pilots/`, so the game's writes land there.
- **Read from zips in place:** done (2026-12-01). The runtime's file calls all go through one
  layer, `vfile.c`: a `.zip` is a folder, and a member a read-only file decoded into memory when
  opened (stored or deflated; our own inflate, `inflate.c`, so nothing to vendor) and kept a while
  after it's closed. Member names match in any case, as on Windows; a Mac zip's `__MACOSX` folder
  and `._` files aren't listed. `CreateFileMapping` copies through it unchanged; `fonts.c` and the
  music (decoded from memory when it's in a zip) read through it too. Checked: a zipped plug-in
  (Info-ZIP's `zip`) loads and recolors the menu, and EV Classic for Nova zipped by the Finder
  (`ditto`) plays the whole EV Classic test. Not handled: zip64 (over 4 GB), encryption, and Mac
  plug-ins whose data is in resource forks (they need converting, zipped or not).
- **Mounts, not links:** each plug-in chosen is mounted into `Nova Plug-ins` by itself
  (`vfs_mount_entry`), and a folder's listing shows the mounts in it (`vfs_list`), so nothing is
  linked or copied, and Windows needs no symlinks. A folder lists in NTFS's order (names compared
  in upper case), so the plug-ins load in the same order on every host.
- **Names in any case:** done (2026-12-01). Windows matches file names without case, and the game,
  TCs and plug-ins count on it (EV Classic's folder is `Plug-Ins`). On a disk that tells cases apart
  (Linux's, as a rule), `vfile.c` looks a path up again a part at a time when it isn't there as
  written; a file to make goes in the folder that's there, or replaces the file that's there in
  another case. Only on a miss, so a disk that ignores case pays nothing. Checked on a
  case-sensitive disk image on the Mac (`vfs-test` with `EVN_CS_DIR`, and the game run from it).

Everything that reads plug-ins sees the same set: the game, `fonts.c`, and later sounds and movies.
Choosing plug-ins never copies, moves or renames a file.

**The Plugins screen:**
- **List:** the plug-ins for each game, with name, size, date, where it came from (native, converted
  from Mac, ported from EV or EVO), and its checkbox.
- **Archive:** the posted archive, by game and category (see *evedit.net*), with each item's
  description, author, screenshots, status and size. A click downloads it; plug-ins land in their
  edition's `Plugins/` ready to use, a TC becomes an edition, documents open to read.
- **Install:** drag in a file, folder or archive, or choose one. It's converted and sorted as above.
  A folder or zip with its own `Nova Files` becomes an edition of its own.
- **Missing game:** a plug-in for a game that isn't installed shows greyed, with what it needs
  ("needs EV Override for Nova") and a button to get it.
- **Order and conflicts:** show the load order and which plug-ins replace the same resources, by
  reading each `.rez` resource map. Later, allow changing the order.

**The other menus:** Play; Pilots (open the folder, back up); Settings: window or full screen,
scaling, CE's Mac fonts (`EVN_MAC_FONTS`), sound, where the player's folders are, update checks;
Updates.

**To check during M3:**
- Load order: our `FindFirstFile` lists a folder in the host's order. APFS isn't alphabetical, and
  NTFS returns names sorted. Unless the game sorts plug-ins itself, sort listings as NTFS does, so
  conflicts resolve as they do on Windows.
- Folders inside `Nova Plug-ins`: **answered (2026-12-01): it doesn't descend into them.** A
  trace (the converter's boot check) shows it list the folder, get a subfolder back and never
  open it, so a plug-in in a folder doesn't load. Plug-ins are laid flat instead
  (above); checked on the Mac and under Wine with archive item 1229 (an `.evn` of three `.rez`
  files, each opened by the game). The runtime's zip reader didn't know `.evn`, `.evo` and `.ev`
  inside a path until then (it listed them but couldn't open them): fixed in `vfile.c`.
- What the game writes and where: preferences, pilots, `EVNova.ini`, the registry (CE registers
  `.nplay` under `Software\Classes`).

**Mobile:** the same folders, inside the app's own Documents folder, which the Files app shows.
Plug-ins come in through the Files app or the share sheet, and the same converter runs in the app.
Tauri 2 also builds for iOS and Android, so one launcher UI could serve every platform. On phones
it would skip the build step and run the prebuilt game.

## Plug-in files, documented, and EV Edit

**How plug-in files are built: [plugin-format.md](plugin-format.md)** (first version 2026-11-30).
One document, written in our own words from open sources, and checked against CE's own files and
the Ambrosia archive. Sections 1 to 6 are complete; the media formats and EV and EVO's own layouts
are outlines still to fill.
- **Resources:** a plug-in is a set of resources. Each has a type (`shïp`, `wëap`, `oütf`,
  `mïsn`...), an ID number and a name. A resource with the same type and ID as one loaded before it
  replaces that one; a new ID adds something.
- **The Mac resource fork,** the original form, and how it travels: BinHex, MacBinary, AppleDouble,
  StuffIt.
- **Nova's Windows `.rez`:** the same resources in an ordinary file.
- **Our `.evn`, `.evo` and `.ev` files,** with `plugin.json` and `tc.json`.
- **Every resource type, field by field,** for each game. EV, EV Override and Nova lay out the same
  types differently, and the document shows how SpacePort maps EV's and EVO's onto Nova's.
- **Graphics, sounds and text:** sprites (`rlëD`, `rlë8`), pictures (`PICT`), icons, sounds
  (`snd `), string lists; music and movies as separate files. A plug-in can be one file, or keep
  its graphics and sounds in files of their own.
- **Sources:** Inside Macintosh (the Resource Manager), the Nova Bible, ResForge's Nova templates,
  EVNEW, `rleduce`, `plugconvert.c` and SpacePort. Their wording and templates aren't copied without
  their authors' OK.

**The type table, as data.** Each resource type's fields, for each game, live in one
machine-readable table in the repository. The document's field lists, EV Edit's forms and the
converter's porting rules all come from it, so they can't drift apart.
- **Nova: done.** `tools/nova_types.py` reads ResForge's Nova templates (MIT) and writes
  [plugin-types-nova.md](plugin-types-nova.md): all 23 data types, every field with its offset.
  Each type's computed size matches its records in Nova's own files.
- **EV and EV Override: to do,** our own (the owner, 2026-12-01): the layouts from the EV and EV
  Override Bibles, the mapping onto Nova's from comparing the originals' records with the TCs'.

**One library for plug-in files.** A Rust crate reads and writes `.rez` files, resource forks, the
simple archive formats and our own files. The batch converter, the launcher, the conflict view and
EV Edit all use it. It's tested on the whole Ambrosia archive: every plug-in is read and written
back, and every resource must come back the same.
- **First version: done (2026-11-30).** `crates/evfiles` and the batch converter `evn-convert`
  (`crates/evn-convert`), for EV Nova plug-ins. It reads CE's 21 `.rez` files (8,362 resources) and
  writes them back byte for byte, also by way of a Mac resource fork.
- **The EV Nova archive, with `unar` 1.10.7:** 1,204 downloads, 1,196 items: four plug-ins Ambrosia
  had in parts (Ashen Galaxy 1475-1478, Colosseum 1.1 1534-1535, Colosseum 1.2 1536-1537, Unity
  2131-2132) are one item each, and the two unnumbered Colosseum 1.2 folders, unzipped copies of
  its parts, are left out. 968 items became `.evn` files (834 MB: 1,603 `.rez` files, 174,652
  resources, each read back and checked, and checked again by a separate reader); 594 of them came
  out of StuffIt and other archives `unar` opened. Utilities and guides aren't converted as such:
  the 95 utilities are kept as they were downloaded (status `asis`, never a file of ours, even the
  10 with plug-in files in them), and the 59 guides are read as pages (`page`), the 6 holding Nova's
  game data with an `.evn` of it too; one of each is missing. 48 archives didn't open (21 of them
  utilities): 20 disk images (`unar` doesn't read them), 15 StuffIt X archives it can't read, 4
  damaged StuffIt archives, 2 with a password, and 7 parts of split or broken zips. 24 are missing
  (13 empty downloads, 9 whose plug-ins lost their forks, 1 broken upload, 1 saved page that only
  links elsewhere), and 29 more hold nothing for the game (programs, pictures, pilots). `index.json`
  gives each file its address on `files.evedit.net` (*Where the files live* in site/design/spec.md):
  966 of ours and 1,177 originals. EV Classic for Nova and EV Override for Nova offer only their
  originals, since EVN-Native plays those two as games of their own from their newer 1.1.6 builds
  (they stay marked as TCs); and an original isn't
  offered when it holds nothing (13 empty files, 5 zips of empty files, ARPIA2's
  redirect page). A plug-in in parts offers one zip of its parts' downloads as its original, and
  the Colosseum TC Teaser folder a zip of its files; the converter makes both. The 8 items with no
  Ambrosia number (7 in `Misc/`, the Teaser) have ids made from their names. 422 items get a picture for
  the library, made from graphics they bring themselves: one of their own ships at random (the ones
  Nova doesn't have first, fixed by the download's SHA-256), its shipyard picture or else its
  sprite, and failing a ship a planet, an outfit's or a target picture. 165 are shipyard pictures,
  41 ship sprites, 8 planets and 208 outfit pictures. They're PNGs of at most 128 px a side, 6.1 MB
  in all (14 KB each on average), at their own addresses like the files. Each is checked against a
  render by the site's extract_art.py, which matched 406 of them; the rest are pictures it doesn't
  read. Of `Plugins/`'s 286 zips: 166 hold `.rez` files, 35 Mac files with AppleDouble
  forks, 69 another Mac archive (mostly MacBinary, which the converter opens), 7 lost forks, 9
  something else. The survey above counted by name; these come from the files' bytes.
- **Run it:** `evn-convert /Volumes/Nope/EVN_Files generated/plugins --index "/Volumes/Nope/EVN
  Addons.html" --nova-files "<EV Nova>/Nova Files"`, and for EV Override's and EV's archives
  `--evo /Volumes/Nope/EVO_Files --evo-index /Volumes/Nope/EVO_FilesList.htm --evo-files "<EV
  Override for Nova>/Nova Files" --ev /Volumes/Nope/EV_Files --ev-files "<EV Classic for
  Nova>/Nova Files"`. StuffIt, Compact Pro, RAR and 7-Zip archives
  need The Unarchiver's `unar` on the PATH (`brew install unar`); without it they're listed as
  `needs-unar`. `--explain <file> --work generated/explain` shows what one download unpacks to.
  What it found about the archive's files is in [plugin-format.md](plugin-format.md), sections 4
  to 6.
- **EV and EV Override listed (2026-12-01):** 758 downloads (EV Override 237, EV 521), 540 of them
  plug-ins, with their originals and pictures offered.
- **EV and EV Override ported (2026-12-01):** our own porter (`crates/evfiles/src/port.rs`,
  [plugin-format.md](plugin-format.md) section 8) rewrites their records in Nova's layout for *EV
  Override for Nova* and *EV Classic for Nova* 1.1.6, as those TCs' makers did, and turns their
  sprite sheets into `rlëD`. 535 became `.evo` (126) and `.ev` (409) files, status `ported`, 310 MB
  in all; the other 5 held nothing Nova uses (dialogs, templates, code). Records that replace the
  TCs' own agree with the TCs' in more than 99% of their words for every type but weapons (98%),
  where the TCs' makers tuned values by hand. Nova's 1,195 items came out byte for byte the same.
- **Every ported sprite reads (2026-12-01):** the 39 ported plug-ins that kept a sprite sheet or
  mask as a `PICT` now make `rlëD`s. QuickTime-compressed pictures are decoded (Photo JPEG through
  the `zune-jpeg` crate; Animation, Graphics, Video, Planar RGB, uncompressed and TIFF by hand), as
  are masks drawn with rectangles and ovals and pictures that lack only their end marker, and
  `spïn`s that declare frames their sheet doesn't have are cut as the sheet is.
- **Published (2026-12-01, `generated/plugins-new5`):** 506 ported items are offered. 29 are held
  back by id (`publish_archive.py --hold-id`), back to `needs-port` with their originals only: they
  point at sprite sheets they don't carry, and one (1003, PlanetsPlug) stopped the game entering
  space ("Error loading spïn resource", then an assertion in Sprite.c). 26 of them had been live as
  ported. The porter is to keep the TC's sprite in that case; they return when it does.
- **Published (2026-12-02, `generated/plugins-new12`):** the converter's boot fixes, merged into
  main (`3fdb374`) at the owner's word. 525 ported items are offered. 20 of the 29 held above
  return as ports, among them 1003 and 883. 9 stay held as originals: the 8 ports that still stop
  on missing sprites (2323, 2457, 2458, 1025, 1035, 758, 760, 777), and 1095, which never got past
  the main menu. The converter's boot re-runs on new12 decide the next holds: the items whose
  masks or clipping changed, and the timing re-run of 840, 654, 749, 817, 877, 942 and 1095.
- **Republished (2026-12-02, new12, 12 held, 522 ported):** the boot re-runs held 883 back again:
  its title picture crashes the game as the menu opens. Its picture is cut into bands of rows under
  one clip region for the whole picture, and the game's picture code (`f_004b8530`) crashes on
  most pixel maps drawn into a band 8 or more rows shorter than the clip. 892 and 1024 carry such
  pictures too and are held with it. 20 ports have them (57 pictures); `plugins-new13` redraws
  them as Nova's own, as the porter does framed and QuickTime ones. 654, 749, 817 and 942 rebuild
  the start system without the planet EV Classic's sample pilot lands on, so the game shows "No
  Pilot File Loaded" until a new pilot is made; they reach space with one and aren't held. 840 and
  877 pass. Clip regions running past a picture's frame don't crash the game after all; cutting
  them to the frame is harmless and stays.
- **Published (2026-12-02, `generated/plugins-new14`, 8 held, 526 ported):** new13 redraws the
  banded pictures in 31 ports (the 20 above, and 11 more the porter's own reader found); new14 adds
  only a note to 654, 749, 817, 942 and 1095: "Start a new pilot". The game's rule for refusing a
  pilot couldn't be derived (9 other ports drop the sample pilot's planet and still open it), so
  the note goes on the ids the boot check found. 883, 892 and 1024 pass now and are released, and
  so is 1095. Held: the 8 ports that stop on missing sprites (2323, 2457, 2458, 1025, 1035, 758,
  760, 777). The porter change is on the converter's branch, not yet in main.
- **Banded pictures in Nova plug-ins (2026-12-02, to fix in the runtime):** 11 Nova plug-ins kept
  as they are (1583 1660 1662 1745 1746 1777 1778 1784 1927 1928 3339) have 94 such pictures, and
  the three drawn (1583 PICT 5000, 1745 PICT 6316, 1927 PICT 5766) crash. The fix goes in the
  runtime's handling of the game's picture code, not in the files: it covers plug-ins from
  anywhere, and the archive's Nova files stay as their authors made them.
- **Withdrawn (2026-12-01):** item 1123 is off the archive, its port and its original, for content
  that mustn't be offered. `publish_archive.py --withdraw-id` drops an item from the index and
  every list (and from the summary's `left_out`), says nothing about it, and stops sending its files;
  the converter leaves 1123 out itself from `plugins-new10` on. Pass `--withdraw-id 1123` on every
  publish all the same, as a safeguard: an id the run doesn't have is only noted. Its two files on R2 were deleted at the owner's word (2026-12-02); both
  addresses answer 404.
- **Ported plug-ins boot (2026-12-01):** each EV port was booted alone in *EV Classic for Nova*
  into space, which found three things the porter now handles. A sprite whose sheet is in neither
  the plug-in nor the TC stops the game, so one that would replace the TC's is left out, and so is
  one nothing uses. Frames that run past the TC's sheet crash it, so they're fitted to the sheet.
  Pictures framed above or left of 0,0, QuickTime-compressed, or cut into bands under one clip
  region crash it too, so they're drawn again as Nova's own are (QuickTime GIF is read now too, by
  the `gif` crate), and clip regions that run past a picture's frame are cut to it. Ports that
  name another plug-in's sheets still have a "sprites missing" note. A survey of all 4,799 masked
  sheets showed nearly every mask is white where the sprite shows, so masks are read that way
  unless black showing fits the sheet on three counts at once (no single count, such as the
  sheet's edge colour, read them all right). Five ports (654, 749, 817, 942, 1095) rebuild the
  starting system, so the game won't open a pilot from before them; each item's note says to start
  a new pilot (`plugins-new14`).
- **Porter checked against the Bibles (2026-12-02):** the porter was gone over field by field
  against the classic EV-Edit templates and the EV, EV Override and Nova Bibles, after the owner
  found some ports seemed incomplete. Four things were put right (`plugins-new15`): a `düde`'s
  `InfoTypes` is carried over (829 dudes, so hailing their ships gives good prices, disaster news
  and the plug-in's own advice again), EV Override's `yëä®` sets the TC's start year, its `dëqt`
  briefing movies go into the `dësc` they belong to, and a weapon's decoy flag (Nova's "passes
  through shields") is cleared. A Mac movie kept in its resource fork (B5 2.6's `theEnd.mov`) is
  flattened so it can be read. The runtime doesn't yet show a plug-in's movies: the shell mounts
  only `.rez` files, and a movie with pictures plays without its sound.
- **Status panels (2026-12-02):** a plug-in with its own 144 × 480 status panel (`PICT` 128; 52
  ports) showed the TC's layout over it, made for the TC's 194 × 548 panel: bars past its edge,
  text out of its boxes (B5 2.6). EV had the layout built in, so the porter writes an `ïntf` 128
  for those with the TC's colours and font and EV's places, and no armor bar.
- **Published (2026-12-02, `generated/plugins-new17`, 8 held, 526 ported):** the four fixes above
  and the status panels, merged into main (00e31a5). Held as before: 2323, 2457, 2458, 1025, 1035,
  758, 760, 777. Both copies of index.json match the publish folder.
- **Next:** open the 20 disk images (read-only, with `hdiutil` on macOS) and join the split
  archives; the boot check on each converted and ported file; disaster news (`crön` events, as
  the TCs made them).

**EV Edit** ([evedit.net](https://evedit.net), after M5). A plug-in editor for Windows, macOS and
Linux:
- **Released (2026-12-02):** [v0.1.0](https://github.com/tagban/EVEdit-Native/releases/tag/v0.1.0),
  an early version, at the owner's word, from EVEdit-Native `dec9cda`. Its files: a Mac zip
  (Universal, Developer ID signed, notarized and stapled), and from GitHub Actions a Windows
  installer, a Linux AppImage and a .deb. evedit.net's EV Edit section finds the newest release
  by itself and shows its downloads.
- **Files:** open a `.rez`, a Mac plug-in, or an `.evn`, `.evo` or `.ev` file; save it in the same
  form or another.
- **A base game to build on** (asked for 2026-12-01): a new plug-in starts from the game it targets,
  and EV Edit reads that game's own files for references, IDs and the resources to copy and change:
  Nova's, or any TC's. EV Override and EV Classic (the original) are always downloaded, as the
  launcher gets them, so plug-ins for all three can be made with nothing else installed; any other
  TC the player has can be chosen too.
- **Total conversions, easily** (asked for 2026-12-01): a new TC as well as a plug-in. It starts
  from a base game (or empty), and EV Edit lays it out as the launcher installs a TC: its own data
  files, its `.nplay`, the menu, colors, font and status bar art it replaces, and an edition the
  launcher lists. It checks what a TC needs that a plug-in doesn't (a starting chär, systems to
  start in, a government for the player's ship), and play-tests it as its own edition.
- **Export to the originals' formats** (asked for 2026-11-30): a plug-in can be saved as the
  original games read it, for each game and version:
  - EV and EV Override: a Mac resource fork, with the file's Finder type and creator (`Mpïf`/`Mërc`,
    `Opïf`/`EsçO`), packed so it survives the trip to a Mac (MacBinary, or a zip with AppleDouble).
  - EV Nova on the Mac: a resource fork (`Npïf`/`Növä`).
  - EV Nova on Windows: a `.rez`.
  - Each export checks the plug-in against what that game accepts, by its own type table: types
    and fields the game doesn't have, and limits the original engine had that ours doesn't.
- **Or publish as -Native:** an `.evn`, `.evo` or `.ev` file with its `plugin.json`, for EVN-Native
  and the archive.
- **Resources:** listed by type. Each opens in a form showing its fields by name, with editors for
  sprites, pictures, sounds and text.
- **References:** a mission's ships or a ship's weapons open with a click. IDs are checked against
  the game's own data and other plug-ins, so clashes show before playing.
- **Play-test:** start the game with the plug-in being edited, through the launcher's mounts, with
  nothing copied. A test setup can go with it: start in a chosen system with only a chosen ship
  about, to try a ship or a weapon against it (what `tools/traffic_plugin.py` makes for our tests).
- **AI assistants can work in it** (asked for 2026-12-01): Claude or Gemini can drive EV Edit.
  - **How:** an MCP server (Model Context Protocol, which both Claude and Gemini's tools take),
    run as `evedit mcp`, plus the same operations as a command line with JSON in and out, for
    assistants without MCP.
  - **What it offers:** open a plug-in; list its resources; read one as named fields and write
    fields back (the names, options and references come from the type table); add, copy and remove
    resources; check IDs against the game and other plug-ins; check against a game's limits;
    export; and a play-test that runs scripted input and returns screenshots, as our tests do.
  - **Kept safe:** the assistant's edits pass the same checks as the forms and are undoable steps
    in the open file, saved only when the user saves. Publishing to the archive always takes the
    user's own click: the signing key never goes to an assistant.
- **Sprites from other plug-ins:** bring a sprite in from another plug-in. EV Edit records which
  plug-in and author it came from, in `plugin.json`, and the archive credits them.
- **Publish:** post a new version of a plug-in to the archive from inside EV Edit, under the author's
  nickname. Each install makes a signing key, tied to the nickname, and only that key can post new
  versions of a plug-in it published. This is the one part of evedit.net that needs server code:
  an upload endpoint (see the design spec).
- **Why a new one:** EVNEW and Duessa (Windows) and MissionComputer and ResForge (Mac) each run on
  one system. None runs on all three desktops.
- **Built like the launcher:** a Tauri app over the shared library. The library is Rust, so it can
  also compile to WebAssembly, and a version could run in the browser at evedit.net.

**HD sprites** (optional, later). Sprites are resources (`rlëD`), so higher-resolution versions
can come as an optional pack:
- Upscaled frames of the game's own sprites (with a tool such as Real-ESRGAN), touched up by hand
  where needed.
- The engine has to draw the game at a higher internal resolution and pick HD frames when a pack
  has them. That's engine work for after M3.
- A plug-in's own sprites always win: the pack only replaces the game's own art, so plug-ins that
  change a ship still show their version.
- Upscaled art is still Ambrosia's art, so it needs the same permission as the game's data before
  it's posted.

## evedit.net: the project's home

[evedit.net](https://evedit.net) is the home of the whole project, not only of EV Edit:
- **Home:** what EVN-Native is, news, and downloads of the launcher.
- **The archive:** everything in the posted archive, the same index the launcher's Archive reads.
  Browse by game and category, search, read descriptions, see screenshots, download. It's called
  the archive, not a store: nothing on the site costs anything.
- **The library:** documents preserved from the Ambrosia era, such as the EV, EV Override and Nova
  Bibles, guides and walkthroughs. Each is kept as its original file and also converted to a web
  page that can be read and searched.
- **Docs:** the plug-in format and field tables from this repository.
- **EV Edit**, later: downloads, and possibly the editor itself in the browser.

**Categories.** The archive follows how the collection is already sorted, crossed with the game.
The collection has the same folders for each game (Plugins, Cheats, Guides, Utilities), plus Misc
for Nova:

| Category | What it holds | Where it goes |
| --- | --- | --- |
| Plug-ins | changes and additions to a game; TCs are marked among them | the edition's `Plugins/`, as `.evn`, `.evo` or `.ev`; a TC becomes an edition |
| Cheats | small plug-ins that change money, ships, rules | `Plugins/` |
| Guides | the Bibles, guides, walkthroughs, maps | the library, as originals and web pages |
| Utilities | editors and tools of the time, kept for history | downloaded as they are; most need classic Mac OS or old Windows |
| Misc (Nova) | a few later files, mostly plug-ins | as plug-ins, or as they are |

**Built static.** The site is generated from the archive's `index.json` and this repository's
docs, with no server code. That stays cheap and fast, and lasts. Accounts, ratings and uploads by
plug-in authors would need a server; leave those for later.

**Hosting** (a few GB of files):
- **The site:** a static host, such as Cloudflare Pages or GitHub Pages.
- **The files:** object storage that doesn't charge for downloads. Cloudflare R2 fits: it had a free
  tier of about 10 GB and no download fees when last checked (confirm before choosing).
  Backblaze B2 or a small server also work.
- **A permanent mirror** on archive.org, so the collection outlives any one host.
- **Design:** it looks like Nova's own interface and uses the game's own sprites, extracted at build
  time and never kept in git. See [site/design/spec.md](../site/design/spec.md) and the mockups in
  `site/design/mockup/`.

## Rights and distribution (decide before the first release)

Set aside by the owner for now (2026-12-01): the launcher uses CE as it is and builds a better
loader for it on the player's machine; it doesn't change or ship CE.

- **EV Nova's own rights.** Nova was developed by ATMOS and published by Ambrosia. Get the permission
  in writing, and make sure it covers Nova's code and data and its release as apps (desktop
  downloads, App Store, Play Store).
- **CE's patches.** The CE repository has no license file, so andrews05 and FunkyFr3sh own their
  code. We translate CE's exe, so their code becomes part of our build. Ask them first. They also
  know this binary better than anyone, so working with them helps.
- **How we release (decided for desktop):**
  - (a) **Built on the player's machine**, by the launcher, from a copy of CE it downloads or
    finds. Our releases hold no game code. This is the desktop plan (see *The launcher*).
  - (b) **Prebuilt apps with the game bundled.** This is the only way on mobile, since phones have
    no compiler. It needs both permissions above.
- **Either way:** no game bytes and no generated C in git. Only addresses, keyed by the exe's SHA-256,
  go in `meta/`. So the source repository can be public whichever way we release.

## Repository layout (proposed)

```
crates/recomp/   the recompiler (from xivlegacy-launcher)
discovery/       Ghidra post-scripts and verdicts.py
meta/            builds.json and EV_Nova.<build>.meta.json (addresses only)
runtime/         guest memory and x87; portable Win32; new ddraw, gdi, gdiplus, quicktime, winmm
platform/        app shells: macos, windows, linux, ios, android (SDL3)
tools/           discover.py, build.py, packaging and signing
tests/           translation tests, boot test, GDI pixel tests
docs/            this plan, discovery notes
inputs/          (gitignored) the downloads below
generated/       (gitignored) images, Ghidra projects, generated C
```

## Inputs on hand

These are in `/Volumes/LargeApps/EV_2026/inputs/` and are never committed.

| File | SHA-256 | Notes |
| --- | --- | --- |
| `EV Nova.exe` (CE r4, from `EV_Nova_Community_Edition.zip`) | `4fd5d9b4b98a0ea8ae479a582e0c353f30d75cb86816d1435cedaf591ceaef32` | 1,971,712 bytes. Original code: `.text` `0x401000`–`0x56A1CB`. CE's code: `.p_text` at `0x871000` (`0x1A0E0` bytes). |
| `EV_Nova.dat` (original 1.0.10, in the CE repo) | `43e8db386caa0fd32d48e8b5a45b81c894063870a0b52e95ef89a1c6471a248c` | 1,703,968 bytes. Reference only. |
| `Nova Files/` | (data) | 152 MB: 22 `.rez` files, `Nova Music.mp3`, `Race 1–4.mov` |

Tools: Ghidra 11.3.2 with Jython at `/Volumes/LargeApps/tools/ghidra_11.3.2_PUBLIC` (the discovery
scripts need Jython; Homebrew's Ghidra 12 has only PyGhidra), JDK 21, SDL3 3.4.16, clang, CMake.

## Where M0 stands (2026-11-30)

- **Discovery:** 3,627 functions, 112 switches and 253 tail jumps, in
  `meta/EV_Nova.ce-r4.meta.json`. The gates are clean: 0 decode conflicts, 0 data decoded as code,
  0 switches left to review. The only manual verdicts were three one-case switches. 97% of the code
  bytes decode as instructions, and the rest is padding and tables. It takes about 2 minutes.
- **Translation:** 4,591 functions, counting entries the recompiler adds from data and branches.
  That's 192 MB of C in 2.5 seconds. All 13 files compile with clang `-O2`, with no errors. The
  biggest file needs about 1.6 GB of RAM, so compile three files at a time.
- **Not translated yet**, and each one traps only if it's reached:
  - `fxtract`, `fbstp` and `jcxz` in one number-formatting routine near `0x527500`
  - `out dx, eax` at `0x4A5883`, a spot Ghidra also flags as a bad decode
  - 37 `ud2` traps the compiler put there on purpose
- **Still to find during M1:**
  - 127 jumps through fixed data slots. Most sit in stubs that share one slot (`0x57765C`), which
    looks like the QuickTime glue jumping through a pointer filled in at run time.
  - The runtime's PE loader sets up static TLS but doesn't run TLS callbacks, which CE's MinGW code
    uses.
  - CE's startup asks whether it's running under Wine (`ntdll!wine_get_version`). Our
    `GetProcAddress` must say no.

## Where M1 stands (2026-11-30): done

The translated game boots headless and reaches the main menu: the door animation plays, then the
menu draws with "No Pilot File Loaded" and the version line.
`EVN_SHOT=<folder>` writes the frames as PNGs. Over a 60-second run, loading
included, it presents 20 to 30 frames a second, with no window and no tuning.

What it took, in `runtime/portable/` (the base came from xivlegacy-launcher):
- **GDI in software** (`gdi32.c`, `gdi_text.c`): bitmaps at every depth, DIB sections, ROP3 blits,
  stretching, regions, clipping, palettes, gamma, and `TransparentBlt`. Text, including `DrawText`,
  uses stb_truetype with the fonts below.
- **DirectDraw in software** (`ddraw.c`): `IDirectDraw` 1/2/4, surfaces with flip chains, `Blt` and
  `BltFast` with color keys, palettes, clippers, and `GetDC`. Each frame on the primary goes to
  `present.c`.
- **waveOut on SDL3** (`wave.c`), with event callbacks. `EVN_NOAUDIO=1` keeps the timing and
  drops the sound.
- **DirectSound on SDL3** (`dsound.c`), which CE prefers when it's there: one looping 16 KB
  secondary buffer at 44.1 kHz that CE's mixer keeps filled just ahead of the play cursor, fed to
  SDL as the device asks, so a shot is heard 50 to 90 ms after it's fired. Through waveOut, CE
  queues 16 KB chunks several deep, and the owner heard shots about a second late. `EVN_DSOUND=0`
  leaves it out (CE uses waveOut again); `EVN_TRACE_DSOUND=1` logs the cursor and CE's writes.
- **GDI+** (`gdiplus.c`): just the bitmap scaling CE uses, 16-bit (555, 565, and ARGB1555, whose
  clear pixels are the rounded ends of CE's pill buttons), 24- and 32-bit, alpha blended.
- **More user32**: window text, child windows, `InvalidateRect`, `WaitMessage`. `MoveWindow` and
  `SetWindowPos` send `WM_MOVE`/`WM_SIZE` only when something changes. The game answers those
  messages with `MoveWindow`, which looped without that check.
- **The Mac Toolbox through QuickTime's dispatcher** (`quicktime.c`). The game still calls the
  routines below through `0x57765C`. Their selectors were worked out from how the game uses each
  one:
  - `GetDateTime` (`0x180008`). It seeds the game's random numbers. A zero seed made the menu loop
    forever.
  - `Microseconds` (`0x180024`): frame timing.
  - `StringToNum`, `NewRgn`, QuickDraw `Random`, `BlockMove`, `MemError` and `DebugStr`.
- **Movies** (`quicktime.c`, `movie.h`): sound-only files play through `music.c`; a movie with
  pictures is decoded by the platform (`movie_mac.m`: AVFoundation; `movie_none.c` elsewhere, where
  it doesn't open and the game goes on). The game makes a GWorld over its own frame buffer
  (`NewGWorldFromPtr`, `'L555'`), gives it to the movie with a box, sets it looping or not, starts
  it, and calls `MoviesTask` each frame; the full-screen player also sets a track's transfer proc,
  called after each frame is drawn. Its clock is the game's. Looked up first in `Nova Plug-ins`,
  then `Nova Files`, so a plug-in's movie wins.

Still stubbed, each logged the first time it's called: the other QuickTime selectors.

## Fonts

The game names its fonts: Geneva for most text and Times for titles in the code, and the rest in
its data. The `cölr` resource names Charcoal for Nova's buttons, and a plug-in or TC can name any
font. On Windows, CE asks players to install Geneva and Charcoal; without them, Windows uses Arial.
Here nothing needs installing. `fonts.c` resolves each name (or each name in a list such as
`"Geneva,Arial,Verdana,Helvetica"`) in this order:

1. A font file in `Nova Plug-ins` or `Nova Files`, at any depth. This is how a plug-in or TC
   brings its own font.
2. For the classic Mac and Windows names, the open fonts built into the engine
   (`third_party/fonts`):
   - DejaVu Sans for Geneva
   - DejaVu Sans Condensed Bold for Charcoal
   - Tinos (the same widths as Times New Roman) for Times
   - DejaVu Sans Mono for Courier and Monaco
3. A font installed on the computer (desktop only).

Anything still unmatched falls back to DejaVu Sans. `EVN_MAC_FONTS=1` uses CE's `Geneva.ttf` and
`Charcoal.ttf` instead, for the original Mac look. That will become a launcher setting.
`tools/build.py fonts-test` checks each path.

To do with `.nplay` (M3): scan the TC's own `Nova Files` and `Nova Plug-ins` too.

## In the game: our additions, in the game's style

Asked for on 2026-11-30. The runtime draws these over the game's frames so they look like part of
Nova:
- **Drawn into the frame:** in software, before the frame goes to the window. Every platform and
  the PNG shots get them, with no GPU code.
- **The game's own look:** its art, fonts and colors, read from the data that's loaded, so a TC's
  or a plug-in's replacements win. `cölr` gives the menu's colors, the button colors and fonts, and
  the main menu's button positions. `ïntf` gives the status bar's art and colors.
- **Knowing the screen:** at each Flip, the return addresses on the game's stack (no hooks). Under
  the frame loop's call at `0x00416f2e`, `0x00486bd7` is the main menu and `0x00486bf0` or
  `0x00486e35` is space; anything else (loading, the splash, the intro) is another screen. A dialog
  with its own loop (New Pilot) keeps the screen it opened over. `EVN_STACKSIG=1` logs the chains.
- **Their clicks are theirs:** a click on one of them doesn't reach the game.

**Wide screens in space: the side panel** (optional, a setting):
- **The layout:** the game is given a screen narrower by the status bar's width. In space, its
  picture goes on the right and the side panel fills the left at the status bar's width, so the
  ship is at the screen's center. On the main menu and the intro, the picture is centered.
- **The art:** the status bar's background, `ïntf` 128's PICT (700 in Nova), decoded in the
  runtime, so a TC's or a plug-in's own wins. A screen taller than it repeats its bottom.
- **Odd widths:** the game draws its picture sheared at a width that isn't a multiple of 4 (1366,
  or 1726 at 1920 less the panel). It's told the width cut down to one; the columns left over
  widen the panel, or the margins.
- **What's in it:** the status bar's art, mirrored, with:
  - **Shortcuts** to a few of the game's commands: the map, missions, player info, hail, land.
    Each presses the key the player has bound to it.
  - **The ships in the system,** when the player's ship has an IFF outfit (mod type 14, "IFF
    (color radar)"; a TC's own IFF outfits count). A list like a chat room's: each ship's name and
    class, in the radar's IFF color. A click targets it.
- **Off:** the game has the whole width, as in Nova.

**Settings and Controls:** two buttons, in space at the bottom of the status bar (over its empty
panel), and in the main menu's bottom right corner.
- **Settings:** window or full screen, the side panel, sound. Nova's own preferences stay under Set
  Prefs.
- **Controls:** the keys, as the player has bound them.

**Plug-ins on the main menu:** beside Open Pilot, in the menu's info colors (the reds of the pilot
details under the buttons):
- `Plug-ins:` and the names of those loaded, or none.
- **Load Plug-ins:** the edition's plug-ins, each with a checkbox, in the game's list colors.
- **Unload Plug-ins:** back to none.
- **A change restarts the game:** Nova reads its data once, at the start, so it comes back to the
  main menu with the new set and the same pilot. The choice is saved in the edition's
  `edition.json`.

**Order of work:**
1. The drawing layer and knowing the screen. Done.
2. The side panel's layout and its shortcuts. Done.
3. Settings and Controls. Done; the game's clock stops while they're up.
4. The plug-ins line and its list, with the edition's folders mounted. Done: each plug-in chosen
   is mounted, from wherever it is, into an empty `.loaded/` folder the game sees as
   `Nova Plug-ins` (no links: the listing shows mount points), and the edition's `Pilots/` as the
   game's `Pilots`.
5. The ship list, once the game's ship table in memory is mapped. Until then the box says "IFF
   Offline".

**Checked** (scripted, `EVN_HOME=generated/home-test` or `generated/home`):
- [tests/shell-wide.txt](../tests/shell-wide.txt), 1366 x 768: the panel, a shortcut (Player
  Info), Settings and Controls on the menu and in space, the game paused under them.
- [tests/shell-plugins-1.txt](../tests/shell-plugins-1.txt) to `-3`, with
  `tools/test_plugins.py`'s two plug-ins: Load, the restart back to the same pilot with the menu
  turned orange, then Unload.
- [tests/shell-1080.txt](../tests/shell-1080.txt), 1920 x 1080: taller than the art, an odd width.
- 1024 x 768: no panel, the buttons on the status bar and the menu.

## Captain Hector, retired (prototype, 2026-11-30)

Asked for on 2026-11-30: Captain Hector still shows up, in every edition, and thanks the people who
made that game instead of saying her old lines. The game is free to play: she never asks for money
or registration.

Cap'n Hector is a real parrot: Hector D. Byrd, an African Grey, she/her (the owner, 2026-12-01).
Wikipedia says Cap'n Hector was named after Ambrosia's office parrot. The game itself spells the name "Captain Hector" (the string at `0x56e235`), and so does the
plug-in; evedit.net uses "Cap'n Hector".

**How Hector works in EV Nova CE r4** (from the exe's code, the data and CE's source):
- **She isn't in the data.** No `përs` or `shïp` in `Nova Files` is hers. After loading every `përs`,
  the loader (from `0x4c3ae2`) fills the last slot, 1023 (resource ID 1151), itself:
  - the name "Captain Hector" and the subtitle "Shareware Enforcer" (strings at `0x56e235` and
    `0x56e245`)
  - a ship from the loaded data: the first ship above 0.88 of an average taken over the ships. In
    Nova that's ship 133, the Starbridge. Under the TCs (from the hook's log): Escape Velocity's
    ship 133, the Confederate Frigate, and EV Override's ship 131, the UE Destroyer. Those two are
    only the Nova engine's picks under the TCs, not her ships: the original games gave her one ship
    each (the owner, 2026-12-01: "Hector only had 3 ships one per each game", "He never had a UE
    Destroyer"), and the EV Nova wiki's Hector page (evnova.miraheze.org/wiki/Hector) names them: a
    Rapier in Escape Velocity, a Helian in EV Override, and in EV Nova "usually a Starbridge" (an IDA
    Frigate or a Raven against stronger pilots). With Ambrosia's own OS X data (`EV Data`, `Override Data 1`
    and `2`: their resource forks made into `.rez`, with the TCs' title screens), CE r4's engine
    picks the Rebel Destroyer (141) for EV and the UE Destroyer (131) again for EVO, so the engine's
    pick isn't her ship there either. The OS X apps' own engines weren't run.
- **When she came:** `0x46ac50` runs once each time the player enters a system (it's called from the
  routine at `0x41d6e0` that fills a system with ships).
  - Unregistered, the chance was 1 in 25,000 up to day 14 after the first run, 1 in 10,000 to
    day 29, 1 in 4,000 to day 59, then 1 in 500.
  - A second flag, set when the registration looked cracked, sent her every time.
  - She's placed at the player's position with the Interceptor AI.
  - Both flags hide in two ship records picked at random at startup (`0x7356e0` and `0x7356e2`,
    fields `+0xab8` and `+0xaba`).
- **Her lines:** `STR# 30000` "Nag Strings", in CE's `Nova.rez`, 13 lines:
  - 1, "Unregistered!", on the main menu
  - 2 to 4, her radio while she's in the system ("Don't forget to register EV Nova!")
  - 5 to 7, when she arrives after day 30 ("Prepare to be destroyed, ...")
  - 8 to 13, when she destroys the player
  - There's no hail or comm quote: slot 1023 has none.
- **In CE she never comes.** CE's `src/k.c` (the "HERETiC crack", redone in 2023) makes the
  registration check (`0x4d44e4`) answer registered, which zeroes the chance. It also changes the
  crack test in `CreateRoid` (`0x4218dd`) so the second flag stays clear. `no-encryption.c` is only
  about pilot files.
- **Other special slots:** more than 20 places in the code test for a ship that is `përs` 1023. Slot 1022
  (ID 1150) is also special: the engine spawns it on its own (`0x426dd0`). Nova leaves it empty.

**The design: Hector as an ordinary `përs`, from a built-in plug-in.** Reviving the engine's own
Hector would mean patching every place that makes her hostile, so she comes back as data instead.
- **In git, text only:** [data/hector.json](../data/hector.json) holds, for each edition:
  - the credits, with a source for every name
  - the visits: each a radio line (`hail`) and a thank-you (`comm`)
  - the ship she flies
- **The plug-in,** built for the edition being played. The prototype is
  [tools/hector.py](../tools/hector.py); later the runtime builds it at startup. It holds:
  - one `përs` per visit, all named "Captain Hector", with the subtitle "Shareware Enforcer
    (retired)". Each one: linked to no system (LinkSyst 30000, see below), independent, the Wimpy
    Trader AI (she never attacks), invincible (ShieldMod -1, like Nova's own Matt Burch `përs`), stock
    weapons, no credits, mission or grants. Her ship is her own ship in that game, from the
    wiki's Hector page (`ship` in `hector.json`): Nova 133, the Starbridge; EV 136, the Rapier; EVO
    143, the Helian (the same IDs in the TCs' data and in Ambrosia's own OS X releases).
  - the highest `përs` IDs nobody uses, below 1150. Nova uses 128 to 643, so its 30 visits get 1120
    to 1149; EV's 12 get 1138 to 1149, EVO's 14 get 1136 to 1149.
  - `STR# 7100` (comm quotes: the hail dialog, after Greetings) and `STR# 7101` (hail quotes: her
    radio line). Each is the list the game would have loaded, with her lines added at the end.
- **When she comes:** a runtime hook at `0x46ac50` (the recompiler's `--hooks hector=0x46ac50`), so at
  the moment the old roll ran: once per system entry.
  - The chance is 1 in 40 (`chance` in `hector.json`). `EVN_HECTOR=off`, `always`, or `N` (1 in N)
    overrides it.
  - If none of her `përs` is in the system already, the hook calls the game's own `përs` spawner
    (`0x4235c0`) with a forced index, the way CE's debug key spawns Hannah Chick. It picks a different
    visit from the last one.
  - The old roll then runs as before and does nothing.
- **Only the hook brings her.** When the game makes a ship, 1 time in 7 it first tries one `përs`
  slot of 1,022 at random (the Nova Bible calls it a 5% chance). `0x4235c0` takes that slot only if
  its LinkSyst matches: -1 (anywhere), this system, or one of the government ranges (10000 up to
  29999). Hers is 30000, so the game never picks her on its own, while the hook's forced index
  doesn't look at LinkSyst. So `EVN_HECTOR=off` turns her off, and the chance stays the same
  however many visits an edition has. (With LinkSyst -1, 30 visits would make about 1 ship in 240
  her.) The plug-in alone, in CE on Windows, brings no Hector.
- **Plug-ins and TCs win** (as for fonts):
  - A plug-in or TC with its own `përs` named "Captain Hector": no built-in plug-in is made. The
    hook matches our name and subtitle, so it leaves theirs to the game's own rules.
  - Ours takes only unused IDs and keeps every existing line of 7100 and 7101, so nothing anyone
    defined changes.
  - It has to load **last**: a later plug-in's own 7100 or 7101 would replace ours and move her
    lines.
  - `STR# 30000` isn't used, so a TC's own nag lines stay as they are.
- **Text that fits:** the hail dialog shows four lines of about 32 characters at 1024 x 768.
  `tools/hector.py` refuses a thank-you that wraps past four lines at 30, or a line over 255 bytes.
- **Plain ASCII:** the engine draws comm and hail text byte for byte as Windows-1252. CE turns Mac
  Roman into Unicode only in its dialog text routine (`src/macroman-fix.c`, at `0x4bc7c7`), so the
  TCs' own comm quotes show "youÕre" for "you’re" in the hail dialog (seen in our runtime; CE on
  Windows most likely does the same, not checked). *Later (2026-12-01):* that was a build from
  before `MultiByteToWideChar` knew Mac Roman; hail text goes through CE's converted routine, and the
  current build shows its quotes right (see *Text* under M3), so non-ASCII lines would now work. `tools/hector.py` refuses anything past ASCII:
  nicknames take straight quotes, as the About screens write them, and Anders Björklund is
  "Bjorklund" in her line (the credits keep the accent).

**Checked** in scripted runs with `EVN_HECTOR=always`, each in its own copy of the run folder
(`generated/run-hector`, and for a TC `generated/run-hector-ev` or `-evo`: CE's game folder with the
TC's `Nova Files`, its `Sillycon.ttf` there too, and its `Plug-Ins` in `Nova Plug-ins`):
- **EV Nova** ([tests/hector-visit.txt](../tests/hector-visit.txt)): entering space, the hook spawns
  her (log: `përs 1012 (ID 1140) -> ship slot 5`). The target display shows "Captain Hector" and
  "Shareware Enforcer (retired)", in a Starbridge. Hailing her (Y), then Greetings, shows "More of
  Ambrosia: thank you, John Champlin, Jen Tontarski, Tom Anthony and Charlene Poletto!" An earlier
  run showed her radio line: "Captain Hector: Hail me, Hector Test. Someone keeps this ship
  flying."
- **Escape Velocity** ([tests/hector-visit-ev.txt](../tests/hector-visit-ev.txt), for EV's own
  dialogs), 2026-12-01 with her own ship: `përs 1020 (ID 1148) -> ship slot 4`, in a Rapier
  ("Class: Rapier"), and Greetings shows "Mark W. Lewis made the logos, titles and main screen; Adam
  Burch added graphics. Thank you!" (shot: `ev-rapier.png`). Earlier runs, in the engine's pick (a
  Confederate Frigate), showed "Thank you, Brian Norwood, for SpacePort, and Zacha Pedro, for the
  Sillycon font!", "Escape Velocity's manual thanks David Richard and Gayle Haarr. So do I: thank
  you!" and her radio line, "Captain Hector: Hector Test, hail me. I have more thanks."
- **EV Override** (the same script, which hails the first twelve ships), 2026-12-01 with her own
  ship: `përs 1014 (ID 1142) -> ship slot 8`, in a Helian ("Class: Helian"), and Greetings shows
  "Ambrosia Software published EV Override. Thank you, Andrew Welch and Matt Slot!" (shot:
  `evo-helian.png`). Earlier runs, in the engine's pick (a UE Destroyer) or a stand-in Shuttle, showed
  "More of Ambrosia: thank you, Chung Ha and John Champlin!" and "Mark W. Lewis and Steve Kody made
  the logos, titles and main screen. Thank you!"
- With a plug-in that has its own Captain Hector, `tools/hector.py` writes nothing and removes its
  earlier file.
- Screenshots and logs are in `generated/hector-shots/` (game art: not in git).
- Found on the way: Nova's Windows defaults target with the `` ` `` key (DirectInput `0x29`). Tab
  isn't bound in flight. Under EV, Tab and then typing in its one-field New Pilot dialog stopped the
  run once (signal 10, a null guest pointer, in `f_004cfdd0`); not looked into.

**The credits** (all in `data/hector.json`, every name with its source; the full beta-tester lists
are there too). Each game's About screen is its "About text", `dësc` 32767, in its data. The three
game folders are CE r4's (Nova) and the two TCs, version 1.1.6, downloaded 2026-12-01 into
`inputs/tcs/` (not in git; sizes and SHA-256 in `hector.json`).

*EV Nova* (30 visits). Sources: the About screen (`Nova Data 5.rez`, ©1996-2008 Ambrosia), the
manual (*EV Nova Documentation.pdf* in CE's `Documentation`: the Credits page and the Documentation
line, ©2001), CE's README ("Authors"), CE's git history, *Nova Bible.txt* in CE's `Documentation`,
Wikipedia's *Escape Velocity Nova* and *Escape Velocity* articles and the EV Nova wiki
(evnova.miraheze.org; both read 2026-12-01). Nova first came out for Mac OS 9 and
Mac OS X. ATMOS, a group of students (since disbanded), also helped bring it to Windows (the owner,
2026-12-01).

| Role | Names | Source |
| --- | --- | --- |
| Engine Programming | Matt Burch ("syntax" in the manual) | About; manual |
| Code Epigraphist (Universal Binary & Modernization) | Rudy Richter | About |
| Concepts, plot, dialogue, scenario, graphics, sound | ATMOS Software Productions | About; manual |
| ATMOS is | Luke "Nuada" Smart, Stephen "-8-" Chick, Philip "particlestan" Chick, Jason "Frandall" Cook, Scott "Eyeya" Vardy, Jarrod "wooly_mammoth" Rainsford, Paul "DalSoth" Pentecost, Dafydd "pipeline" Williams | About (the manual spells Phillip and Dalsoth) |
| Tools Programming | Ralph "Dr.Ralph" Sutherland | About (the manual has Rodger "Dr. Ralph" Sutherland) |
| Ambrosia Software Inc. is | Andrew Welch, Matt Slot, Bernard Cockhern, David Dunham, Jen Tontarski, John Champlin | About |
| Published by Ambrosia Software (2001) | also Ed Ota, Tom Anthony, Charlene Poletto | manual |
| Additional artwork | Adam Burch | About |
| Alpha testing; beta testing | Rodger Sutherland; 40 beta testers | About |
| Nebula images | R. Sutherland, M. Bessell, Research School of Astronomy and Astrophysics, ANU | About |
| Sound | R. Sutherland, E. Slater (environmental); Jonathan Elliot (weapons); Paul Goodwin (vocal and ambient production) | About |
| Vocal Talent | Hannah "Madame Floozy" Chick, Deborah "Lenoré" Chick, Erik Sogn | About |
| Grammar & Editing | Neil "The Antiquarian" Chick, Cathryn Gurrin | About |
| Code | RezLib: Ian Ollmann; SpriteWorld: Vern Jensen, Karl Bunker, Anders Björklund | About |
| Documentation | David Dunham | manual |
| EV Nova Community Edition: its authors | andrews05, FunkyFr3sh | CE's README |
| CE: any screen resolution, the interface scaled to fit; `.nplay` files to play a TC | andrews05 (124 commits) | CE's git history: `ef77bcc`, `6da0036`, `3f79e16` |
| CE: the build and patch macros it's made with; switching between a window and full screen without a restart | FunkyFr3sh (68 commits) | `75efe33`, `8456b27`, `524400c`, `77c84d3` |
| CE: the exe large address aware, its memory pool raised from 1 GB to 2 GB | SeverianVoid | `a0ce1e7` |
| CE: an off-by-one in the ship stats display fixed | Throstur | `7c3fb17` |
| WineNova | Geek | the owner |
| The EV Nova Resource Bible | Matt Burch | *Nova Bible.txt* |
| Developed the engine, "while also working a second job as an engineer" | Matt Burch | Wikipedia |
| Director; managed the project | Andrew Welch | Wikipedia |
| Introduced the LASIK technique to ATMOS | Andrew Welch | EV Nova wiki |
| Students from Tasmania who started the modding project "Override Nova", then signed with Ambrosia | Dafydd Williams, Jason Cook, Scott Vardy | Wikipedia |
| ATMOS Software Productions Pty. Ltd., an Australian company | ATMOS | EV Nova wiki |
| Concept art of the Patrol Boat, Carachnor and Subarashii; texture work on the Starbridge | Philip Chick | EV Nova wiki (spelled Phillip) |
| Helped Scott Vardy with the first thinking about the setting | Jarrod Rainsford | EV Nova wiki |
| w00tware tools for making EV Nova; nebula images, environmental sounds | Ralph "Dr.Ralph" Sutherland | EV Nova wiki |
| w00tware tools; alpha testing | Rodger Sutherland | EV Nova wiki |

Where the manual and the About screen differ, the visits follow the About screen: it's what the game
itself shows.

*Escape Velocity*, from the *EV Classic for Nova* TC (12 visits). Sources: the About screen (`EV
Data.rez`), the TC's `Read Me.rtf`, `Play Escape Velocity.nplay` (its author field) and *Escape
Velocity Documentation.pdf* (its first page, ©1995-6 Ambrosia), and Wikipedia's *Escape Velocity*
article (read 2026-12-01).

| Role | Names | Source |
| --- | --- | --- |
| Engine Programming; Game & Sprite Artwork; Scenario Design | Matt Burch | About |
| Logos, Titles, Main Screen Art | Mark W. Lewis | About |
| Additional Graphics | Adam Burch | About |
| Music | Killer Tracks & Ambrosia Labs | About |
| Additional missions | Jeremy Condit, Doug Hempel, Tim Aldrich | About |
| Ambrosia Software Inc. is | Andrew Welch, Matt Slot, Bernard Cockhern, David Dunham, Chung Ha, John Champlin | About |
| Beta Testers | 45 names | About |
| Vocal Talent and Stunt Coordinator | Patrick Delahanty | About |
| Documentation | Matt Burch, Andrew Welch; special thanks to David Richard, Gayle Haarr | the manual |
| Programmed all of it but the registration system and some libraries; wrote the scenario | Matt Burch | Wikipedia |
| The fighter pilot voices | Patrick Delahanty | Wikipedia |
| Ambrosia, headed by Andrew Welch: marketing, registration, distribution, libraries | Andrew Welch | Wikipedia |
| Ported to the Nova engine | Andrew Simmonds (andrews05) | About; the `.nplay` and read-me give the handle |
| The port's thanks | Brian Norwood (SpacePort), EVWeb (the Hawk icon), Qaanol (Manual Flares), Zacha Pedro (the Sillycon font), the EVDC | About |
| Fix for "Deliver Refined Toxins" | Chamrin | read-me |

*EV Override*, from the *EV Override for Nova* TC (14 visits). Sources: the About screen
(`Override Data 1.rez`), the TC's `Read Me.rtf`, `Play EV Override.nplay`, *Unofficial UE Training
Manual.pdf* (its first page, ©1996-8 Ambrosia), and Wikipedia's *Escape Velocity Override* and
*Escape Velocity* articles (read 2026-12-01).

| Role | Names | Source |
| --- | --- | --- |
| Engine Programming | Matt Burch | About |
| Game & Sprite Artwork | Matt Burch, Chris West, Peter Cartwright | About |
| Logos, Titles, Main Screen Art | Mark W. Lewis, Steve Kody | About |
| Music | Killer Tracks & Ambrosia Labs | About |
| Scenario Design | Peter Cartwright ("author of EV Override" in the read-me) | About; read-me |
| Vocal Talent | Patrick Delahanty | About |
| Ambrosia Software Inc. is | Andrew Welch, Matt Slot, Bernard Cockhern, David Dunham, Chung Ha, John Champlin | About |
| Beta Testers | 17 names | About |
| Documentation | David Dunham; special thanks to Andrew Welch, Matt Burch, Peter Cartwright | the manual |
| Wrote it "with the support of his school-friends"; it began as a plug-in, and Ambrosia took it up as a sequel | Peter Cartwright | Wikipedia |
| Designer | Matt Burch | Wikipedia (infobox) |
| A plug-in of extra fighter pilot phrases, later part of EV Override (its maker unnamed) | | Wikipedia |
| Ported to the Nova engine | Andrew Simmonds (andrews05) | About; `.nplay`; read-me |
| The port's thanks | Brian Norwood (SpacePort), Edwards (the Random Mission Fix), Zacha Pedro (the Sillycon font), the EVDC | About |

Neither TC has a `përs` of its own named Captain Hector (each has cameo `përs` named Andrew Welch and
Matt Burch), so ours comes in both.

**What the runtime still needs** (the files involved belong to other work in progress):
- **The hook in every build:** `--hooks hector=0x46ac50` in the translation step, with the address
  kept per build in `meta/` (an address for one exact exe). `runtime/portable/hector.c` goes into
  `tools/build.py`'s runtime list too. Until then it can't link into the normal build:
  `rt_hook_hector` exists only in a hooked `table.c`.
  - The prototype translates into `generated/c-hector` (only `funcs_001.c` and `table.c` change) and
    links `build/hector/boot` with the shared build's other objects.
  - Pass `--hooks` and `--patches meta/EV_Nova.ce-r4.patches.json` (the title flames, `0x48c19b`,
    `funcs_002.c`) in the same translation run: a run with only one of them drops the other. The
    prototype's `funcs_002` object comes from the shared build, so it already has the patch.
- **Registering the hook:** `hector.c` does it from a constructor. A Windows build needs a
  `hector_init()` called at startup instead.
- **The plug-in at startup:** `tools/hector.py`'s steps in C, run on the edition's mounted files. The
  `.rez` is kept in memory, and `vfs` serves it as the last file in `Nova Plug-ins` (see *The
  logical pointer: mounts*). In the prototype the file is copied into the run copy's
  `Nova Plug-ins`.
- **Her IDs to the hook:** the builder hands its IDs to the hook directly. The prototype's hook finds
  them by name and subtitle, up to 32 (Nova has 30).
- **Settings:** how often she comes, and off.

- **The edition:** the launcher knows which game is being played and passes it on (`nova`, `ev`,
  `evo`), as `--edition` does for the prototype. For any other TC, see *Decisions for you*.

Nothing is blocked. Not done yet: the runtime parts above, and a check of the text on CE under
Windows.

## M2: done (2026-11-30)

- **The window:** `user32_present` draws each finished frame into the game's SDL window with an
  SDL renderer (Metal on the Mac), letterboxed at the frame's shape. The mouse is mapped back to the
  frame's pixels, so clicks land in the bars' shape too.
- **Input:** mouse, keyboard, typing and focus come from SDL as the game's window messages. The
  mouse buttons are also kept for `GetAsyncKeyState`.
- **For working on the game:**
  - `EVN_WINDOWED=1` shows the full-screen game in a window, and the game isn't told.
  - `EVN_SCREEN=<w>x<h>` fixes the screen size the game sees.
  - `EVN_INPUT=<file>` scripts clicks, keys, typing and screenshots by time.
  - A scripted run doesn't take the focus, and ignores the real mouse and keyboard.
- **Checked** with [tests/m2-new-pilot.txt](../tests/m2-new-pilot.txt), at 1024 x 768:
  - the main menu
  - a new pilot: names typed, Tab between fields
  - the ship's name, then the intro's pages
  - in space, turning and thrusting; L gets landing clearance from Port Kane
  - Quit Nova ends the run
- **Measured:** about 45 frames a second at the menu and 30 in space, Nova's own rate. It's about
  15 s from start to the main menu.
- No new stand-ins or recompiler opcodes were needed on this path.

## Where M3 stands (2026-12-01)

Nova plays as normal: the owner, who knows the game, finds it so after these runs. Against the M3
row above, what's left is opening a Mac pilot; music on Windows and Linux waits on an MP3 decoder,
and movies there on a video decoder. See *Next steps (M3)*.

**From the owner's own play (2026-12-01), fixed:** shots heard a second late (DirectSound, above);
the bar's pill buttons cut off (GDI+ ARGB1555); the cursor gone over Settings, Controls and the
side panel (the system's arrow is shown wherever the shell draws); the side panel at wide screens
(it shows from 1218 wide, Settings says when the screen is too narrow, and on a screen taller than
the status bar's art both columns continue its pattern down). The owner's layout for wide screens
(2026-12-01): a bar on each side, in space all of the middle is the game, the ship at the center.
That's the side panel's design (the shortcuts on the left, the game's status bar on the right); for
art with no pattern below its boxes (EV Classic's and EV Override's, 547 tall), both bars now
stretch its last box to the screen's bottom, and the left bar's boxes take the art's own inside
color, so the TCs' bars are full height and green like their status bars. **Display and zoom** (the owner's design, 2026-12-01: the
launcher decides, and the game always fills its window or the screen): the launcher's Play screen
has Display (Full screen or Window; Cmd+F in the game switches, and the game remembers it) and Zoom,
both saved in the player's folder's settings.json, which the game reads at the start. Zoom is the
screen's pixels to one of the game's: Auto, the default, is the screen's own scale, so on a 4K
screen that looks like 1920 × 1080 the game is given 1920 × 1080, its menus, bars and space the
size everything else on the screen is, every pixel drawn as 2 × 2, sharp; None gives it every pixel
(3840 × 2160), more of space and everything half the size. The game is kept at least 1024 × 768
(its menus), so a zoom too large for the screen is lowered. `EVN_ZOOM` sets it for a test run.
This replaces the earlier High resolution setting (the game given every pixel, which the owner
found too small). CE's `ui_scale` (ddraw.ini) can't stand in for a zoom: it enlarges dialogs, the
status bar and every font but not the main menu's art, whose text then overlaps it. Fixed after the owner played it in the app
(2026-12-01): the window was sized in the game's pixels where SDL takes points, so at high
resolution it was twice the screen (the owner saw its top-left quarter, the rest blurred by the 2x);
and full screen never covered the screen in either mode, because setting a window's aspect ratio
puts a full-screen SDL window back at its windowed size (now not done while full screen). Every
window now has the screen's own pixels, and a picture smaller than them is enlarged with SDL's
pixel-art scaling, so the normal 1920 × 1080 on a 4K screen is sharp too, not blurred by the system.
`EVN_TRACE_WINDOW=1` logs the window's sizes. The bar's Gamble plays its race movies
(`tests/m3-gamble.txt`). The title's flames changed to a random frame every 5 ticks (12 a second) by
CE's own code, at 60 ticks a second as on Windows; the owner found them too fast, so they're slowed
to 6 a second by a patch (see *Decisions for you*).

**Works, checked with scripted runs:**
- **Land:** L for clearance, A (approach target) to fly there, L again. Port Kane, Snowmelt
  and Ryll in Nova; Levo in EV Classic; Earth in EV Override.
- **The spaceport:** the Bar, the Mission BBS / Mission Computer, the Trade Center (10 tons of
  food bought), the Outfitter (the Map bought, and the map then shows more), Leave. The game's own
  offers on the first landing (the old captain, a courier; in EV Override, the UE officer's first
  mission).
- **Hyperspace:** the map, a system picked on it, J. Fomalhaut to Tichel and Kania onward in Nova,
  Levo to Vulcan in EV Classic, Sol to Centauri in EV Override (picked with `\`). The fuel goes
  down.
- **Combat:** a test plug-in (`tools/traffic_plugin.py`, made from the game's own files) sets up the
  fight: a new pilot starts in Kania with only one kind of ship about. ` targets a ship; A ("Approach
  target") only turns to it, and Up flies there.
  - **Hits:** the Shuttle fires at a Leviathan and its shield falls (100% to 84%, and to 78% in a
    second run). [tests/m3-combat.txt](../tests/m3-combat.txt).
  - **To the end:** a Fed Patrol Boat against a Leviathan that can't move, in Kania emptied of its
    planets and stations. Its shield goes, then its armor; at a third of its armor it's "Disabled";
    then it explodes and the display says "No Target". [tests/m3-fight.txt](../tests/m3-fight.txt);
    with `EVN_TRACE_TEXT=all` the log has the target display's text, so a run can be checked
    without looking.
  - **Under fire** (a trial run with Port Kane still there): other ships joined in, most likely the
    station's defence, and shot the Patrol Boat's shield and armor down to "Ship disabled."; a
    passing ship then boarded it and took 3,150 credits.
  - **Boarding:** a Leviathan that starts disabled (`--derelict`: a government whose ships start
    as derelicts) and can't move. The Shuttle closes in by rounds (face it and thrust; Down turns
    the ship to face backwards and the same thrust stops it; B), past the game's own "You're not
    close enough to board this ship." and "You're moving too fast to board this ship.", to the board
    screen ("Select what to plunder from this ship:", Energy, Capture Odds, Abort). Energy: "You
    couldn't store any of the energy you transferred from this ship." (the fuel was full), and in
    one run "Oops! You tripped this ship's security self-destruct mechanism." and the Leviathan blew
    up. [tests/m3-board.txt](../tests/m3-board.txt). Capture Odds read 0%, even from a Fed Patrol
    Boat (crew 10) against a crew of 1 (`--crew 1`), so Capture Ship stays greyed. That's normal
    for a new pilot, as the owner confirms from playing Nova.
  - The plug-in's options: `--ship`, `--system`, `--count`, `--ai`, `--govt`, `--start-ship`,
    `--start-speed`, `--inertialess` (stops when the thrust stops), `--still` (the ship can't
    move), `--crew`, `--derelict` (it starts disabled), `--empty` (no planets or stations).
- **Missions:** Nova's first mission, Barry's "Head to Sol", from offer to completion. A new pilot
  lands at Port Kane; Barry asks to be taken to Earth (Yes), his briefing (Okay), Leave; the map,
  Tichel, J; in Tichel, Sol on the map, J; in Sol, L picks Earth and the ship closes in and lands;
  the completion text ("As soon as you land, Barry gives you a hand...") shows, and after Okay he's
  gone from the mission list. The map won't plot a route through systems not yet visited, so each
  jump is picked on its own. A script brakes with Down (turns the ship to face backwards) and a
  little Up. [tests/m3-mission.txt](../tests/m3-mission.txt), about three minutes.
- **Saving and opening a pilot:** a landing saves the pilot into the edition's `Pilots`. EV
  Classic's own pilot (Rick Hardslab, a Windows pilot from the TC) opens through `Last Pilot`.
  A Mac pilot won't open as it is: its data is in the resource fork (type `NpïL`: 128 "Pilot Data",
  59,826 bytes, and 129 named after the ship, 26,366 bytes, both encrypted), where a Windows `.plt`
  is one flat file of about 86,120 bytes laid out differently. Opening one needs a pilot converter
  (the archive's Utilities has Mac-to-Windows ones to learn the mapping from).
- **A TC through `.nplay`:** EV Classic for Nova runs as an edition: its menu, colors, font
  (Sillycon, from the TC's top folder), status bar and data. See *A TC* below.
- **Music:** the game's `.mp3` music plays (`music.c`: QuickTime's Movie Toolbox calls for a
  sound-only movie, decoded with AudioToolbox on the Mac into an SDL stream). The volume is the
  game's (`SetMovieVolume`, selector `0x2F`), and the player's mute silences it.
- **Text:** the Mac code page is now Mac Roman in `MultiByteToWideChar` (CE turns the game's
  text into wide characters with `CP_MACCP`, then draws it with `DrawTextW`). Curly quotes, dashes
  and accents show as on the Mac, and so do the characters Windows-1252 lacks (π, ≠, ∞, Ω, √, ﬁ):
  the text drawing works in Unicode, and every font the game falls back to has them.
  CE's text routine has two more `DrawTextA` calls it doesn't convert (`0x4BCB9B`: button titles
  and the target's ship and class names; `0x4BCD0A`: measuring a dialog's text); we decode those as
  Mac Roman too (`gdi_text.c`, `mac_text`). Comm and hail text goes through the converted calls, so
  its curly quotes show (seen in EV Classic and EV Override). `EVN_TRACE_TEXT=1` logs each text
  call's caller and any text that isn't ASCII (`=all`: every string).
- **Loading:** about 3.5 s from start to the main menu, down from about 15. The time went to
  converting each 16-bit frame pixel by pixel; it's a table now.
- **Frames:** the menu and space wait for the display's tick (60 Hz) at each flip, as DirectDraw
  waits for the display; loading, the splash and fades don't wait, and show a frame a tick (as
  cnc-ddraw, CE's own, does). About 45 frames a second at the menu and in space. The game keeps
  time by the clock, not by frames: a ship thrusting for 3 s goes as far at 24 and 36 frames a
  second.

**A TC** (as the launcher will lay it out): the TC as downloaded inside its edition's folder
(`~/EV Nova/EV Classic/EV Classic for Nova/`), found by its `Nova Files` or `.nplay`; or
`EVN_TC=<folder or .nplay>`, or the game's second argument. It's mounted as `C:\TC` and passed to
the game as its first argument, as a double-clicked `.nplay` does; CE makes it the current folder.
- The TC's own plug-ins (its `Plug-Ins`) are listed with the edition's, and chosen the first time,
  as CE loads them.
- Its sample pilots are copied into the new edition's `Pilots`.
- The shell reads its look from the TC's data; the fonts are searched in its plug-ins, its data
  and its top folder.

**For test runs:** `EVN_SEED=<n>` starts the game's clock and QuickDraw's random numbers at the same
place each run, so a given pilot starts the same way. A new pilot's start (Snowmelt, Ryll or Port
Kane) still varies, as does what the game offers later, since its random numbers also follow its
threads' timing. `EVN_HZ=<n>` sets the display's rate.
[tests/m3-ev-classic.txt](../tests/m3-ev-classic.txt) runs the whole EV Classic path,
[tests/m3-ev-override.txt](../tests/m3-ev-override.txt) the same in EV Override (a new pilot, Earth,
the jump to Centauri), [tests/m3-nova.txt](../tests/m3-nova.txt) the Nova landing, and
[tests/m3-combat.txt](../tests/m3-combat.txt) and [tests/m3-fight.txt](../tests/m3-fight.txt) the
fights, [tests/m3-board.txt](../tests/m3-board.txt) boarding, and
[tests/m3-mission.txt](../tests/m3-mission.txt) a mission from offer to completion (with
`python3 tools/traffic_plugin.py`; each script's header gives its options).

## Where M4 stands (2026-12-01)

Started at the owner's word ("Jump to m4"), with M3's Mac pilot still open. Built:
- **The game as a module.** `runtime/xi_game.h`, `xi_module.c` and `portable/xi_load.c`, from
  ffxi-native: the translation and `xi_module.c` compile into `ev_game.dylib`, exporting one symbol;
  the host (`tools/build.py host`: the runtime and `tests/boot.c` with `XI_SPLIT`) loads it
  (`EVN_MODULE`), hands it four functions and binds the guest window. The translation needs only
  `rt_call_indirect`, `rt_fatal`, `rt_cpuid` and `rt_safepoint` from the runtime. A hook field is
  ready for Captain Hector (`EV_HOOK_HECTOR`, `hook_hector`). Checked: `tests/m3-gamble.txt` passes on
  the split host.
- **The launcher** (`launcher/`, Tauri 2, from ffxi-native's): identifies `EV Nova.exe` by SHA-256
  against `meta/builds.json` (its metadata, patches and hooks), translates in process (`ev-recomp` as
  a library), compiles the module with clang (or zig, downloaded and checked, when the Mac has no
  compiler), a few files at once by memory (one per 5 GB), caching objects by what made them.
  Measured: 74 seconds from nothing on this Mac (16 GB, 3 at a time); the module it made passes
  `m3-gamble` and has the flame patch (6 a second). Gets the game: the player's own folder (its
  plug-ins and pilots copied into `~/EV Nova/EV Nova`, never moved) or CE downloaded from
  `mirror.json`'s addresses in turn, size and SHA-256 checked. The Play screen: the edition (EV Nova;
  EV Override and EV Classic downloaded into their folders when first picked, kept zipped; any other
  TC in `~/EV Nova`), its plug-ins (edition.json, as the shell reads it), Play. While the game runs
  the launcher leaves the Dock. `--identify` and `--make-game` run it without the window.
- **Plug-in files read in place:** the runtime now opens `.evn`, `.evo` and `.ev` as zips, as
  *One extension per game* says (it took only `.zip`).
- **macOS 11 and later:** the runtime's address waits use `os_sync_wait_on_address` from 14.4 and the
  kernel's ulock calls before (as libc++ does), so the Universal app runs on older Intel Macs.
- **The app** (`tools/package_mac.py`): Universal launcher and host, the host as `EV Nova Game.app`
  inside (its own name and icon in the Dock) with SDL3.framework from SDL's own release, signed inside
  out with the hardened runtime; the host alone has library validation off, since the module is
  compiled on the player's Mac. The icon is original (`launcher/icon.swift`). 38 MB, 16 MB zipped.
  Checked on the app as packaged, signed with the owner's Developer ID: both programs are Universal;
  the launcher inside it identifies CE r4 and makes the game from nothing in 74 seconds from its own
  copy of the engine; the hardened game host loads that module (signed only by the linker) and
  passes `m3-gamble` (the race movie and the winnings).
- **Notarized** at the owner's go-ahead (2026-12-01): `python3 tools/package_mac.py --notarize
  ffxi-native` (ffxi-native's notarytool profile, the same team). Apple accepted it with no issues
  in its log (submission `8cf39383-76aa-4ad0-95a9-b6156fc2ab7c`; with the new icon,
  `4aef340f-410f-44f4-9b89-409d6b71f96c`; with the window and side bar fixes,
  `bdd652b9-70cb-488a-816b-eea3c0afabd7`; with the launcher's Display and Zoom,
  `aee40710-0395-4f19-9b91-133ea927baf5`; with Find plug-ins, the reviews and the quit fix,
  `c301f406-58ad-442a-8d1f-75ed3ccdaa8b`; with the update check and the merged converter,
  `7292a348-9fb8-4bf1-bbaf-bc74b49cb404`), the ticket is stapled, and
  Gatekeeper says "accepted, Notarized Developer ID". `build/EV Nova.zip` is the stapled app, ready
  to hand out.
- **Released** at the owner's word (2026-12-01): [v0.1.0](https://github.com/tagban/EVN-Native/releases/tag/v0.1.0),
  `EV-Nova-0.1.0-mac.zip` (the notarized app, SHA-256 `fb893233729a5315…`). A later release needs
  a higher version in `launcher/src-tauri/tauri.conf.json` and `Cargo.toml` and a tag to match
  (`v0.1.1`), as a full release (not a draft or pre-release), with a `.zip` named `…-mac.zip`:
  that's what the launcher's update check offers.
- **Released v0.1.1** at the owner's word (2026-12-01):
  [v0.1.1](https://github.com/tagban/EVN-Native/releases/tag/v0.1.1), `EV-Nova-0.1.1-mac.zip`
  (notarized, submission `4c8d607a-6e14-4c65-ad70-f0a902591894`, no issues in Apple's log; stapled;
  SHA-256 `4a3bf6e45d7662b4…`), now the latest release, so 0.1.0's update check offers it.
  v0.1.0's host never loads a plug-in that is a folder or a zip, which is every `.evn`, `.evo` and
  `.ev` the archive offers; 0.1.1's does (plug-ins laid flat, the zip reader knowing
  those extensions), and its scripted runs keep their script. Its packaged host loads archive
  item 1229 and plays the music; the zip unpacked passes Gatekeeper as "Notarized Developer ID".
- **Released v0.1.2** at the owner's word (2026-12-02, "Just cut that release"):
  [v0.1.2](https://github.com/tagban/EVN-Native/releases/tag/v0.1.2), the latest, with all four
  files: `EV-Nova-0.1.2-mac.zip` (notarized, submission `ededdca1-1200-42a8-b363-8b8d8913f36a`, no
  issues; SHA-256 `abe617f250b277ba…`), and the Windows installer, AppImage and `.deb` from run
  46798162198. The owner's first try of 0.1.1 on Windows found **Make the game** worded for the Mac
  (no compiler "on this Mac", Apple's command line tools offered); 0.1.2 tells the window its
  system, and on Windows and Linux Make the game downloads zig first and then makes the game. The
  Mac's launcher is unchanged but for the version. Made as a draft (pinned to `2d05738`) that CI and
  the Mac filled, then published; the run the tag started was canceled, as it would only rebuild
  the same files.

Not yet, against the M4 row:
- **The launcher's own updates:** done the owner's way (2026-12-01, "set updates to look at the
  github releases"). `update.rs` asks GitHub for tagban/EVN-Native's latest release as the window
  opens (at most every 12 hours) and when the version is clicked; a newer one shows in the footer
  and opens its page, where the player gets the new app. Drafts and pre-releases are never offered.
  Installing it in place (Tauri's updater) would need an update signing key: later, if wanted.
- **The game's updates** (CE's ETag, rebuilding when the exe changes): the launcher rebuilds when its
  engine changes (`engine.txt`), not yet when CE does.
- **Seen in its window:** the window was checked in a browser with stand-in data at each stage; the
  owner declined screen access, so a click-through of the real app is the owner's.
- **Intel:** built for Intel, not run on one. The owner has no Intel Mac and is taking it as
  working (2026-12-01); it runs well on an M4 Mac mini.
- **Drag a plug-in or TC onto the app** and opening `.evn` by double-click: M5's.


1. **Combat, the rest:** a ship that fights back on purpose, rather than a station's defence
   (`traffic_plugin.py --ship "Fed Patrol Boat" --ai 3` with a hostile government).
2. **Mac pilots:** a converter from the Mac pilot (resource fork, `NpïL` 128 and 129) to the
   Windows `.plt`, so the shell can open a Mac player's pilot; or the shell converts it on opening.
   The encryption and the field layout are to learn from the archive's converters and the pilot
   code in the recompiled game.
3. **Movies on Windows and Linux:** `movie_mac.m` decodes with AVFoundation; the others need
   Media Foundation (Windows) and a decoder for Linux (MPEG-4 Part 2).
4. **Music on Windows and Linux:** `music.c` decodes with AudioToolbox, so it's Mac-only. The
   others need an MP3 decoder (dr_mp3 or minimp3, both public domain): to be downloaded and vendored.
5. **A fixed-step clock for test runs,** so the game's random numbers repeat and a whole spaceport
   visit can be scripted.
6. **Sound effects with audio on:** the owner listened (2026-12-01); shots were late through
   waveOut, so DirectSound is now provided. To confirm by ear that shots are on time.
7. The opcodes still missing in the recompiler (`fxtract`, `fbstp`, `jcxz`), if the number
   formatting near `0x527500` is reached.
8. ~~`TerminateThread` isn't supported~~ Done (2026-12-01): threads suspend and end for real at
   safe points, which fixed the crash on quitting from the main menu.
9. Movies are rare in play: Nova's data names only `Race 1.mov` to `Race 4.mov` (`dësc` 32760 to
   32763), for the bar's Gamble. Plug-ins and TCs may bring more (the full-screen player, with a
   transfer proc, is in the code but untested with a real file).
10. A dialog over the main menu (New Pilot's "There's already a pilot file loaded") is taken for
    the game screen by the shell, which then draws the side panel around the menu.

## Decisions for you

- Decided: the project is EVN-Native, public on GitHub (`tagban/EVN-Native`), MIT-licensed.
- Decided (2026-11-30), see *Plug-ins and TCs*:
  - The player's folders are `EV Nova` in the home folder, on macOS, Windows and Linux.
  - The Play screen picks the game first: EV Nova, EV Override, Escape Velocity, or any TC.
  - Superseded the same day: each edition has its own `Plugins/` and `Pilots/` (see below). Was:
    one `Plugins/` folder holds every plug-in, kept zipped, with one extension per game: `.evn`,
    `.evo`, `.ev`, and a TC's own.
  - We convert the whole Ambrosia add-on archive ahead of time and post it as `.evn`, `.evo` and
    `.ev` files with an index. The project's author hosts it. The batch tool runs `unar` on our
    machine, so the launcher never ships it.
- The converter: decided (2026-12-01): our own, from the formats. For EV and EV Override plug-ins
  too: we don't wait for SpacePort's authors.
- Hosting for evedit.net: a static site plus object storage for the files (recommended:
  Cloudflare Pages and R2 under evedit.net, with an archive.org mirror), and the address authors
  write to for a takedown.
- The archive's categories: the collection's own folders (Plug-ins, Cheats, Guides, Utilities, and
  Misc for Nova), as the site's design uses them.
- Decided (2026-11-30): the launcher app picks the edition, and a TC is downloaded the first time
  it's picked. Each edition has its own `Plugins/` and `Pilots/`, and remembers its last plug-ins
  and pilot.
- Decided (2026-11-30), see *In the game*: Settings and Controls buttons in space and on the main
  menu; plug-ins shown and changed beside Open Pilot; an optional side panel in space with shortcuts
  and, with an IFF outfit, the ships in the system.
- Decided (2026-11-30): evedit.net is the project's home: the archive, the library of preserved
  documents, docs, and later EV Edit.
- Decided (2026-11-30): the site's section for downloads is the Archive, not a Store. It uses EV
  Nova's own sprites throughout, extracted at build time and never in git, with no logos. A written
  OK from Matt Burch for EVN-Native would settle the art's rights.
- `.evo` is also the HD DVD video extension. Keep it (recommended; the clash only affects
  double-clicking), or pick another.
- One launcher UI for desktop and mobile (Tauri 2), or a separate mobile shell.
- Captain Hector (see *Captain Hector, retired*):
  - Decided (2026-12-01): the two TCs were downloaded for their credits.
  - How often she comes: proposed 1 in 40 system entries, with a setting to turn her off.
  - Her subtitle: proposed "Shareware Enforcer (retired)".
  - Any other TC: proposed no Hector, since we have no thank-yous for it. A TC can bring its own.
  - Where EV Nova's manual and About screen spell a name differently (Phillip or Philip Chick,
    Dalsoth or DalSoth, Rodger or Ralph Sutherland for Tools Programming), her lines follow the
    About screen. Asking ATMOS would settle it.
- Decided (2026-12-01): the title's flames are slowed to 6 a second. CE picks a random frame every 5
  ticks (`add edx, 5` at `0x48c19b`), 12 a second at Windows' 60 ticks, which the owner found too
  fast. `meta/EV_Nova.ce-r4.patches.json` makes it every 10 ticks; the translation step applies it
  (`--patches`, README), and only `funcs_002.c` changes. Measured: 18 changes in 3 seconds at the
  main menu. That file is where any other change to CE's behavior goes, each with its reason.
- M4 (2026-12-01): the app's identifier is `net.evedit.evnova` (the game's `net.evedit.evnova.game`),
  minimum macOS 11; notarized with the owner's Developer ID (the owner's go-ahead, 2026-12-01). To
  decide: the updater's signing key. The icon (original, `launcher/icon.swift`): "EV" over "NOVA" in
  silver, with "NATIVE" small on the planet, at the owner's word (2026-12-01).
- Mobile releases (b): wait until permission is in writing. Desktop is decided: the launcher builds
  the game on the player's machine (a).
- Who to contact:
  - andrews05 and FunkyFr3sh, about building on CE
  - andrews05, Michael Hewitt and Brian Norwood, about SpacePort and the plug-in converters
