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
| Music and movies | QuickTime for Windows (`QuickTime.qts`, loaded by name): `Nova Music.mp3` (7.8 min) and `Race 1–4.mov` (MPEG-4 Video, 768×384, about 4.5 s each) | music: dr_mp3 on every platform. Movies: the platform's decoder (AVFoundation, Media Foundation, MediaCodec, libavcodec). macOS still decodes them. | new |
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
| M3 Playable | new pilot, fly, fight, land, trade, outfit, missions, hyperspace, save and load; sound, music, intro movies; an existing Windows or Mac pilot opens; a TC runs through `.nplay` |
| M4 The app | `EV Nova.app` is the launcher (see *The launcher*): first run gets the game and builds it, later runs play it and update it. Universal (Apple silicon and Intel); Retina, full screen, Cmd-Q; Developer ID signed and notarized |
| M5 Plug-ins | Mac plug-ins (resource forks) converted natively when installed, replacing `Convert Plug-ins.exe`; drag a plug-in or TC onto the app to install it |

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

### 4. Linux

- x86_64 and aarch64 builds on SDL3 (Vulkan, falling back to OpenGL), for Wayland and X11.
- Flatpak, AppImage and `.deb`. On the Steam Deck: a controller layout, and Game Mode through
  "Add a Non-Steam Game".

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

## Plug-ins and TCs: the player's folders and the plug-in manager

Plug-ins and total conversions are a large part of why people still play Nova. They have to keep
working, and the launcher should make them easier to use than on Windows.

**How the game finds them today** (CE's read-me and the Nova Bible):
- The game loads `Nova Files`, `Nova Plug-ins` and `Pilots` from one data folder. That's normally
  the `EV Nova` folder, but CE also takes a folder path as its first argument, or from a `.nplay`
  file the player double-clicks. That's how TCs are played.
  - With no `Nova Files` in that folder, it uses the main game's.
  - With no `Nova Plug-ins`, it tries `Plug-ins` (the Mac name).
- `Nova Files` loads first, then the plug-ins. A plug-in's resource replaces the same-numbered one
  loaded before it, so load order decides conflicts.
- Plug-ins can carry more than resources: shipyard movies (`.mov`) and, here, fonts.

**The player's folders.** CE's download is the launcher's own copy: replaced on updates, never
edited. Everything the player owns lives in folders of their own, by default `EV Nova` in
Documents, where they're easy to find and back up:
- `Plug-ins/` holds the plug-ins.
- `TCs/` holds one folder per TC (its own `Nova Files`, `Nova Plug-ins`, `Pilots`).
- `Pilots/` holds the main game's pilots.
- Settings sit next to these.

The launcher can point at another location (a synced folder, an old `EV Nova` folder).

**The logical pointer: mounts.** The game always sees one Windows layout, `C:\EV Nova\` with
`Nova Files`, `Nova Plug-ins` and `Pilots`, and the runtime's file layer (`vfs`) maps each part to
a real folder when the game starts:
- `C:\EV Nova` is CE's copy.
- `C:\EV Nova\Nova Plug-ins` is a folder made of the enabled plug-ins only, each mounted from
  wherever it sits.
- `C:\EV Nova\Pilots` and the settings are the player's folders, so the game's writes land there.
- A TC is mounted as its own folder and passed as the first argument, the way `.nplay` does it.
  The game's own fallbacks do the rest.

Everything that reads plug-ins sees the same set: the game, `fonts.c`, and later sounds and movies.
Nothing needs copying or moving to switch plug-ins on or off.

**The plug-in manager** (a launcher screen):
- **List:** each plug-in with its name, size, date and kind (Windows `.rez`, Mac plug-in to
  convert, TC, fonts or movies), and an on/off switch. Off only hides it from the mounted set; the
  file stays where it is.
- **Install:** drag in a file, folder or `.zip`, or choose one. A folder with its own `Nova Files`
  goes to TCs. Mac plug-ins are converted on the way in (M5, replacing `Convert Plug-ins.exe`).
  Archives are kept, unpacked.
- **Order and conflicts:** show the load order and which plug-ins replace the same resources, by
  reading each `.rez` resource map. Later, allow changing the order.
- **Setups** (later): a named set, the main game or a TC plus the plug-ins switched on, each with
  its own pilots. A pilot made with plug-ins can break without them.
- **TCs:** listed on their own, each with Play, and `.nplay` files open in the launcher.

**The other menus:** Play; Pilots (open the folder, back up); Settings: window or full screen,
scaling, CE's Mac fonts (`EVN_MAC_FONTS`), sound, where the player's folders are, update checks;
Updates.

**To check during M3:**
- Load order: our `FindFirstFile` lists a folder in the host's order. APFS isn't alphabetical, and
  NTFS returns names sorted. Unless the game sorts plug-ins itself, sort listings as NTFS does, so
  conflicts resolve as they do on Windows.
- Folders inside `Nova Plug-ins`: the exe builds `Nova Plug-ins:%s%s` paths, which suggests it
  descends into them. Confirm it.
- What the game writes and where: preferences, pilots, `EVNova.ini`, the registry (CE registers
  `.nplay` under `Software\Classes`).

**Mobile:** the same menus, inside the app. Plug-ins come in through the Files app or the share
sheet. Tauri 2 also builds for iOS and Android, so one launcher UI could serve every platform. On
phones it would skip the build step and run the prebuilt game.

## Rights and distribution (decide before the first release)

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
- **GDI+** (`gdiplus.c`): just the bitmap scaling CE uses.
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

Still stubbed, each logged the first time it's called:
- Movie files don't open, so there is no music or intro movie (M3).
- `DirectSoundCreate` isn't offered. The game falls back to waveOut, which works.
- The other QuickTime selectors.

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

## Next steps (M2)

1. An SDL3 window that shows `present_frame`'s pixels, with the game's window messages fed from
   SDL: mouse, keyboard, focus and quit.
2. Click through the menu: new pilot, then into space. Each new stub or trap is the next to-do.
3. The opcodes still missing in the recompiler (`fxtract`, `fbstp`, `jcxz`) if the number
   formatting near `0x527500` is reached.

## Decisions for you

- Decided: the project is EVN-Native, public on GitHub (`tagban/EVN-Native`), MIT-licensed.
- Where the player's folders live by default: `Documents/EV Nova` (recommended) or the app's own
  data folder.
- Turning plug-ins off: hide them from the mounted set (recommended; files never move), or move
  them to a `Disabled` folder (visible in Finder, but switching setups means moving files).
- One launcher UI for desktop and mobile (Tauri 2), or a separate mobile shell.
- Mobile releases (b): wait until permission is in writing. Desktop is decided: the launcher builds
  the game on the player's machine (a).
- Contacting andrews05 and FunkyFr3sh about building on CE.
