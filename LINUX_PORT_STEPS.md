# Steps Toward a Native Linux Port of Total Overdose

Status: M0 complete; M1 has 116 of 118 neutral sources compiling. The 2 excluded files
are the local `GfxInternal_OGL.cpp` shim and the original DInput
`InputKeyboard.cpp` (superseded by the SDL2 wrapper). The compiled sound and
control classes still need real DSound/DieselPower implementations.
Step 0–1 are complete, step 2 (build system) is in progress, and steps 3–7
(platform, renderer, audio/input, video and assets) have working foundations;
step 8 (playable game path) has not started.
Last updated 2026-12-04.

## Progress summary

| Item | State |
| --- | --- |
| Source↔binary map (`SOURCE_BINARY_MAP.md`) | Done — 24,499 procedures, 3,881 annotations classified |
| Linux CMake scaffold (`scaffold/`) | The 32-bit build has 184 objects and `tod_core` compiles 117 neutral sources |
| Win32/DX compatibility shim (`scaffold/stdafx_linux.h`) | Done — placeholders, to be replaced by real Linux code |
| Source classification (`source_groups.json`) | Done — 152 `.cpp` files grouped |
| SDL2 + OpenGL + FFmpeg dev packages | Installed (32-bit), including the FFmpeg Bink decoder |
| SDL2 platform layer (`Platform_Linux` + original `Platform` API, POSIX `FileBufferImpl`, `tod_smoke`) | Working headlessly |
| OpenGL backend (`GfxInternal_OGL`, `gfx_smoke`) | Context, render states, basic geometry and a partial engine-facing bridge work; framebuffer commands/effects pending |
| Current build | 184 objects. `tod_native` links the core, initializer, scene, renderer, input, and platform objects |
| Game-facing asset loading and engine initialization | `tod_native --engine` completes initialization, loads/applies the `OverdoseIntro` scene and renders its cutscene through the engine's `MoviePlayer`. `--check-asset` verifies archive reads through native `FileBuffer` |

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
| Annotation extractor | `tools/extract_annotations.py` | Done — `source_annotations.jsonl` (4,271 annotations) |
| Mapping script | `tools/map_sources.py` | Done — `source_binary_map.jsonl`, `SOURCE_BINARY_MAP.md` |
| Build scaffold | `scaffold/` | Done — CMake + `stdafx_linux.h` + `sal.h`, copied into local `TOD_tools/` |
| Source classifier | `tools/classify_sources.py` | Done — `source_groups.json` |
| REA notes | `PORT_NOTES.md` | Findings, evidence IDs, legal boundary |

## Step 0 — Tooling and baseline

- [x] Install `cmake` 3.28, `ninja-build`, `g++-multilib`, Python 3.
- [ ] Install SDL2 dev headers, OpenGL/GLEW and FFmpeg dev headers (needed for
      steps 3–6; not required for the current `tod_core` target).
- [x] Record the reference binary hash locally:
      `d0335df01150f56d4cc01d390ebc618da2d5a6bb138129f58431fb6f4c3ffab1`
      (18,032,384 bytes).
- [x] Use `REA_GHIDRA_STARTUP_TIMEOUT_MS=900000` for the 18 MB binary;
      default 330 s is too short. REA opened it successfully at 900 s.

**Done when:** REA opens the unpacked EXE without timeout (done) and a trivial
SDL2 window compiles (pending step 3).

## Step 1 — Source ↔ binary mapping

- [x] Dump the procedure inventory (`procedures.jsonl`, 24,499 rows) for the
      unpacked EXE with REA/Ghidra 12.2.
- [x] Run `python3 tools/map_sources.py source_annotations.jsonl
      procedures.jsonl source_binary_map.jsonl`.
- [x] Classify the 3,881 annotated addresses: 1,332 `function`, 456 `thunk`,
      1,672 `missing` code addresses, 421 `data_reference`.
- [ ] Pick 20 high-value functions (platform, file, renderer, allocator, audio)
      and compare REA pseudocode against `TOD_tools` source line by line.
      **1 of 20 done:** `Platform::QuitGame` @`0x43b930` matches exactly
      (`m_QuitRequested = true` → `*(byte *)(ecx + 0x2e) = 1`).

