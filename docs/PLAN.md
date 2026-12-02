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
| M4 The app | `EV Nova.app` is the launcher (see *The launcher*): first run gets the game and builds it, later runs play it and update it; pick your EV and its plug-ins, read from zips in place. Universal (Apple silicon and Intel); Retina, full screen, Cmd-Q; Developer ID signed and notarized |
| M5 Plug-ins | the Ambrosia add-on archive converted to `.evn`, `.evo` and `.ev` files (Mac Nova plug-ins and original EV and EV Override plug-ins included) and posted with an index, replacing `Convert Plug-ins.exe`; the launcher browses and downloads it, and converts the simple formats players bring; drag a plug-in or TC onto the app to install it |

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

## Plug-ins and TCs: pick your EV, one Plugins folder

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

**Pick your EV.** The Play screen starts with the game, then its plug-ins:
- **The game:** EV Nova, EV Override, Escape Velocity, or any other TC. EV and EV Override run on
  the Nova engine as TCs: *EV Override for Nova* and *EV Classic for Nova* (1.1.6, October 2024,
  each with a `.nplay` launcher), from andrews05's site. The launcher downloads one only when the
  player asks for it.
- **Its plug-ins:** only those made for that game, each with a checkbox. The choices are kept per
  game, and each game has its own pilots, since a pilot made with plug-ins can break without them.

**The player's folders.** `EV Nova` in the player's home folder: `~/EV Nova` on macOS and Linux,
`C:\Users\<name>\EV Nova` on Windows.
- `TCs/`: one entry per game other than EV Nova, as a folder or a zip, left as downloaded.
- `Plugins/`: every plug-in, for every game.
- `Pilots/`: one folder per game.
- Settings sit next to these.

The home folder rather than Documents: on macOS, an app has to ask before it reads Documents,
Desktop or Downloads, but not the home folder. On Windows, OneDrive's folder backup can move
Documents into OneDrive, where files may be online-only until opened. CE's own download stays in
the launcher's data folder: the launcher's copy, replaced on updates, never edited. The launcher
can point at another location (a synced folder, an old `EV Nova` folder).

**One extension per game.** A file in `Plugins/` says by its extension which game it's for:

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
- **The posted archive** (hosted by the project's author): one file per plug-in, plus `index.json`.
  For each plug-in, the index gives:
  - its Ambrosia add-on number, name, author, description and version
  - the game it needs
  - its size and SHA-256, and the original file's name and SHA-256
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
  - Two plug-ins can both have a file with the same name (`Graphics.rez`). If the game reads
    folders inside `Nova Plug-ins` (an M3 check), each plug-in gets its own folder. If not, the
    names are prefixed with the plug-in's.
- `Pilots` is `Pilots/<game>` in the player's folder, so the game's writes land there.
- **Read from zips in place:** the runtime's file calls all go through one layer (`plat_file_*`).
  A zip entry becomes a read-only file served from memory, inflated once (with miniz, MIT, or
  similar). `CreateFileMapping` already copies a file into guest memory, so it works unchanged.
  `fonts.c` lists plug-in fonts through the same layer.

Everything that reads plug-ins sees the same set: the game, `fonts.c`, and later sounds and movies.
Choosing plug-ins never copies, moves or renames a file.

**The Plugins screen:**
- **List:** the plug-ins for each game, with name, size, date, where it came from (native, converted
  from Mac, ported from EV or EVO), and its checkbox.
- **Archive:** the posted archive, by game and category (see *evedit.net*), with each item's
  description, author, screenshots, status and size. A click downloads it; plug-ins land in
  `Plugins/` ready to use, TCs in `TCs/`, documents open to read.
- **Install:** drag in a file, folder or archive, or choose one. It's converted and sorted as above.
  A folder or zip with its own `Nova Files` goes to `TCs/`.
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
- Folders inside `Nova Plug-ins`: the exe builds `Nova Plug-ins:%s%s` paths, which suggests it
  descends into them. Confirm it. It decides whether each plug-in can keep its own folder.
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
- **Ported plug-ins boot (2026-12-01):** each EV port was booted alone in *EV Classic for Nova*
  into space, which found three things the porter now handles. A sprite whose sheet is in neither
  the plug-in nor the TC stops the game, so one that would replace the TC's is left out, and so is
  one nothing uses. Frames that run past the TC's sheet crash it, so they're fitted to the sheet.
  Pictures framed above or left of 0,0, or QuickTime-compressed, crash it too, so they're drawn
  again as Nova's own are (QuickTime GIF is read now too, by the `gif` crate), and clip regions
  that run past a picture's frame are cut to it. Ports that name another plug-in's sheets still
  have a "sprites missing" note. A survey of all 4,799 masked sheets showed nearly every mask is
  white where the sprite shows, so masks are read that way unless black showing fits the sheet on
  three counts at once (no single count, such as the sheet's edge colour, read them all right).
- **Next:** open the 20 disk images (read-only, with `hdiutil` on macOS) and join the split
  archives; the boot check on each converted and ported file; disaster news (`crön` events, as
  the TCs made them).

**EV Edit** ([evedit.net](https://evedit.net), after M5). A plug-in editor for Windows, macOS and
Linux:
- **Files:** open a `.rez`, a Mac plug-in, or an `.evn`, `.evo` or `.ev` file; save it in the same
  form or another.
- **Resources:** listed by type. Each opens in a form showing its fields by name, with editors for
  sprites, pictures, sounds and text.
- **References:** a mission's ships or a ship's weapons open with a click. IDs are checked against
  the game's own data and other plug-ins, so clashes show before playing.
- **Play-test:** start the game with the plug-in being edited, through the launcher's mounts, with
  nothing copied.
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
| Plug-ins | changes and additions to a game; TCs are marked among them | `Plugins/`, as `.evn`, `.evo` or `.ev`; TCs in `TCs/` |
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
- Decided (2026-11-30), see *Plug-ins and TCs*:
  - The player's folders are `EV Nova` in the home folder, on macOS, Windows and Linux.
  - The Play screen picks the game first: EV Nova, EV Override, Escape Velocity, or any TC.
  - One `Plugins/` folder holds every plug-in, kept zipped, with one extension per game: `.evn`,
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
- Decided (2026-11-30): evedit.net is the project's home: the archive, the library of preserved
  documents, docs, and later EV Edit.
- Decided (2026-11-30): the site's section for downloads is the Archive, not a Store. It uses EV
  Nova's own sprites throughout, extracted at build time and never in git, with no logos. A written
  OK from Matt Burch for EVN-Native would settle the art's rights.
- `.evo` is also the HD DVD video extension. Keep it (recommended; the clash only affects
  double-clicking), or pick another.
- One launcher UI for desktop and mobile (Tauri 2), or a separate mobile shell.
- Mobile releases (b): wait until permission is in writing. Desktop is decided: the launcher builds
  the game on the player's machine (a).
- Who to contact:
  - andrews05 and FunkyFr3sh, about building on CE
  - andrews05, Michael Hewitt and Brian Norwood, about SpacePort and the plug-in converters
