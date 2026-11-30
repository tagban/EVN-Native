# EV Nova, native

Escape Velocity Nova as a native program on macOS first, then Windows, Linux, iOS and Android. No Wine,
no emulator, no internet connection. The Windows game (EV Nova Community Edition) is statically
recompiled from 32-bit x86 to C and runs on a portable stand-in for the Windows APIs it calls.

The plan, platform by platform, is in [docs/PLAN.md](docs/PLAN.md).

## Status

| Milestone | State |
| --- | --- |
| M0 Discovery: metadata for CE r4 with clean gates; the whole exe translates and compiles | done |
| M1 Boot to the title screen, no window | |
| M2 First frame in a window | |
| M3 Playable | |
| M4 `EV Nova.app`, signed and notarized | |

## Rules

- **No game bytes in this repository, ever.** No exe, no `.rez`, no music or movies, and **no
  generated C**: generated code is derived from the game. `.gitignore` covers `inputs/`,
  `generated/` and `build/`.
- What is committed: the recompiler, the discovery scripts, the runtime, tests, and per-build
  **metadata** (addresses and shapes only), keyed by the exe's PE timestamp and SHA-256.

| Build | `EV Nova.exe` SHA-256 | What it is |
| --- | --- | --- |
| `ce-r4` | `4fd5d9b4b98a0ea8ae479a582e0c353f30d75cb86816d1435cedaf591ceaef32` | EV Nova Community Edition r4: EV Nova 1.0.10 plus CE's patches, linked 2024-10-16 |

## Discovery

Ghidra 11.3.x with Jython (not Ghidra 12, which has only PyGhidra) and JDK 21:

```bash
JAVA_HOME=/opt/homebrew/opt/openjdk@21/libexec/openjdk.jdk/Contents/Home python3 tools/discover.py --game "<EV Nova folder>"
```

It writes `meta/EV_Nova.<build>.meta.json` and leaves its reports in `generated/discovery/<build>/ev_nova/`.
If a gate fails (decode conflicts, data decoded as code, unaudited switches), read the reports, add
verdicts to `discovery/verdicts.py`, and rerun with `--reuse`.

The CE exe has two code sections: the original game's `.text` and CE's `.p_text` (petool links the
patches' code there, at `0x871000`). `discovery/codeblocks.py` gives the scripts both, and the
metadata's `code` list carries both to the recompiler.

## Translating

```bash
cargo build --release -p ev-recomp
target/release/ev-recomp recomp --meta meta/EV_Nova.ce-r4.meta.json --image generated/images/ce-r4/EV_Nova.exe --retail generated/images/ce-r4/EV_Nova.exe --out generated/c --all --stats
```

## Layout

```
crates/recomp/   the recompiler, x86 -> C (from xivlegacy-launcher and ffxi-native)
discovery/       Ghidra (Jython) post-scripts, codeblocks.py, verdicts.py
tools/           discover.py; ce_names.py (labels from a local CE checkout, into generated/names/)
runtime/         guest.h, runtime.h, sse.h (what the generated C includes; the rest comes in M1)
meta/            per-build metadata (addresses only)
docs/            PLAN.md
inputs/          (gitignored) downloads: the CE game folder, the CE repository
generated/       (gitignored) images, Ghidra projects, reports, generated C
```

## Credits

The recompiler and discovery pipeline come from **xi-on-mac** by rubymatrix (MIT, used with its
author's permission), by way of ffxi-native and xivlegacy-launcher. The game is EV Nova by ATMOS,
published by Ambrosia Software. Its Windows fixes come from **EV Nova Community Edition** by
andrews05 and FunkyFr3sh.