**Done when:** the 20-function audit is recorded with evidence IDs (map itself
is complete — see `SOURCE_BINARY_MAP.md`).

## Step 2 — Build system

- [x] Add `CMakeLists.txt` at `TOD_tools/` with `PLATFORM_LINUX` and
      `BUILD_CORE_ONLY`. `USE_OPENGL` will be added with the renderer.
- [x] Mirror the VS defines (`INCLUDE_FIXES`, `PLATFORM_LINUX` instead of
      `PLATFORM_PC`/`DIRECTX`; `_EXE` reserved for the later standalone target).
- [x] Split the 152 `.cpp` files into groups (`source_groups.json`):
      118 neutral candidates, 27 D3D9, 5 Win32, 2 input/sound, 0 OpenGL.
- [x] Add `stdafx_linux.h` and patch `stdafx.h` so Windows/DX headers are
      excluded under `PLATFORM_LINUX`. Use `-m32` (32-bit pointer assumptions)
      and temporary `-fpermissive`; disabled `ASSERT_CLASS_SIZE` until layouts
      are reconciled.
- [x] Build `tod_core` OBJECT target: **116 sources compile** (allocators,
      type/string containers, assets/entities, logging, decals, fonts, effects,
      memory manager, animation, characters, vehicles, save points, script
      threads/database, virtual HUD, game-facing sound/control classes) with no
      Windows headers or DX SDK.
- [x] The excluded files are `GfxInternal_OGL.cpp` (local shim, compiled in
      the gfx target) and the original DInput `InputKeyboard.cpp` (replaced by
      `InputKeyboard_Linux.cpp`). `Control`, `ControlSetup` and `BuiltinType`
      compile via placeholder DInput types and an OGL resolution path.
- [x] `SoundFile`, `SoundAsset`, `SoundEmitter`, `SoundSlot`, `StreamedWAV` and
      `SceneSaveLoad` compile using placeholder DirectSound types and no-op
      semaphore shims. These are **not functional** ports; real streams and
      3D sound remain in step 5.
- [x] `VirtualHud.cpp` now uses the OGL viewport resolution under
      `PLATFORM_LINUX` and an explicit `Vector4f(...)` construction.
- [x] Add CI (GitHub Actions, Ubuntu) to guard the build. Apply the Linux
      adaptations patch before copying the scaffold files.
- [x] Compile the next batch: `AuxQuadTree`, `BaseAsset`, `DataType`,
      `MockupBox` and `QuadTree`.
- [x] Compile `Defragmentator`, `Folder`, `Progress` and `Wind` after fixing
      timing type declarations and header dependencies.
- [x] Implement and smoke-test the Linux timer used by the new core callers.
- [x] Compile `FontAsset`, `LoadScreenNode` and `MemoryCard`.
- [x] Declare `CameraMatrix` in the renderer header and compile
      `FragmentAsset`, `Model`, `SkinnedMeshBuffer` and `TextureAsset`.
- [ ] Resolve the last two intentionally excluded candidates only if they are
      needed by the native target; the current measured build compiles 116/118.

**Done when:** the full platform-neutral subset compiles (currently 116/118; the
remaining two are intentionally excluded from this target) and
CI enforces it.

## Step 3 — Platform layer (SDL2 + POSIX)

- [x] Provide Linux-compatible Win32 scalar types in `stdafx_linux.h` and a
      `windef.h` shim so `Platform.h` parses without Windows headers.
- [x] Add `Platform_Linux` (SDL2 window, `SDL_PollEvent` loop, quit/Escape
      handling, XDG config path, keyboard state). `main_linux.cpp` is a working
      smoke test that opens a window and exits cleanly.
- [x] Map the original `Platform` class API onto `Platform_Linux`
      (`Platform_Engine_Linux.cpp`).
- [x] Replace the `WinMain` @`0x43cb40` body with a native `main()`
      (`platform/linux/main_native.cpp`), mirroring the REA-observed CRT entry
      sequence: timer init/calibration, command line, executable path, game
      directory and the SDL event loop. `tod_native` runs headlessly.
- [ ] Replace `GetUserDocumentsDir`, sticky-key APIs and `MessageBox` calls.
      `GetUserDocumentsDir` and `MessageBox` have native stand-ins; the
      sticky-key feature is only a static placeholder.
