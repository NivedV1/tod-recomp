# Steps Toward a Native Linux Port of Total Overdose

Status: step 2 started — a 32-bit `tod_core` target compiles 10 sources natively.
Last updated 2026-12-04.

## Ground rules

- Work locally with a game copy you own. Do **not** commit game binaries,
  `.naz` archives, the no-DVD EXE, or extracted assets to any repository.
- Decompiled source (`TOD_tools/`) is a public project; keep our own work in
  this repo and treat the original game code as read-only reference.
- Never treat Ghidra pseudocode as original source. Record evidence IDs,
  confidence (observed / derived / inferred), and unknowns for every finding.

## Current assets

| Item | Location | State |
| --- | --- | --- |
| Disc game data (1.7 GB) | `../Program Files/Eidos/Total Overdose/` | Reference only, never commit |
| SecuROM-packed EXE | `../Program Files/Eidos/Total Overdose/TOD.exe` | 293 functions visible; dead end for static RE |
| Unpacked no-DVD EXE | `../unpacked_no_dvd/TOD.exe` | 24,498 functions; analysable reference |
| Decompiled source | `../TOD_tools/` | 708 C++ files, ~71k LOC, 3,881 address annotations |
| Annotation extractor | `tools/extract_annotations.py` | Done — `source_annotations.jsonl` |
| Mapping script | `tools/map_sources.py` | Done; waiting on procedure inventory |
| REA notes | `PORT_NOTES.md` | Findings, evidence IDs, legal boundary |

## Step 0 — Tooling and baseline

- [ ] Install native build deps: `cmake`, `ninja`, SDL2 dev headers,
      OpenGL/GLEW or Vulkan headers, FFmpeg dev headers, Python 3.
- [ ] Record the reference binary hash locally:
      `sha256sum unpacked_no_dvd/TOD.exe` → `d0335df0…` (18,032,384 bytes).
- [ ] Keep a local-only `REA_GHIDRA_STARTUP_TIMEOUT_MS=900000` for the 18 MB
      binary; default 330 s is too short.

**Done when:** a clean Linux box can compile a trivial SDL2 window and REA can
open the unpacked EXE without timeout.

## Step 1 — Source ↔ binary mapping

- [ ] Finish the procedure inventory dump (`procedures.jsonl`) for the unpacked
      EXE.
- [ ] Run `python3 tools/map_sources.py source_annotations.jsonl
      procedures.jsonl source_binary_map.jsonl`.
- [ ] Classify the 3,881 annotated addresses as `function`, `thunk`,
      `external`, or `missing`. Thunks point into the no-DVD code cave;
      `missing` means the annotation is stale or the function was inlined.
- [ ] Pick 20 high-value functions (platform, file, renderer, allocator, audio)
      and compare REA pseudocode against `TOD_tools` source line by line.
      Already validated: `Platform::QuitGame` @`0x43b930` matches exactly
      (`m_QuitRequested = true` → `*(byte *)(ecx + 0x2e) = 1`).

**Done when:** a machine-readable map exists and a spot-check report lists
confirmed / thunk / stale annotations with evidence IDs.

## Step 2 — Build system

- [ ] Add `CMakeLists.txt` at `TOD_tools/` with options
      `PLATFORM_LINUX`, `USE_OPENGL`, `BUILD_EXE`.
- [ ] Mirror the VS defines: `INCLUDE_FIXES`, `PLATFORM_PC` (or
      `PLATFORM_LINUX`), `_EXE` for standalone mode; drop `DIRECTX` on Linux.
- [ ] Split the 152 `.cpp` files into three groups:
    1. platform-neutral (math, asset structures, scripts, game state);
    2. Win32-only (`Platform.cpp`, `File.cpp`, registry/DirectX code);
    3. stub/replacement needed on Linux (`GfxInternal_OGL.cpp`, audio, input).
- [ ] Add CI (GitHub Actions, Ubuntu) that configures and compiles whatever
      subset currently builds; fail on new regressions.

**Done when:** `cmake -S TOD_tools -B build -DPLATFORM_LINUX=ON` configures on
Linux and compiles the platform-neutral subset.

## Step 3 — Platform layer (SDL2 + POSIX)

- [ ] Replace `HWND`, `HINSTANCE`, `WPARAM`, `LPARAM` in `TOD1/Platform.h`
      behind a `PLATFORM_LINUX` abstraction.
- [ ] Implement `WinMain` @`0x43cb40` equivalent as `main()`; create an SDL2
      window, translate `WindowProc` messages to SDL events.
- [ ] Implement `Platform::ProcessMessages()` with `SDL_PollEvent`.
- [ ] Replace registry reads (`Software\Eidos\Total Overdose`, Direct3D keys)
      with a config file under `$XDG_CONFIG_HOME/total-overdose/`.
