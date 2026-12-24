# Steps Toward a Native Linux Port of Total Overdose

Status: M0 complete; M1 compiles 117 of 118 neutral candidates (the original DInput
`InputKeyboard.cpp` is replaced by the SDL2 wrapper). The current Linux build has
191 objects. `tod_native --engine` loads the intro fragment, attaches its parent
links, selects the `EditorCamera`, opens the Bink intro and uploads frames. Main
scene model sizing/rendering and script-driven transitions remain incomplete.
Last updated 2026-12-05.

## Progress summary

Option B compatibility follow-up (2026-12-23):
- [x] Advertise 1366x768 and 1920x1080 through the D3D9 adapter mode list,
      retaining the existing mode indices.
- [x] Verify both widescreen launch overrides with OpenGL intro captures.
- [x] Keep both launch resolutions through the first mission (PORT_NOTES §291).
- [x] Extend the engine's separate candidate list at runtime: the five
      `Trigger_Root_Menu` settings slots now advertise 640x480, 800x600,
      1024x768, 1366x768 and 1920x1080, with labels and index mapping
      handled by `compat/src/resolution_compat.cpp` (PORT_NOTES section 292).
- [x] Verify selection and rendered resolution from SETTINGS at 1366x768 and
      1920x1080 under OpenGL and Vulkan (800x600 -> 1366x768 and
      800x600 -> 1920x1080, swapchain/window/back buffer resized).
- [x] Enable the engine's widescreen HUD layout (`WideScreen` flag) for
      back buffers wider than 3:2 and keep the wide projection immediate at
      the active aspect (PORT_NOTES section 302); verified edge-anchored radar
      and health at 1920x1080/1920x1200 and original layout at 800x600.
- [ ] Review HUD proportions, camera aspect ratio and gameplay framing
      interactively in each widescreen mode during missions.
- [x] Implement D3D9 `MULTIPLYADD` with `COLORARG0`/`ALPHAARG0` in the
      software, OpenGL and Vulkan combiners (fixes the black environment-mapped
      rewind pickup; PORT_NOTES section 293).
- [x] Map `SHGetFolderPathA` CSIDLs to host directories under `$HOME` so the
      game can create its `Total Overdose` save/profile folder; verify autosave
      writing interactively in the game.
- [x] Add `--mission=NAME|INDEX` to load any mission directly via
      `MissionCtrl.Start_Mission` instead of New Game (PORT_NOTES section 294);
      verified MM020_ContactMarco (OpenGL) and MM030_SmashTheStash (Vulkan)
      with textures rendering correctly.
- [x] Correct Win32 virtual-memory reservation/decommit/recommit behavior and
      save-file creation dispositions (PORT_NOTES section 303).
- [ ] Verify the fixes through an extended mission session and a complete
      in-game save/load cycle using a new slot.
- [x] Keep Bink movie playback on its authored clock when the renderer
      misses frames (PORT_NOTES section 304).
- [ ] Verify subtitle and dialogue alignment interactively across later
      mission cutscenes.
- [x] Harden looping stream cursors against audio callback jitter and
      premature buffer notifications (PORT_NOTES section 305).
- [ ] Verify the reported missing audio after the Bad Son ending cutscene.
- [ ] Fix the distant terrain texture striping (tracked in `work_left.md`).

| Item | State |
| --- | --- |
| Source↔binary map (`SOURCE_BINARY_MAP.md`) | Done — 24,499 procedures, 3,881 annotations classified |
| Linux CMake scaffold (`scaffold/`) | The 32-bit build has 191 objects and `tod_core` compiles 117 neutral sources |
| Win32/DX compatibility shim (`scaffold/stdafx_linux.h`) | Done — placeholders, to be replaced by real Linux code |
| Source classification (`source_groups.json`) | Done — 152 `.cpp` files grouped |
| SDL2 + OpenGL + FFmpeg dev packages | Installed (32-bit), including the FFmpeg Bink decoder |
| SDL2 platform layer (`Platform_Linux` + original `Platform` API, POSIX `FileBufferImpl`, `tod_smoke`) | Working headlessly |
| OpenGL backend (`GfxInternal_OGL`, `gfx_smoke`) | Context, render states, textured quads and FrameBuffer command dispatch work; scene mesh geometry/effects pending |
| Current build | 191 objects. `tod_native` links the core, initializer, scene, renderer, input, and platform objects |
| Game-facing asset loading and engine initialization | `tod_native --engine` completes initialization, attaches intro scene children, selects the `EditorCamera`, and opens/uploads the 640×360 Bink intro through the engine `MoviePlayer`. `--check-asset` verifies archive reads through native `FileBuffer` |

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
      primitives and indexed mesh/vertex-buffer draws.