- [x] Implement the `FileBufferImpl` static POSIX helpers (`stat`, `opendir`,
      `rename`, `unlink`, `statvfs`) in `File_Linux.cpp`.
- [x] Port the `FileBufferImpl` buffered read/write path (`CreateFile_`,
      `ReadBlock`, `Read`, `WriteBuffer`, `Seek`, `FlushAndClose`) in
      `FileBuffer_Linux.cpp` using POSIX fd I/O.
- [x] Implement POSIX `FileBuffer::ExtractFilePath` for the native entry point.
- [x] Link the existing initializer into `tod_native` and call it via
      `--engine`. The default SDL loop remains the platform smoke path.
- [ ] Validate the remaining `FileBuffer` paths and complete startup through
      the first engine frame.

**Done when:** the original engine's `Platform`/`FileBuffer` APIs run natively
with no Windows headers — the smoke test proves the new layer itself, not the
full engine.

## Step 4 — Renderer (largest single chunk)

- [x] Replace the 3-line `GfxInternal_OGL` stub with an SDL2/OpenGL backend
      owning a GL context, with clear/swap/viewport and a `gfx_smoke` test.
- [ ] Map the full engine-facing `GfxInternal` interface onto `GfxInternal_OGL`.
- [x] Dispatch `FrameBuffer` command lists from the Linux bridge: layer
      viewport/clear/projection, model/view matrices, render state, 2D/3D
      primitives and indexed mesh/vertex-buffer draws. The upstream
      `FrameBuffer::_436BF0` trigger and game-side command submission are still
      empty, so this path is not yet reachable from `Scene::Render`.
- [ ] Implement `FrameBuffer::_436BF0` and game-side mesh/command submission so
      the dispatcher is actually reached from `Scene::Render`.
- [x] Map the next Dx9 subset onto `GfxInternal_OGL`: `BeginScene`/`Present`,
      flag-based `Clear`, fog enable/properties, alpha test/threshold, Z bias,
      mip/filter state and 2D/3D primitives. REA evidence is recorded in
      `PORT_NOTES.md`; `gfx_smoke` exercises them.
- [ ] Port the remaining `GfxInternal_Dx9.cpp` (2,635 lines) functions:
      render layers, framebuffers, `GFXEffect`, screenshot dump, effects and
      text rendering.
- [ ] Replace DirectXMath types (`XMMATRIX`) with GLM or a small local math
      layer matching column-major conventions.
- [x] Port the MSVC-only `XMVECTOR::m128_f32` indexing used by the scene graph
      (`Node`, `Camera`, `RenderList`) to `XMVectorComp`/`XMMatrixComp`
      helpers in `Types.h`; those objects now compile in `tod_engine_scene`.
- [x] Implement the `FileBuffer`/`SaveFileHelper` members that upstream defines
      in `File.cpp` in the POSIX `File_Linux.cpp` layer, so the file API links
      natively.
- [x] Port `Input::Gamepad` onto SDL2 and implement the `FrameBuffer`
      command-submission members and a silent `StreamedSoundBuffers` backend,
      clearing the three largest undefined-symbol groups.
- [ ] Implement shaders for the fixed-function effects used by the game;
      start with unlit textured meshes, then effects.
- [ ] Add a visual smoke test: render one mesh from an unpacked asset and
      compare with a screenshot from the original game.

**Done when:** the standalone build renders a textured mesh and a HUD layer at
the correct resolution, with no `d3d9.dll` dependency.

## Step 5 — Audio and input

- [x] Add `Audio_Linux` (SDL2 device, tone generator, multi-voice mixer),
      PCM playback (`LoadPCM`) and `audio_smoke` / `pcm_smoke`.
- [x] Add `AudioStream_Linux`: FFmpeg decoding of WAV/OGG to 44.1 kHz stereo
      PCM, played as volume/pan-controlled voices via `stream_smoke`.
- [ ] Connect the game's `DSOUND.dll` streamed sound buffers to `Audio_Linux`
      (device-level streaming exists; game classes still use placeholders).
- [ ] Reimplement or bypass `DieselPowerImplementation.dll` (Diesel Power 3D
      sound engine) — maintain gain, occlusion and stream mixing.
