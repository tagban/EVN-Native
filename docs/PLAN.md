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
| Drawing and text | GDI (72): DIB sections, `BitBlt`/`StretchBlt`, regions, clipping, paths, palettes, `TextOutA`/`DrawTextA`, fonts | a software GDI; text drawn with stb_truetype from Geneva and Charcoal, so every platform draws identical pixels | **new, the largest piece** |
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
| M4 The app | `EV Nova.app`, universal (Apple silicon and Intel); Retina, full screen, Cmd-Q; Developer ID signed and notarized |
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

## Rights and distribution (decide before the first release)

- **EV Nova's own rights.** Nova was developed by ATMOS and published by Ambrosia. Get the permission
  in writing, and make sure it covers Nova's code and data and its release as apps (desktop
  downloads, App Store, Play Store).
- **CE's patches.** The CE repository has no license file, so andrews05 and FunkyFr3sh own their
  code. We translate CE's exe, so their code becomes part of our build. Ask them first. They also
  know this binary better than anyone, so working with them helps.
- **Two ways to release:**
  - (a) **Built on the player's machine** from their own download, as ffxi-native does. Our
    releases then hold no game code. This works on desktop only.
  - (b) **Prebuilt apps with the game bundled.** Simplest for players, and the only way on mobile.
    It needs both permissions above.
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

## Next steps (M1)

1. Bring in the runtime from xivlegacy-launcher: guest memory, the thunks, the PE loader, kernel32,
   files, registry, threads, user32 and input. Leave out D3D9, XAudio2 and the FFXIV pieces.
2. Write a boot test like XIVLegacy's: load the exe, run its entry point (CE's startup, then the
   original at `0x503F30`), and stop at the first Windows call with no stand-in. That list is the
   to-do list.
3. Add the missing x87 instructions and `jcxz` to the recompiler.
4. Work down the list until the title screen draws into a PNG (M1).

## Decisions for you

- The project's name, and whether its GitHub repository is private or public.
- Releasing as (a), (b), or (a) now and (b) once permission is in writing.
- Contacting andrews05 and FunkyFr3sh about building on CE.