- [x] Implement `FrameBuffer::_436BF0` and game-side mesh/command submission so
      the dispatcher is actually reached from `Scene::Render`. `Scene::Render`
      walks the graph and dispatches virtual `Node::Render()`; `MockupBox`
      submits a model matrix, texture and mesh draw. The `Locomotive_map10_
      dynamic_ground` box now rasterizes in the main-scene probe (see section 38
      of `PORT_NOTES.md`).
- [ ] Express the remaining renderable node types. `MockupBox::Render` resolves
      a material (a Linux-only fixture override or the authored texture asset)
      and submits it with its mesh; a checkerboard fixture reproduces section
      38's lit extent with checkerboard greys instead of flat white (section 46
      of `PORT_NOTES.md`). Compiled `ModelAsset` records now deserialize pivots,
      skinned meshes, vertex/index buffers and texture references into off-record
      side tables (section 48). `TextureAsset::ApplyAssetData` decodes DXT/RGB
      payloads to RGBA8 and uploads them through `Texture_OGL`, and its
      `m_Texture_1` field resolves to the GPU-backed `Texture` object.
      `Model::Render` is wired to submit model matrices, textures and mesh draws,
      and the authored scene now renders textured geometry. The remaining
      blockers were: `Asset::SetResourcePath` copied `strlen` bytes without the
      null terminator (native `@0x851DF0` copies `strlen+1`), corrupting asset
      names and creating phantom assets; `Scene::Render` never handed the active
      camera's view/projection to the 3D render layer; `Model::m_SoloPivot` was
      unsigned so `>= 0` skipped every pivot; `ParsedPivot::m_LocalMatrix` used a
      16-byte-aligned `XMMATRIX` inside a 32-bit `std::vector` (misaligned
      `movaps`); and a model parsed before its texture block linked an empty
      texture placeholder, so texture paths are re-resolved against the loaded
      asset set at render time. An 800×600 capture with `TOD_NO_MOVIE=1` is now
      62.79 % non-black textured terrain (section 48 of `PORT_NOTES.md`). The
      fixed-function light rig (flat shading) is unported.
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
- [x] Render 2D UI fullscreen textures: port `FrameBuffer::SubmitRenderFullscreenTextureCommand`
      and `CMD_RENDERFULLSCREENTEXTURE` onto `GfxInternal_OGL`, and enable the
      native `LoadScreenInfo::Show` sequence on Linux (roadmap Phase 3.1). The
      diagnostic `TOD_LOADSCREEN=<texture path>` capture is 99.91 % non-black.
- [x] Bake a legible ASCII font atlas on Linux (`Font::CreateBakedFont`, `#41E6D0`
      native equivalent) and implement the `BeginText`/`RenderText2`/`EndText`
      framebuffer commands plus `Font::DrawText`; `TOD_TEXT=<string>` diagnostic
      captures legible glyphs (roadmap Phase 3.2, `PORT_NOTES.md` §50).
- [x] Port the fixed-function light rig subset: `FrameBuffer::SubmitEnableLightCommand`
      and `CMD_ENABLELIGHT` feed `GfxInternal_OGL::ToggleLight` (ambient/point
      folded into an ambient term, directional lights into GL light slots);
      `TOD_LIGHT=1` tints authored geometry red in a captured frame. The
      layer's registered `FrameBufferPtr` command lists are now executed too,
      so scene-level state commands take effect. Shadow commands and shader
      effects remain stubbed.
- [x] Execute the shadow effect command chain: `SubmitBeginShadowCommand`/
      `SubmitRenderShadowCommand`/`SubmitEndShadowCommand` feed
      `GfxInternal_OGL::RenderTexturedTriangle` with per-vertex alpha;
      `TOD_SHADOW=1` draws an alpha-modulated textured triangle (roadmap M3
      effect slice, `PORT_NOTES.md` §52).