- [x] Replace `DInput8.dll`/`DirectInput8Create` with SDL2-backed
      `Input::Keyboard`/`Input::Mouse` implementations.
- [x] Add `InputGamepad_Linux` on SDL2 `SDL_GameController` with `gamepad_smoke`.
- [ ] Port the game-facing sound stream classes to actually use `Audio_Linux`.
      The six classes compile against placeholder DSound/semaphore shims and
      do not produce sound yet; `pcm_smoke` only proves the device path works.

**Done when:** sound plays, music streams, and input reaches game logic with
no Windows audio/input DLLs.

## Step 6 — Video

- [ ] Drop `binkw32.dll` imports in the game's `MoviePlayer` class itself: REA
      shows `_BinkOpen@8` in `OpenMovie` and `_BinkDoFrame@4` /
      `_BinkCopyToBuffer@28` / `_BinkNextFrame_4` in `FrameInfo::ProcessFrame`.
- [x] Add `Video_Linux`: FFmpeg decode (including Bink) to RGBA frames via
      `sws_scale`, with `video_smoke` verifying a generated test clip.
- [x] Add `Texture_OGL::UpdateRGBA` and `MoviePlayer_Linux`, which uploads
      decoded frames into an OpenGL texture; `movie_smoke` renders a clip.
- [x] Add `tod_native --intro` to play the initial 112-second Bink cutscene
      and Ogg soundtrack straight from the mounted game archives; Escape stops
      playback. The local run opened the 640x360, 30 fps clip with audio.
- [x] Wire the native adapter into the game's `MoviePlayer` class: Linux
      `BinkWrapper` (`BinkOpen/DoFrame/CopyToBuffer/NextFrame/Wait`) decodes
      through FFmpeg over `FileBuffer`, `OpenMovie`/`ProcessFrame` upload into
      `Texture_OGL`, and `tod_native --engine` renders the intro frame on render
      layer 23 (verified with two headless frame captures that differ).
- [x] Route normal game startup through the intro adapter: the engine path no
      longer resolves `binkw32.dll`; the native Bink API is linked into
      `tod_native`. Script-driven `play` commands remain unimplemented, so a
      bootstrap starts the intro scene's first `MoviePlayer` after
      `Scene::Start()`.

**Done when:** an FMV plays in the native build at correct frame rate.

## Step 7 — Assets and resource loading

- [x] Reverse `naztozip.exe` with REA (`NAZ_FORMAT.md`): full footer and
      46-byte entry-header mapping recovered from the disassembly.
- [x] Corrected earlier finding: the 2-bit rotate applies to **filenames**,
      not payloads; payload bytes are plain.
- [x] Implement `tools/naz_extract.py`; list/extract works on `uk_sounds.naz`,
      `videos00.naz` and `blocks.naz`. An extracted OGG plays via
      `stream_smoke` and a Bink video uploads via `movie_smoke`.
- [x] Add `tools/test_naz_extract.py` synthetic round-trip test to CI. Never
      commit extracted data.
- [x] Parse the shared and localized intro `.main` blocks from the mounted
      archive. The local run processed all 15 shared and 9 localized records.
- [x] Match the built-in property id table to the reference binary: 711
      built-in properties (ids 0–710) are pre-registered before the per-type
      `X::Register()` calls, which then only attach getters/setters. After the
      `Database.bin` load the list reaches 5994, matching
      `SCRIPT_PROPERTIES_BUILTIN_TOTAL` and `SCRIPT_PROPERTIES_TOTAL`.
- [x] Parse the full `OverdoseIntro` fragment end-to-end: no out-of-range
      property ids reach `FragmentAsset::ApplyFragmentResource`, and the run
      logs `Scene load and apply` followed by `Scene instantiate all
      completed`.
- [ ] Reconcile the property/command checksums. The engine's built-in checksum
      is `0xB26FA6E3` against the constant `0xE99606BA`; ids are independently
      validated by ten anchors (`id`=0 … `imagefile`=710) and the full fragment
      parse, so the residual difference is in an entry the intro fragment does
      not use. The fingerprint path remains untested.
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