- [ ] Replace `GetUserDocumentsDir`, sticky-key APIs, and `MessageBox` calls.
- [ ] Port `TOD1/File.cpp`: Win32 `HANDLE`/`CreateFileA` → POSIX `open/read`,
      case-sensitive paths, path separator handling. Keep `FileBufferImpl`
      semantics (buffer fill, flush, execute attr) validated against the
      binary.

**Done when:** a standalone binary opens an SDL2 window, reads config and
asset paths, and exits cleanly on quit — with no DirectX or Win32 headers.

## Step 4 — Renderer (largest single chunk)

- [ ] `GfxInternal_OGL.cpp` is currently 2 lines; implement
      `GfxInternal_OGL` against the interface declared in `GfxInternal.h`.
- [ ] Port `GfxInternal_Dx9.cpp` (2,635 lines) function by function:
      render layers, clear flags/colors, framebuffer, mesh buffers, textures,
      `GFXEffect`, screenshot dump.
- [ ] Replace DirectXMath types (`XMMATRIX`) with GLM or a small local math
      layer matching column-major conventions.
- [ ] Implement shaders for the fixed-function effects used by the game;
      start with unlit textured meshes, then effects.
- [ ] Add a visual smoke test: render one mesh from an unpacked asset and
      compare with a screenshot from the original game.

**Done when:** the standalone build renders a textured mesh and a HUD layer at
the correct resolution, with no `d3d9.dll` dependency.

## Step 5 — Audio and input

- [ ] Replace `DSOUND.dll` calls (streamed sound buffers, 3D sound) with SDL2
      audio or PipeWire; preserve `StreamedSoundBuffer` semantics seen in
      strings at `0x9b5af8`/`0x9b6088`.
- [ ] Reimplement or bypass `DieselPowerImplementation.dll` (Diesel Power 3D
      sound engine) — maintain gain, occlusion and stream mixing.
- [ ] Replace `DInput8.dll`/`DirectInput8Create` with SDL2 keyboard, mouse and
      gamepad events.
- [ ] Add an audio/input test that plays one sound and reports input events.

**Done when:** sound plays, music streams, and input reaches game logic with
no Windows audio/input DLLs.

## Step 6 — Video

- [ ] Drop `binkw32.dll` and its imports (`_BinkOpen@8`, `_BinkDoFrame@4`,
      `_BinkNextFrame@4`, `_BinkCopyToBuffer@28`, `_BinkClose@4`).
- [ ] Decode Bink frames with FFmpeg `libavcodec` (Bink decoder) and upload
      frames to the OpenGL texture path.
- [ ] Test with one `.naz` video (e.g. `videos00.naz`) extracted locally.

**Done when:** an FMV plays in the native build at correct frame rate.

## Step 7 — Assets and resource loading

- [ ] Use `naztozip`/`restools` (or write a Python extractor) to unpack the
      nine `.naz` archives locally. Never commit extracted data.
- [ ] Implement `.main` asset-block parsing in the native resource loader.
- [ ] Handle localized `uk/de/es/fr/it_sounds.naz` selection by language
      setting from Step 3.

**Done when:** the native build can list and load one asset from `blocks.naz`
and one sound from `sounds.naz` without Windows tooling.

## Step 8 — Game logic and validation

- [ ] Work through the ~784 `TODO` comments in `TOD_tools/TOD1/`, prioritized
      by the Step 1 map.
- [ ] For each corrected function, add a unit test in `tests/` and an REA
      evidence reference.
- [ ] Compare behaviour with the original game using the unpacked EXE under a
      controlled local setup (no DRM checks needed).

**Done when:** all systems in Steps 3–7 run together and the main menu → first
level path works.

## Milestones

| Milestone | Meaning | Rough effort |
| --- | --- | --- |
| M0 | Tooling + mapping report | days |
| M1 | CMake + platform-neutral subset builds | 1–2 weeks |
| M2 | SDL2 window, POSIX filesystem, config | 2–4 weeks |
| M3 | Renderer draws basic geometry | months |
| M4 | Audio/input/video working | months |
| M5 | Assets loaded natively | months |
| M6 | Full game loop playable | years, team-scale |

REA accelerates Steps 1 and 8 (function discovery, xrefs, pseudocode,
source validation). It does not implement the missing renderer, audio backend
or un-decompiled game logic.

## Immediate next action

Run the mapping script once `procedures.jsonl` finishes, commit
`source_binary_map.jsonl` and a short `SOURCE_BINARY_MAP.md` summary, then
start the `CMakeLists.txt` scaffold.