- [x] Execute environment-map and noise effect commands: `CMD_ENABLEENVIRONMENTMAP`/
      `CMD_SETENVIRONMENTMAPCOEF` fold the coefficient into the mesh tint, and
      `CMD_DRAWNOISE` draws a scrolled alpha-modulated fullscreen quad; the
      Linux `SubmitDrawNoiseCommand` also restores the missing texture pointer.
      Diagnostic hooks `TOD_ENVMAP`/`TOD_NOISE` exercise both (`PORT_NOTES.md` §54).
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
- [x] Route game-facing streamed slots, emitters and global streams through
      FFmpeg and `Audio_Linux`. The engine intro uses its authored music slot.
- [x] Replace DieselPower device calls on the Linux stream path with SDL
      mixing, pitch, gain, distance attenuation and listener-relative pan.
- [x] Play file-backed short sound effects through SoundSlot and SoundEmitter.
- [x] Play embedded 16-bit PCM from compiled SoundAsset records.
- [x] Implement occlusion and Doppler (`Audio_Linux` per-voice low-pass filter,
      `GameSound_Linux` velocity-based Doppler pitch shift and occlusion
      attenuation, `SoundEmitter`/`SoundSlot` Doppler factor and probe hookup).
- [x] Replace `DInput8.dll`/`DirectInput8Create` with SDL2-backed
      `Input::Keyboard`/`Input::Mouse` implementations.
- [x] Add `InputGamepad_Linux` on SDL2 `SDL_GameController` with `gamepad_smoke`.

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
- [x] Reconcile the property/command checksums. Two changes made the built-in
      checksum exact (`PORT_NOTES.md` 247): `crossblendframes` registered as
      `tINTEGER`/`:integer` instead of `tNUMBER`/`:number`, and the checksum
      functions rewritten to accumulate into a single buffer with the
      10 000-byte truncation cap removed (the cap, not the table, was the
      residual cause). Built-in `0xE99606BA` == `0xE99606BA` and loaded
      `0x65C37710` == `0x65C37710`; the full fragment parse still logs
      `Scene load and apply` and `Scene instantiate all completed`.
- [ ] Test the fingerprint path.
- [ ] Handle localized `uk/de/es/fr/it_sounds.naz` selection by language
      setting from Step 3.

**Done when:** the native build can list and load one asset from `blocks.naz`
and one sound from `sounds.naz` without Windows tooling.

## Step 8 — Game logic and validation

- [x] Correct the post-intro collision list traversal and verify repeated render
      passes after the transition to `Overdose.scene` (PORT_NOTES §201).
- [x] Port selected upstream (`NivedV1/TOD_tools@linux-port`) hunks missing
      locally: FrameBuffer/GfxInternal submit guards, VirtualHud init,
      session-variable store allocation + `GetSessionVariableTruth` fix,
      `TriggerGlobalScript` invalid-target guard, Sprite opacity
      signedness, AuxQuadTree live-registry guards, and the
      `Trigger_Root_Menu` / `master_control_object_fade_ctrl` /
      `Controller_input` / `master_control_input_ctrl` script classes
      (PORT_NOTES §266; the upstream `SetPos` blend-polarity change was
      rejected against objdump @0x88D6C0).

- [ ] Work through the ~784 `TODO` comments in `TOD_tools/TOD1/`, prioritized
      by the Step 1 map.
- [ ] For each corrected function, add a unit test in `tests/` and an REA
      evidence reference.
- [ ] Compare behaviour with the original game using the unpacked EXE under a
      controlled local setup (no DRM checks needed).

**Done when:** all systems in Steps 3–7 run together and the main menu → first
level path works.

With the local scene-teardown patch applied, normal intro playback reaches end
of stream, automatically loads and instantiates `Overdose.scene`, and both the
intro-skip and full-intro runs now shut down cleanly (status 0, no double-free)
after the `Node::Destroy` quadtree-ownership fix. The post-transition frame is
still nearly black, but the trace in section 58 of `PORT_NOTES.md` shows this
is the authored HUD (`TEXT IN MENU :`, `0.0 kph`, a subtitle icon and a
full-screen black sprite) over an unrendered 3D background, not missing HUD
submission. The loaded scene creates no `ScriptThread` (`scriptthread_ctor=0`,
`scriptthread_tick=0`), so the authored menu is never populated or driven. An
original HUD fixture verified that the Linux renderer draws legible text after
isolating glyph draws from scene lighting. An interactive fixture verified
keyboard input and queued script callbacks through `Scene::Update`, bounded
method grouping, and registered callback dispatch on an active thread. The
authored menu and creation of a script thread on demand remain open. See
sections 55–58 of `PORT_NOTES.md`.