| Milestone | Meaning | Status | Rough effort |
| --- | --- | --- | --- |
| M0 | Tooling + mapping report | **Complete** | days |
| M1 | CMake + platform-neutral subset builds | **In progress** with 117/118 candidates compiling | 1–2 weeks |
| M2 | SDL2 window, POSIX filesystem, config | **In progress** with `InitialiseGame` linked and callable through `--engine` | 2–4 weeks |
| M3 | Renderer draws basic geometry | **In progress** — partial engine-facing bridge links; framebuffer commands/effects pending | months |
| M4 | Audio/input/video working | **In progress** — engine `MoviePlayer` renders the intro cutscene through the native Bink adapter; device-level audio/input paths exist; game audio wiring pending | months |
| M5 | Assets loaded natively | **In progress** — intro `.main` records and the full intro fragment parse and apply; built-in ids match (711), scene load/apply completes and engine video playback works. Checksum reconciliation remains | months |
| M6 | Full game loop playable | Not started | years, team-scale |

REA accelerates Steps 1 and 8 (function discovery, xrefs, pseudocode,
source validation). It does not implement the missing renderer, audio backend
or un-decompiled game logic.

## Immediate next action

The native engine reaches the end of the intro at frame 3371. Its Linux
MoviePlayer startup helper leaves the stop callback unset, so the runtime
does not request a scene change. Static disassembly of the local reference
shows a script branch at `0x727179` requesting `Overdose.scene` through
`BuiltinType::LoadScene` at `0x485CD0`. Which intro event reaches that
branch still needs verification.

A local debugger probe started directly in `Overdose.scene` and supplied
record sizes measured from the installed archive. It traversed the shared
and English blocks (1,308 and 713 records), and the loader logged
`Scene load and apply` and `Scene instantiate all completed`. This probe
changes values only in the running process. The current source still reports
zero sizes for models and animations, and its texture size estimate misses
trailing data in some records. Two 800×600 OpenGL captures after starting the
scene (frames 600 and 900) were both entirely black.

In the same debugger setup, the scene root had no first child when the main
loop began. The first 99 OpenGL presents had no calls to `glBegin`,
`glDrawElements`, or `glDrawArrays`. Fragment application dispatched 61
parent properties, but none reached `Node::SetParent`. Static inspection
of the reference entity type identifies separate entity-reference decoding
at `0x86C980` and setter dispatch at `0x4894A0`. Linux now has entity
reference decoding and direct entity setter dispatch. This does not yet
attach children, because `Node::SetParent` still lacks the link operations.
REA decoder evidence: `ev_8c0953734b33455574a55bc67a13ab940e3cd00f20831db3d59ac4430170965c`.
REA setter evidence: `ev_9b4d658d377330eb9592ef40a37eac313b8bfc9ee98791834856bbab8429d9ff`.
With the decoder built, the same debugger probe recorded 61 calls to
`Node::SetParent`, each with a resolved target. A normal intro launch
still uploaded its first frame. The main scene probe still supplies the
record sizes through the debugger.

A debugger probe temporarily linked 61 nodes using the serialized
references, including 15 direct children of the scene root. Linking before
camera discovery exposed a null name passed to `strcmp`. A separate
trace saw 59 decoded name properties, including `editorcamera`, but none
of the 15 direct children had a stored name when enumeration began.
After enabling direct string setters on Linux, the same probe found stored
names on 13 of those children, including `editorcamera`. The two children
without a name property remain unnamed. Camera discovery now checks type
ancestry and skips absent names. The camera update also tolerates a scene
with no active camera. With the debugger holding the temporary scene
links, the probe reached 100 presents with no draw calls. The captured
800×600 frame was black. The node named `editorcamera` had a plain
`Node` vtable and no camera ancestor, so no camera was selected.
Investigate fragment ID resolution before attaching the tree in the engine.
REA string setter evidence:
`ev_6fd280cc8b7673f8429e6e88359875c128ae1588c356e2a91778591d3d4e3de9`.
REA camera discovery evidence:
`ev_1915546ee30a72959c7c288d8ff45a63d3f0b0236e4d10f1fc5e874ece6f0b02`.
REA evidence for the animation reader is
`ev_23190222e7713e517d1ec53aeb722ea1f7c453750b08c79d6e3f9da283ff8443`.

Validate and implement record sizing and asset conversion for the main
scene, then resolve and attach fragment parent references. Verify a rendered
frame using the installed assets, then verify the cutscene completion path
reaches that scene on a normal launch.
