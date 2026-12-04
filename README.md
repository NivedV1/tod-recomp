# tod-recomp

Research and tooling for a **native Linux port** of *Total Overdose* (2005,
Eidos / Deadline Games). This repository contains notes, analysis reports and
build scaffolding only — **no game binaries, archives, extracted assets or
DRM-circumvention material are stored here.**

## Status dashboard

Legend: 🟩 done · 🟦 in progress · ⬛ not started (each row is 20 cells)

| Area | Detail | Coverage |
| --- | --- | --- |
| REA analysis / source↔binary map | 3,881 / 3,881 annotations classified | 🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩 |
| Build scaffold + CI | CMake, Ninja, shims, patch set, workflow active | 🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩 |
| Platform-neutral sources compiled | 73 / 118 candidates (62%) | 🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟦⬛⬛⬛⬛⬛⬛⬛ |
| Native platform layer | SDL2 window/events, original `Platform` API, POSIX file I/O | 🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟦🟦⬛⬛⬛⬛⬛⬛ |
| OpenGL renderer | `GfxInternal_OGL` is still a stub | ⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛ |
| Audio / input | DSound + DirectInput still Windows-only | ⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛ |
| Video | Bink still via `binkw32.dll` | ⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛ |
| Asset loader | `.naz` / `.main` still Windows tooling | ⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛ |
| Game logic / TODOs | ~784 TODOs in `TOD_tools` | ⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛ |
| **Overall native port** | early implementation phase | 🟩🟦⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛ |

Module grid (same legend):

| Module | Status |
| --- | --- |
| Allocators | 🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟦⬛⬛⬛⬛⬛⬛⬛⬛⬛ |
| Types / strings | 🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟦⬛⬛⬛⬛⬛⬛⬛ |
| Platform / window | 🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟦🟦⬛⬛⬛⬛⬛⬛ |
| File I/O | 🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟦🟦⬛⬛⬛⬛⬛⬛⬛ |
| Assets / entities | 🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟩🟦⬛⬛⬛⬛⬛⬛⬛⬛ |
| Renderer | ⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛ |
| Audio / input / video | ⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛ |
| Asset loader / game logic | ⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛⬛ |

## Current progress (2026-12-04)

| Milestone | Status | Evidence |
| --- | --- | --- |
| M0 — tooling + source/binary mapping | **Complete** | `SOURCE_BINARY_MAP.md`, `REA_TOD_unpacked_evidence.json` (local only) |
| M1 — CMake + neutral subset builds | **In progress** | 73 of 118 candidate sources compile to object files |
| M2 — SDL2 window, POSIX filesystem, config | In progress | `Platform_Linux`, original `Platform` API, POSIX `FileBufferImpl`, smoke test |
| M3 — OpenGL renderer | Not started | — |
| M4 — audio/input/video | Not started | — |
| M5 — native asset loading | Not started | — |
| M6 — playable game loop | Not started | — |

Highlights:

- The shipped disc EXE is SecuROM-packed (293 visible functions). A supplied
  unpacked no-DVD EXE exposes **24,498 functions** to REA/Ghidra and is used
  as the static reference binary.
- 3,881 source address annotations were classified: 1,332 exact function
  matches, 456 thunks, 1,672 missing code addresses and 421 data references.
  `Platform::QuitGame` was validated line-by-line against REA pseudocode.
- A 32-bit CMake target (`tod_core`) builds 73 sources (allocators, type
  containers, simple assets/entities) on Linux with no Windows headers or
  DirectX SDK. GitHub Actions CI is active at
  `.github/workflows/linux-build.yml`; it builds the native targets and runs a
  headless SDL2 smoke test.
- Step 3 is largely implemented: `Platform_Linux` (SDL2 window/events/XDG
  config), the original `Platform` class API mapped to it, POSIX
  `FileBufferImpl` statics and buffered I/O, and a working `tod_smoke`
  executable. A clean build produces 79 object files.
- All 152 `.cpp` files were grouped by API usage: 118 neutral candidates,
  27 D3D9, 5 Win32, 2 input/sound.

## Repository contents

| Path | Purpose |
| --- | --- |
| `README.md` | This file — overview and progress |
| `LINUX_PORT_STEPS.md` | Detailed 9-step port plan, acceptance criteria, milestones |
| `PORT_NOTES.md` | REA findings, evidence IDs, observed/inferred/unknown ledger, legal boundary |
| `SOURCE_BINARY_MAP.md` | Source↔binary classification summary and priorities |
| `source_annotations.jsonl` | 4,271 extracted `// @XXXXXX` annotations |
| `source_binary_map.jsonl` | 4,271 classified annotation rows |
| `source_groups.json` | API-based classification of all 152 `.cpp` files |
| `tools/extract_annotations.py` | Extract address annotations from `TOD_tools` |
| `tools/map_sources.py` | Join annotations with REA procedure inventory |
| `tools/classify_sources.py` | Classify sources into Linux-porting buckets |
| `scaffold/` | CMake, `stdafx_linux.h`, `sal.h`, `windef.h`, platform layer and patches |

## How the port is being done

1. **Validate before changing.** Use REA on the unpacked reference binary to
   confirm decompiled functions before porting them.
2. **Compile-first incrementality.** Grow a 32-bit CMake target one subsystem
   at a time; never assume a file portability fix is correct without a build.
3. **Replace, don't emulate.** Win32 → SDL2/POSIX, D3D9 → OpenGL, DSound → SDL2
   audio, DirectInput → SDL2, Bink → FFmpeg, `.naz` → native loader.
4. **Keep original behaviour.** Compare against the reference binary at each
   step; record evidence IDs and confidence for every conclusion.

See `LINUX_PORT_STEPS.md` for the full ordered plan.

## Applying the build scaffold locally

The public decompilation project (`Michael0ne/TOD_tools`) is **not** stored in
this repo. Clone it separately, then copy the scaffold files:

```bash
git clone https://github.com/Michael0ne/TOD_tools.git
mkdir -p TOD_tools/cmake
cp scaffold/CMakeLists.txt TOD_tools/CMakeLists.txt
cp scaffold/cmake/linux_core_sources.cmake TOD_tools/cmake/linux_core_sources.cmake
cp scaffold/stdafx_linux.h TOD_tools/TOD1/stdafx_linux.h
cp scaffold/sal.h TOD_tools/TOD1/sal.h
# Then apply the documented stdafx.h / Types.h / Globals.h / include-path edits
# listed in scaffold/README.md
sudo apt-get install -y cmake ninja-build g++-multilib
cmake -S TOD_tools -B build-linux -G Ninja
cmake --build build-linux
```

Full details and shim limitations are in `scaffold/README.md`.

## Legal boundary

Work locally with a game copy you own. Do not commit or distribute game
binaries, `.naz` archives, extracted assets, or DRM-circumvention tools. The
decompiled source is a public third-party project; this repo contains only our
own notes and tooling. Ghidra pseudocode is analysis output, not original
source, and is treated as untrusted data.

## Next steps

1. Grow `tod_core` from 73 to the full 118-file neutral subset.
2. Add GitHub Actions CI for the native build.
3. Complete `tod_platform`: native `main()` replacing `WinMain`, remaining
   `FileBuffer`/zip paths, and behaviour checks against REA.
4. Implement `GfxInternal_OGL` against the validated function map.