On-demand thread creation is now implemented: `Scriptbaked::_48A7E0` calls
`_48A1B0` when the node has no thread, matching `FUN_0048a7e0`, and `_48A1B0`
matches the script's entry handler (`Scriptbaked+0x60`, set by every compiled
script class constructor) before creating and pushing the thread. A synthetic
fixture run (`TOD_SCRIPT_FIXTURE=1`) creates a thread, runs its entry and body
handlers, ticks it twice and shuts down cleanly (status 0). The authored menu
still cannot run because all 402 `TOD1/scripts/*.h` classes are empty stubs and
the real method bodies exist only as native code in the shipped EXE. See
section 59 of `PORT_NOTES.md`.

## Milestones

| Milestone | Meaning | Status | Rough effort |
| --- | --- | --- | --- |
| M0 | Tooling + mapping report | **Complete** | days |
| M1 | CMake + platform-neutral subset builds | **In progress** with 117/118 candidates compiling | 1–2 weeks |
| M2 | SDL2 window, POSIX filesystem, config | **In progress** with `InitialiseGame` linked and callable through `--engine` | 2–4 weeks |
| M3 | Renderer draws basic geometry | **In progress** — the engine bridge dispatches FrameBuffer commands, draws the intro quad, renders authored `Model`/`MockupBox` scene geometry with resolved textures (62.79 % non-black scene capture), draws 2D fullscreen loading-screen textures (99.91 %), legible text glyphs (`TOD_TEXT`), applies a fixed-function directional light (`TOD_LIGHT`) and executes shadow, environment-map and noise effect commands (`TOD_SHADOW`/`TOD_ENVMAP`/`TOD_NOISE`); shader effects remain pending | months |
| M4 | Audio/input/video working | **In progress** — engine `MoviePlayer` renders the intro cutscene through the native Bink adapter; the authored intro music slot and game-facing streamed/effect/PCM emitters play through SDL with positional pan, attenuation, Doppler pitch shift, and low-pass occlusion filtering (world-geometry probe awaits `CollisionProbe::IsLineColliding_Impl` in M6) | months |
| M5 | Assets loaded natively | **In progress** — intro `.main` records and the full intro fragment parse and apply; built-in ids match (711) and both property checksums are exact (builtin `0xE99606BA`, loaded `0x65C37710`); scene load/apply completes and engine video playback works. Fingerprint path untested | months |
| M6 | Full game loop playable | **In progress** — script-thread creation and dispatch framework works (fixture); the 402 compiled game scripts are still empty stubs and their native method bodies exist only in the shipped EXE | years, team-scale |

REA accelerates Steps 1 and 8 (function discovery, xrefs, pseudocode,
source validation). It does not implement the missing renderer, audio backend
or un-decompiled game logic.

## Immediate next action

The Linux `Node::SetParent` implementation now updates `m_Parent`, unlinks the
node from its old sibling chain, and inserts it under the new parent. This was
verified in the native engine: the scene root has children, the `editorcamera`
name setter resolves to the created `EditorCamera` (runtime entity 106), and
`Scene::StoreGameCamera` selects it. A null-parent-quadtree case in
`AuxQuadTree::UpdateLodDistance` now follows the native root calculation instead
of recursing through null. REA evidence: `ev_ae8bdc3d06f08f60627de642544f064725e210e67aa66fe831c8c0251b8c3d9c`,
`ev_eeccb5d794cb5ee23af933f7b4a41b63b8113a7bea73dae98c8b257138811153`,
`ev_30860074b272e9bd3f9051cf300dee6411bf45bf3868b222b4083a27467b2d35`, and
`ev_366cd3af5612bd74bde1d4463f40f517754172486310ad18e9797d43a055fa94`.
The Linux MoviePlayer bootstrap checks that its selected movie path exists; the
intro record currently contains an unavailable `/data_pcequences/...` path, so
the adapter falls back to `/data/cutsequences/...`. A normal engine run then
logged `Game init complete`, opened the 640×360 Bink clip at 30 fps, and uploaded
the first frame.

- [x] Load the Runaway Train shared and UK map and submap blocks in the
  opt-in main-scene probe. With `TOD_LOAD_BLOCKS=1`, the loader advances past
  the baked lighting asset, processes 242/6 map records and 1/0 submap
  records, and reaches the SDL event loop. See section 36 of `PORT_NOTES.md`.
- [x] Verify that the loaded map fragment creates Model entities and submits
  visible geometry (PORT_NOTES §48 Phase 2.4: 62.79% non-black terrain
  capture with resolved textures). Script-driven selection and transitions
  remain open.
- [x] Port all four mission-controller `0x208` selection handlers. A focused
  fixture checks follow-up selection and the saved continuation. Dispatch
  during ordinary mission startup is still open (finding 257).
- [x] Load a `.mission` block: the scene carries 384 mission folders (block id
  3, equal to the archive's 384 `mission` entries), and forcing
  `MM092_EscapeJungle` through the block loader reads both halves from
  `blocks.naz` (`mm092_escapejungle.mission`, 11 records;
  `mm092_escapejungle_uk.mission`, 81 records) and instantiates the mission's
  fragments, characters, animations, weapons and vehicles with no fault. The
  container layout is confirmed for all three kinds (24-byte header + info +
  `total*4` size table + payload, sizes exact). What remains is the *request*
  that fills the mission slot during gameplay. See finding 252 of
  `PORT_NOTES.md`.

Local direct-scene probes now instantiate every record in both main-scene
blocks: 1,308 in `Overdose.shared.main` and 713 in `Overdose_uk.main`. A probe
that redirects `OpenScene` to `/data/Overdose_THE_GAME/Overdose.scene` reaches
`PROGRESS COMPLETE`, `Scene instantiate all completed` and `Game init complete!`
without a crash (about 269 s locally). This comes from Linux-only record-extent
shims for model, animation, text and sound records plus a bounded, snapshot-based
record-boundary check in `AssetManager::LoadResourceBlock`; the shims are
source-derived from `restools/AssetBlockReader` and validated against the actual
`.main` bytes, not REA pseudocode. Scene geometry submission now works for
`MockupBox` nodes: with node transforms, the view matrix and the GL matrix
upload corrected (section 38 of `PORT_NOTES.md`), the `Locomotive_map10_
dynamic_ground` box rasterizes in a captured frame and now resolves its
material in `Render` (fixture override or authored texture asset, section 46
of `PORT_NOTES.md`). `Model` nodes submit parsed geometry without authored
materials and lighting is flat white. Fragment-authored `pos`/`orient`,
model materials and the solo-pivot/alignment fixes since landed (§48
Phase 2.4: textured geometry renders). Effects, the fixed-function light
rig and shaders remain unported. See Step 8 for the latest transition
test.

### Next steps (2026-12-11, ordered)

1. **AB6 (in progress)** — port the remaining `Thread_6D4270` /
   `Thread_6D3860` / `Thread_6AE540` ParkThread stubs in
   `HUD_intermission.h` (objdump) and hunt writers of InterMission_HUD
   params `[0x398]` (gates `FUN_6CC920`), `[0x394]`
   (`MouseCurrentOverEntity`, gates `Proc_6CE3C0` state-8) and
   `[0x180]`, in any addressing form. Parent builds/probes after.
2. **REA retry** — raise `ghidra.startup_timeout_ms` (330 s startup
   deadline timed out under load), then query: xrefs/callers supplying
   the first `0x208` SelectMission index in ordinary gameplay
   (finding 257 open item); writers of `+0x394`/`+0x398`; what ticks
   `Proc_7478E0` (map/submap folder names) during gameplay.
3. **Authored-value check** — read InterMission_HUD words `0xE5`/`0xE6`
   (`[0x394]`/`[0x398]`) from the `Overdose.main` fragment data (port
   trace or naztools): authored vs script-written decides whether the
   `0x3C3`/`FUN_6CC920` path is live in retail at all (finding 254
   says its sender does not exist).
4. **Mission request** — connect `SelectMission` continuation
   (finding 257) to the block-3 folder mount (finding 256): who sends
   the first `0x208`, and what fills/uses mission slot index 0
   (`mm092_escapejungle`).
5. **Graphical verification** (user present) — hover/click mission
   select in the InterMission HUD; headless equivalents exist
   (`TOD_INJECT_MOUSE_SWEEP`, `TOD_INJECT_MOUSE_BUTTON=<frame>`). Section 47 records a separate open
issue: the loaded block path now reaches init and submits mesh draws but
the captured frame is black, consistent with authored transforms moving the
geometry outside the test cameras.

M6 script-class progress: `Scriptbaked::_48A7E0` now creates a thread on demand
and two real compiled classes, `HUD_fade` and `HUD_root`, have been
reconstructed from the shipped constructors (flags, members, `field_60`, method
ids and handler wiring). Their method bodies are still stubs, so scene-driven
HUD behaviour is not expected yet. Script ids are taken from scene data, not
looked up by command name at the dispatch site; translating name-based global
triggers into those ids remains open (sections 60–61 of `PORT_NOTES.md`). The
env-gated `TOD_SCRIPT_FADE=1` / `TOD_SCRIPT_ROOT=1` fixtures exercise both
classes. `ScriptThread`'s fields are now laid out at the EXE's offsets and
`HUD_fade`'s three thread handlers and its saved-`MethodStruct` registration
(`FUN_0048ce10`) are ported, and a cache-index bug in `_48A1B0` is fixed; two
EXE thunks and the other method bodies remain open. `HUD_root`'s three thread
handlers and its entry-body `DecreaseStateMessageCount` path are now ported too
(section 63). `HUD_root` method `0x480` is the first method body ported: it
dispatches a global script through the script parameter at `+0x30` (section 64).
A real-scene census found 106 scripted nodes using 11 intro scripts (not
`HUD_root`), and `IntroInputCtrl` is now reconstructed from its constructor and
handler (section 65). `Introcutscene_ctrl`, present on four real nodes, is now
reconstructed with its nine members and six method ids, and its cutscene state
machine `FUN_00722970` is ported in full: the `"%s_Sound"` lookup, the
`TriggerScript` rank calls, the `CacheScriptNode` command-id publication and all
states 0..0xe including the two sleep points. `TriggerScript`'s first argument
is the sorted-table rank (validated against the stored id), matching `Scene`
and `MoviePlayer` call sites. Two shared script-thread fixes were required:
`SetSleepTime` now sets the `Sleeping` bit and `PopFromCallstack` restores the
last valid frame. The real `SCIIntro` node is confirmed as
`Introcutscene_ctrl(MoviePlayer)` with parent `MoviePlayer` (section 68), but
its rank 73/74 `TriggerScript` calls originally missed by one table slot. A
documented port compatibility fallback in `Node::TriggerScript` (section 69)
now resolves the authored id at `rank-1`; the full runner shows the real
`SCIIntro` starting the native movie through
`MoviePlayer::PlayWithStopEventAllocated(1112)`. The continuation
`0x725920 -> 0x723C30` and the `StringType` comparison operations it uses are
now ported, as is `IntroMain` state handler `0x7258A0`; the stop event 1112 is
delivered to `SCIIntro` but has no registered method, so the cutscene thread
does not advance (section 202 of `PORT_NOTES.md`). Remaining: the exact EXE
built-in table (property checksums are now exact — `PORT_NOTES.md` 247),
`Call_trigger`,
script compiler/`ScriptThread` scheduler integration and the other ~400 script
classes (sections 67–70 of `PORT_NOTES.md`). `Node::FindNode` is now ported, so
the real `SCIIntro_Sound` node is found and the cutscene's state 2 reaches
`SoundSlot::AllocateStream(node, stereo=1)`; state 7's `play` call also
dispatches. `IntroInputCtrl`'s control state machine (`FUN_00723280`) is now
ported and its one-frame wait verified against the `TOD_SCRIPT_INPUT` fixture
(section 71); the sleep/frame-wait fields were corrected to the binary's
semantics in the same change. Method `0x13a` now binds the `TwoStickSetup`
`ControlSetup` and its five control ids (menu_up/down/select,
cutscene_fast_fwd, menu_freeblocks) into parameters 1..6, as `FUN_007233e0`
does (section 72).

Recent work (sections 118–156 of `PORT_NOTES.md`): further `FUN_00723E70`
slices (4–15) plus the language-textbox and language-selection loops were
ported, and all seventeen ported `MenuBuilder_*` slices were independently
re-derived against the EXE with three defects fixed (section 147).
`ListType::PerformOperation` now covers operations 3, 9 and 0xB.
`ScriptThread`'s call-stack layout, serialization buffer order and clock
handling were corrected (sections 123, 136), script re-registration was fixed
with `--script-selftest` passing (section 145), the 67 script parent types were
corrected (section 137), `StringType`/`StructType` `Clone` bodies were
reconstructed (section 153) and `FormatScriptValue` was implemented (section
143). On the renderer side, FBO render targets (section 146), post-process
overlays (section 148) and texture-stage/lighting parity (section 151) were
added, and particle commands are now consumed instead of aborting the render
list (section 156). The fragment loader now links the scene tree with verified
invariants (section 144). The script tick itself remains unported.
