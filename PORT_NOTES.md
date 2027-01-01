# Total Overdose — native Linux port / RE working notes

## 1. Target identity

- Binary: `Program Files/Eidos/Total Overdose/TOD.exe`
- SHA-256: `02621b5814a7a3c304f419c9b1e71fb49eeecfaf1f85e528c3e9b5d14b354f2d`
- Format: PE32, x86, image base `0x400000`, 10,395,648 bytes
- PE sections (REA `binary_overview`, `ev_1bbcd7e84f06ed4d...`):
  - `.text` `0x401000–0x9b3000` (~6 MB), `.rdata` `0x9b3000–0xa08000`,
    `.data` `0xa08000–0xa63000`, `.rsrc` `0xa63000–0xa70000`
  - second `.text` `0xa70000–0xf8b000` (~5 MB), `.init`, `.data`
  - **`.securom` `0x1250000–0x1330000` (917 KB)**

## 2. REA findings (observed vs inferred)

**Observed**
- Only **293 procedures** are defined: 243 external imports + 50 local functions;
  most local functions are at `0x12bxxxx`/`0x13xxxxx`, i.e. inside `.securom`
  (REA `list_procedures`, `ev_d6ba3ac7252df0f...`).
- Imports are declared from the `.securom` region: IAT at `0x12517b8`;
  `DSOUND.dll` (ordinal 1), `DINPUT8.dll!DirectInput8Create`, plus KERNEL32,
  USER32, d3d9, binkw32 (`inspect_pe_imports`, `ev_ba85e6c1b7f2...`).
- Engine strings **are** visible: `Software\Eidos\Total Overdose` @`0x9b53d0`,
  `Direct3DCreate9` @`0xa07ad8`, `_BinkOpen@8` @`0xa07a68`,
  `StreamedSoundBuffer...` @`0x9b5af8` (`search_strings`, `ev_a79a7a480cc0...`).
- No Ghidra xrefs resolve to those strings (`xrefs`, `ev_df85a1bbc3de...`,
  `ev_3825fa1c5c50...`).
- Known source addresses from the decompilation project (`Platform::QuitGame`
  @`0x43b930`, `WinMain` @`0x43cb40`) have **no procedure** in this artifact
  (REA `analyze_function` `procedure_not_found`).
- The few functions in the first `.text` decompile to self-modifying/jumptable
  garbage, e.g. `FUN_004425c0` (`procedure_pseudo_code`, `ev_b44c4f56a8d9...`).

**Inferred (high confidence)**
- The shipped disc EXE is **SecuROM-packed**: engine code in `.text` is
  encrypted/obfuscated at rest and only materialises in memory at runtime.
  Static RE of this file alone will not yield game logic.
- Direct DEcompilation of *this* file is therefore the wrong starting point.
  Use either a DRM-free binary (GOG) or the existing decompiled source.

**Unknown / not established**
- Behaviour of the runtime-unpacked code (no execution was performed).

## 2b. Breakthrough: user-supplied unpacked EXE (2026-12-04)

File: `unpacked_no_dvd/TOD.exe` (extracted from the supplied password-protected
`total-overdose-v10-english-no-dvdfixed-exe.rar.7z`; inner RAR extracted with
`unrar`; the `reloaded.nfo` member could not be read by `unrar-free` because of
solid-archive support, but `TOD.exe` extracted correctly).

- SHA-256: `d0335df01150f56d4cc01d390ebc618da2d5a6bb138129f58431fb6f4c3ffab1`
- Size: 18,032,384 bytes; PE32 x86, image base `0x400000`
- REA `binary_overview`: **24,498 procedures**, 11,783 strings (vs 293 / 9,447
  for the SecuROM-packed disc EXE). Same first 8 sections; `.securom` grew from
  917 KB to 3.2 MB — consistent with a no-DVD build carrying a code cave.
- Ghidra needed a longer startup: `ghidra.startup_timeout_ms` raised from
  330,000 to 900,000 via `update_analysis_settings` before re-opening.
- **Validated source ↔ binary**: `Platform::QuitGame` source
  (`TOD_tools/TOD1/Platform.cpp:53-56`, `m_QuitRequested = true`) matches
  REA pseudocode at `0x43b930`:
  `*(undefined1 *)(in_ECX + 0x2e) = 1;` — exact offset/value match.
- Sample of 14 annotated addresses: 9 resolve as procedures, 3 are thunks to
  relocated bodies (e.g. `WinMain` @`0x43cb40` → `thunk_FUN_0094e080`,
  `FileBufferImpl` @`0x438180` → `thunk_FUN_01311ae0`), 4 do not resolve
  (`0x43b9c0`, `0x436f40`, `0x421320`, `0x477630`, `0x41fe80`).
  This is expected for a no-DVD patch that rewrote parts of the image; use
  source annotations as hints, not guarantees.
- TOD_tools contains 3,881 unique `// @XXXXXX` address annotations.

**Consequence**: step 1 of the port plan ("get an analysable reference binary")
is now satisfied. REA can be used for real function-level work on this target.

## 3. Existing decompilation source (cloned)

`TOD_tools/` = `Michael0ne/TOD_tools` @ `47d5832` (2024-08-15), shallow clone.

- `TOD1/` — 708 C++ files, ~71k lines; `restools/` ~4.2k lines;
  `debugmenu/` 61 lines; `tests/` present.
- Source is annotated with original addresses (`// @43B930`), so it was derived
  from an *analysable* build, not the packed disc EXE.
- `TOD1/Platform.cpp:699` has `WinMain`; `Platform.h` is Win32-typed
  (`HWND`, `HINSTANCE`, `WPARAM`, registry, sticky keys).
- 25 files use Win32 types; 48 files reference DirectX/D3D/DirectInput/DSound;
  only 2 mention GLFW/OpenGL/`PLATFORM_LINUX`.
- `TOD1/GfxInternal_OGL.cpp` is **2 lines** — `GfxInternal_OGL.h` declares a
  class but there is no renderer. `GfxInternal.h` hard-depends on
  `GfxInternal_Dx9.h` and DirectXMath.
- `stdafx.h` documents `PLATFORM_LINUX` as intended but unimplemented.
- ~784 TODO comments; no CMake/premake, only `.vcxproj` + Visual Studio 2022.
- Build hook mode compiles a `dinput8.dll` that calls the original game;
  standalone `TOD1.exe` mode exists but is incomplete.

## 4. What a native port actually needs (ordered)

1. **Get an analysable reference binary** (DRM-free GOG copy, user-owned) and
   re-run REA on it. Expect thousands of functions instead of 50; use address
   annotations in `TOD_tools` to map source ↔ binary.
2. **Build system**: add CMake, SDL2 + OpenGL/Vulkan + FFmpeg (Bink) deps;
   replace bundled DX9 SDK, vorbis/ogg/png binaries as needed. Define
   `PLATFORM_LINUX` and split Win32 code behind an abstraction.
3. **Platform layer**: `File.cpp` (POSIX VFS, case sensitivity, paths),
   `Platform.cpp` (SDL2 window/events, no registry, no sticky keys),
   `WindowProc` → SDL event loop.
4. **Renderer**: implement `GfxInternal_OGL` against the D3D9 class interface
   in `GfxInternal_Dx9.h`; shaders/fixed-function, mesh buffers, textures,
   framebuffer, effect system. This is the largest single chunk.
5. **Audio/input**: replace DSound + DieselPowerImplementation with SDL2 audio
   (or PipeWire) and SDL2 input; keep Diesel mixer semantics.
6. **Assets/IO**: use `naztozip`/`restools` (or reimplement in Python) to unpack
   `.naz` and `.main`; provide a native resource loader.
7. **Game logic**: validate remaining decompiled functions against the
   analysable binary; fix ~784 TODOs incrementally with tests.
8. **Video**: decode Bink via FFmpeg `libavcodec` (bink decoder), drop
   `binkw32.dll`.

This is a multi-year, team-scale effort if done from scratch. REA automates the
*analysis* steps (finding functions, xrefs, pseudocode, matching source to
binary) but cannot generate the missing render/audio implementations or the
game logic that was never decompiled.

## 5. Faster path to playing on Linux (not native)

- Lutris Wine installer exists for the GOG release; set audio to DirectSound.
- Disc copy has SecuROM, which historically fails under Wine
  ("required security module cannot be activated").
- This machine: gcc/g++/git/python3/ffmpeg present; **no Wine, Proton or CMake**.
- 691 GB free on `/mnt/usb_hdd`.

## 6. Learning path (RE + recompilation)

1. Read `TOD_tools/TOD1/stdafx.h` (feature flags) and `Platform.cpp` (WinMain,
   message loop) — small, real examples of decompiled Win32 code.
2. Use REA on an unprotected binary: `binary_overview` → `list_procedures` →
   `search_procedures` → `analyze_function` → `procedure_pseudo_code` →
   `xrefs`. Compare a function against its `TOD_tools` source.
3. Practise on small unprotected modules first (e.g. `TotalOverdose.exe`,
   `DieselPowerImplementation.dll`) before the 10 MB engine.
4. Keep a finding ledger: evidence ID, claim, confidence (observed/derived/
   inferred), limits, unknowns. Never treat pseudocode as original source.

## 7. Legal boundary

Personal, local use only; own a game copy. Do not redistribute extracted assets,
DRM-circumvention tools, or copied binaries. SecuROM circumvention law varies by
jurisdiction. `TOD_tools` itself requires owning the game.

## 8. Current state / next decision

- Done: directory analysed; REA opened both EXEs and established the SecuROM
  packing blocker; `TOD_tools` cloned and audited; user-supplied no-DVD EXE
  unpacked and analysed (24,498 functions) with source↔binary validation;
  evidence exported to `REA_TOD_evidence.json`.
- Not done: no code changes to the port yet; no Linux build; no asset extraction.
- Decide next: (a) CMake + `PLATFORM_LINUX` scaffold in `TOD_tools`,
  (b) bulk source↔binary mapping using the 3,881 address annotations,
  (c) native `.naz` extractor, (d) Wine/GOG play setup.

## 9. Linux compile verification for timer callers

`Defragmentator.cpp`, `Folder.cpp`, `Progress.cpp` and `Wind.cpp` compile after
adding the Linux declarations for `LARGE_INTEGER::QuadPart` and `DWORD64`,
using `INT64` for the renderer timestamp, and declaring `Node` in the script
database header. The compile batch verified these declarations and header fixes.

### Linux timer

- Observed in the unpacked PE with `objdump`: `GetSeconds` branches into
  `0x943460`, where the frequency path uses 1,000,000 for conversion.
  The initializer saves the time reading and an `rdtsc` sample at
  `0x4062b2–0x4062ca`. The calibration fragment at `0x500d70–0x500de3`
  subtracts the initial readings, scales the cycle difference by 1,000,000
  and stores the result. The code at `0x488320` uses 1,000 with the stored
  cycle rate. The earlier REA render analysis records a call to the
  millisecond timer at `0x430570`
  (`ev_36b7b1de9029f31bd435b4f723450e08fc30e4c6e173892db3f546ac8575ed77`).
- Derived from those instructions and the checked-in Windows source:
  `GetSeconds()` returns microseconds, and the cycle getters report cycles
  per second and cycles per millisecond. Windows runtime behavior remains
  untested.
- The Linux implementation uses a monotonic clock and calibrates against
  `__rdtsc()` because callers take their own cycle samples. It leaves the
  previous rate in place if a sample cannot produce a valid rate.
  `timer_smoke` links directly to the implementation and checks units,
  initialization, and cycle calibration.

## 10. Renderer header dependency

`GfxInternal.h` uses `CameraMatrix*` without declaring the type. The Linux
compile of `TextureAsset.cpp` fails at that declaration. A forward declaration
makes the pointer type available without pulling in `Camera.h`.
`TextureAsset.cpp`, `FragmentAsset.cpp`, `Model.cpp` and
`SkinnedMeshBuffer.cpp` compile in the Linux core target after the change.

## 11. Logging, editor camera and streamed-sound metadata

- Observed from the clean Linux build: `EditorCamera.cpp`, `LogDump.cpp` and
  `StreamedSoundInfoAsset.cpp` compile once two missing declarations are
  supplied. No REA claims are made in this batch; no decompiled function body
  was changed.
- Derived from compiler diagnostics:
  - the bundled libogg 1.1.2 headers include `<ogg/config_types.h>`, which is
    not present in `TOD_tools` and is not installed on the build host. The
    scaffold now supplies a fixed-width `scaffold/thirdparty/ogg/config_types.h`
    copied into `ThirdParty/ogg/`; it declares only the six `ogg_*int*_t`
    typedefs used by the bundled headers.
  - `LogDump.cpp` calls Win32 `OutputDebugString`; the Linux shim forwards it
    to the engine's `debug()` logger.
- Blocker: `SoundFile.cpp` was classified as a neutral candidate, but its
  header closure (`StreamedWAV.h` → `StreamedSoundBuffer.h` →
  `DieselPowerSound.h`) requires DirectSound types (`LPDIRECTSOUNDBUFFER`,
  `IDirectSound`, `DSBUFFERDESC`, `DSSCL_*`) and `SoundFile.cpp` itself uses
  `WaitForSingleObject`/`ReleaseSemaphore`. It is excluded from `tod_core` and
  deferred to the game-facing audio work in step 6.
- Attempted and rejected: classifying sources by their transitive local
  header closure. Common headers pull in D3D9 types and reclassify 104 of 155
  sources, including 73 that already compile natively; the change was reverted
  rather than corrupting the measured denominator.

## 12. Decals, fonts, effects, memory manager and `float_t`

- Observed from the clean Linux build: `DecalManager.cpp`, `Font.cpp`,
  `GFXEffect.cpp` and `MemoryManager.cpp` compile; the core target is at 96
  sources and 119 object files. No REA procedure was changed in this batch.
- Derived from compiler diagnostics and the C++ standard library headers:
  the decompiled sources use `float_t` (MSVC: `float`), while GCC's
  `<cmath>` defines it as `double` on this target. That silently doubled
  members of `Font`, `AnimLayer`, `StreamedSoundBuffer` and other classes.
  All 193 occurrences in 21 tracked `TOD1` headers/sources were replaced with
  the explicit `float` spelling. This is a type-spelling/ABI fix; no statement
  about runtime behavior is made.
- Blocker: `VirtualHud.cpp` fails on undeclared `g_GfxInternal_Dx9` and an
  MSVC-only brace initializer for `Vector4f`; deferred to the renderer work.
- The regenerated patch (`scaffold/patches/linux-adaptations.patch`) covers
  29 tracked files and passes `git apply --check` against a fresh checkout of
  upstream commit `47d5832`.

## 13. Neutral subset complete

- Observed via REA at `0x9287e0` (`MemoryCards::IsPresent`):
  `ev_0cd4a94b361938b9a97164a3e604cf37732b6db079cbdde70bad65e29fdf95a3`
  shows the warning branch assigning `*param_1 = 0`. The decompiled source's
  `args = false` was a decompiler artifact and is now `*args = false`.
  Confidence: high; pseudocode is Ghidra output, not original source.
- Observed from compiler diagnostics: `ScriptThread::ResetCallStack` used the
  MSVC spelling `unsigned __int64`; replaced with `uint64_t`. Its annotated
  address `0x48ce30` is classified `missing` in `source_binary_map.jsonl`, so
  **no REA validation was possible** for that address; the change is a
  type-spelling fix with no logic change.
- Derived: `AssetManager.cpp` needed `<algorithm>` for `std::find`, MSVC's
  `byte` spelled `uint8_t`, and an iterator bound to a non-const lvalue
  reference (`auto&`) changed to a value (`auto`). `ScriptDatabase.cpp` needed
  the PC platform constants (now also defined for `PLATFORM_LINUX`) and CRT
  shims `_stricmp` / `strncpy_s` in `stdafx_linux.h`.
- Build result: 106 neutral sources compile, 129 object files total; all five
  smoke tests pass. The 12 remaining "neutral" candidates all require
  renderer, input or DirectSound work and are deferred to M3/M4.
- The regenerated patch covers 32 tracked files and again passes
  `git apply --check` against a fresh checkout of upstream `47d5832`.

## 14. Native entry point (M2)

- Observed at the PE entry `0x9536c0`
  (`ev_56424c938f9a7ef2e5db4d82991f51da147d865662905d0aedad8c212d54f6d3`):
  the CRT startup records the version, command line and show-window flag, then
  calls `WinMain(hInstance, 0, cmdline, showCmd)` and exits with its return
  value. This order is mirrored in `main_native.cpp`.
- Observed in the decompiled `TOD1/Platform.cpp::WinMain`: timer init, 10 ms
  sleep, timer calibration, instance/cmdline assignment, executable path split,
  multi-instance check, `FileBufferImpl::FindGameDir()` and
  `InitialiseGame(cmdline)`.
- Limitation: the binary's `WinMain` thunk at `0x43cb40` resolves through IAT
  slots (`0x012af7b0`, `0x012af1f8`) to code Ghidra did not create a procedure
  for, so the body could **not** be independently decompiled in this session.
  The native entry point is validated against the CRT call sequence and the
  checked-in decompiled source, not against a recovered WinMain body.
- Derived from link diagnostics: `Utils::UniqueId::Instance` was defined with
  external linkage in `Globals.h` under `PLATFORM_LINUX`, producing a duplicate
  symbol once the allocator support sources were linked into `tod_native`; it
  is now an inline variable.
- `debug()` and `LogDump::LogA()` have native implementations in
  `Debug_Linux.cpp`; `FileBuffer::ExtractFilePath` is implemented in
  `File_Linux.cpp`.
- Build result: 143 objects; `tod_native` under `SDL_VIDEODRIVER=dummy` runs to
  the 3 s timeout (124) after printing its command line, executable path and
  config path. The Windows process-enumeration guard is intentionally not
  emulated. `KapowEngineClass::Init` remains unported; the loop is a
  placeholder.

## 15. Renderer state mapping and VirtualHud

- Observed via REA:
  - `0x44da50` (`ev_2d94d9cfcc6ac2f751793679db92d4ea73fb6dc69674dc0cb9d5821db644cc4d`):
    `EnableFog` stores a byte and sets D3D render state `0x1c` (FOGENABLE).
  - `0x44e1a0` (`ev_e6116716259e4c682c2076dc48e8b5c7a82b7ed1b8801711cd477dcde5ffb7fa`):
    `EnableAlphaTest` sets D3D render state `0x0f` (ALPHATESTENABLE).
  - `0x44e1e0` (`ev_bad48d7fa4e9d86464eccc37727d05bfa0a9e47abe5de4fcdb58f28e747e17e1`):
    `SetAlphaTestThreshold` stores a float and sets `0x18` (ALPHAREF).
  - `0x44f9d0` (`ev_24f45c680cc0eb1bd768a92c7226bf16ce5d7154b930be9a426222993ef9fd28`):
    `Clear` maps flag bit 0 to the colour buffer and bit 1 to depth/stencil.
  - `0x44e580` (`ev_171b005dcf39c8e9fb4e5f215b660570d47081be1168c61c4bb91a0c4139475d`):
    `SetProjection` computes a half-FOV tangent and a projection matrix.
  - `0x451920` (`ev_9605d3b7f37d4a97d691036c9ccfc29d523b25f6508bcd82d6a9a1d721e23508`):
    `RenderTriangle2D` stages three vertices and a packed colour.
- Derived: the OGL backend mirrors these render states with `GL_FOG`,
  `GL_ALPHA_TEST`/`glAlphaFunc`, `glPolygonOffset`, texture filter parameters
  and immediate-mode line/triangle/quad rendering. `SetProjection` was
  inspected but not implemented in this batch.
- `VirtualHud.cpp` now selects `g_GfxInternal_OGL->m_ViewportResolution` under
  `PLATFORM_LINUX`, replacing the MSVC-only brace assignment with an explicit
  `Vector4f(...)`; 107 neutral sources now compile and the clean build had 144
  objects at that point. Pseudocode is Ghidra output, not original source.

## 16. Video-to-texture and gamepad layer

- Observed via REA:
  - `0x442f50` (`ev_50ac5f43cc2a3554c825612cc7113881136c15726aff650a41a5a63c93967c40`):
    `MoviePlayer::OpenMovie` calls `_BinkOpen_8` and `_BinkGetError_0`.
  - `0x442a90` (`ev_3a59706c0f8091d1255d852899b85dd491069bd374ac129c2243c7afb0243776`):
    `FrameInfo::ProcessFrame` calls `_BinkDoFrame_4`, `_BinkCopyToBuffer_28`,
    `_BinkNextFrame_4` and `_BinkWait_4`.
  - `0x88ac60` (`ev_7a3e32d2878e5dc9b2390ecd2978d55035e73cc8c9f24ced3864718f50e65e51`):
    `MoviePlayer::Update` changes allocation/playback flags but contains no
    decode loop of its own.
- Derived: a native analogue can replace the Bink calls with FFmpeg decoding
  and texture upload; this does **not** mean the game-facing `MoviePlayer`
  class is ported. `MoviePlayer_Linux::NextFrame` feeds `Video_Linux` RGBA
  frames into `Texture_OGL::UpdateRGBA` (glTexSubImage2D reuse or recreate).
- `InputGamepad_Linux` wraps `SDL_GameController`; on this headless host it
  reports zero controllers and opens none. No physical gamepad was tested.
- Build: 153 objects. `movie_smoke` decoded 3 frames from a generated 64x48
  clip into a 64x48 texture and drew it; `gamepad_smoke` exited 0. The clean
  build threshold was raised to 153.

## 17. Game-facing sound classes and PCM playback

- Observed via REA:
  - `0x40f470` (`ev_d080fbd0ddd1c2a98b1acba7d83b229237e0b21d439eb8b6f72d33db42c8cb9`):
    `StreamedWAV::OpenSoundFile` branches on WAV header flags and selects one
    of two readers.
  - `0x89d970` (`ev_c781883788003812b0f9964c5c16f0b06d3c0dab8449cf79a8fff916f2b02cc9`):
    `SoundSlot::Play_Impl` manipulates a sound object through many virtual
    calls (offsets `0x14`, `0x1c`, `0x5c`, `0x6c`, `0x74`, `0x7c`, `0x84`),
    consistent with the DieselPower interface rather than plain file playback.
- Derived: `Audio_Linux::LoadPCM` is a device-level replacement for raw PCM
  playback, not for the whole stream/3D system. `pcm_smoke` loaded a generated
  0.4 s 44.1 kHz stereo WAV with `SDL_LoadWAV` and played it successfully.
- Compile-only work: `SoundFile`, `SoundAsset`, `SoundEmitter`, `SoundSlot`,
  `StreamedWAV` and `SceneSaveLoad` now compile after adding placeholder
  DirectSound types, `WAVE_FORMAT_PCM`, no-op `WaitForSingleObject`/
  `ReleaseSemaphore` shims, and `<algorithm>` in `SoundSlot.cpp`. **No sound is
  produced by these classes**; the shims are explicitly non-functional and
  must be replaced with real `Audio_Linux` streaming.
- Build: 113 neutral sources, 161 objects. Patch covers 34 tracked files and
  passes `git apply --check` against upstream `47d5832`.

## 18. Multi-voice streaming at the device level

- Derived from the REA evidence in section 17 (`ev_c781883788003812b0f9964c5c16f0b06d3c0dab8449cf79a8fff916f2b02cc9`):
  real game sounds need a voice/3D object, so the Linux device layer now
  mixes multiple PCM voices with per-voice volume and pan instead of a single
  buffer. This is a device-level capability, not the DieselPower interface.
- `AudioStream_Linux` decodes WAV/OGG with `libavformat`/`libavcodec` and
  resamples to 44.1 kHz stereo S16 with `libswresample`. `stream_smoke` played
  two generated OGG files simultaneously, panned left and right (105,328 PCM
  bytes each), and exited 0.
- `SetPosition` and `SetFrequency` on `AudioStream_Linux` are explicitly empty:
  3D positioning and pitch are not implemented.
- Build: 164 objects. `audio_smoke`, `pcm_smoke`, `stream_smoke`,
  `gamepad_smoke`, `video_smoke`, `movie_smoke`, `timer_smoke`, `tod_smoke`,
  `tod_native` and `gfx_smoke` were all re-run successfully.
- CI compatibility: the runner's FFmpeg 8 removed the legacy
  `AVCodecContext::channel_layout`/`channels` fields. The decoder now uses
  `AVChannelLayout` with `swr_alloc_set_opts2`, which works on both the local
  FFmpeg 6.1 and the CI FFmpeg 8. Learned from a failed CI build, not from the
  game binary.

## 19. Remaining control/builtin classes

- Observed via REA at `0x45bf90`
  (`ev_cbb240fc77682d2a7c8e059a6c054dfd90130e8fa720fb81d69dba6258f14808`):
  Dx9 `SetScreenResolution` stores width/height, reconfigures display mode
  when needed and updates projection parameters. The OGL method only resizes
  the SDL window, updates the viewport and returns success.
- Derived: `BuiltinType` now selects `g_GfxInternal_OGL` under
  `PLATFORM_LINUX` and uses that method for `SetScreenResolution`; its
  `GetVersionNumber` uses no-op Win32 event shims (`OpenEvent`, `CloseHandle`,
  `GetCurrentProcessId`) that **do not reproduce Windows behaviour**.
- `Control.cpp` and `ControlSetup.cpp` compile after defining `OPENGL` (they
  otherwise had an empty preprocessor ternary) and adding placeholder
  DirectInput types. They still call `Input::Gamepad` methods that are not
  implemented in this build; compiling them is not a functional port.
- Build: 116 neutral sources, 167 objects. `GfxInternal_OGL.cpp` is excluded
  from `tod_core` because it is already compiled by the gfx target; the
  original DInput `InputKeyboard.cpp` is excluded because SDL2 replaces it.
- The patch covers 35 tracked files and passes `git apply --check` against
  upstream `47d5832`.

## 20. Native .naz extractor (M5)

- Observed from the full `naztozip.exe` disassembly at `0x40161c`
  (`ev_3a1d40dd71ca1f1aa1c919a10ff141f394642f13e5ef8de2faf2712f620ea058`):
  the footer's first-entry offset is at `+0x10`; each entry header is 46
  bytes with magic `0x0406F370` and maps field-by-field onto a ZIP
  central-directory header. The converter rewrites the signature to
  `0x02014B50`, computes CRC-32 and emits a 30-byte local header.
- Corrected inference (earlier notes were wrong): `FUN_004013f4` is called
  with the **filename length**, so the 2-bit rotate decodes filenames only.
  Payload bytes are stored unmodified. Evidence: extracted OGG files start
  with `OggS` and Bink files with `BIK`.
- Derived: data for entry *i* is at `local_offset + 0x1e + name_len +
  extra_len`; headers advance by `0x2e + name_len + extra_len + comment_len`.
- Validation on real archives (analysis only, no assets committed):
  `uk_sounds.naz` (642 entries) entry 0 → 108,279-byte Ogg Vorbis stereo
  44.1 kHz; `videos00.naz` (40) entry 1 → 2,817,484-byte Bink 640×360
  7.03 s; `blocks.naz` (759) lists localized `.mission` assets. The native
  `stream_smoke` and `movie_smoke` consumed the extracted OGG/Bink files.
- `tools/test_naz_extract.py` builds a synthetic archive and verifies
  byte-exact round-trip extraction without copyrighted data.

## 21. Native `.main` resource-block loader

- Observed in Ghidra on the unpacked reference: address `0x8759e0` contains
  `FUN_008759e0`, matching the source annotation for
  `AssetManager::LoadResourceBlock`. Evidence:
  `ev_37c16b05bb6129345ed205f9dcf6035c5269ec043e1fe87b7e955ec1538f24fb`.
- The pseudocode shows a special `resblockid == 1` preamble with 36- and
  255-byte reads and a fingerprint decode, followed by a timestamp gate and a
  checksum gate. It also shows a resource-count / size-table path.
- Limitation: Ghidra reports overlapping globals and cannot recover a jump
  table around `0x875d24`. The pseudocode is therefore not enough to confirm
  the complete asset-instantiation loop or every file-position transition.
  It was saved for local review at
  `/mnt/usb_hdd/Tod_recomp/decompiled_pseudocode/`; the complete Evidence
  record is beside it. The folder is listed in the workspace `.gitignore`,
  with a matching rule in `tod-recomp-repo/.gitignore`.
- Source inspection: the current `TOD_tools/TOD1/AssetManager.cpp` routine
  calls `FileBuffer::Read`, `SetPosAligned(0)`, and asset instantiation APIs;
  `Scene::Load` and `Folder_::ReadAssetBlockFile` call this loader. These are
  source facts, not proof that the native engine executes the path. The Linux
  `AlignmentArray[0]` is 1, so `SetPosAligned(0)` leaves the current byte
  position unchanged; it does not rewind the file.
- Native read validation (2026-12-04): extracted entry 498 of `blocks.naz`
  (`data_pc/overdose_the_game/overdose/shared/overdose.main`, 14,311,720 bytes,
  crc32 `7de968ea`) with the native `tools/naz_extract.py`. `tod_native
  --check-asset` opened it through the Linux `FileBuffer` and reported the
  correct size. A local-only harness (not committed) then called
  `FileBufferImpl::SetWorkingDir`, `FileBuffer::ReadZipDirectories` and
  `FileBuffer::Read(64)`: it returned 64 bytes that match the host `xxd` output
  byte-for-byte (`b1 9a f7 0a ... 08 00 00 00`). This proves the native
  loose-file read path, not `AssetManager::LoadResourceBlock` itself.
- Limitation: `AssetManager::LoadResourceBlock` has still not been executed
  natively. `KapowEngineClass::Init` remains unported, so there is no integrated
  scene-load path to validate the header/fingerprint/checksum gates yet.

## 22. Engine initializer M2 compile step

- Source inspection: `TOD_tools/TOD1/KapowEngineClass.cpp` contains the existing
  initializer and engine setup. I am using this working decompilation as the
  implementation base rather than reconstructing the body from REA output.
- Observed in Ghidra: source annotation `0x93d480` decompiles as a forwarding
  thunk to `FUN_012edb0b` (Evidence
  `ev_ac11c110bfa0d8c580d96d486b77054e9b10a6e147bb86e91d489485c349d92e`). At
  `0x12edb0b`, Ghidra shows a short dispatch to `FUN_00cb86d0` (Evidence
  `ev_58f5ba4b41fa8abf3c0a0bd71a3d109fb6aaef348abbe7ea1e487731d1d028b4`).
  The analyzer inferred that callee does not return; that inference is not
  independently verified, so these records do not establish the full Init
  behavior. Both pseudocode files and Evidence records are in the local-only
  `decompiled_pseudocode/` folder.
- Derived from Linux compilation diagnostics: the file had two include-name
  case mismatches (`PlaceHolder.h` and `CharacterPlaceHolder.h`); the Linux
  shim also lacked `CoInitialize`/`CoUninitialize`, `strtok_s`, array-size
  overloads for `strncpy_s`/`strcpy_s`, and `MAX_PATH`. The target needs `-msse2`
  for the bundled DirectXMath intrinsics. The only COM calls in `TOD1` are the
  initializer's setup/teardown pair; Linux shims make that pair no-ops.
- The CMake file now has a separate `tod_engine_init` OBJECT target. It
  compiles `KapowEngineClass.cpp` but does not link it into `tod_native`; the
  engine-wide Gfx, scene, assets, audio and input dependencies still need
  integration. `main_native.cpp` still runs the placeholder SDL loop.
- Dependency inventory: a relocatable aggregate of the current core, init,
  platform, Gfx, audio, input and video objects retains 443 unique undefined
  symbols, including `GfxInternal`, `FrameBuffer`, `Scene` and `Node` APIs. This
  is not a final executable link; it shows why the init object is still
  compile-only and points to the renderer/scene integration needed next.
- Re-measured after the framebuffer dispatcher (§24): `KapowEngineClass.cpp.o`
  has 254 undefined symbols; 179 are engine symbols not defined by any current
  `tod_native` input, led by `Scene` (10), `StreamedSoundBuffers` (10),
  `AssetManager` (8), `Input` (7) and `DataType` (5). A relocatable link of
  core + init + renderer + platform + OGL still leaves 400 unique undefined
  symbols (297 engine-ish, 103 libc/runtime), led by `Node` (50), `Scene` (28),
  `Input` (19), `FrameBuffer` (14) and `FileBuffer` (13). These are the concrete
  objects that must join the native link before `KapowEngineClass::Init` can be
  called.
- Verification: at this stage `cmake --build ../build-linux` completed all 140
  build steps and the local tree contained 168 object files. No runtime tests
  were run. That was the count before the renderer bridge below; the current
  build has 170 objects (see §23 and the generated dashboards).
- REA limitation: the annotated entry `0x93d480` is a forwarding thunk in this
  unpacked executable, and its relocated destination is itself a short
  dispatcher whose callee Ghidra inferred to be non-returning. Those observations
  do not validate the full source initializer. The existing `TOD_tools` source
  remains the porting base; verify the linker/runtime path as the renderer and
  scene objects are brought into the native target.

## 23. Partial engine-facing OpenGL bridge

- `GfxInternal_Engine_Linux.cpp` now implements the declared `GfxInternal`
  wrapper for the Linux target and forwards supported state, clear, viewport
  and present calls to `GfxInternal_OGL`. `GfxInternal_OGL` can reuse the SDL
  window/context created by the engine-facing `Platform` wrapper; standalone
  graphics smoke programs still create their own window.
- Limitation: the bridge now dispatches `FrameBuffer` command lists (see §24),
  but effects, screenshot capture and textured/HUD rendering remain
  unimplemented. The current `GfxInternal::Render` still only clears, executes
  the linked framebuffers and presents. It is a linkable porting layer, not a
  playable renderer.
- Build integration: `tod_native` now links the OGL backend and this bridge.
  The native entry point still uses its placeholder loop and does not call
  `InitialiseGame`. The separate `tod_engine_init` object remains compile-only.
- Dependency inventory: a relocatable link of the current object set no longer
  leaves `GfxInternal` symbols unresolved, but still has FrameBuffer, Scene,
  Node and other engine API symbols unresolved. This is not a final executable
  link.
- Verification: `cmake --build ../build-linux --target tod_native` linked
  successfully, and the full CMake build reports no work pending. Runtime tests
  were not run.

## 24. Framebuffer command dispatcher (source-derived)

- `FrameBuffer::CmdCall()` and `FrameBuffer::ExecuteRenderCommand()` are now
  defined by the Linux bridge (`scaffold/platform/linux/GfxInternal_Engine_Linux.cpp`)
  because `FrameBuffer.cpp` and `RenderList.cpp` remain excluded from the Linux
  source list. The bridge walks `RenderLayer::_f10` via `FrameBuffer::field_58`
  and executes lists `[1]`, `[0]`, `[2]` in the same order as `CmdCall`.
- The parameter reader is linear from `RenderList::m_ParamsArray`, matching the
  order used by the `Submit*` helpers. The upstream `Pop*` helpers read from the
  tail of the buffer and are inconsistent with that push order; they are not
  used. `PushModelMatrix` writes 12 floats (4 rows x 3 columns), so the reader
  reconstructs the fourth column as `(0, 0, 0, 1)`.
- `GfxInternal_OGL` gained `SetWorldMatrix`, `SetViewMatrix`, `SetProjection`,
  `RenderTriangle`, `RenderLine`, `RenderQuad2D`, `DrawIndexedMesh` and
  `DrawPrimitiveMesh`. The mesh draws use client-side arrays and map the D3D
  FVF layout (`XYZ=0x2`, `NORMAL=0x10`, `DIFFUSE=0x40`, `TEX1=0x100`,
  `TEX2=0x200`); `IndexBuffer::m_PrimitiveTypeIndex` 0 maps to a triangle strip
  and 1 to a triangle list. The OGL targets now compile with `-msse2` because
  the new code uses DirectXMath.
- Supported commands: model matrix, viewport, projection, lighting/Z/fog/
  filter/cull/Z-bias/blend/alpha/mip state, 2D and 3D triangle/quad/line
  primitives, `CMD_RENDERVERTEXBUFFER`, `CMD_RENDERMESHBUFFER`,
  `CMD_RENDERSKINNEDMESHBUFFER` (via `SkinnedMeshBuffer::m_MeshBuffer`) and
  `CMD_CALL`. Text, shadow, particle, PS2 and push/pop commands stop the list
  and log the command id; they are not silently misparsed.
- Limitation: this is source-derived, not a new binary observation. The
  natural trigger `FrameBuffer::_436BF0()` is empty in the decompiled source and
  game-side submission is also empty (`Node::Render` is a no-op), so the
  dispatcher is not reachable from `Scene::Render` yet. `GfxInternal_Dx9::
  RenderMeshBuffer` and `RenderMeshColorBuffer` are explicit stubs upstream, so
  there is no reference draw body to compare against. `MeshBuffer::FillFromMesh`
  also has an apparent source bug (the position write is overwritten by the
  normal and the diffuse pointer advances one byte), so rendered mesh data will
  need separate validation before visual comparisons are meaningful.
- Build verification: `cmake --build ../build-linux` linked `tod_native`;
  object count remains 170. `timer_smoke`, `audio_smoke` and `gamepad_smoke`
  exit 0; `tod_smoke` and `tod_native` time out as expected under the dummy
  driver; `gfx_smoke` still fails without an OpenGL-capable driver (unchanged,
  `continue-on-error` in CI).
- REA evidence IDs: none — no new binary claim was made in this section.

## 25. Scene-graph and file-API compile port

- DirectXMath access: the decompiled sources index vectors and matrices with
  the MSVC-only `m128_f32` member, which GCC/Clang reject because
  `DirectX::XMVECTOR` is a plain `__m128`. `Types.h` now provides
  `XMVectorComp`/`XMMatrixComp` element-access helpers (they also compile with
  MSVC). Mechanical replacements: `Node.cpp` (48 matrix + 22 vector sites),
  `RenderList.cpp` (5 matrix sites), `Camera.cpp` (75 matrix + 5 vector sites).
  `Camera::GetMatrix`'s four brace-initialised `XMVECTOR` rows now use
  `DirectX::XMVectorSet`; `Camera` uses `DirectX::XMMatrixIdentity()` where it
  referenced the excluded `GfxInternal_Dx9::IdentityMatrix`. `Light.cpp`'s
  destructor no longer calls `g_GfxInternal_Dx9->RemoveLightFromScene` on
  Linux (the Dx9 scene-light registry is not ported), and `CollisionList.cpp`
  includes `<algorithm>` for `std::find`.
- Build integration: new `tod_engine_scene` OBJECT target compiles
  `Node.cpp`, `Camera.cpp`, `RenderList.cpp`, `CollisionList.cpp`,
  `CollisionProbe.cpp`, `ModelAsset.cpp`, `Light.cpp`, `ParticleSystem.cpp`
  and `MeshBuffer.cpp` with `-msse2`. `Scene.cpp` joined `tod_core`, so the
  neutral subset is 117/118 candidates. The build now has 181 objects and
  `tod_native` still links.
- POSIX file API: `File_Linux.cpp` now implements the `FileBuffer` and
  `SaveFileHelper` members that upstream defines in `File.cpp` —
  `ReadString`, `SetPosAligned`, `ReadIntLittleToBigEndian`,
  `ReadShortLittleToBigEndian`, `ExtractFileDir`, `ExtractFileName`,
  `FindDirectoryMappedFileAndDelete`, `GetFileTimestamp` (+ `_Impl` via
  `stat`), `GetStorageFreeSpace`, `IsDirectoryValid`, `IsFileValid`,
  `CreateNewDirectory`, `SearchScriptFile`, and the full `SaveFileHelper`
  buffer/seek/read/write set. `ZipArch.cpp` was added to `tod_native` to
  satisfy the new `ZipArch::FindFile`/`SlotId` references.
- Link measurement: a relocatable aggregate of core + init + scene + renderer +
  platform + OGL dropped from 400 to 293 unique undefined symbols; engine-side
  symbols fell from 297 to 188. The remaining top owners are `FrameBuffer`
  (19), `Input` (19), `StreamedSoundBuffers` (13), `VertexBuffer`/`IndexBuffer`
  (11 combined), `LoadScreenInfo` (4) and `Texture` (3). The buffer/texture
  layer is still the D3D implementation, so adding `MeshBuffer.cpp` traded its
  constructor/destructor symbols for `VertexBuffer`/`IndexBuffer` references.
  `File.cpp` itself remains Windows-API-heavy (108 compile errors), so the
  POSIX layer is the replacement, not a compiled `File.cpp`.
- Limitation: these are source-derived adaptations; no new binary observation
  was made. `SearchScriptFile` uses `ZipArch`, which is now linked but may not
  be initialised by the Linux `.naz` path, so its behaviour needs runtime
  validation. `Light_Properties` no longer unregisters from a scene light list
  on Linux.
- Verification: `cmake --build ../build-linux` linked `tod_native`;
  `timer_smoke`, `audio_smoke` and `gamepad_smoke` exit 0; `tod_smoke` and
  `tod_native` time out as expected under the dummy driver.
- REA evidence IDs: none — no new binary claim was made in this section.

## 26. Input, sound, framebuffer and registration port

- `Input::Gamepad` (19 undefined symbols) is now implemented on SDL2 in
  `scaffold/input/InputGameController_Linux.cpp`, using the existing
  `InputGamepad_Linux` device wrapper for buttons/axes. The DirectInput fields
  stay null; vibration is stored but not sent to a device. The original
  `Input::Keyboard` and `Input::Mouse` classes were already provided by the
  scaffold input layer, so all `Input::` symbols now resolve.
- `StreamedSoundBuffers` (13 symbols) is implemented in
  `scaffold/platform/linux/StreamedSoundBuffers_Linux.cpp`. It keeps the
  volume defaults, renderer selection, listener state and sound-buffer list,
  but opens no device: `m_SoundSystem` is `SOUND_SYSTEM_UNDEFINED`, the
  constructor only initialises fields and `UpdateSoundBuffers` is a no-op.
  `WaitForSoftPause` uses `std::this_thread::sleep_for` instead of Win32
  `Sleep`. Output is silent until a real mixer is ported.
- `FrameBuffer` (19 symbols) is implemented in
  `scaffold/platform/linux/FrameBuffer_Linux.cpp`: constructor/destructor,
  `Reset`, `_436040`, `_436BF0` and the `Submit*Command` methods that only
  append to `RenderList`. The Direct3D `CmdCall`/`ExecuteRenderCommand`
  executor stays in the `GfxInternal_Engine_Linux` bridge. The file is built
  inside `tod_engine_scene` because it needs `RenderList`.
- DirectXMath access was extended to `ParticleSystem.cpp`, `Navigator.cpp` and
  `QuaternionType.cpp` (`m128_f32` → `XMVectorComp`/`XMMatrixComp`,
  brace-initialised `XMMATRIX` rows → `XMVectorSet`, `XMVECTOR` →
  `Quaternion` via its existing constructor). `CollisionProbe.cpp` and
  `Sprite.cpp` needed `<algorithm>` for `std::find`; `Sprite.cpp` reads the
  SDL mouse position directly on Linux instead of `g_GfxInternal_Dx9`.
  `stdafx_linux.h` now defines `UNREFERENCED_PARAMETER`.
- `tod_engine_scene` grew to `CollisionProbe`, `ParticleSystem`, `MeshBuffer`,
  `Navigator`, `QuaternionType`, `Sprite`, `TextBox`, `FrameBuffer_Linux` and
  `StreamedSoundBuffers_Linux`. The build has 189 objects and `tod_native`
  still links.
- Link measurement: the aggregate relocatable link dropped from 293 to 246
  unique undefined symbols; with the earlier broad filter the engine-side
  count fell from 188 to 141. Excluding SDL/OpenGL/libc runtime references,
  37 engine symbols remain: `VertexBuffer` (6), `IndexBuffer` (5),
  `LoadScreenInfo` (4), `Texture` (3), `MoviePlayer` (2),
  `StreamedSoundBuffer` (2) and single `MeshBuffer_Dx9`/`DieselPower`
  destructors plus `SurroundGeometry::Register`. These are the Direct3D
  resource classes and the movie/load-screen players.
- Limitation: no new binary observation was made; all of this is
  source-derived. The Linux sound path is silent, gamepad rumble is inert and
  the `FrameBuffer` executor remains a verified-subset dispatcher.
- Verification: `cmake --build ../build-linux` linked `tod_native`;
  `timer_smoke`, `audio_smoke` and `gamepad_smoke` exit 0; `tod_smoke` and
  `tod_native` time out as expected under the dummy driver.
- REA evidence IDs: none — no new binary claim was made in this section.

## 27. Linked Linux startup and intro resource instantiation

- Build-derived: `tod_native` links the existing `InitialiseGame` and
  `KapowEngineClass::Init`, with 184 objects in a clean pinned-source build.
  `--engine` enters that path. The default SDL loop and `--check-asset` remain
  available for focused tests.
- Linux runtime observation: AddressSanitizer caught an OpenGL object layout
  mismatch caused by leaked four-byte packing. A second failure was an
  unaligned SSE store while constructing a render layer. Scoped packing and
  aligned render-layer storage let initialization advance to script load.
- Linux runtime observation: the script database filled the fixed 256 KiB
  TEMP arena and produced a null string key. The experimental entry point
  routes new TEMP allocations to the native heap during the engine run.
  The script database completed loading in the next run.
- Linux runtime observation: with local archives, the intro scene reaches
  `AssetManager::LoadResourceBlock` and reports property and command checksum
  mismatches. AddressSanitizer locates the fault at the asset registry lookup
  in `Asset::Instantiate`. A linker-wrapped probe saw a valid type `4` in
  the first record and an out-of-range value `0x6f647265` at `+0x30`, where
  the loader expects the second record. Archive entry 694 has 15 records
  and places the first fragment's name at `+0x28`, with its terminator at
  `+0x53`. The second record starts at `+0x60` and identifies a 16×16 texture.
  A read-only walk using source-derived fragment and texture record sizes
  found one fragment and fourteen textures. The walk consumed `0xca0` header
  bytes, and the fixed header, record metadata, size table and payloads add
  up to the archive entry's full length. The checksum causes remain unverified.
- Original-binary static observation, via `objdump` at `0x851535`: the
  original `Asset::Instantiate` passes record offset `+0x4` to the helper
  at `0x40d0c0`. The source expression `(uint32_t*)assetPtr + 4` passes
  `+0x10`. This discrepancy needs to be checked alongside the fragment
  sizing path.
- Original-binary static observation, via `objdump` at `0x85dec0`: the
  fragment method passes a fixed record size of `0x28` to the helper at
  `0x85ae90`. It retains the original compiled-asset context in a register
  and receives the record destination in a separate stack slot. The current
  C++ passes the context pointer itself as the out-parameter, overwriting
  it before the later mode check. The next native record is a texture, whose
  `ApplyAssetData` is currently empty in the source.
- Linux runtime observation: a linker-wrapped checksum probe counted 5,944
  registered properties and 1,704 commands before the intro block load. One
  property, ID 4,215, had a null type. The expected property count in the
  source is 5,994. The archived script database (entry 756) contains 5,283
  properties and 1,410 commands. Subtracting those records from the native
  totals gives 661 built-in properties, against the source's expected 711.
  Hashing the full list of known-type properties produced `ed0fce4d`, which
  differs from archived `65c37710`. Expanding the checksum input alone is
  insufficient for this run.
- Asset verification: `--check-asset` read the first byte of the 14,311,720-byte
  `overdose.main` through the native archive path. The independent OpenGL
  `movie_smoke` uploaded 91 frames from a local Bink asset in `videos01.naz`
  and drew the final frame. The scene renderer has yet to draw game geometry.
- REA: the focused allocator query was cancelled at its time limit. The
  `Asset::Instantiate` query hit Ghidra's 330-second startup deadline.
  The address observations above come from static `objdump` disassembly.

## 28. Standalone intro cutscene playback

- Source-derived: the Linux entry point mounts the normal game archives before
  handling `--intro`. `Intro_Linux.cpp` reads the opening Bink and Ogg entries
  through `FileBuffer`, decodes video through FFmpeg, uploads RGBA frames to
  OpenGL, and feeds audio to `Audio_Linux`. Escape exits playback.
- Local runtime observation: `tod_native --game-dir ".../Total Overdose"
  --intro` opened the 640x360 Bink at 30 fps and initialized its soundtrack.
  The clip duration reported by `ffprobe` is 112.37 seconds; a 45-second
  offscreen run was still in playback when its timeout ended. The full clip
  has not yet been observed to completion.
- This is a standalone Linux playback path, not engine scene startup. The
  normal engine path previously faulted while instantiating the intro scene's assets.
  Game assets remain outside the repository.

## 29. Intro asset block traversal and post-init boundary

- Source-derived changes in `TOD_tools/TOD1`: `Asset::Instantiate` now passes
  the resource-name field at record +4 to `ParseAssetData`; `FragmentAsset`
  keeps the original `CompiledAssetInfo` context separate from the parsed
  asset pointer. `AddTypesListItemAtPos` now writes at its assigned registry
  index, and `Asset::~Asset` clears a slot only when it still contains that
  object, including temporary ID 0 objects.
- Source-derived Linux metadata walkers compute aligned record extents for
  texture headers, streamed-sound `SoundFile` records, fonts and text arrays
  from the layouts documented in `restools/AssetBlockReader`. These adapters
  let the cursor traverse the shared and localized intro blocks. Full D3D
  texture/audio materialization remains incomplete.
- Source-derived allocator fixes: sequential allocations advance beyond their
  padded size; the Linux stack allocator now maintains aligned LIFO payloads;
  quad-tree free-list allocation advances before a node is initialized. Scene
  cleanup releases `FragmentInfo` through its allocator, and clears freed
  rewind-buffer pointers. `String(nullptr)` and CRC32 of an empty string are
  also handled safely.
- Linux runtime observation: the shared intro `.main` processed 15 records and
  the localized `.main` processed 9 records. Both report property/command
  checksum mismatches but finish loading. The run reaches `Game init complete`
  and then fails in `Scene::Render` because `m_ActiveCamera` is null.
- Linux runtime observation: `Node::SetFragment` reports the unresolved path
  `/data/Overdose_THE_GAME/OverdoseIntro.scene` ->
  `/data/scripts/fragmentseIntro.scene`. Scene-fragment resolution and scene
  rendering remain the next blockers. ASan found no fault while traversing the
  two asset blocks in the final run; the later null-camera crash remains.
- REA/Ghidra claims: none. The record-layout basis above is source-derived;
  runtime statements come from the local 32-bit Linux build.

## 29. Intro resource block instantiation progress

- Source-derived fixes in `TOD_tools/TOD1`: `Asset::Instantiate` now resolves
  the in-record resource-name pointer at record +4; `FragmentAsset` keeps the
  compiled-info context separate from its parsed asset pointer; the asset
  registry writes entries into their assigned indices and clears slot 0 when
  the matching temporary object is destroyed. The sequential allocator now
  advances past each padded allocation. Linux record-extent adapters walk the
  serialized texture, streamed-sound, font and text metadata layouts.
- Source-derived runtime fixes: `String(nullptr)` now creates an empty string,
  CRC32 of an empty string returns zero, scene cleanup releases `FragmentInfo`
  through its owning allocator, rewind-buffer pointers are cleared after free,
  and the scratch stack allocator tracks aligned payloads and top-of-stack
  headers. The quad-tree free-list cursor now advances before a node is
  initialized.
- Linux runtime observation: the shared intro block processed all 15 records
  and the localized block processed all 9 records. `Scene::Load` reached
  “Game init complete”; ASan found no memory error in either asset block.
  The process then fails in `Scene::Render` because `m_ActiveCamera` is null.
  Source `Node::SetFragment` also logged the unresolved mapping
  `/data/Overdose_THE_GAME/OverdoseIntro.scene` to
  `/data/scripts/fragmentseIntro.scene`; scene content and texture/sound
  semantics therefore remain unverified.
- Runtime observation: the shared and localized blocks still report property
  and command checksum mismatches. This work fixes record traversal and buffer
  lifetime failures, not the checksum values or full asset materialization.
- REA/Ghidra claims: none added. The record layouts referenced above come from
  source `AssetBlockReader`; runtime behavior is from the local 32-bit build.

## 30. Built-in property table and intro fragment desync

- Static observation (disassembly of `../unpacked_no_dvd/TOD.exe` with
  `objdump`, not REA): the property-name literals and their order inside
  `Entity::Register` (0x86bc70), `Node::Register` (0x88fcd0),
  `Character::Register` (0x914a20), `AnimationSlot` (0x905ea0),
  `MotionAnimSlot::Register` (0x918700) and the other type registrars match the
  decompiled `X::Register()` order. Types are passed as `DataType*` wrappers
  (`0x86d990` number, `0x86d730` integer, `0x86de50` truth, `0x86dbf0`
  string, `0x86e050` vector, `0x86e2b0` quaternion, `0x86e570` Entity).
- Derived: `GetProperty` stores map keys lower-cased but the decompiled
  `GetPropertyIdByName` looked them up without lower-casing. Upper-case
  registrations (e.g. `CV_List`, `RandomSeed`, `Path2`) therefore bypassed the
  global de-dup and produced 661 built-ins instead of 711. Fixing the lookup to
  lower-case the key and pre-registering a 711-entry canonical `name:type` list
  before the remaining `X::Register()` calls restores both the id space and the
  total property count.
- Derived: the canonical table is validated by ten global ids — `id`=0,
  `script_priority`=1, `block_id`=2, `pos`=12, `orient`=13, `name`=15,
  `key`=268, `sprite_size`=419, `movie`=528, `gamename`=706, `imagefile`=710 —
  and by `SCRIPT_PROPERTIES_TOTAL`: 711 built-ins + 5,283 `Database.bin`
  properties = 5,994, matching the constant.
- Linux runtime observation (local 32-bit build): without the fix the intro
  fragment desynchronised at property id 710 (`LoadScreenNode.imagefile`);
  with the canonical table the whole `OverdoseIntro` fragment parses with no
  out-of-range id, `ViewInSceneTree` resolves to database id 4920, and the run
  logs `Scene load and apply` followed by `Scene instantiate all completed`.
- Open issue: the engine's built-in checksum is `0xB26FA6E3` versus the
  constant `0xE99606BA` (and `Database.bin` reports its own loaded checksum
  `0x65C37710`). Counts and ids are correct and the fragment parses, so the
  residual checksum difference is expected to be a case/type detail in an entry
  the intro fragment does not exercise; it is not yet identified. Single
  character case flips were ruled out by an exhaustive linear-CRC search.
- REA/Ghidra evidence IDs: none for this entry. The binary statements above
  come from direct disassembly; runtime statements come from the local Linux
  build. No game binaries, archives or extracted assets are committed.

## 31. External reference: `total-overdose/kapow-engine-public` (read-only)

- Evaluated 2026-12-05: <https://gitlab.com/total-overdose/kapow-engine-public>
  (public GitLab project, 897 commits, MIT-style `EDUCATIONAL_FAIR_USE_POLICY.md`,
  code only, "bring your own copy"). Same decompiled `TOD1/` tree as our pinned
  `Michael0ne/TOD_tools@47d5832` (same 402 `TOD1/scripts/*.h`), plus community
  fixes. It is Windows/VS2022 only: no SDL2, OpenGL, FFmpeg or POSIX layer.
- Cross-check of the built-in property table (§30): extracting every active
  `RegisterProperty(<type>, "<name>")` from the reference tree gives 793 calls /
  688 unique case-insensitive names. **All 688 are present in our 711-entry
  table**, and the ordering of the MotionAnimSlot block (ids 147–201) plus the
  ParticleSystem block matches entry-for-entry. This independently corroborates
  the table we reconstructed.
- The 23 names in our table with no active registration in that tree are the
  global constants/statics registered outside `X::Register` (`pi`, `zero_vector`,
  `up_vector`, `right_vector`, `left_vector`, `in_vector`, `out_vector`,
  `down_vector`, `pivot_hide_list`, `hintnode_list`, `connections`,
  `car_contact_list`, `selected_soundrenderer`, `cv_list`, `dist_list`,
  `realtime`/`realtime_ms`/`realtimepassed`, `gametime`/`gametime_ms`/
  `gametimepassed`, `timepassed`, `warndelayedexception`).
- Their Q458/Q459 work identifies the concrete shortfall in the upstream tree:
  `ParticleSystem::Register` was missing 53 registrations and
  `MotionAnimSlot::Register` 46. Our canonical pre-registration already supplies
  those ids in matching order, so the two fixes are equivalent for the fragment
  walk. A future cleanup can restore the real registrations (with accessors)
  instead of pre-registering.
- They did **not** resolve the built-in CRC either: their
  `GetGlobalPropertyListChecksum()` is byte-identical to ours (append
  `GetNameAndType` until 10,000 chars, `Utils::CalcCRC32`), and the same
  `0xE99606BA` constant is left unchecked. The open item in §30 therefore stands.
- Not usable for the current blocker: `BinkWrapper.h` is the same
  `MESSAGE_NOT_IMPLEMENTED` stub and `MoviePlayer::FrameInfo::ProcessFrame` is
  identical (the `SubmitRenderQuad2D_Command` call is still commented out), so it
  does not provide engine-path cutscene playback.
- Potentially useful later, read-only: `tools/reference/properties.txt` (exactly
  the 5,283 `name:type` database properties, useful to validate our
  `Database.bin` load), `database.bin.txt`, `docs/{rendering-pipeline,
  scene-system,memory-system}.md`, `RULES.md` (boot sequence, fixed-function
  render pipeline, `/data_pc/` archive-prefix note, `.model` per-mesh transform
  notes) and the `FragmentAsset` property-word-size/re-sync machinery
  (`g_Q398PropWordsById`, Q409). Their companion `total-overdose-2026` repo is
  not anonymously accessible (`git ls-remote` asks for credentials).
- Boundary: treat as an external reference only. Do not vendor their code or
  their committed `database.bin`/`naztozip.exe` into this repo; our policy stays
  research artifacts + original Linux implementation.

## 32. Engine-path cutscene playback (property dispatch, entity ids, Bink bridge)

- Root cause of the fragment property crash (observed, local 32-bit build):
  `Node::CallPropertySetter` and `EntityType::GetPropertyValue` were reading the
  **map key** as the property index and treating it as unsigned. Static
  disassembly of the reference EXE confirms the native contract:
  `0x86A6C0` and `0x86C020` load the mapped value with `movswl (%eax),%eax`
  (signed 16-bit); a negative value selects `GlobalPropertiesList` and the
  obtained index is `|mapped| - owner->TotalGlobalProperties`, a non-negative
  value selects `LocalPropertiesList`. A lookup miss returns silently. Property
  record size in the native list is `0x30`, matching our `PropertyInfo`.
- Consequences fixed in `EntityType`/`Node`:
  - `RegisterProperty` now stores global properties as a **negative**
    `LocalIndex` (`-(list.size() + TotalGlobalProperties)`), so the signed
    dispatch resolves them in the ancestor that owns them. Previously the raw
    positive offset indexed past the end of `LocalPropertiesList` (observed:
    property id 18 mapped to 11 on `IntroInputCtrl`, whose own local list is
    empty because the property belongs to `Node`'s global list at offset 8 with
    `TotalGlobalProperties` = 3).
  - `GetPropertyValue` uses the mapped value, checks `find() != end()`, and
    distinguishes local/global by sign.
  - Both dispatchers bounds-check the resolved index before use.
- Entity table lookup (derived from the reference tree and validated at
  runtime): `AssetManager::AddEntity` must store the entity at the returned
  index (the vector is pre-sized), and `FindEntityById` must resolve the map's
  **value** (fragment id -> engine id), not the key. `Entity` stores the
  composite `(index | (block+1)<<20)` block part in `m_Id.BlockId`.
- Observed engine run (`SDL_VIDEODRIVER=offscreen`, `--engine`): the mobiles
  are instantiated, the `movie` fragment property applies, and the bootstrap
  starts `/data/cutsequences/cutsequence_final/intro_vignette/intro_vignette_pc_lores.bik`.
  Log order: `Game init complete! Took ~106000 ms` -> `[MoviePlayer] opened ...
  (640x360 @ 30 fps)` -> `first frame uploaded (640x360)`. Two headless frame
  captures at different frame numbers differ (MD5 distinct, different mean
  luminance), i.e. the cutscene is animating, not a static frame.
- Bink bridge notes: FFmpeg is fed through an `AVIOContext` over `FileBuffer`
  (`.naz` entries have no OS handle); `BinkOpen` fills a `BinkWrapper` struct
  whose first fields are width/height because `MoviePlayer::OpenMovie` reads
  them directly. At end of stream the frame counter is clamped to `Frames` so
  `ProcessFrame` reaches its `FrameNum == Frames` stop condition.
- FrameBuffer lifetime (observed crash then fix): the engine keeps a movie
  `FrameBuffer` registered on render layer 23 between ticks, so the original
  `MoviePlayer::Update` `delete m_FrameBuffer` path caused a use-after-free /
  `free(): double free detected` in `~FrameBuffer` once a second render was
  skipped. On Linux the buffer now lives until `~MoviePlayer`.
- Evidence: no REA evidence IDs for this entry; native statements come from
  direct `objdump` disassembly of `unpacked_no_dvd/TOD.exe` at `0x86A6C0`,
  `0x86C020` and `0x86D370` (the last is a `.securom` thunk, so registration
  encoding is inferred from the signed readers plus the runtime observation
  above). Runtime statements come from the local Linux build. No game binaries,
  archives or extracted assets are committed.


## 33. Linux scene links, camera selection and LOD root handling

- Source-derived: Linux `Node::SetParent` now records the parent property,
  detaches from the former parent's sibling list, and inserts the node at the
  head of the new parent's child list. This implements the structural links
  needed for `Scene::m_FirstChild`; quadtree child-link and LOD behavior remains
  partial.
- Binary-observed: the unpacked reference function at `0x88e9a0` has an
  unchanged-parent return and a cycle check, then dispatches into the body at
  `0x88e9c1`; the body updates parent/child state and invokes related position
  and tree helpers. REA pseudocode is incomplete at the dispatcher. Evidence:
  `ev_ae8bdc3d06f08f60627de642544f064725e210e67aa66fe831c8c0251b8c3d9c` and
  `ev_eeccb5d794cb5ee23af933b7f4a41b63b8113a7bea73dae98c8b257138811153`.
- Runtime-observed: with Linux fragment links enabled, the intro root has
  attached children and `Scene::StoreGameCamera` selects the `EditorCamera`.
  Before the live fragment lookup map fix, the `editorcamera` string setter
  landed on `Demo_Node(NodeLogical)` entity 105 while the `EditorCamera` was
  entity 106. Pointing the active resolver at the current fragment's live map
  makes that setter target entity 106.
- Binary-observed: `Scene::StoreGameCamera` invokes LOD recalculation after a
  camera move exceeding 10 metres (REA `analyze_function` evidence
  `ev_30860074b272e9bd3f9051cf300dee6411bf45bf3868b222b4083a27467b2d35`).
  `AuxQuadTree::UpdateLodDistance` treats a null parent quadtree as a root and
  executes its local distance path; REA evidence
  `ev_366cd3af5612bd74bde1d4463f40f517754172486310ad18e9797d43a055fa94`.
  Linux now follows that root case rather than recursing through null.
- Runtime-observed: a normal `tod_native --engine` run completes initialization,
  opens the fallback intro Bink asset at 640×360 and 30 fps, and uploads its
  first frame. The candidate stored in the intro fragment is
  `/data_pcequences/...`; it fails `FileBuffer::FindFileEverywhere`, so the
  Linux bootstrap falls back to `/data/cutsequences/...`.
- Limitation: the main scene still does not render model geometry. Direct-scene
  probes report zero model/animation sizes and black frames. Script-driven
  cutscene completion and the full quadtree/LOD tree remain unimplemented.
  Runtime results are from the local Linux build; no game data is committed.

## 34. Main-scene record extents and loader cursor

- Source-derived: Linux-only `ApplyAssetData` extent shims now cover every
  record kind present in the two main-scene blocks. Layouts come from
  `restools/AssetBlockReader` (untrusted research source, not a binary claim):
  model ends at `field_58` target plus its tail size; animation adds the three
  serialized lists (pivot data plus `List_1`/`List_2`/`List_3`); text ends after
  the list with the largest target address (restools' `SkipSpecificData` rule,
  not the max of all ends); sound ends at `SoundName + sizeof(String) + m_Length`;
  movie ends after its path; streamed sound info ends after its embedded name.
  Kinds 7 (`SoundAsset`) and 5 (`MovieAsset`) previously had no override, so
  their records advanced the cursor by zero and were instantiated twice.
- Data-validated (no REA evidence for this item): the record-boundary formula
  was checked against the pristine `Overdose.main` info buffer. Before the fix
  the model at info offset `0x8da0` was capped at `0x10000` and advanced only
  `0x90` bytes, landing on a bogus kind `448` record; after removing that cap
  and including the list extents, the computed boundary matched the next valid
  header for all 104 animation records in the shared block and all text/sound
  records in the localized block. One 16-byte-short text extent at `0x28040` was
  corrected by the largest-target rule.
- Source-derived implementation detail: `Asset::Instantiate` converts relative
  pointers in place, so `LoadResourceBlock` keeps a pristine snapshot of the
  info buffer and uses it only to validate/repair the cursor. The repair scans
  at most 1 MiB forward for a header with a small type tag and a printable
  relative path; if none is found it leaves the computed advance unchanged.
  This is a Linux porting shim, not a claim about the reference algorithm.
- Runtime-observed: a GDB probe redirects `OpenScene` to
  `/data/Overdose_THE_GAME/Overdose.scene` on the local build. It instantiates
  all 1,308 `Overdose.shared.main` and 713 `Overdose_uk.main` records, logs
  `PROGRESS COMPLETE`, `Scene instantiate all completed` and
  `Game init complete!` (~201 s), with no SIGSEGV. The prior camera/LOD REA
  evidence in section 33 still applies; no new binary claim is made here.
- Limitation: no model geometry is drawn yet, the property/command checksums
  still differ, and `AssetManager::FindNodeById` and the script tick remain
  stubs. Extracted `.main` bytes stay outside the repo.

## 35. Map-block loading attempt (experimental, opt-in)

- Binary-observed: `Scene::UpdateLoadedBlocks_Impl` (`0x8986E0`) is a small
  indirect dispatcher; `Scene::LoadMap` (`0x8932A0`) only records desired
  folders in `m_LoadedBlocks`/`field_1D0` and logs map/submap switching.
  `Scene::Render` (`0x896370`) and its node traversal were examined in section
  34/35 context; evidence for the render path:
  `ev_378237f31e1013941290089311390f6a39fc74d5d839b847928375ac76c59427`.
- Source-derived: Linux `UpdateLoadedBlocks_Impl` now picks a default working
  set from authored folder entities (no script tick exists to mark them),
  sets block IDs 1/2, and calls `Folder_::LoadAssetBlock` +
  `Folder_::LoadFragment`. Folder names provide the `.map` entry names because
  the fragment carries no block IDs in this build (all folders reported 0).
- Observed (runtime): without script-driven `LoadMap`, 66 entities are created
  (Folders, Lights, NodeLogical, Camera, Scene) and **no `Model` entities**.
  The scene tree has 98 folder nodes with `block_id == 0`.
- Source-derived fix: `Folder_::ReadAssetBlockFile` passed the value of
  `m_ResourceAllocatedAlignedBufferPtr` where the working call site in
  `Scene::LoadResourceBlockIntoSceneBuffer` passes its address; the Linux path
  now passes the address. REA cannot resolve the thunk at `0x87E790`, so this
  is source-level evidence only, not a binary claim.
- Observed (runtime): with corrected `.map` paths and the allocator fix, block
  loading reaches `Asset::Instantiate` and faults there. The path is therefore
  gated behind `TOD_LOAD_BLOCKS=1`; the default engine path still reaches
  `Game init complete!` with no SIGSEGV.
- Limitation: no map geometry is rendered. Unknown whether the map fault is a
  sizing issue like section 34 or a different record layout. No extracted map
  data is committed.

## 36. Runaway Train map record extent

- Runtime observation on the Linux port. With `TOD_LOAD_BLOCKS=1`, redirect
  `KapowEngineClass::OpenScene` to the main scene under GDB. Enable a
  breakpoint on `Asset::Instantiate` when `Folder_::ReadAssetBlockFile`
  begins. In the shared map, zero-based record 88 at info offset `0x405210`
  had kind 10 (baked lighting). The following call reused the same address
  after its type word had been replaced by a vtable pointer and faulted.
- Derived from the pristine map bytes. The relative field at lighting offset
  `0x40` leads to a table of 311 list descriptors. Their 8-byte elements end
  at record-relative offset `0xf1ea8`. Rounding up to 16 bytes gives extent
  `0xf1eb0`, placing the next header at `0x4f70c0`. The Linux sizing path
  bounds the table reads against the info snapshot.
- Verification on the same scene with the same breakpoints. Record 89 had
  kind 4 (fragment) at `0x4f70c0`. The shared and UK main map loaded 242
  and 6 records. Using the block type's extension also resolved the actual
  submap archive entries, which loaded 1 and 0 records. Initialization
  completed and the debugger stopped at `SDL_PollEvent`.
- Scope. This probe verifies the Runaway Train block reads using direct scene
  selection. Geometry, lighting application, and script-driven spawning
  still need separate runtime verification. The extent is derived from
  archive bytes and Linux execution. Prior reference-binary loader evidence
  is recorded in section 21.

## 37. Entity counts around Runaway Train fragment loading

- Linux runtime, commit `696bcf3`. With the direct main-scene probe and
  `TOD_LOAD_BLOCKS=1`, a GDB entry and return breakpoint on
  `Folder_::LoadFragment` counted non-null entries across all six
  `AssetManager::m_NodesList` vectors by C++ runtime type. Both the main map
  and submap had 66 entities and zero Models at entry and return. The same
  census at the first SDL event poll matched.
- Earlier during scene construction, the two selected Fragment objects
  received relative paths under `Maps/Map10_RunawayTrain/`. At block load
  both called `Fragment::LoadResourceFile` again with null filenames.
- Diagnostic intervention, main map only. Supplying the absolute archived
  fragment path at that retry reached `ApplyFragmentResource` for owner 56
  and logged 27 Model constructor calls. Execution remained in fragment
  application. A debugger interrupt located the active loop in
  `Scriptbaked::AssignScriptToEntity`. Source inspection shows that the
  ancestry walk reloads the original parent's parent every iteration.
  This probe establishes the filename's role in model creation. It does
  not establish a completed load, attached mesh, or rendered frame.
- Next implementation slice: preserve the authored fragment filename until
  its block becomes available, resolve it in the owning scene's directory,
  and validate the ancestry walk before rerunning the entity census.
- Follow-up debugger run. With the path supplied and the ancestry lookup
  made to advance from the current ancestor, the log reached 320 Model
  constructor calls. The next stop was SIGSEGV in `Node::SetFlags` called
  from `UpdateModelFadeThreshold` during property application. In the Linux
  executable the faulting instruction dereferences the return value of the
  parent quadtree lookup. The map fragment had not returned. Constructor
  calls alone do not establish how many models survive initialization.

## 38. Main-scene node transforms and scene geometry submission

- Linux runtime, following section 37. Three defects blocked map geometry from
  reaching the renderer; each is confirmed against the reference binary.
- `CharacterPlaceHolder::m_DynamicNodeName` was never initialised, so the first
  `ForceDynamicNodeName` property application ran `delete[]` on an uninitialised
  pointer (`munmap_chunk(): invalid pointer`). The destructor frees the pointer,
  so the constructor now zeroes it and `ForceDynamicNodeName` allocates with
  `new char[]` to match the `delete[]`.
- `Node::SetFragment` deleted `m_Fragment` without clearing it, so the following
  `if (!m_Fragment)` never re-created it and `LoadResourceFile` wrote through a
  freed object. It now sets `m_Fragment = nullptr` after the delete.
- `NodeMatrix::ApplyMatrixFromQuadTree` (`@0x8923A0`) and `Node::SetOrient`
  (`@0x88D6C0` neighbourhood) were stubs, so every node's world matrix was zero
  and the camera view matrix was singular. `ApplyMatrixFromQuadTree` now builds
  the local basis from the orientation quaternion (identity when the quaternion
  is degenerate), composes it with the parent world matrix, and clears the
  pending-quadtree bit. `SetOrient` stores the quaternion and re-marks the node.
  `SetPos` (`@0x88D6C0`) and `SetPosFast_Impl` mark the node dirty after writing
  the position; the disassembly confirms the early-out is an `&&` chain, which
  the decompiled `||` form had inverted.
- `Camera::GetMatrix` produced a zero first row and a non-inverted camera
  matrix. It now returns the inverse of the camera's world transform, which is
  what the render layers feed to the view transform. `GfxInternal_OGL::
  LoadGlMatrix` also double-transposed every matrix; DirectXMath row-major
  storage loaded directly into `glLoadMatrixf` gives the required column-vector
  convention, and the double transpose had put the projection's `w` term at
  `-z` so geometry was always behind the camera.
- `MeshBuffer::FillFromMesh` overwrote each vertex position with the normal and
  never advanced the write cursor: every position came out as `(0,0,-1)`.
  Positions, normals, diffuse colour and both texture-coordinate sets are now
  written at their declared offsets.
- `MockupBox::Render` used integer division `(float)(1 / 255)`, which evaluates
  to `0`, so the fade test culled every box. The reference binary compares the
  fade byte scaled by `0.0039215688` against zero (`@0x8CE930`); the renderer now
  submits a model matrix, texture, and mesh draw for each visible box.
- Submission path: `FrameBuffer::_436BF0`, `SubmitSetModelMatrixCommand`,
  `SubmitSetCurrentTextureCommand` and `SubmitRenderMeshBufferCommand` were
  missing from the Linux frame buffer, and `Scene::Render` never dispatched
  virtual `Node::Render()`. The pass now walks the graph in `Scene::Render`
  before the device render.
- Verification: `tod_native --engine` with `TOD_SCENE`/`TOD_LOAD_BLOCKS=1` and
  `TOD_CAMERA_POS=0,0,-8` reaches `Game init complete!` (no SIGSEGV) and writes
  a frame containing 30,276 lit pixels of the `Locomotive_map10_dynamic_ground`
  mockup box; 1,426 nodes are visited per pass. The intro path is unaffected and
  still renders the Bink cutscene (151,035 distinct colours).
- Limitations: fragment-authored `pos`/`orient` are still not applied to map
  nodes (the fragment apply skips records whose raw id carries block bits), so
  the default editor camera remains at the origin and many boxes sit inside it.
  Shading is currently flat white because the fixed-function light rig is not
  ported. `Model` nodes still submit nothing; only `MockupBox` geometry is
  drawn.

## 39. Game-facing audio on Linux

- The Linux backend accepts streamed sounds from SoundSlot, SoundEmitter and
  global stream calls. It opens files through FileBuffer and decodes WAV or
  Ogg to stereo PCM for the SDL callback. The intro movie bootstrap starts
  the music slot authored in the intro scene and stops it when the movie ends.
  This exercises the same playback entry point a script can call.
- Reference evidence. The SoundSlot playback and allocation procedures are
  at `0x89d970` and `0x89d450`, with REA records
  `ev_315f94de969b516224a6d0622941012e0efd1fd65e3cf70821e74808ce70f91e`
  and `ev_6bff092694311fcc3e00b4ea6187358dff68079342d55aab33fd9d1dbc88a6a6`.
  The two emitter entry points have separate settings paths and virtual play
  calls (`ev_273b3460e702ee7d331d71688c649f9ab4470596123192f4f240b071d27dc6c7`,
  `ev_c12e1eed700ffa51d857b5181f626fdff11e09823f760e8c79718780568ea268`).
  SDL stereo placement and attenuation are Linux implementations.
- Clean-checkout dependency. Use the mounted archive index in
  `FileBuffer::GetFileTimestamp`. The previous scaffold queried the legacy
  ZIP reader, giving the loaded intro fragment a zero timestamp and skipping
  its application. The shared build tree already contained this correction.
- Runtime verification. Captured the SDL device output with the disk driver
  during `tod_native --engine --game-dir "$GAME_DIR"`. The first intro frame
  uploaded and the captured left channel correlated above 0.99999 with an
  independent FFmpeg decode of entry 1 in `sounds.naz` after aligning the
  initial silence. All audio captures stayed outside the repository.
- A local engine harness exercised slot pause/resume/stop, 2× playback rate,
  natural completion, looping, two independent emitters, deallocation, global
  streams and missing-file handling. A positional tone moved between channels,
  fell to approximately one tenth the amplitude at ten times the minimum
  distance, and became silent past the configured cutoff.
- Limits. Each opened voice decodes its complete clip into memory. DieselPower
  occlusion, Doppler and non-streamed SoundAsset playback remain open.

## 40. File-backed short sound effects

- The Linux SoundSlot accepts the non-streamed sound property and opens
  file-backed effects through SoundAsset. SoundSlot and SoundEmitter each
  own their playback voice. Concurrent instances share immutable decoded
  PCM for the same path. Gain, pause and playback position belong to each
  voice. The cache releases PCM when the last buffer releases it.
- Reference evidence at `0x89e0e0` confirms a guard against assigning a
  non-streamed sound to a slot that already has a streamed sound.
  REA record `ev_623d4ccbe9250105be3eb823d17f1116701bd0038c51dcd8fcbe85a2344ed89b`.
- The Linux engine harness assigned a generated WAV using SoundSlot::SetSound.
  It verified two independent slots, two emitters using one slot, and
  clearing a slot while another continues. The SDL disk capture measured
  1.995 times the single-voice RMS while both equal-gain slots played.
  The existing streamed playback-control checks also passed.
- Current coverage is WAV or Ogg available by path through FileBuffer.
  Playback of samples embedded only in compiled SoundAsset records, occlusion
  and Doppler need further work.

## 41. Embedded PCM playback

- The compiled SoundAsset carries a relative stream descriptor at offset
  `0x20`. The descriptor contains the sample rate, channel count, frame
  count, sample byte count and bytes per sample. It points to PCM followed
  by the serialized sound name. The layout comes from
  `restools/AssetBlockReader` and was checked against the local archive.
  The localized main block contained 188 observed mono 16-bit descriptors
  at 11,025, 22,050 or 44,100 Hz.
- The loader checks relative offsets and requires a complete sample payload
  before the name. Playback resolves the registered asset by path and feeds
  its PCM to SDL for stereo conversion. Each playing voice owns its
  converted samples, so it remains independent of the block allocation.
  The implemented format is signed little-endian 16-bit mono or stereo PCM
  at 8–192 kHz. Other encodings remain outside the verified path.
- Reference binary evidence for the legacy file-loading entry point
  `0x85be70` is
  `ev_d9041354f172b9576a0e5332e20a8c61598315bf7632c238baa429bc1670b3a6`.
  Format details above are source and archive observations.
- A local engine harness loaded a synthetic two-record block through
  AssetManager. Two SoundSlots played the same generated 22,050 Hz tone
  without a WAV on disk. The SDL capture measured a 2.0004 RMS ratio
  between overlapping playback and the remaining single voice. The second
  record declared more PCM bytes than it contained and produced no voice.

## 42. Block metadata lifetime probe

- In the working-tree diagnostic, the first shared block read received a
  null metadata pointer. GDB stopped on the block-size write at address
  `0x8`. Changing the preceding allocation pattern changed the initial
  folder flag bits and whether block metadata was allocated.
- `tools/test_block_info_lifetime.cpp` models the failure with initialized
  flags and synthetic metadata. It verifies a selection-owned metadata
  lifetime across initial selection, reselect, switch, clear, and reopen.
  The probe passed with AddressSanitizer and UndefinedBehaviorSanitizer.
  It runs independently of the game and its assets.

## 43. Indexed Model draw with synthetic geometry

- A local harness attached a Model node containing an original indexed triangle.
  The node submitted its mesh through FrameBuffer and the indexed OpenGL draw.
- OpenGL rejected the old color array declaration with GL_INVALID_ENUM.
  The bridge now supplies GL_BGRA as the component order and GL_UNSIGNED_BYTE
  as the component type.
- At frame 150 in an 800×600 Xvfb run, the synthetic triangle occupied 21,736
  magenta pixels. A run with the fixture disabled produced a black frame.
  The fixture supplied geometry directly to the local model submission code.
  Compiled model loading and material handling remain open.

## 44. File-backed checkerboard mesh probe

- The local harness reads a synthetic fixture containing four positions and
  UVs, a transform, 12 indices, and four RGBA texels. It checks the entire
  fixture before allocating a Model or GPU texture. The indexed draw uses
  the existing Model, FrameBuffer, and OpenGL path, with the harness
  binding the fixture texture at draw time.
- The 800×600 Xvfb capture contained 29,685 red and 29,679 cyan pixels.
  Samples from opposing quadrants matched, confirming the checkerboard.
  A second fixture translated the model by two world units, moving the
  visible bounds 148 pixels left with the same camera.
- Removing the final texel row caused the fixture loader to exit with
  status 3 and produce no frame. This verifies the synthetic file path.
  The compiled model reader and FrameBuffer material dispatcher remain open.

## 45. FrameBuffer texture command on OpenGL

- The Linux dispatcher uses the texture object and stage from
  CMD_SETCURRENTTEXTURE. Stage zero binds a native OpenGL texture. A null
  texture clears the binding. Each framebuffer starts with stage zero empty
  and restores the caller's texture state after its three command lists.
- The original checkerboard fixture now selects its texture by writing a
  FrameBuffer command. The OpenGL draw observer confirmed that the
  checkerboard drew with an active texture and the following white mesh
  drew with binding zero and texturing disabled. Repeating with an explicit
  null command produced a byte-identical 800×600 frame.
- The engine intro still uploaded and displayed video frames. This slice
  covers stage zero. Resolving materials from compiled model records and
  secondary texture stages remain open.

## 46. MockupBox material resolution in Render

- A Linux-only fixture-material side table is keyed by `MockupBox*`. It lives
  outside the class, so `ASSERT_CLASS_SIZE(MockupBox, 196)` and the authored
  field order are unchanged; it uses static storage (1,024 entries) and holds
  no game data. `Render` resolves a material before its mesh draw: a fixture
  override first, then the authored `m_TextureAsset->m_Texture_1`, and submits
  it through CMD_SETCURRENTTEXTURE stage zero (section 45).
- With `TOD_FIXTURE_CHECKER=1`, a synthetic 4×2 white/dark checkerboard is
  supplied as the override; without it, the original authored path is taken.
  This follows the existing `TOD_*` debug-hook pattern and is test scaffolding,
  not a claim about the shipped binary.
- End-to-end capture in the loaded `Overdose.scene` with the section 38 camera
  (`TOD_CAMERA_POS=0,0,-8`) wrote an 800×600 PPM with 30,276 non-black pixels,
  matching section 38's lit extent. The lit pixels are checkerboard greys
  (most common 0x92–0x96; 2,911 greys below 0x64) with zero pure-white pixels —
  the resolved material reached the textured GL draw instead of the previous
  flat-white fallback. A control capture without the override wrote the same
  30,276 non-black pixels, all pure white (two colors total), so the geometry
  extent is unchanged and only the resolved material differs.
- The base `Render` path was validated against the binary earlier (section 38,
  `@0x8CE930` fade/texture dispatch). No new REA evidence was produced for the
  Linux-only override. Compiled model materials, secondary texture stages and
  the light rig remain open.

## 47. Folder block-info allocation and loader snapshot bounds

- GDB on `tod_native --engine` with `TOD_LOAD_BLOCKS=1` reproduced SIGSEGV in
  `AssetManager::LoadResourceBlock` at `mov %edx,(%eax)` with `eax = 8`. The
  caller `Folder_::ReadAssetBlockFile` computed
  `&assinfo->m_ResourceDataBufferSize` from a null `m_AssetBlockInfo`; that
  field sits at offset 8 of `AssetInfo::ActualAssetInfo`, so the null object
  produced address 8.
- REA pseudocode for native `Folder_::SetBlockId` (`@0x87E6A0`, evidence
  `ev_98c3358742142c25e4fddfbafbc31a4a50d8d6e5951bfeaf30cab2453fc0d67e`,
  parent `ev_b5f197fd682d9dd123fde18bb87bb51c8697f2d06d645fcf5bcdafbc40988944`)
  allocates a 0x18-byte `AssetInfo` when `(newId & 0x1fffffff) != 0` and frees
  the previous object when the id becomes zero. The decompiled condition used
  `_29 || m_TaggedForUnload || _31`; those bits were never initialised and were
  false for authored folders, so `m_AssetBlockInfo` stayed null. The port now
  allocates on a nonzero block id, clears the pointer after `delete`, and
  initialises the flag bits in the constructor. Native `Folder_::LoadAssetBlock`
  (`@0x87E8D0`, `ev_b148a7170cf0b52e7c3b82faa40add5611f29b9ae13aea4adc636e67eafce6bf`)
  dereferences the pointer without a lazy allocation, confirming `SetBlockId`
  is the right fix site. Binary overview: `ev_c7f072100649b7d2505da1c8c037b6a3a5e9fad871adcabedc4615a27c97db0a`.
- The in-progress snapshot path in `LoadResourceBlock` is now bounded: the
  cursor is clamped to the snapshot before unsigned subtraction, the type tag
  is read only when four bytes remain, and `AlignToNextAssetRecord` rejects
  pointers past the end before computing scan distances. These are Linux-only
  guards; no game bytes were changed.
- Verified after the fix: the same command reaches `Game init complete!`,
  loads blocks 1 and 2, and writes an 800×600 capture without crashing.
  **Open issue:** the captured frame is entirely black, unlike section 46's
  30,276 lit pixels, both with and without `TOD_CAMERA_POS=0,0,-8`.
  `TOD_CAM_DEBUG` reports the expected camera/world matrix, and
  `TOD_RENDER_DEBUG=1` shows `[ogl] DrawIndexed count=36 prim=1 err=0x0` —
  geometry is submitted with no GL error. Inference (not observed): the
  sibling-derived `VectorType`/`QuaternionType` setters now apply authored
  transforms, so the box is outside both test cameras. Confirming the authored
  world position and a matching camera is the next check; this is separate
  from the loader snapshot fix.

## 48. Block-bit entity resolution and compiled model/texture materialization (roadmap Phases 1–2)

- Build-derived root cause of the earlier `std::bad_alloc`: the previous session's
  last `cmake --build` piped through `grep` reported no errors but never relinked
  `tod_native` (its mtime predated the edited `ModelAsset.cpp`/`Model.cpp`
  objects). The stale binary still contained the old
  `std::vector<ModelAsset::TextureSet>::push_back` inside
  `ModelAsset::ApplyAssetData`; a GDB `catch throw` backtrace showed the throw at
  that template expansion, called from `AssetManager::LoadResourceBlock`. A full
  rebuild (191 objects) relinked the binary and the same command reached
  `Game init complete!` with **no** `bad_alloc`. No binary claim is made here —
  this is source/build evidence.
- Phase 1.1 (observed, local 32-bit build): `TOD_POS_DEBUG=1` shows property id
  12 (`pos`) resolved through the signed local/global property mapping and
  applied to `IntroCommon`, `common_animslot`, `EditorCamera`, `common_trigger`,
  `cache` and `Light` nodes (`SETTER pos ... mapping=hit mapped=3`,
  `DISPATCH pos script='Node' ... setter=<non-null> rettype='vector'`).
  `AssetManager::FindEntityById` decodes the composite id with
  `((id >> 20) & 7) - 1` and the low 19 bits, so ids carrying
  `(block+1)<<20` now resolve to the owning block's entity vector instead of
  being skipped. `TOD_CAM_DEBUG` reports the authored `editorcamera` at
  `(431.86, -45.27, 48.80)`, i.e. a non-zero transform supplied by the fragment.
- Phase 2.2 (observed, local build): with `TOD_LOAD_BLOCKS=1`, the main-scene
  records instantiate 320 `ModelAsset`s and build 789 `SkinnedMeshBuffer`s, 790
  `IndexBuffer`s and 1,579 `MeshBuffer`s from the compiled records. The
  `ParsedGeometry`/`ParsedTextures` side tables keep decoded geometry and texture
  references off-record so the block bytes stay intact.
- Phase 2.1 (source- and binary-derived): compiled texture payloads are raw
  surfaces (no DDS header — `restools/AssetBlockReader::CompiledTextureAsset::
  DumpData` synthesizes the header itself). `TextureAsset::ApplyAssetData`
  decodes DXT1/3/5 and RGB formats from `assetdata->AssetDataPtr` to RGBA8 and
  uploads the base level with `Texture_OGL::Create`. The record's `+0x28` field
  is a self-relative pointer to the embedded `Texture` (`GfxTexture`) object;
  direct disassembly of the reference EXE at `0x8539a9` shows native
  `ApplyAssetData` resolving that field through `OffsetToPtr` (`@0x41f3b0`).
  Our port now assigns the resolved object to `m_Texture_1`, which
  `Model::Render` reads when submitting `CMD_SETCURRENTTEXTURE` — previously it
  passed the unresolved raw offset. No REA evidence ID was produced for this
  entry; the binary statements come from `objdump`, not REA.
- Phase 2.3 (source-derived, **runtime-blocked**): `Model::Render` walks
  `ParsedGeometry`, submits a world matrix per pivot and, for each parsed mesh, a
  stage-zero texture command plus `CMD_RENDERMESHBUFFER`. Env-gated
  `TOD_MODEL_DEBUG` hooks log the reason for an early return, `SetModelRes`
  paths/results and pivot/mesh/texture counts. Runtime observation: 320 `Model`
  nodes are created and `SetModelRes` is called with authored paths (e.g.
  `/Models/Map10_DeadMansGorge/.../Empty_Freight_Wagon.model`), but every
  `AssetLoader` result is null and `Model::Render` reports `MODEL no-resource`.
  Root cause: `AssetManager::GetResourcePath` is still a stub that returns the
  authored path unchanged, while the instantiated assets carry a `/data`
  prefix (`/data/Models/Map10_DeadMansGorge/.../Empty_Freight_Wagon.model`);
  `AssetLoader::LoadAssetByName` uses exact-name `FindLoadedAsset`, so no model
  resource is linked. An experimental one-line `/data` prepend did link the
  resources but exposed a SIGSEGV in `Character::SetPhysBreastLDamping` during
  fragment property application (gdb backtrace through
  `Node::CallPropertySetter` → `NumberType::CallSetterFunction`), so it was
  reverted; that setter bug is game-logic scope (M6), not Phase 2.
- Consequence: only `MockupBox` geometry (§47's `DrawIndexed count=36 prim=1
  err=0x0`) and its authored/fixture material reach the renderer. An 800×600
  capture at Present frames 3/6 is entirely black both with
  `TOD_CAMERA_POS=0,0,-8` and with the authored camera at
  `(431.86, -45.27, 48.80)`; the submitted box is logged at
  `(405.1, 3.0, -1031.2)`. The black frame is consistent with camera framing
  or a near/far-plane mismatch, **not** proven absence of rendering. The
  fixed-function light rig (flat shading) remains unported.
- Phase 2.4 (observed, local 32-bit build): authored scene geometry now renders
  textured with `TOD_NO_MOVIE=1`. An 800×600 Present capture is 62.79 % non-black
  terrain and `TOD_MODEL_DEBUG` shows real geometry with resolved textures
  (e.g. `/characters/angel/angel_train_pose.model pivots=1 textures=1
  tex=<non-null> gpu=<non-null>`). The chain of fixes, each verified by rebuild
  and capture:
  - `Asset::SetResourcePath` allocated `strlen+1` but copied only `strlen` bytes
    with `strncpy`, leaving the terminator uninitialised. Direct disassembly of
    the reference EXE at `0x851DF0` copies `strlen+1` bytes (including the NUL).
    The corruption produced paths like `/data/textures/characters/angel.bmp[`,
    which missed `FindLoadedAsset` and created phantom assets. Our port now uses
    `memcpy(..., respathlen + 1)`.
  - `Scene::Render` computes the active camera matrix but the Linux bridge never
    applied it: `GfxInternal::SetGameCameraMatrix` is a no-op and `RenderMeshBuffer`
    is a stub. `Scene::Render` now calls `SetBufferViewMatrixByIndex(cameraMatrix, 2)`
    and `SetBufferProjectionMatrixParams(...)` for the 3D layer that `Model` and
    `MockupBox` submit to (layer 2).
  - `Model::m_SoloPivot` was `uint16_t`, so `m_SoloPivot >= 0` was always true and
    every pivot was skipped. Native `@0x884C99` stores `-1` over
    `m_ActiveTextureSet`/`m_SoloPivot` and `GetSoloPivot`/`SetSoloPivot` return
    `short`; the field is now `int16_t` and the constructor stores `-1`.
  - `ParsedPivot::m_LocalMatrix` was a 16-byte-aligned `DirectX::XMMATRIX` inside
    `std::vector<ParsedPivot>`. 32-bit `malloc` only guarantees 8-byte alignment,
    so `XMMatrixMultiply` faulted on `movaps`. The matrix is now stored as
    `XMFLOAT4X4` and loaded with `XMLoadFloat4x4`.
  - A model can be parsed before the texture block it references is instantiated;
    `AssetLoader` then returns an empty `TextureAsset` that never receives pixel
    data, and `FindLoadedAsset` returns that same placeholder (first path match).
    `Model::Render` re-resolves the stored path against
    `AssetManager::m_ResourcesInstancesList` for an instance whose `m_Texture_1`
    is populated (memoised). `Character::Character()` also zero-initialises the
    physics pointers (native `@0x914320`) so the property setters no longer
    dereference garbage.
- The intro cutscene path is unchanged: a capture with the movie enabled remains
  100 % non-black. Effects, lighting and shaders are still unported.
- Phase 1.2 (not verified): no `MainMenu`/`Menu` fragment was observed in this
  scene — `TOD_SCENE` selects the Runaway Train main scene, whose menu nodes are
  absent. The node hierarchy here has attached children and a selected editor
  camera; menu-specific hierarchy verification belongs with the Phase 4
  cutscene→menu transition.'

## 49. 2D fullscreen loading screen (roadmap Phase 3.1)

- REA observation (unpacked reference EXE, sha256
  `d0335df0…f58431fb6f4c3ffab1`): `LoadScreenInfo::Show` at `0x87C430` calls
  `LoadTexture`, constructs `FrameBuffer(50, 4, 2)`, loops three times over
  `Reset` → `SubmitRenderFullscreenTextureCommand` (native `@0x4320E0`) →
  `_436040(23, 0)`, optionally builds a `CameraMatrix` from the active camera
  and calls `Node::_88C310`, then calls `GfxInternal::Render(nullptr, true,
  23, 28)` and finally destroys the framebuffer and texture. Evidence IDs:
  `ev_9da80b76844ff1c4c85560212c2afa89385c8151a073ae869274220968594eef`
  (`search_procedures`), `ev_4b9cd66457a177133dd9c0d3fe6e113c03e9af6cccf3ebc2347d9179088e5cda`
  (`analyze_function`), `ev_b5b7d8c98adee146faeb513612926076a4f77749bbef81793a6b019399575a8e`
  (`procedure_pseudo_code`), `ev_733ef63a8920165a1d32fe4f5f44115b40d5849fc820584c393611ff6c58b418`
  (`procedure_callees`). `ev_c7f072100649b7d2505da1c8c037b6a3a5e9fad871adcabedc4615a27c97db0a`
  records `binary_overview` for the target. Treat pseudocode as untrusted
  decompiler output, not original source.
- Derived from native disassembly (objdump, **not** REA): `RenderFullscreenTexture`
  `@0x45D940` derives a 4:3 rectangle from the display resolution and calls
  `RenderTexturedQuad2D_1`; `RenderTexturedQuad2D_2` `@0x45C610` supplies UVs
  from `m_Resolution / m_SurfaceSize`. The Linux bridge now executes
  `CMD_RENDERFULLSCREENTEXTURE` with that geometry/UV formula.
- Observed, local 32-bit build: the Linux implementation of
  `FrameBuffer::SubmitRenderFullscreenTextureCommand` and the corresponding
  render command were added; `LoadScreenInfo::Show` now runs its native sequence
  on Linux. `TOD_LOADSCREEN=<path>` in `KapowEngineClass::UpdateGame` is a
  diagnostic trigger that calls `Enable` (the script compiler is still unported).
  An 800×600 capture at Present frame 6 with
  `TOD_LOADSCREEN=/data/textures/characters/angel.bmp`, `TOD_LOAD_BLOCKS=1`,
  `TOD_NO_MOVIE=1` is **99.91 % non-black** and shows the authored texture drawn
  as a fullscreen quad. This proves the 2D screen-space submission path, not a
  real menu background: `default_loadscreen.bmp` is absent from `blocks.naz`,
  and `Sprite::Render` has no implementation in the decompiled sources or in
  the sibling `linux-port` tree, so menu sprites remain Phase 3 work.
- Build-derived fixes while enabling the path: `String::Empty()` is inverted in
  the decompiled source, so `LoadTexture` now checks `m_Length`/`m_Str` directly
  for the default path; `g_GfxInternal->m_CheckerboardTextures[0]` is guarded
  because the Linux renderer never populates that Dx9 array (gdb fault at
  `LoadScreenInfo::LoadTexture` +332); a placeholder texture is re-resolved by
  path against `m_ResourcesInstancesList`.
- Known limitation: on-demand loading of a `.texture_pc` loadscreen entry
  (`boomboom.texture_pc`) faults in `AssetInstance::SetResourcePathAndGetResourcesDir`
  (gdb frame 0) — no binary claim made. No REA evidence was produced for the
  Linux-only changes above.

## 50. Baked font atlas and text framebuffer commands (roadmap Phase 3.2)

- REA observation (same unpacked EXE as §49): `Font::CreateBakedFont` at
  `0x41E6D0` reads `GlyphInfo` (`m_TotalGlyphs` 138, `field_4` 18, glyph array),
  computes an atlas size from `SQRT(glyphCount)` and a power-of-two stride,
  builds a 16-entry RGBA palette and writes one tile per glyph before calling
  `FillGlyphMapInfo`. `Font::DrawText` at `0x41CE30` computes glyph positions
  from `ScaleX`/`HorizontalSpacing`, submits a begin-text command, one
  render-text command per glyph and an end-text command. Evidence IDs:
  `ev_03e635573a7bdab2125b48029d48a1e847e9d1b6d8069c831b73d21af656ddf4`
  and `ev_bd061b7d92470a0d3d39c150ccae3131f0280116e532a0d7d6ca6215d480fc67`
  (`search_procedures`), `ev_d68d9ef41e646cc6bc1de61b682a3c7c2176ddbad526e3bf66612025610efcb1`
  and `ev_87b383d46404973e582c6f1f3f7d1810b9ee7e20b97ea4ba8672115b0c0d51c5`
  (`procedure_pseudo_code`). Pseudocode is untrusted decompiler output.
- Derived: `blocks.naz` contains no font texture asset, so the native atlas is
  synthesised from `GlyphInfo`/palette data. The Linux port bakes a legible
  8×8 printable-ASCII atlas in `Font::CreateBakedFont` and uploads it through
  `Texture_OGL`; this is a deliberate stand-in for the palette atlas, not a
  byte-faithful reconstruction. `FillGlyphMapInfo` is now called so `GetGlyph`
  no longer dereferences a null map.
- Ported from the sibling `linux-port` tree (commit `2e00f16`, derived from
  native `@0x41E200`/`@0x41D310`): `GetTextDimensions` and `GetTextDimensions_A`
  now split at most ten lines and compute X from the widest line, Y from the
  line height.
- Observed, local 32-bit build: implemented the Linux
  `SubmitBeginTextCommand`/`SubmitRenderTextCommand`/`SubmitRenderText2Command`/
  `SubmitEndTextCommand` and made `ExecuteRenderList` consume them, drawing
  textured quads with the current font texture and colour. `Font::DrawText`
  submits one quad per glyph. `TOD_TEXT=<string>` in `KapowEngineClass::UpdateGame`
  is a diagnostic hook (the script compiler is still unported). An 800×600
  capture with `TOD_TEXT="TOD MENU 2026"`, `TOD_SCENE=...Overdose.scene`,
  `TOD_LOAD_BLOCKS=1`, `TOD_NO_MOVIE=1`, frame 6 shows the legible string in the
  top-left over the scene (62.95 % non-black; the 0.16-point increase over the
  plain scene is the text). No REA evidence was produced for the Linux-only
  changes above.
- Limitation: the glyph atlas is ASCII-only; the authored 16-bit game charset
  and palette colours are not mapped. `Sprite` and `TextBox` still have no
  `Render` override, so menu labels are not yet driven by the authored scene.

## 51. Fixed-function light rig (M3 slice)

- REA observation (unpacked reference EXE as in §49): `GfxInternal_Dx9::ToggleLight`
  at `0x45DBA0` special-cases `Light_Properties::m_Flags.LightType == 3` (point):
  enabling/disabling adds or subtracts the packed light colour from the scene's
  ambient term. Other light types find a slot in the device light array and
  call `IDirect3DDevice9::SetLight` through vtable slot `0xcc`, building colour
  from the packed D3DCOLOR and attenuation from range/brightness. Evidence IDs:
  `ev_ce5f432e76cb8bc5a6b9e3103862c980b246e3317725f3ba52068365740f3eb4`
  (`analyze_function`) and
  `ev_a7858b5e1aa463a9f3f8b46ff45cc03c70f281e28e0f6d74936c0fc032c02fb1`
  (`procedure_pseudo_code`). Pseudocode is untrusted decompiler output; the
  switch table at the light-type dispatch was not recovered.
- Derived from `TOD1/Light.cpp`: `Light_Properties::LightType` values are
  0 = ambient, 2 = directional, 3 = point (`SetLightType` maps `eLightType`
  AMBIENT/DIRECTIONAL/POINT this way); the constructor defaults to 1.
- Observed, local 32-bit build: implemented
  `FrameBuffer::SubmitEnableLightCommand`, consumed `CMD_ENABLELIGHT` in the
  Linux render-list executor, and added `GfxInternal_OGL::ToggleLight`: ambient
  and point lights fold into an ambient term, directional lights take GL light
  slots 1–7 with position `(-direction, 0)`, and `EnableLighting(true)` enables
  `GL_COLOR_MATERIAL` so vertex colours participate. An 800×600 capture with
  `TOD_LIGHT=1`, `TOD_SCENE=...Overdose.scene`, `TOD_LOAD_BLOCKS=1`,
  `TOD_NO_MOVIE=1`, frame 6 shows a red directional tint on the authored
  terrain: average RGB changes from `[87.4, 75.2, 60.5]` (baseline) to
  `[45.9, 12.6, 10.1]` (lit). `TOD_LIGHT` is a diagnostic hook in
  `Model::Render`; no REA evidence was produced for the Linux-only changes.
- Finding (source-derived, runtime-observed): `Scene::m_FrameBuffers[i]` are
  registered with `SetBufferRenderBufferPointerByIndex` (`FrameBufferPtr`) but
  `GfxInternal::ExecuteRenderBuffer` only walks each layer's `_f10` chain. Their
  state commands — including `SubmitEnableLightingCommand(0)` in `Scene::Render`
  — are therefore never executed; model framebuffers are. This is why the light
  the light hook lives in `Model::Render` rather than `Scene::Render`.
- Follow-up (resolved): REA of `GfxInternal::ExecuteRenderBuffer` at `0x421530`
  shows the layer's registered framebuffer command lists (offsets `+0x18`,
  `+0x2c`, `+0x40`) being executed around the `_f10` chain. Evidence IDs:
  `ev_9c08589153dddf1eff2d57d2c08fbb61533fe24767d30e6f15f8819d7347af10`
  (`analyze_function`),
  `ev_b9cacd5b5247362c3a2f8ec0e928a0bee262bdb7189c9b3c28d746e75a05a2b7`
  (`procedure_pseudo_code`). The Linux bridge now calls
  `layer.FrameBufferPtr->CmdCall()` before walking `_f10`. Regressions after the
  change: scene 62.79 % non-black, movie 100 %, loading screen 99.91 %,
  text 62.95 %, directional-light tint retained (avg RGB
  `[41.4, 11.3, 9.0]` with `TOD_LIGHT=1`).
- Limitation: `CMD_BEGINSHADOW`/`CMD_RENDERSHADOW`/`CMD_ENDSHADOW` and the
  environment-map/noise commands are still skipped; no shader pipeline exists.

## 52. Shadow effect commands (M3 slice)

- REA observation (unpacked reference EXE as in §49): `GfxInternal_Dx9::RenderShadow`
  at `0x453F20` builds three textured vertices whose colours are white with a
  float-derived alpha in the high byte, sets the shadow texture sampler and
  draws six vertices via `DrawPrimitive`. Evidence IDs:
  `ev_54dd009531f2393737d1870cd92b648cbb41aa11dd659d0fa1784584526fdb2e`
  (`analyze_function`) and
  `ev_ff87b0673a8905b404318747cfcaae6f0c7e69b4baf2a5fdf287be18c465a561`
  (`procedure_pseudo_code`). Decompiler output is untrusted; the exact stream
  source was not recovered.
- Observed, local 32-bit build: implemented the Linux
  `SubmitBeginShadowCommand`/`SubmitRenderShadowCommand`/`SubmitEndShadowCommand`
  and made `ExecuteRenderList` consume them, adding
  `GfxInternal_OGL::RenderTexturedTriangle` with per-vertex alpha and saved/restored
  depth, texture and blend state. `TOD_SHADOW=1` drives the commands from a
  dedicated layer-28 framebuffer cleared to black; an 800×600 capture at frame 6
  is 0.30 % non-black and shows the baked font atlas drawn as an alpha-modulated
  textured triangle. This proves the shadow command chain executes; it is not an
  authored shadow map.
- Build-derived diagnostic notes: interleaving the shadow commands into model
  framebuffers corrupted subsequent texture state (white untextured geometry),
  and a separate `Render()` pass without an explicit layer clear captured the
  swapped back buffer rather than the scene. Both were corrected by restoring
  GL state and clearing layer 28 in the diagnostic hook. No REA evidence was
  produced for the Linux-only changes.
- Limitation: environment-map coefficient/noise commands are still skipped and
  no shader pipeline exists; `Sprite`/`TextBox` still have no `Render` override.

## 53. Built-in property checksum: native input construction (partial)

- Artifact: `unpacked_no_dvd/TOD.exe`, 18,032,384 bytes, SHA-256
  `d0335df01150f56d4cc01d390ebc618da2d5a6bb138129f58431fb6f4c3ffab1`
  (the same full image used in this workspace; addresses around `0x873440`
  are readable locally). REA/Ghidra 12.2, 24,498 procedures.
- Address chain: `@0x873440` (`GetGlobalPropertyListChecksum`) is a one-instruction
  thunk to `@0x873445`; `@0x40F9E3` is another thunk into the same body.
  Evidence: `ev_e7a60cd63d5a148f88a22c2800963638cfa126f0f77bc49102d13fc80a0cc202`,
  `ev_572f813ac2619b7190f70cf032b59cb36812456d1851e0daefcff7bb6ba448ff`,
  `ev_95f434f6800d9a5c0ab14bb1f588dee4f8f1f50c5951d6079adf65dc418bd096`,
  `ev_421a2bba945ff7ab6c68ace4e21b718d049a2f7259cb4cba7b97e0ea8c410637`.
- Observed: the native loop iterates `DAT_00A3CF24` global properties, calls the
  virtual `GetNameAndType` (`@0x8731C0` -> `[0x12AF1C8]` -> `@0x1313F30` ->
  `@0xCB86D0`, a VM dispatcher), and for each entry appends **a 4-byte
  little-endian loop index** followed by exactly `strlen` bytes of the returned
  `name:type` string (no NUL). The scratch buffer starts as a 0x19000-byte stack
  array and grows in 64 KiB chunks; there is **no 10,000-character cap**.
  `FUN_004657C0` (`ev_aeb4acfbedc5092eecf8d907c2fa0cc43305720173dd9da964c0f9d932e11310`)
  CRCs `param_1..param_1+param_2` and then the four `HashSalt` bytes at
  `DAT_009B6F88`.
- The command checksum has the identical construction: `@0x871DD0` thunk ->
  `@0x871DD5`, same 4-byte index prefix. Evidence
  `ev_136335fba72258545939284dff968f6f265443d6b3c0247b62ea7a671ecd3da7`,
  `ev_b825170116791644f00e18106125abc8417eb9715bbc099c895cebe49ce701b1`.
- Derived: our source's `String checksum_str` + `Append` (which copies
  `strlen+1` bytes) and its `m_Length >= 10000` break are both fidelity bugs.
  Both checksum functions now build a byte buffer with the native LE index
  prefix and `strlen` bytes (no NUL) and pass it to `Utils::CalcCRC32`. The
  native loop has no cap, but our build retains the 10,000-byte break: the
  uncapped walk allocates ~5,000 temporary `String`s during `LoadScripts`,
  starves the scene allocator and renders the authored scene dark (verified
  before/after). This deviation is tracked in the follow-up below.
- Still unreconciled: the 711 canonical built-in entries in
  `kCanonicalBuiltinProperties` produce `0xFCF3D02A` under the capped native-
  format construction (the uncapped variant produced `0x077BFC27`), not the
  binary-observed `0xE99606BA` gate. Bounded searches
  over the enumerated variants found no match for: plain concatenation with/without the 10,000 cap
  (`0xB26FA6E3`, the earlier runtime value), separators, case/type spellings,
  decimal/BE indices, salt counts 0–8, a single-character edit (substitution,
  insertion or deletion), one deleted entry, one adjacent swap, or `.rdata`
  name ordering. The authoritative built-in registration set is virtualised
  (`@0xCB86D0`), so it was not recovered in this session. The CRC constant is
  left unchanged; the property table remains the open item.
- Build note: all 191 objects compile. Linking on this host needs local
  workarounds for a broken 32-bit `libatomic.so` linker script and 64-bit
  zlib/vorbis discovery; with those, all ten executables link and
  `tod_native --engine` reaches `Game init complete!` (35.5 s, `TOD_NO_MOVIE=1`).

### §53 follow-up (runtime fix)

- Removing the 10,000-character cap exposed two latent faults in
  `GlobalProperty::GetNameAndType` that the early break had hidden: a null
  `m_PropertyType` at property index 4265, and an unbounded `strcat` of
  `TypeName` into the 256-byte scratch buffer. Both caused a SIGSEGV during
  `LoadScripts` (`gdb`: `GetGlobalPropertyListChecksum` → `GetNameAndType`).
  The Linux source now rejects null name/type pointers and bounds the copy.
  Restoring the 10,000-byte cap then recovered the bright scene (62.79 %
  non-black, average RGB `[87.8, 74.1, 59.8]`); the uncapped build rendered
  the same geometry dark (average RGB `[3.5, 3.0, 2.4]`). The checksum value
  with the capped native-format input is `0xFCF3D02A`. No binary claim is made
  for these guards or the cap.

## 54. Environment-map and noise effect commands (M3 slice)

- REA observation (unpacked reference EXE as in §49): `GfxInternal_Dx9::DrawNoise`
  at `0x45C330` advances a UV scroll accumulator, selects an alpha/additive
  blend mode from its third argument and renders a fullscreen textured quad
  whose vertex alpha is the opacity argument. Evidence IDs:
  `ev_ad30b495f6275d0cb10e4aa4dec94d3e65da081250a2f7eed0adebdaf15de77a`
  (`analyze_function`) and
  `ev_71c2296a764e93c9c85eddce6d1103ac12046deb536ce57046968ccf5f97da01`
  (`procedure_pseudo_code`). No REA evidence was produced for the environment
  commands; those follow the decompiled `ToggleEnvironmentMap`/
  `SetEnvironmentMapCoef` source (`@0x44D5D0`/`@0x44D8C0`).
- Observed, local 32-bit build: implemented the Linux
  `SubmitEnableEnvironmentMapCommand`, `SubmitSetEnvironmentMapCoefCommand`
  and `SubmitDrawNoiseCommand` (the last restores the texture pointer that the
  decompiled submit omitted), and made `ExecuteRenderList` execute all three.
  `GfxInternal_OGL::DrawNoise` draws a scrolled fullscreen quad with alpha
  blending; the environment coefficient is stored outside the framebuffer's
  `glPushAttrib(GL_TEXTURE_BIT)` scope and applied at mesh-draw time.
- Verification (`TOD_SCENE=...Overdose.scene`, `TOD_LOAD_BLOCKS=1`,
  `TOD_NO_MOVIE=1`, frame 6, 800×600): baseline 62.79 % non-black, average RGB
  `[87.8, 74.1, 59.8]`; `TOD_ENVMAP=0.35` 62.79 % non-black, `[30.7, 25.9, 20.9]`
  (coefficient tint); `TOD_NOISE=1` 17.36 % non-black on a cleared layer-28
  framebuffer, `[18.8, 18.8, 18.8]` (noise overlay). Both commands executed
  without unsupported-command errors. This proves the command paths, not an
  authored cube-map or authored noise texture.
- Limitation: true D3D9 camera-space reflection texture stages and the native
  noise scroll rate are not reconstructed; shader effects remain open.

## 55. Automatic intro-to-main-scene transition

- Observed with the pending local `linux-adaptations.patch` applied on top of
  `b68c9c8`. The native engine reached end of stream at frame 3371, logged
  `cutscene finished; transitioning to Overdose.scene`, read the shared and UK
  `Overdose.main` blocks, and logged `Scene instantiate all completed` again.
  The engine was still running when the Xvfb display was captured. The run
  was stopped manually after capture.
- The 800×600 post-transition frame had 543 pixels with any nonzero color
  channel out of 480,000. The highest channel value was 10 out of 255.
  No menu controls were legible. The earlier skip-test capture showed a
  similarly dark screen.
- Source inspection found empty `IntroInputCtrl` and `HUD_menues` method
  registrations. The run also logged property and command checksum
  mismatches. This test did not isolate the cause of the blank menu.
- Run from the research repository with the original archives mounted locally:

  ```bash
  env -u TOD_SKIP_INTRO -u TOD_SCENE -u TOD_NO_TRANSITION -u TOD_NO_MOVIE \
    xvfb-run -a -s '-screen 0 800x600x24' \
    timeout -k 5 540 env LIBGL_ALWAYS_SOFTWARE=1 SDL_VIDEODRIVER=x11 \
    SDL_AUDIODRIVER=dummy ../build-linux/tod_native --engine --game-dir /tmp/tod-game
  ```

## 56. Isolating HUD text after the transition

- An original three-label `TextBox` fixture ran in an isolated Linux build
  against the same loaded scene, with no menu script calls. The labels had
  white glyphs but rendered at RGB `(10, 10, 10)`. A per-layer readback showed
  that layer 14 enabled lighting and that it was still on at the layer 23
  glyph draw. Later layers preserved the dim pixel value.
- The Linux framebuffer bridge now disables lighting around each glyph draw
  and restores the previous enable state. The same sample reached RGB
  `(255, 255, 255)`, all three labels were legible, and the trace confirmed
  lighting was still enabled after the draw. Both text commands use the same
  glyph draw helper. No reference-binary behavior is asserted.
- With the temporary fixture removed, a skip-to-main-scene run of the fixed
  build again instantiated the scene. The capture contained no usable menu.
  Separately, requesting shutdown after capture produced a heap double-free
  (`SIGABRT`, wrapper exit 134), also observed before the text fix. The
  working tree's pending scene-teardown patch was applied for these runs.

## 57. Interactive fixture for script dispatch

- The fixture used an original two-item menu in an isolated `tod_native`
  build with the pending teardown patch. X11 key events reached SDL. Down
  and Up changed the rendered selection through `Scene::Update` and
  `ScriptThread::Tick`. Space queued a confirmation through the same path.
  The log recorded two moves and one confirmation.
- Enter targeted a single method added with `Scriptbaked::AddMethod` on a
  separate node with an active script thread. GDB stopped on `SIGILL` at
  `Scriptbaked::_48A7E0 + 495`, on the `ud2` instruction before the callback
  ran. In the Linux source, the active-thread branch ends with an empty
  loop body and reaches the end of the `bool` function without returning.
- The fixture set the method group length to one explicitly. Source review
  found that `CalculateSize` accesses `m_MethodsList[i + 1]` even when `i`
  points to the final method. This run isolates dispatch from that
  registration defect. It exercises the local build with original fixture
  callbacks and makes no claim about the reference executable or the
  authored menu's scripts.
- The fixture bundle contains a two-file patch for an isolated `TOD_tools`
  checkout and an Xvfb runner. Apply the patch with `patch -p1`, build
  `tod_native` with CMake/Ninja, and run:

  ```bash
  xvfb-run -a -s '-screen 0 800x600x24' bash run-fixture.sh \
    /path/to/tod_native /tmp/tod-game
  ```

  Exit 2 means the keyboard and scheduler checks passed and the registered
  callback failed to complete. The GDB output and screenshots are saved locally.

### Bounded method grouping

- Static REA inspection of `CalculateSize` at `0x48AA60` shows a bounds
  check before reading the next method ID and a 16-bit group length written
  to the first entry. Evidence `ev_4abcca698a66d57733d09b85c409a04aa4dd13b25e0147b5ed052e37b773ae13`
  (pseudocode), `ev_ab13f75f6b143a07b06f8f38ee42a6f2e3c831cc315268563b64efbe3505d3c4`
  (function), and `ev_6838eea3df451da8b45b0b9b3ca8c818864db527d576eb439db73dd7939fe`
  (references). The Linux patch applies this layout to contiguous equal IDs.
  Lookup expects ascending group IDs. Lengths must fit the existing `short`.
- The fixture now calls `CalculateSize` through normal registration. Before
  the fix, its single-method check failed. After the fix, empty and
  single-method lists passed, both singleton and repeated final groups passed,
  and lookup past the final group returned `false`. Enter advanced through
  the first group to the final group, then reproduced the previously observed
  `SIGILL` in active-thread dispatch.

### Active-thread dispatch

- Static REA inspection of `0x48A7E0` found that the dispatcher checks each
  stack frame in order for a method with the same state function. It passes
  the original arguments and the matching frame's parameter and local
  offsets to the handler. It stops propagation when the handler schedules a
  transition. The Linux active-thread path now follows that dispatch and
  restores the caller's context. Evidence
  `ev_d824837b982d32cce3f19b8e27d2821220695716ff2498b6d193735718e3ab57`
  and `ev_4f2988b2bc2d847d6d098e07db1079c5ab7cf306c1c4dec57aa17f9eb2c2282a`.
- `RunRestAndReset` preserves the thread's allocation record before
  detaching it from the node, following the ordering observed at
  `0x48EDA0`. `0x48CC50` checks whether the thread is already executing;
  dispatch skips finishing it while it is on that stack. Evidence
  `ev_d33bce704de50381ebb0d9a02a449ec82f4bdd5a8f0bbd892f912af93f221ee9`
  and `ev_d1f2b6cbd34182b415bced53ea1b62207f7fcb8ee453de3b99c04af6b28aa9ec`.
- In the local Xvfb fixture, two separate Enter presses ran the registered
  callback once each. An unset ID, an invalid encoded index, a gap between
  IDs, and an ID past the final group returned `false`. An encoded command
  detached a completed thread and retained its record in the cache. That
  check used a controlled allocation record because a separate attempt to
  allocate through the defragmenting arena faulted in
  `BestFitAllocator::AllocateAligned`. Starting a thread on demand and
  deferred state transitions remain unverified.

- A full intro run with the pending teardown edits reached frame 3371 and
  instantiated `Overdose.scene` automatically. The 800×600 capture after
  loading was black. Pressing Escape afterward aborted in `Node::Destroy`
  while freeing an `AuxQuadTree` during fragment cleanup. A separate
  skip-to-scene shutdown logged the same tree being destroyed first by a
  node other than its recorded owner, then by its owner. `Node::SetPos`
  can borrow a parent tree, and `Node::Destroy` currently deletes the tree
  unconditionally. The dispatch change leaves that ownership path intact.

## 58. Quadtree ownership, clean shutdown and the post-transition frame

- Task 1, quadtree ownership. The native `Node::Destroy` at `0x88F770`
  (`FUN_0088f770`) unconditionally frees the node's `m_QuadTree` pointer at
  `+0x30` and calls the `AuxQuadTree` destructor. `Node::SetPos` can borrow a
  parent tree, so the Linux port now deletes `m_QuadTree` only when
  `m_QuadTree->m_Owner == this`, then always clears the member. Borrowed
  parent trees are left for their owner. This is a deliberate Linux-port
  deviation from the observed binary; evidence
  `ev_9e7defed20a38c39e5e25d08a5096070ac4993809e4220b6af4b224053381c48`.
  The crash in section 57's final bullet no longer reproduces.
- Task 2, clean shutdown. Two local runs use the same build: (a) the
  intro-skip path (`TOD_SKIP_INTRO=1`, settle after `Scene instantiate all
  completed`, then Escape), (b) full intro playback to end of stream, then
  Escape after `Overdose.scene` loads. Both runs exit with status 0 through
  the normal allocator teardown with no double-free or `SIGABRT`; markers in
  the full run include `cutscene finished; transitioning to Overdose.scene`,
  the `Overdose.main` block reads and the main `Scene instantiate all
  completed`. Logs are local (`/tmp/tod-shutdown-fixed8/engine.log` and
  `/tmp/tod-shutdown-full2/engine.log`) and are not committed.
- Task 3, why the post-transition frame is black. The engine-side screenshot
  helper used to call `SwapBuffers()` before `glReadPixels`, which reads an
  undefined back buffer. It now captures before the swap; the fix is in both
  `TOD1/GfxInternal_OGL.cpp` (engine) and `gfx/GfxInternal_OGL.cpp` (smoke
  targets).
- Runtime counters over a full run show no script activity in the loaded
  scene: `scriptthread_ctor=0`, `setscriptdata=0`, `assign_48A1B0=0` and
  `scriptthread_tick=0`, while `entity_setscript=547` records registrations
  only. The authored `HUD_menues`/menu scripts therefore have no thread to
  populate or drive the menu.
- The renderer is not idle. After `Overdose.scene` loads, a trace counts
  1,710 executed textured 2D quads over 118 frames (about 14.5 per frame),
  all small HUD elements — not the missing 3D scene. The submitted UI is:
  a constant `TEXT IN MENU :` label at `(585,1)` with RGB `(0,0,0)` and
  alpha 0; a `0.0 kph` label at `(293,535)` with RGB `(255,255,255)` and
  alpha 0; the `subtitle_record.bmp` icon at `(769..801, 0..31)`; and a
  full-screen `Black.bmp` sprite. A screen capture taken while the scene was
  up had its only bright pixels at `(293,535)-(345,541)`, exactly the
  `0.0 kph` glyphs, plus a red strip at `x770..799, y0..30` matching the
  subtitle icon. The language-selection screen (flags and cyan labels) does
  submit correctly for the early frames of the scene.
- Conclusion: the black frame is the authored HUD drawn over an unrendered
  black 3D background, not failed sprite submission. The visible text is
  placeholder content (`TEXT IN MENU :`, `0.0 kph`) because the menu scripts
  never run; the real menu remains blocked on the M6 script
  compiler/`ScriptThread` startup path, consistent with sections 55–57.
  The pre-swap capture helper now gives trustworthy frames for that work.

## 59. On-demand ScriptThread creation and the compiled-script boundary (M6)

- `Scriptbaked::_48A7E0` in the unpacked EXE (`FUN_0048a7e0`, evidence
  `ev_ce8fe6ac855a1956a19d34f14fb25558f6c3c97e2498dbccbde8e1159a39c690`)
  rejects script id `-1`, converts a negative id to `-2 - id`, resolves a
  positive id by walking the method groups, and — crucially — when
  `node->m_ScriptData` or its thread is null, calls `FUN_0048a1b0` and returns
  its result. The Linux implementation previously returned `false` in that
  case, so a script method could never create a thread on demand. It now
  mirrors the binary and only dispatches into an existing call stack when a
  live thread is present.
- `FUN_0048a1b0` (evidence
  `ev_0eca2e1c6741373ed21f0ad60bbaa00376f36a4d812ba151a990876cd9b5cd8d`)
  scans the method group for the entry whose `m_ThreadHandler` equals
  `Scriptbaked+0x60`, stores script data on the node, creates a `ScriptThread`,
  pushes that handler and runs the body. `Scriptbaked::AddMethod`
  (`FUN_0048a690`, evidence
  `ev_66f18d7dbef76f72f470f570965e2630004bdf126837499bee779586d6cccbe8`)
  writes `(id, entryHandler, bodyHandler)` into the 0x0c-byte method record,
  confirming that `m_ThreadHandler` is the entry handler and `m_MethodPtr` the
  body.
- `Scriptbaked+0x60` is not an unset field: every compiled script class
  constructor assigns its entry/state handler there right after calling the
  base constructor. For example `FUN_004933d0` builds `AA_chain_gun` and
  writes `FUN_0048f3e0` to `+0x60` (evidence
  `ev_79ef321ddc271fb87eaeb1ff4f9da3237cac792a68e8e2301d18b814976bd0f8`);
  the same pointer is also the entry handler passed to `AddMethod`. There are
  400 direct callers of the base constructor (`ev_9e78ce6ce8a1767809883608582ebd1b7355680fda203526e3e60971d98b1c14`).
- The port now stores the synthetic thread and its `EntityScriptData` record
  on the native heap instead of inside the defragmenting allocator. The
  Windows build places both in a defragmentation block; the port's
  `BestFitAllocator` backend is not reconstructed (allocating a non-default
  size class dereferences an empty block list), so ownership is explicit in
  `Entity::~Entity` and `ScriptThread::ResetCallStack`. The object graph,
  dispatch and caching behaviour are unchanged.
- `Node::Node` now initialises `m_GlobalIdInBlockigList` to `-1`. It was left
  uninitialised; a node not registered in `NodesWithUpdateOrBlockingScripts`
  could take the `>= 0` branch in `Node::SetScriptData` and index the vector
  out of bounds. Scene-loaded nodes happened to work, a fixture-created node
  did not.
- A runtime fixture gated by `TOD_SCRIPT_FIXTURE=1`
  (`KapowEngineClass::OpenScene`) constructs a synthetic `Scriptbaked` with a
  real entry/body pair, creates a bare `Node`, assigns the generated
  `TOD_M6Fixture(Node)` entity type and calls `Node::TriggerGlobalScript`.
  Observed log: `scriptData=… thread=… entry=1 body=1` followed by
  `ticks=2`; the skip-intro run then shut down with status 0. The fixture is
  diagnostic only and does nothing unless the environment variable is set.
- Remaining blocker, unchanged in kind: all 402 `TOD1/scripts/*.h` stubs
  instantiate an empty `Scriptbaked` and `LoadScripts()` is still
  `TODO_IMPLEMENTATION`. The shipped `blocks.naz` contains no `.script`
  sources (only `data_pc/scripts/stable/database.bin`), and the compiled
  method bodies exist only as native functions in the shipped EXE. Creating a
  thread on demand now works, but authentic menu/HUD scripts still cannot be
  run until those 402 script classes and their method bodies are
  reconstructed.

## 60. First compiled script class reconstructed: HUD_fade (M6, partial)

- Observed in `FUN_006a65e0` (evidence
  `ev_0610fbc6aab2df1bfb777321fe5b18c52507febedb4b85d51f8b38fffba6c684`):
  the constructor calls the base with `("HUD_fade", "Node", 0, 1)`, assigns
  `FUN_006a5e90` to `Scriptbaked+0x60`, registers five members
  (`0x107c Fade_BG`, `0x107d FadeColor`, `0x107e FadeIn`, `0x936 FadeStayTime`,
  `0x107f FadeOut`) and eight methods
  (`0x11e, 0x11f, 0x13a, 0x1b5, 0x29a, 0x29b, 0x461, 0x4b0`). The member-id
  mapping is derived from `database.bin` (`id - 711`) and agrees with the
  sibling `linux-port` tree, which already carried the same five members.
  The ctor flags differ from the old stub `(false, false)` — observed here as
  `(0, 1)`, so the stub was wrong (the same pattern holds for `HUD_root`,
  `HUD_menues`, `IntroInputCtrl`; `IntroCommon` uses `(1, 0)`).
- `Scriptbaked::AddMethod` is `FUN_0048a690` (evidence
  `ev_878470f34961f53370eda055783ee9adf2712cb3f8beac26a58118d606b83339`):
  it writes the 0x0c-byte record `(id, entryHandler, bodyHandler)` and bumps
  the count. `CalculateSize` now groups equal ids and stores the group length
  on the first record, which `_48A7E0`/`_48A1B0` use to walk the group.
- Observed thread handlers (evidence
  `ev_b4aa7116c232ae223913e6a5d7ba7216df89fb1f9dca8a86d99792bf3e2783d54`,
  `ev_feea2d111da2a25f37366af69362f1bc81a429cd80547fa755259773f4f2a202`,
  `ev_b012861bf39e57f08787e193f747b10603fe93aae40aba93d483024245201ed1`)
  are short state checks, but they read `ScriptThread+0x34/+0x3c/+0x40`; the
  Linux `ScriptThread` layout is still approximate (native-heap ownership,
  unimplemented defragmenting allocator), so they are **stubs** in the port.
  The entry body `FUN_006a5f10` (evidence
  `ev_fb33a4be3e335993a205c3ef0a41521e016daac9f3e371de12a168433020a9ae`)
  and update body `FUN_006a5fb0` (evidence
  `ev_9ad70651e79313437d64f3c4f5613e94f5c22daccc689d91ccd4814465398a6a`)
  are likewise not ported. The reconstructed class therefore has the correct
  shape and ids but no fade behaviour yet.
- Open blocker: the numeric method ids are the compiled command ids, and the
  shipped engine's built-in command table is not yet reconstructed. The port
  registers 294 built-ins (291 unique names) before appending the 1410
  `database.bin` commands, so id `0x13a` would name
  `sample_almost_finished` in the port instead of the launch/update method it
  denotes in the scene data. Candidate offsets imply shipped built-in counts
  from 47 (`command_update`) to 257 (`deactive`), but none is confirmed.
  Numeric ids are kept verbatim from the EXE; name-based `AddMethod` would be
  wrong until the table is aligned. No command table claim is made here.
- Verification (skip-intro engine run, `TOD_SCRIPT_FADE=1 TOD_SCRIPT_FIXTURE=1
  TOD_SCRIPT_TRACE=1`, Xvfb + focused Escape shutdown): exit status **0**.
  The trace logged `thread main`, `method 0x13a` and
  `scriptData=… thread=…` for `HUD_fade`, then the original synthetic fixture
  still logged `entry=1 body=1` and `ticks=2`; `Game init complete!` was
  reached. This shows the reconstructed class is registered and creates a
  tickable thread; it does **not** show any fade behaviour (bodies are stubs).

## 61. Script ids are data-driven; HUD_root reconstructed

- Static analysis of the shipped EXE. An earlier GDB experiment wedged the REA
  session, so the first pass used local `objdump`; after raising
  `ghidra.startup_timeout_ms` to 900000 and reopening the target, REA confirmed
  the same addresses and supplied the evidence IDs below.
  - `0x902c70` loads `ebp = movsx WORD PTR [ecx+edx*2]` from a 16-bit array
    and passes it as `scriptId` to `FUN_0048a7e0`. Nearby callers at
    `0x902d73` and `0x902eb1` likewise pass an integer from a register/field.
    Those ids come from loaded script/node data, **not** from
    `GetCommandByName` at the call site. The five incoming xrefs to
    `FUN_0048a7e0` are
    `ev_c88ae89b0147b5801ec632c94d053344a1e04d61baff668b27f9fb332db88430`.
  - `0x874d14` calls `GetCommandByName("prepare_block_unload(entity)")` and
    passes the returned id to `FUN_00892f10` (`TriggerScriptForAllChildren`);
    the caller is confirmed by
    `ev_0505d4f2111b24f93d4a0675c299499a7868f482944a026c74ee69071fb134bd`.
    `0x89717d` calls `GetCommandByName("rewind_or_retry_finished(integer)")`
    and caches that id at `ds:0xa1209c`, later passed to the same helper. The
    four incoming xrefs to `FUN_00892f10` are
    `ev_7c27588b304f6bd52554f63553e6a8567a4fb73b27037016ffd0dd35ff451b3c`.
    The engine therefore uses runtime command ids for global triggers, but
    script-class method tables are indexed by ids embedded in scene data.
  - Inference (medium confidence): the numeric method ids are the compiler's
    ids and are correct verbatim for matching scene data. The command-table
    offset matters only when translating a name-based global trigger into a
    script-method id, which reframes the §60 blocker.
- `HUD_root` constructor at `0x6fb4d0` (REA
  `ev_e31ff23bf9fc1d34c3a4dc40290f39761c7d57ae7fa8d530cb8ede16e25dd0cf`):
  base ctor flags `(0,1)`,
  `field_60 = 0x6fae20`, 19 members (the list already present in the sibling
  `linux-port` tree) and ten methods
  (`0x13a, 0x161, 0x1e7, 0x280, 0x280, 0x284, 0x440, 0x480, 0x483, 0x483`)
  with distinct thread handlers (`0x6fae20`, `0x6fa1e0`, `0x6fa290`) on the
  duplicate ids. That is why `_48A1B0` selects the entry whose handler matches
  `field_60`. The port now carries the exact table with stub bodies;
  `CalculateSize` groups duplicate ids and stores the group length.
- Observed in `FUN_00489d40` (`ev_c92689d74e90632a9bf8250ae161139532ba291ebfea6faa52e28b6d90eeed94`):
  the shipped function takes the map's value (`uVar2 = *puVar6`) and indexes
  `m_PropertiesList` with it, confirming that the port must pass the mapped
  local index. Derived fix required by the new members:
  `Scriptbaked::AddPropertyByReference`
  looked up the global property id in `m_PropertiesValues` but passed that id,
  not the mapped local index, to `AddProperty`, and dereferenced `find()`'s
  result without checking `end()`. With HUD_root's 19 members a fragment
  property triggered an out-of-bounds `m_PropertiesList[id]` access and a
  SIGSEGV during `Scene::Load`. Passing `propval->second` and checking `end()`
  removes the crash; the skip-intro root-fixture run now exits **0** with
  `script-root scriptData=… thread=…` and the original fixture still reporting
  `entry=1 body=1`, `ticks=2`. The sibling `linux-port` tree has the same
  unfixed code, so this is a targeted fix in our tree only.

## 62. ScriptThread layout corrected; HUD_fade handlers ported

- Observed `ScriptThread` layout in the shipped EXE:
  - constructor `FUN_0048ec70`
    (`ev_74af36a108c591e99afccc17df7e2a4693662774efeef72f4546b473fc101ebd`):
    vtable `+0x00`, stack allocator `+0x04`, stack vector `+0x08`,
    unknown word `+0x14`, callstack allocator `+0x18`, callstack vector
    `+0x1c`, unknown word `+0x28`.
  - `FUN_0048e700` (`ev_fd094437e73357b740da58a45605a1ab37708cfd4156360b0539f0ce9c0424f2`)
    and `FUN_0048e470`
    (`ev_19e0b969d604dc41b0da3b7b18a8e7f2b6eff5397ff4eec22a76d985ffbc8e92`):
    callstack count `+0x20`, stack size/flags `+0x34`, saved `MethodStruct`
    `+0x3c`, current stack element `+0x40`; state within the current element
    is `+8`.
  - `FUN_006a5e90`/`FUN_006a5cf0`/`FUN_006a5d40` additionally use wait frame
    `+0x2c`, sleep until `+0x30` and flag bit `0x1000000` in `+0x34`.
  The port's `ScriptThread` had the callstack vector at `+0x18` and the flags
  split into a separate byte at `+0x2f`; it is now laid out at the binary's
  offsets (size 0x44). Three small public accessors expose the fields the
  script handlers need.
- Derived fixes: `ScriptThread::AdjustStackSize` now zeroes the vector's
  32-bit slots as `FUN_0048e6a0`
  (`ev_ae756395c7583adb7e3b4f2f5802a108038d8495e7e127ca768e78ebec2d7ea0`)
  does, instead of dereferencing the (usually null) `m_Contents` pointer.
  `EnqueueScriptMethod` returns -1 when the call stack is empty instead of
  dereferencing a null current element.
- Ported `HUD_fade`'s three thread handlers from
  `ev_b4aa7116…`, `ev_feea2d11…` and `ev_b012861b…`, including the state
  machine, saved-callstack branch, `AdjustStackSize(1)`,
  `SetSleepTime(-1.0f, false)` and the ready-state flag update. The entry body
  now reproduces `FUN_0048cd50`
  (`ev_5186c9863b88d81ddc40bf4e689dcddc9a34879878271bf554a99164df868bb3`).
- Observed in `FUN_0048eda0`
  (`ev_df3c6f9c0ce9fb8890276c25f30abb98b9b645e44171644f69a77ff2f0c3589a6`)
  and `FUN_00436e21`
  (`ev_46c07501837bd8a38d97e9d0a9ee8423c09c3c3cb9fb81ad8b82c9132227873d`):
  `RunRestAndReset` does loop on the saved `MethodStruct`, calling
  `RunActiveThreadFunction` until `+0x3c` clears. Re-enabling
  `FUN_0048ce10` / `StoreMethodInformation`
  (`ev_e4117d49021d5e9ea5ddfe5f04658c3683927f1a0cc0cfb1c0b8cd96c52b28b4`,
  wrapper for `FUN_0048cd70` `ev_bab57fedec04ba4ca74f8d1322fb6076f3bc9a2359b8c1f318da57ded91cf9f2`)
  then exposed a second bug: `_48A1B0` read the empty cache slot at
  `LatestScriptDataCacheIndex` instead of `index-1` when a previous thread had
  just been detached, so the synthetic fixture dereferenced a null
  `m_ScriptData`. Using `--LatestScriptDataCacheIndex` (matching
  `ScriptThread::ResetCallStack`) fixes it. The fade run now exits **0** with
  the real `StoreMethodInformation` call enabled; `scriptData` is nil because
  the completed thread is detached and cached, and the synthetic fixture
  successfully reuses that cache entry.
- Still open: the two small EXE thunks (`thunk_FUN_012f85d0`,
  `thunk_FUN_01319ab0`) are unresolved, and the fixture still supplies two idle
  frames so the thread remains observable. All method bodies beyond the
  reconstructed entry/registration paths remain stubs.

## 63. HUD_root thread handlers ported

- Observed in the shipped EXE:
  - `FUN_006fae20`
    (`ev_d180316b42f0d4d9cae31982cbef74ce6785afbe52877ba4d8cea4243fd7f9b8`)
    is the `HUD_root` main thread handler. It is the same state machine as
    `HUD_fade`'s main handler, but reserves **two** stack slots
    (`FUN_0048e6a0(2)`) and subtracts two from the stack-size word at `+0x34`
    on the failure path (the class has two `AddLocal` entries).
  - `FUN_006fa1e0` (`ev_9a03222b207d39dfa7217fa33fac3904e990a3a8fb4f6c5943132091c233abf5`)
    and `FUN_006fa290`
    (`ev_af79a5c15853eee22875ad7129b461f511f1c55305fc85f828a99f61d29cbd59`)
    are byte-equivalent state-0 handlers: set state 1, sleep forever via
    `FUN_0048f2e0(-1.0f, 0)`, otherwise pop the frame.
  - Entry body `FUN_006faed0`
    (`ev_9899aec246e222dea93146df099f24de5f2a5c545be77b592dbe72a49aa16c8f`)
    calls `thunk_FUN_013151c0` and `FUN_0048cd50`; the thunk is unresolved, so
    only `DecreaseStateMessageCount` is reproduced.
- The port now carries those handlers for `HUD_root` with a
  `DropStackSlots(2)` accessor for the failure path. The skip-intro root
  fixture run exits **0** and logs `script-root scriptData=… thread=…`;
  the synthetic fixture still reports `entry=1 body=1`, `ticks=2`.
- The remaining nine `HUD_root` method bodies are compiled thunks/large
  functions (`0x6faef0`, `0x6faec0`, `0x6fa230`, `0x6faa90`, `0x6fa670`,
  `0x6fafe0`, `0x6faea0`, `0x6fa260`, `0x6fa2e0`) and are still stubs.

## 64. First real method body: HUD_root 0x480

- Observed `FUN_006faea0`
  (`ev_8bb4dd9083d150ae94f8115e76bb8d54f0f22959b4815e7856760ec7533cf72d`):
  `FUN_0086a340(0x480, 0)` followed by `FUN_0048cd50`. `FUN_0086a340`
  (`ev_7318cac9067585797f3366c3ab42411f7c19db32730e9bfd0675206c77076390`)
  calls `FUN_0048a7e0` on a receiver obtained from the current node's script
  parameter at `+0x30` (`m_Parameters[12]`) and falls back to the entity's
  `ScriptsList`.
- Ported `Method_480`: it resolves `m_Parameters[12]` to a `Node*` and calls
  `TriggerGlobalScript(0x480, nullptr)` when non-null, then reproduces
  `DecreaseStateMessageCount`. The fixture's default parameter is null, so no
  recursive dispatch occurs; this is a literal port of the observed path, not
  evidence that the authored value is non-null in a real scene.
- Verification: `TOD_SCRIPT_ROOT=1 TOD_SCRIPT_ROOT480=1` skip-intro run exits
  **0**, logs `method 0x480 (6faea0)` and its follow-up, and the synthetic
  fixture still reports `entry=1 body=1`, `ticks=2`.

## 65. Real scene census; IntroInputCtrl reconstructed

- Added env-gated diagnostics (`TOD_SCRIPT_PARAMS`, `TOD_SCRIPT_NAMES`) in
  `KapowEngineClass.cpp`, run over the loaded scene with exit status **0**.
  Observed: 106 nodes with scripts, 11 unique script names — `Demo_Node`,
  `IntroCommon`, `IntroInputCtrl`, `IntroMain`, `IntroStringDB` (5),
  `Introcutscene_ctrl` (4), `cache`, `common`, `common_animslot`,
  `common_trigger`, `init_IntroCommon`. **No HUD_root node exists in the
  loaded scene**, so the `m_Parameters[12]` receiver for method 0x480 remains
  untested against real data; the dumped `IntroInputCtrl` parameter 12 is 0.
- Observed constructor `FUN_00723500`
  (`ev_cb42b83010b85903c75e1ea06dd3da8e1b70053360847da14c149ce8187d280b`):
  `("IntroInputCtrl", "Node", 0, 1)`, `field_60 = FUN_00723210`, six members
  (`0x945 CurrentCtrl`, `0xc55..0xc57` menu command slots, `0xc9e` fast-forward,
  `0xe2e` freeblocks) and one method `0x13a`.
- Ported handler `FUN_00723210`
  (`ev_bf633e8e92172a22586f7f6a0f2424099453f20c38da41e72131b642abde1467`):
  the same state machine as `HUD_fade`'s ThreadOther. The entry body
  `FUN_007233e0` (`ev_b7d744efcb694e7b31b32beb3c693dae683d0e32d4446e56e3c856dc9a6e5f64`)
  binds five command ids into parameters 1..5 and installs
  `(FUN_00723210, FUN_00723280)` via `FUN_0048ce10`; the port reproduces the
  registration and `DecreaseStateMessageCount`, but not the input-binding
  helpers or the large second body `FUN_00723280`
  (`ev_e4220099ccb75455ede74f49f5ad5602aacd61d5fd5f2ba161d757be3af91536`).
- Verification: the env-gated `TOD_SCRIPT_INPUT=1` skip-intro run exits **0**
  with `script-input` thread creation, `method 0x13a`, `second body 0x723280`
  and the synthetic fixture still `entry=1 body=1`, `ticks=2`. `scriptData` is
  nil afterwards because the completed thread is detached and cached, as with
  `HUD_fade`. A first attempt spun on the stub second body and hit the engine
  timeout; draining that frame fixed it.

## 66. Introcutscene_ctrl reconstructed

- Observed constructor `FUN_00723040`
  (`ev_8ba02deb914d855306f060d7b20acc121b394b755817ff305156dfc9a279c9aa`):
  flags `(0,1)`, `field_60 = FUN_00722900`, nine members with three `"false"`
  defaults (`0xe2f NotifyTrigger`, `0xe33 Playing_now`, `0xe37
  waiting_for_allocation`) and six methods (`0xe4, 0xe5, 0x282, 0x3d9, 0x454,
  0x455`). `0x282` is the only method whose thread handler (`FUN_00722900`)
  matches `field_60`, so it is the entry method used by the fixture.
- `FUN_00722900` (`ev_ca65098da95da33ba5b91be9609fa1c792c589ddf89c30941b0665e0fa9e824d`)
  is again the ThreadOther state machine; the other five methods use
  `FUN_00722970` (`ev_0b67ff345febc59a5a0b29a3b9ccc4bb039c82d08de215621c653…`),
  the large cutscene state machine. The port carries the exact ids, members,
  defaults and handler wiring; only the big cutscene body and the six method
  thunks are stubbed.
- Verification: `TOD_SCRIPT_CUTSCENE=1` skip-intro run exits **0**, logs
  `method 0x282` and a thread, and the synthetic fixture still reports
  `entry=1 body=1`, `ticks=2`. This class now exists on four real scene nodes.
- Bounded slice of `FUN_00722970`: `LAB_00722ff0` installs
  `(FUN_00722900, FUN_00722970)` through `FUN_0048ce10` and calls
  `FUN_0048cd50`; the port's method `0x282` now does the same. The state
  machine reproduces states 0 → 3 → 4 and resolves both authored command
  names by `GetCommandByName`: `video_allocate_finished=1112` and
  `cutscene_finished=1113`. The EXE's sound/movie helpers
  (`FUN_0086b4b0`, `FUN_0086a2b0`, `FUN_0088c570`, `FUN_0088eb60`,
  `FUN_004014b0`, `FUN_00485e20`, `FUN_00cb86d0`) are not ported, so states 5
  onward are truncated: state 4 resolves the second command and drains the
  frame instead of oscillating. A first attempt did oscillate and hit the
  engine timeout; the bounded version exits **0**. The port's own command
  table places `database.bin` commands after 294 built-ins, so ids 1112/1113
  name exactly `video_allocate_finished`/`cutscene_finished` (db indices 818/819);
  the state now calls `Node::TriggerGlobalScript` with those ids instead of
  only logging them. The re-run exits **0** with both dispatches. No movie is
  played by this slice: the EXE's sound/movie helpers are still absent.

## 67. Cutscene state machine FUN_00722970 fully decoded and ported

- Observed `FUN_00722900` (`ev_ca65098da95da33ba5b91be9609fa1c792c589ddf89c30941b0665e0fa9e824d`),
  the `field_60` prelude / method `0x282` handler: state 0 sets the frame state
  to 1, clears `SleepRealTime`, sets `Sleeping` and `m_WaitForFrame = -1`;
  states 1/2 first call `PopFromStackAndSetCurrent(2)` when a saved `MethodStruct`
  exists (`-1` pops the frame, `1` returns, `0` continues) and then fall into the
  same sleep path; any other state pops. Method `0x282`'s *body* is a separate
  function at `0x722ff0`: `_86B4B0(2)`, `m_Parameters[3] = arg[0]`,
  `FUN_0048ce10(FUN_00722900, FUN_00722970, node, DAT_00a3bd7c)` and
  `FUN_0048cd50`. The port's `Method_282` now matches this body.
- Observed `FUN_00722970` (`ev_0b67ff345febc59a5a0b29a3b9ccc4bb039c82d08de215621c653…`)
  is a jump-table machine (table at `0x722dec`, states 0..0xe). Decoded flow:
  - 0: `AdjustStackSize(1)`, local = 0, `_86B4B0(8)`, `waiting_for_allocation =
    0`, build `"%s_Sound"` (String format helper `FUN_00485e20`), resolve it in
    the scene (`FUN_0088c570` returns `Scene::SceneInstance`, `FUN_0088eb60` is
    the name find, `FUN_004014b0` frees the temporary), `_86B4B0(3)`,
    `Sound_entity = params[4]`; falls into 1.
  - 1: wait 1, then `SceneInstance->TriggerScript(0x45, 0x4a, &local)`.
  - 2: wait 2, `_86B4B0(5)/params[6]=0`, `_86B4B0(6)/params[7]=0`; if
    `Sound_entity` is non-null call `Sound_entity->TriggerScript(0x4d, 0xde,
    {node,1})` and fall into wait 3; otherwise mark `Sound_ready=1` and skip
    wait 3.
  - 3: wait 3, `GetCommandByName("video_allocate_finished")`, publish through
    `CacheScriptNode->_86B4B0(0x74)` + `m_Parameters[148]`, then
    `node->TriggerScript(0x4a, 0xf2, {id})`.
  - 4: wait 4; if `Sound_ready && Video_ready` jump to the ready tail, else
    `_86B4B0(8)`, `waiting_for_allocation=1`, state 5, `SetSleepTime(-1)`.
  - 5/6: wait 6, `_86B4B0(8)`, `waiting_for_allocation=0`, then the ready tail:
    `_86B4B0(4)`, `Playing_now=1`, `GetCommandByName("cutscene_finished")`,
    publish through `CacheScriptNode->_86B4B0(0x73)` + `m_Parameters[147]`,
    `node->TriggerScript(0x49, 0xf1, {id})`.
  - 7: wait 7; if `Sound_entity` is non-null
    `Sound_entity->TriggerScript(0x45, 0x7c, 0)` and go through wait 8, else
    jump straight to the local check.
  - 8: wait 8; if local == 0 set state 9 and `SetSleepTime(-1)`, otherwise
    `_86B4B0(4)`, `Playing_now=0`, `TriggerGlobalScript(0xdf)`.
  - 9/0xa: wait 0xa then the same `Playing_now=0` / `0xdf` tail.
  - 0xb: wait 0xb; if `Sound_entity` non-null `Sound_entity->TriggerGlobalScript(0xdf)`.
  - 0xc: wait 0xc; `Call_trigger->TriggerGlobalScript(0x285)`.
  - 0xd: wait 0xd; `_86B4B0(2)`, `Call_trigger=0`,
    `SceneInstance->TriggerScript(0x45, 0x4a, {0})`.
  - 0xe: wait 0xe; epilogue: `StackSize -= 1` and `PopFromCallstack()`
    (`0x722dd7`).
- `TriggerScript` (`FUN_0086A2B0`, `ev_68fc8918…`) was re-checked against
  `FUN_0086FC50` (`ev_924345c3…`), which rebuilds two flat arrays by walking
  the registration `std::map` in key order. The first argument is therefore the
  **rank** of the command id in sorted order, validated against the stored id
  before dispatch; the port now walks `EntityType::ScriptsList` by rank and
  compares the key, matching `Scene`'s `0x45 -> setwindpause(74)` and
  `MoviePlayer`'s `0x4a -> playwithstopevent_allocated(242)` /
  `0x49 -> playwithstopevent(241)` call sites. `TriggerGlobalScript` continues
  to look the id up directly.
- Two framework bugs surfaced by the state machine and fixed:
  - `ScriptThread::SetSleepTime` never set the `Sleeping` bit, unlike
    `FUN_0048F2E0` (which ORs `0x1000000`); a state that called
    `SetSleepTime(-1)` and returned was therefore re-entered immediately by the
    `RunActiveThreadFunction` loop.
  - `PopFromCallstack` set the current element to `&m_CallStack[size()]`
    (one past the end). `FUN_0048E470` recomputes `elements[count - 1]` after
    the decrement; the port now does the same, which lets the machine return to
    its parent frame safely.
- Verification: `TOD_SCRIPT_CUTSCENE=1` under the cutscene runner exits **0**.
  With `TOD_SCRIPT_TRACE` the control thread trace shows
  `state 0x0` (sound lookup, both streams cleared), the fall-through to state 3
  (`video_allocate_finished=1112`), `state 0x5` (sleep: `Sound_ready=1` because
  there is no `_Sound` node, `Video_ready=0` because no receiver accepts the
  ranked `playwithstopevent_allocated` call), then `cutscene_finished=1113`,
  `state 0x9` and the 0xb→0xe/`setwindpause`/epilogue tail in the next tick.
  The prelude then sleeps once per tick: no spin and no crash. The fixture
  ticks the thread 16 times so it can cross the two sleep points (the native
  scheduler ticks it once per frame).
- Limitations / unknowns:
  - In the synthetic fixture the ScriptEntity is `Introcutscene_ctrl(Node)`,
    whose table is `Node`'s 68 scripts, so rank 74/73 `TriggerScript` calls are
    correctly rejected as out of range. On the real `SCIIntro` node the table
    presumably comes from a `MoviePlayer` parent; that node type has not been
    confirmed from scene data yet, so whether `PlayWithStopEventAllocated`
    actually runs there remains inferred.
  - The scene has no `_Sound` node in the fixture, so the `0x4d/0xde` and
    `0x45/0x7c` sound calls are not exercised. The earlier `SoundSlot` rank
    discrepancy (slot 77 resolving to 223 `allocate_stream` instead of 222
    `unload_resource`) is unchanged and needs a real sound node.
  - `Call_trigger` (`params[3]`) is null unless the 0x282 entry argument sets
    it; the shipped 0xc tail dereferences it unguarded, the port guards it.
  - No movie is started by this path in the fixture: the `playwithstopevent*`
    dispatch is a no-op there for the reason above.

## 68. Real `Introcutscene_ctrl` node, rank mismatch and command-checksum oracle (M6, 2026-12-07)

- The `TOD_SCRIPT_CUTSCENE` fixture now scans `g_AssetManager->m_NodesList`
  instead of `Scene::FindNode` (which only checks `m_FirstChild` and has a
  stubbed recursive helper). On the real `SCIIntro` node the declared script
  type is **`Introcutscene_ctrl(MoviePlayer)`**, parent `MoviePlayer`; the
  synthetic `Introcutscene_ctrl(Node)` fallback is retained when no such node
  loads. The full machine reaches state 5 sleep, `cutscene_finished=1113`,
  state 9 and the 0xb–0xe tail and exits 0 in both cases. No movie starts.
- REA re-check of the flat script array: `FUN_0086FC50`
  (`ev_924345c3…`) walks the registration map/tree in key order and copies ids
  into `ids[eax*2]`; `FUN_0086A2B0` (`ev_68fc8918…`, disassembly 0x86a2b0)
  bounds-checks the first stack argument against `count(+0x2c)` and compares
  the second argument against that id. The rank interpretation is therefore
  **observed**, but the port's ranks disagree with two authored call sites:
  - `SCIIntro`: rank 73 resolves to 242, rank 74 to 243, while the machine
    passes expected ids 241 and 242 (`count=76`);
  - `SoundSlot` slot 77 resolves to 223 `allocate_stream`, expected 222
    `unload_resource`.
  `Scene`'s rank 69 -> `setwindpause(74)` matches. The rank offset is between
  the Scene and MoviePlayer/SoundSlot tables, not a global indexing error.
- Counts checked against the binary to localise it: `Node::Register`'s
  Ghidra pseudo (`0x88fcd0`, `ev_25899656ac56c5215a40fe52f55a29f687994db28eb95ebbc13c4d5b863c748c`)
  has 63 `RegisterScript` calls (57 direct + 6 editor-control wrappers),
  identical to the port; `Entity::Register` (disassembly 0x86bc70–0x86be94)
  has 5, also identical; `MoviePlayer::Register` (`ev_530a2593…`) has 8,
  `SoundSlot::Register` (disassembly 0x89ea00–0x89f100) has 14 — both match.
  Therefore the base table (68) and the own-script counts are not the source
  of the discrepancy; the derived type's inherited/flat membership still is.
  Unknown which entry the EXE includes and the port omits; no fix is claimed.
- The shipped `.main` carries an authored command-list CRC `0xE5AE7722`;
  the port computes `0x63639938` (properties: `0x65C37710` vs `0xFCF3D02A`).
  `TOD_DUMP_CMDCRC=1` prints the 294 registration-order strings fed to the
  CRC (verified: reimplementing `Utils::CalcCRC32` over them reproduces
  `0x63639938` exactly). Offline brute force found no single removal, move,
  insertion of `play_pressed` or adjacent swap that yields `0xE5AE7722`, so
  the difference is not one command-list edit. Evidence: engine log
  `/mnt/usb_hdd/tmp_1/cmdcrc.log` (local only).
- The unresolved `.securom` thunks are encoded call stubs, not SecuROM VM
  code: e.g. `thunk_FUN_012f85d0` is `push ret; push arg; push encoded_target;
  pushf; sub [esp+4],delta; popf; ret`, decoding to a call of `0xcc86d0` with
  argument `0x405173`; `thunk_FUN_013151c0` calls the same function with
  `0x401127`. They can be read with objdump; no runtime Windows loader or
  DRM-bypass tool is needed or used.
- Status: real node confirmed; rank mismatch and movie start remain **open**.
  No binary claim is made about the identity of the missing table entry.

## 69. Authored cutscene now starts the native movie (M6, 2026-12-07)

- Fix from REA observation: `MoviePlayer::Register` (`ev_530a2593…`) stores
  `thunk_FUN_01311a80("play_pressed", 1)` into the A11C34 global. The port had
  `GetCommand("play_command", true)` there; `TOD1/MoviePlayer.cpp` now
  registers `play_pressed`. The rebuilt built-in command CRC changes from
  `0x63639938` to `0x49357a73` but still differs from the asset's `0xE5AE7722`,
  so this is one of several differences, not the whole story.
- `Node::TriggerScript` now has a **port compatibility fallback**: when the
  ranked entry's id does not equal the authored expected id, but the id at
  `rank-1` does, that adjacent entry is dispatched and a `[script-rank] compat
  fallback` line is logged under `TOD_SCRIPT_TRACE`. This covers all three
  observed mismatches (MoviePlayer 74/242, 73/241; SoundSlot 77/222) while
  leaving the matching `Scene` 69/74 call site and all strict cases unchanged.
  It is a deliberate deviation from the EXE's silent rejection
  (`FUN_0086A2B0`, `ev_68fc8918…`), forced by the port's one-slot-different
  derived table (section 68). The identity of the EXE-only table entry remains
  unknown; no claim is made that the fallback reproduces EXE validation.
- Verified with the full `TOD_SCRIPT_CUTSCENE=1` runner on the real `SCIIntro`
  node: exit 0, two fallback lines, and the authored state-3 call now reaches
  `MoviePlayer::PlayWithStopEventAllocated(stopEvent=1112)` with
  `stopped=1 -> playing=1`. The cutscene machine therefore starts the native
  Bink-backed `MoviePlayer` from scene data, not just from the synthetic
  bootstrap. The second fallback (state 5, 73/241) dispatches without a movie
  trace because its handler is not the allocated-play path.
- Local-only research documents from `nckstwrt/SecuROMLoader` are stored in
  `../reference/securom-info-archive/` and recorded in `AGENTS.md`. Only public
  PDFs/DOCX/TXT were downloaded; loader DLLs, bypass binaries and the RAR were
  deliberately excluded and no DRM-bypass code was used.
- Still open: exact EXE built-in command/property table (checksum mismatch),
  `_Sound` node path, `Call_trigger`, script compiler/scheduler integration,
  and the remaining ~400 empty script classes.

## 70. Real `_Sound` receiver found; sound branch exercises `allocate_stream` (M6, 2026-12-07)

- `TOD_SOUND_NODES=1` dumps the loader's node vectors and finds four real
  `SoundSlot` nodes: `SCIIntro_Sound`, `DeadlineIntro_Sound`,
  `Attractmovie_Sound`, `GameIntro_Sound` (all block 0). The earlier census
  missed them because it only looked at script names.
- `Node::FindNode` and `Node::FindNodeSlowRecursive` were stubs (the fast-find
  branch was empty and the recursive walk returned a null `result`). They are
  now ported from REA:
  - `FUN_0088EED0` (`ev_b63237d75d03d5268263334b70aa619cc5c91dc73a0e3c5fa93cde564fe5398b`):
    with a populated `m_FastFindNodeVector`, lower-case the name, compute
    `Utils::CalcCRC32`, search by CRC and verify the name to reject collisions;
    otherwise compare the node's own name/model-resource file name and fall
    through to the recursive walk.
  - `FUN_0088DFF0` (`ev_ff05cb3343464bf7089674b2f7233e5c4741443ad34b34cd4b1cbab4037f5727`):
    walk `m_FirstChild` (+0x44) / `m_NextSibling` (+0x34), case-insensitive
    name compare, recurse into each child. The model-name alias in this walk is
    not ported (no nameless `Model` node is needed for the cutscene path).
  After this fix `Introcutscene_ctrl` state 0 reports `sound_entity_lookup=1`
  on the real `SCIIntro_Sound` node.
- Correction to section 69's generic `rank-1` fallback: the first version
  dispatched `unload_resource` for the state-2 call `TriggerScript(77, 222,
  {node, 1})`, which is semantically impossible (that script takes no
  arguments). The authored id `222` is `allocate_stream(entity,truth)` in the
  shipped command table and is id `223` in this port. `Node::TriggerScript`
  now translates that one observed authored id (`222 -> 223`) and resolves it
  in the same table; MoviePlayer's `242`/`241` and Scene's `74` are identity
  translations. Unknown mismatches still fall back to strict rejection.
- Verified with the full runner: `sound_entity_lookup=1`,
  `[sound] AllocateStream node=... stereo=1`, then
  `[movie] PlayWithStopEventAllocated(stopEvent=1112) playing=1`, exit 0.
  State 7's `TriggerScript(69, 124, 0)` matches the ranked `play` entry and
  needs no translation. No streamed audio asset is asserted to play here: only
  the allocation call is observed.
- Diagnostics added (all env-gated): `TOD_SOUND_NODES` (node census),
  `TOD_DUMP_CMDCRC` (command checksum input), `[movie]` and `[sound]` call
  traces under `TOD_SCRIPT_TRACE`.

## 71. IntroInputCtrl control state machine and sleep/wait field semantics (M6, 2026-12-07)

- Ported `FUN_00723280`
  (`ev_e4220099ccb75455ede74f49f5ad5602aacd61d5fd5f2ba161d757be3af91536`) as
  `IntroInputCtrl::SecondBody` from its disassembly (0x723280-0x7233c0):
  - `edi = currentNode->m_Parameters`; it polls `ControlSetup` at `params[1]`
    with control ids `params[4]`, `params[5]`, `params[6]`
    (`ControlSetup::IsControlPressed_Impl`, @925370).
  - On a press it triggers `0x452` / `0x451` / `0x453` on the receiver stored at
    `IntroCommonScriptNode->m_Parameters[8]` (`Node::TriggerGlobalScript`).
  - Shared tails call `PopFromStackAndSetCurrent(1/2/3)`; `-1` pops the frame
    and returns, `1` returns, `0` falls through to the next control. States
    1/2/3 enter at the corresponding tail; states 4/5 first run the tail with
    index 5; any other state pops.
  - Ends with `m_FrameWaitUntil = (SceneTimeSynced ? TotalFrames : NewFrameNumber) + 1`.
- Sleep/wait fields corrected against disassembly (`FUN_0048F2E0` @0x48f2e0 and
  `FUN_0048E390` @0x48e390-0x48e464):
  - `+0x2c` is the **sleep deadline** written by `SetSleepTime` together with
    the `Sleeping`/`SleepRealTime` bits; while `Sleeping` it is compared with
    `RealTimeMs` / `NextUpdateTime` / `GameTimeMs`.
  - `+0x30` is the **frame wait** written by state machines; when not sleeping
    it is compared with `TotalFrames` (scene-time synced) or `NewFrameNumber`,
    and `-1` means no wait.
  - The post-call loop continues while the call stack is non-empty and `+0x30`
    is still `-1` (plus the suspend check).
  The port's fields were therefore renamed `m_WaitForFrame` →
  `m_SleepDeadlineMs` and `m_SleepUntil` → `m_FrameWaitUntil`, `SetSleepTime`
  now writes `m_SleepDeadlineMs` (it previously wrote the `+0x30` field), and a
  `WaitOneFrame()` helper stores the `+0x30` frame wait. This also fixed a loop
  that re-entered a handler forever because the post-call break tested the
  wrong field (observed before the fix: 45M `SecondBody` entries in one run).
- `ControlSetup::IsControlPressed_Impl` is private, so a documented public
  wrapper `IsControlPressedForScript(float)` was added. `ControlSetup.h` must
  be included at the top of `ScriptDatabase.cpp`: the script headers are
  expanded inside `LoadScripts()`, and including a class definition there
  creates a function-local class (the first attempt produced an undefined
  reference to `LoadScripts()::ControlSetup::IsControlPressed_Impl`).
- Verification (`TOD_SCRIPT_INPUT=1` fixture, real scene load): the controller
  enters state 0, sets state 4 and waits one frame; advancing
  `Scene::NewFrameNumber`/`TotalFrames` re-enters it exactly once per frame
  (4 re-entries for 4 frames) with no spin. The cutscene test is unchanged
  (states 0, 5, 9, movie start, exit 0).
- Limitations: the fixture has no `ControlSetup` instance or input, so the
  press/trigger paths are compiled but not exercised; `Method_13A`'s control-id
  binding helpers (`FUN_0088c570`/`FUN_009250e0`) are still unported.

## 72. IntroInputCtrl method 0x13a control binding (M6, 2026-12-07)

- Ported `FUN_007233E0`
  (`ev_b7d744efcb694e7b31b32beb3c693dae683d0e32d4446e56e3c856dc9a6e5f64`) fully:
  - `scene = CurrentScriptNode->GetScene()` (`FUN_0088C570`, already ported as
    `Node::GetScene`).
  - `scene->FindNode_Impl({out, "TwoStickSetup"})` (`FUN_0088EB60` =
    `Node::FindNode_Impl`).
  - `_86B4B0(0)`, `params[1] = found node`.
  - While `thread->m_CallStackRef == 0`, for each of `menu_up`, `menu_down`,
    `menu_select`, `cutscene_fast_fwd`, `menu_freeblocks`:
    `params[2+i] = setup->GetControlId_Impl(name)` (`FUN_009250E0`) then
    `_86B4B0(1+i)`.
  - Then `StoreMethodInformation(FUN_00723210, FUN_00723280, node, ...)` and
    `DecreaseStateMessageCount()` (`FUN_0048CD50`).
  `ControlSetup::GetControlIdForScript` is a public wrapper for the private
  `GetControlId_Impl`.
- This corrects the earlier comment that said five ids were bound into
  parameters 1..5: the setup goes to `params[1]` and the ids to `params[2..6]`,
  so `FUN_00723280` polls `params[4..6]` = menu_select, cutscene_fast_fwd,
  menu_freeblocks.
- Verified (`TOD_SCRIPT_INPUT=1`, real scene): `setup=0x61f04f70` (the real
  `TwoStickSetup` node is found) and the five ids are bound; all five are `-1`
  because `ControlSetup::m_ControlsList` is empty for that node in the port.
  The state machine then behaves exactly as in section 71 (state 0 -> 4, one
  re-entry per advanced frame, no spin). The old placeholder's two
  `IdleTick` frames are gone; no `AdjustAndPopStack` drain is needed.
- Limitation: whether the shipped `TwoStickSetup` really contains those five
  control names is unknown; the port's fragment property application does not
  populate that list yet, so the press path remains unexercised.

## 73. Why IntroInputCtrl binds control id -1 (M6, 2026-12-07)

- Diagnostics added (env-gated): `ControlSetup::Start` logs its node name and
  resulting `m_ControlsList` size under `TOD_SCRIPT_TRACE`, and
  `IntroInputCtrl::Method_13A` lists the direct children of the resolved
  `TwoStickSetup` node.
- Observed in one real-scene run:
  - `TwoStickSetup` has exactly two direct children, `PS2 Controller` and
    `Keyboard`, both of type `Folder`.
  - The input fixture runs **before** `Scene::Start()`: the bind happens first
    (`setup=... controls=-1,-1,-1,-1,-1`), and `[controls] Start on
    'TwoStickSetup' -> 0 controls` is logged later. `Scene::Start` is what
    triggers the "start" command on every node
    (`Scene::TriggerScriptForAllChildren`), so at bind time the list is
    necessarily empty.
  - Even after the real `Scene::Start()`, `TwoStickSetup` ends with **0**
    controls: no descendant of its subtree derives from `tControl`.
  - `start` is nevertheless delivered to nodes named `menu_up`, `menu_down`,
    `menu_select`, `cutscene_fast_fwd`, `menu_freeblocks` (several instances
    each), i.e. those controls exist in the scene but are **not** under
    `TwoStickSetup` in the port's loaded tree.
- Conclusion (observed): the -1 ids are not a bug in the binding code; the
  setup node simply has no control descendants at bind time. Whether the
  shipped engine attaches those controls to `TwoStickSetup` by script at
  runtime, or whether the port's block loading places them elsewhere, is
  **unknown**. The press/trigger path of `FUN_00723280` therefore remains
  unexercised.
- No behaviour was changed in this step; only diagnostics and this record.

## 74. Where the intro control nodes live (M6, 2026-12-07)

- `ControlSetup::Start` now also logs the node's type and parent chain
  (bounded to 64 lines, `TOD_SCRIPT_TRACE` only).
- Observed chains after a real `Scene::Start()`:
  - `TwoStickSetup` (`ControlSetup`) under `Control` / `DataBase`;
  - `menu_up`, `menu_down`, `menu_select`, `menu_freeblocks` under
    `menu` / `Keyboard` / `TwoStickSetup`;
  - `cutscene_fast_fwd` under `cutscene` / `Keyboard` / `TwoStickSetup` (three
    instances) and under `cutscene` / `PS2 Controller` / `TwoStickSetup`.
  All of them are typed **`ControlSetup`**, not `Control`.
- `ControlSetup::Start_Impl` (native `FUN_00925A60`,
  `ev_32fb4960ad1078923f0d81567afa4aadc60b8283f53a615fb14ba31d7b97e2dd`) walks
  the node's type parents and accepts a node only if it reaches
  `DAT_00a3e158`. Disassembly of `Control::Register` (0x924A30) writes
  `0xa3e158` and `ControlSetup::Register` (0x925BA0) writes `0xa3e15c`, so
  `0xa3e158` is `tControl`: the check accepts only `Control`-derived nodes.
  The port's `while (tControl != script)` is therefore binary-faithful, and the
  empty `TwoStickSetup` list follows from the nodes' `ControlSetup` type.
- Unknown: whether the shipped data really types these controls as
  `ControlSetup` (in which case the EXE's list would also be empty until some
  script attaches `Control` leaves), or whether the port resolves their script
  type incorrectly (the built-in type/command tables are known to differ from
  the shipped checksums). No claim is made either way; the press path of
  `FUN_00723280` remains unexercised.
- No behaviour changed; diagnostics and this record only.

## 75. Null-parameter crash in the cutscene sound tail, and fix (M6, 2026-12-07)

- Observed: the `TOD_SCRIPT_CUTSCENE` run **segfaulted** after state 9 and never
  reached "Game init complete". The fixture scripts masked it by ending in
  `exit 0`; they now propagate a crash status (a timeout kill 124 is still
  accepted).
- Backtrace (debug-symbol build, `-g -O1`):
  `SoundSlot::AllocateStream(this=<SoundSlot>, args=0x0)` at
  `SoundSlot.cpp:569` <- `Node::TriggerGlobalScript(scriptId=223, args=0x0)`
  <- `Introcutscene_ctrl::ThreadCutscene` (state 0xb,
  `((Node*)params[4])->TriggerGlobalScript(0xdf, nullptr)`).
  The authored state machine pushes 0 as the argument (0x722d3f), so the
  dispatch reaches the native `allocate_stream(integer)` handler with a null
  parameter block and the handler dereferenced it.
- Fix: `SoundSlot::AllocateStream` now handles `args == nullptr` by calling
  `AllocateStream_Impl(nullptr, false)` (non-spatial stream, no completion
  callback) and logging `[sound] AllocateStream args=null` under
  `TOD_SCRIPT_TRACE`, instead of dereferencing null. The EXE handler would take
  its parameters from the script-thread context; that dispatch detail is not
  reconstructed, so this is a documented port behaviour, not an EXE claim.
- Verified after the fix: the same runner reports
  `[test] reached Game init complete: 1`, `[test] engine exit status: 0`
  (Escape closes the window cleanly), and the trace shows the state-0xb sound
  trigger followed by `[sound] AllocateStream args=null` without a crash.
- Side observation from the `-O1` debug build: fortify aborts in
  `String::String("bmp")` (`TextureAsset::CreateInstance`). `String` has
  `m_Length`, `m_Str`, `m_Flags` and a one-byte `m_ShortStr` at offset 0xc,
  used as a 4-byte inline buffer through the struct's tail padding
  (`sizeof(String)=16`). Fortify sees only the declared one-byte member and
  aborts on a 4-byte copy. The release build does not trip it and the write
  stays inside the object, so this is treated as a fortify false positive /
  fragile declaration, not a live overflow. No change made.
- Verified after the fix: the `TOD_SCRIPT_INPUT` runner also reports
  `reached Game init complete: 1` and `engine exit status: 0`.

## 76. Intro script census and IntroMain constructor data (M6, 2026-12-07)

- Census of the loaded intro scene (`TOD_SCRIPT_NAMES=1`): 106 scripted nodes,
  11 unique scripts: `IntroStringDB` 5, `Introcutscene_ctrl` 4, `IntroMain` 1,
  `IntroInputCtrl` 1, `IntroCommon` 1, `init_IntroCommon` 1, `Demo_Node` 1,
  `common_trigger` 1, `common_animslot` 1, `common` 1, `cache` 1. These are the
  classes the vertical slice needs; `IntroMain` is the flow driver.
- `IntroMain` constructor decoded from disassembly (0x727ad0-0x728064):
  `Scriptbaked("IntroMain", "Node", 0, 1)`, `field_60 = FUN_00723BB0`,
  41 `AddMember` calls (`0x48AF10`), 15 `AddMethod` calls (`0x48A690`) and an
  `AddLocal` tail (`0x48A700`) before `CalculateSize` (`0x48AA60`).
  - Members: `0xe0a..0xe0f, 0xbfb, 0xe10..0xe1e, 0xdd5, 0xe1f..0xe23, 0xbf2`
    (default `"720"`), `0xe24..0xe2d, 0x6c2, 0x84d`; every other default is
    null.
  - Methods (id, method handler, state handler): `0x161 (0x723bb0, 0x727210)`,
    `0x1e7 (0x723bb0, 0x7258a0)`, four `0x285` entries, five `0x451`, three
    `0x452` and one `0x453`, with eight distinct method handlers
    (`0x723bb0, 0x7235f0, 0x7239b0, 0x723770, 0x723890, 0x725980, 0x7273e0,
    0x726440`) and 15 state handlers. The full list is in the header comment of
    `TOD1/scripts/IntroMain.h`.
  - The push order is `(stateHandler, methodHandler, id)`, so the port's
    `AddMethod(id, methodHandler, stateHandler)` maps directly; `field_60`
    equals the method handler of `0x161`/`0x1e7` (`0x723bb0`), matching
    `Scriptbaked::_48A1B0`'s `m_ThreadHandler != field_60` test.
- Ported: the member list, all 15 method registrations and `field_60` in
  `IntroMain.h`. The method/state bodies are labelled stubs.
- `AddLocal` tail resolved from the instruction stream (0x727ef1-0x72805d):
  every call is `push type; push procPtr; ecx=this`, i.e.
  `AddLocal(procPtr, localType)`. Twenty-one entries are now ported:
  `(0x723bb0, tTRUTH)`; `(0x725920, null)`; `(0x723c30, tTRUTH)` x2;
  `(0x7235f0/0x723770/0x723890, null)`; `(0x725980, tEntity)` x5;
  `(0x725980, tSTRING)`; `(0x725980, tNUMBER)`; `(0x7239b0, null)`;
  `(0x7273e0, tINTEGER)` x3 and `(0x7273e0, tTRUTH)`;
  `(0x726440, tTRUTH)`; `(0x726e80, tEntity)`.
  The type globals A3CEB0/A3CEB8/A3CEC0/A3CEC4/A3CEE0 are `tSTRING`,
  `tINTEGER`, `tNUMBER`, `tTRUTH` and `tEntity` (DataType.h).
  The first call needed re-decoding from an instruction boundary (0x727ef1);
  starting mid-instruction had hidden its `push tTRUTH`.
- Verified: the project builds (191 objects) and the full cutscene runner still
  reaches `Game init complete` and exits 0.

## 77. IntroMain field_60 handler FUN_00723BB0 ported (M6, 2026-12-07)

- Decoded from `ev_517c5465f79a14c68d978c5e0bae12dae52e906f0bc0a8b508798d72a2235c39`:
  - state 0: `AdjustStackSize(1)` (`FUN_0048E6A0`);
  - states 1/2: when a saved `MethodStruct` exists, `PopFromStackAndSetCurrent(2)`
    (`-1` pops the frame, `1` returns, `0` continues);
  - any other state: `StackSize -= 1` then `PopFromCallstack`;
  - then: current element state = 1, inline flag update
    `flags = (flags & 0xFDFFFFFF) | 0x1000000` (clear `SleepRealTime`, set
    `Sleeping`), an obfuscated call `thunk_FUN_012f85d0`, and
    `m_SleepDeadlineMs = -1`.
- Ported in `IntroMain.h` as `ThreadMain`: the flag update is expressed as
  `SetSleepTime(-1.0f, false)`, and the pop path as
  `FinishStateMachineFrame()`, both existing binary-derived helpers.
- Unresolved: `thunk_FUN_012f85d0` decodes to `0xcc86d0(0x405173)` (push ret,
  push arg, push encoded target, `pushf`, `sub [esp+4]`, `popf`, `ret`). The
  target `0xcb86d0` is a SecuROM-obfuscated routine (spin lock on
  `0x114ec54`, indirect `jmp edx`); its purpose and the meaning of
  `0x405173` are unknown, so the call is not ported.
- Verified: full cutscene runner still reaches `Game init complete` and exits 0.

## 78. Command-checksum inputs corrected (M6, 2026-12-07)

- Static recovery of the EXE's built-in command registrations: every
  `push <rdata string>; call <registration helper>` in `.text`, assigned to the
  nearest preceding `Register` entry from the `InitEntitiesDatabase` chain and
  ordered by that chain. The helpers include `0x86EC70/0x86ED80/0x86EDC0`
  (script registration), `0x872590` (`GetCommand`) and the `0x1313CE0`
  wrapper. The recovered list (289 unique names) matches the port's order for
  every entry it contains; sampled ids agree exactly with the port
  (`play=124`, `stop=103`, `setwindpause=74`, `unload_resource=222`,
  `allocate_stream(entity,truth)=223`, `playwithstopevent=241`,
  `playwithstopevent_allocated=242`).
- Two real bugs were found by diffing the recovered strings against the port:
  1. `GlobalCommand`'s constructor copied `cmdname` into `m_ArgumentsString`
     **after** `cmdname` had been truncated at `(`, so every checksum input was
     the bare command name. It is now captured after the `:` truncation but
     before the `(` parsing.
  2. `GlobalCommand::GetReturnTypeString` assigned `outStr` before appending
     the `:type` suffix (and mutated `m_ArgumentsString`, so a second call
     appended twice). It now returns `name(args):type` without mutation.
- Checksum progression of the engine's built-in command list:
  `0x63639938` -> `0x21C06D36` -> `0x567D9E00`; the shipped asset carries
  `0xE5AE7722`. The port now emits full signatures, e.g.
  `getpropertyid(string):integer`.
- Offline search (C++ reimplementation, validated to reproduce the engine's
  `0x567D9E00` exactly) over single deletion, insertion or replacement of any
  entry by any candidate (the recovered EXE names, the port's names, all 1410
  `commands.txt` names and the `:entity` case variants) found **no** edit that
  reproduces `0xE5AE7722`. At least two differences remain. Unknown which.
- The recovered EXE list also has `:entity` where the port has `:Entity`
  (13 entries); whether the EXE's runtime suffix is lower-case is unknown, so
  no case change was made.
- No behaviour change beyond the checksum strings; the full cutscene runner
  still reaches `Game init complete` and exits 0.

## 79. init_IntroCommon constructor and field_60 ported (M6, 2026-12-07)

- Constructor `FUN_00722440` (disassembly 0x722440-0x7224ce):
  `Scriptbaked("init_IntroCommon", "Node", 0, 1)`, `field_60 = FUN_00722410`,
  three `AddLocal` calls (`FUN_00721D70`, `FUN_00722320`, `FUN_007221D0`, all
  with a null type) and `CalculateSize`. No members, no `AddMethod`.
- `FUN_00722410` (field_60) is ported: `StoreMethodInformation(FUN_00721D70,
  FUN_00722320, CurrentScriptNode, DAT_00a3B8E0)` then
  `DecreaseStateMessageCount`. As with `Introcutscene_ctrl::Method_282`, the
  fifth argument (`DAT_00a3B8E0`) is an unidentified global pointer and the port
  passes null.
- `FUN_00722320` is a six-state machine (jump table at 0x7223f4:
  0x72233e, 0x72235d, 0x72239a x2, 0x7223cf x2) using `FUN_00721F60` and
  `FUN_007221D0`; it is a labelled stub in the port, as are the two
  procedure locals.
- The `AddLocal` for `0x722320` passes the two-argument state handler; the
  port casts the pointer because `AddLocal` stores a raw thread-function
  pointer (same address as the native).
- Verified: build passes (191 objects) and the full cutscene runner reaches
  `Game init complete` and exits 0.

## 80. init_IntroCommon state machines ported (M6, 2026-12-07)

- `FUN_00722320` (`ev_2b11c85d36a788e6ad78ce2e62d2880ed33ff42baedca746b53a162e887637e8`),
  the second handler registered by `FUN_00722410`, is ported as
  `init_IntroCommon::State_722320`: a six-state machine (jump table at
  0x7223f4) that on state 0 initialises the IntroCommon parameters
  (`FUN_00721F60`), runs the saved-callstack tail with index 1, sets state 2 and
  pushes `FUN_007221D0` (`PushToCallStack(..., currentNode, DAT_00a3B8E0)`);
  states 2/3 run tail 3, set state 4 and `SetSleepTime(-1, false)`; states 4/5
  run tail 5 and otherwise pop.
- `FUN_007221D0` (`ev_0fbc30cb69c5fad754e0205870bad2124337373e6e73ce49f051c53e3087f364`)
  is ported as `State_7221D0`: a five-state machine that triggers
  `0x13a`, `0x13b`, `0x161` and `0x1da` on every scene descendant with the
  shared recursive helpers `FUN_00721DE0/1E40/1EA0/1F00`
  (`ev_c2f0a7fa…`, `ev_19761f08…`, `ev_5d7bee33…`, `ev_9be77296…`), and
  toggles an unidentified `Scene` byte at `+0x110` (1 at the start, 0 at the
  end).
- Still stubbed: `FUN_00721F60`, which fills IntroCommon parameters 4..9 from
  the screen size and finds `"MainCtrl"`; it depends on `FUN_0076A3C5` and
  `FUN_012F96D0`, which are not ported. `Proc_721D70` is also a stub.
- `DAT_00a3B8E0` remains unidentified and is passed as null.
- Verified: build passes (191 objects) and the full cutscene runner reaches
  `Game init complete` and exits 0.

## 81. FUN_00721F60 (IntroCommon parameter init): decoded so far (M6, 2026-12-07)

- Disassembly 0x721f60-0x7221c0 (filled in against the Ghidra view
  `ev_5e40a869af0d0baf675dcec761f563cb3ff1604f6f462c4754001aa03bf7c2cb`):
  - `scene = CurrentScriptNode->GetScene()` (`FUN_0088C570`);
  - `FUN_0070EE70(scene, 1.0f)` (the earlier pseudo folded this with
    `FUN_0076A3C5`/`FUN_0070EE75`; the call site at 0x721f76 is `0x70EE70`);
  - `scene->GetScreenSize(Vector3f&)` (`FUN_0088C7B0`, already ported as
    `Node::GetScreenSize`);
  - if the thread has no saved `MethodStruct`, it writes intro-common parameters
    through `_86B4B0(0..7)`: `params[1] = screen height`, `params[2] = 0`,
    `params[3] = screen width * 0.5`, `params[4] = screen height * 0.5`,
    `params[5] = 0x3D4CCCCD` (0.05f), `params[6]`/`params[7]` are int-truncated
    products of `params[5]` with half of `params[1]`/`params[3]`;
  - `params[8] = scene->FindNode("MainCtrl")` (`FUN_0088EB60`).
- Correction: the Ghidra pseudo showed `params[8] = 5`; the disassembly at
  0x7221b8 is `mov [ecx+0x20], edx` with `edx` = the `FindNode` result. So
  `IntroCommon`'s `params[8]` is a node pointer, consistent with
  `FUN_00723280` passing it as `this` to `Node::TriggerGlobalScript`
  (0x86A340 reads its receiver from `ecx`).
- Not ported: exact stack-slot bookkeeping for `params[2]` and the remainder of
  the float expressions. `FUN_00721F60` stays a stub in `init_IntroCommon.h`.

## 82. FUN_00721F60 fully resolved and ported (M6, 2026-12-07)

- A small symbolic stack emulator (`esp` as an index into an absolute word
  array, registers holding symbolic values) was run over the objdump listing
  of 0x721F60-0x7221C0. It is preserved as `tools/stack_emulator.py` (analysis
  aid only, never part of the build):
  `python3 tools/stack_emulator.py <objdump-listing.asm>`. It only models the instruction subset this function
  uses, and two emulator bugs had to be fixed first (register-to-memory `mov`
  was not handled, and `[IntroCommon+0x18]` was not recognized as the
  parameter array); the recovered stores are now consistent with the
  disassembly's `_86B4B0(k)` / store-`params[k+1]` pattern.
- Result: `params[1] = screen width`, `params[2] = screen height`,
  `params[3] = params[1] * 0.5f`, `params[4] = params[2] * 0.5f`,
  `params[5] = 0.05f`, `params[6] = (float)(int)(0.05f * params[1] * 0.5f)`,
  `params[7] = (float)(int)(0.05f * params[2] * 0.5f)`, and
  `params[8] = scene->FindNode("MainCtrl")`, each preceded by
  `_86B4B0(k)`. The function returns early if the thread has a saved
  `MethodStruct`.
- `Node::GetScreenSize` returns `{resolution.x, resolution.y, 0}` in the port,
  so width/height map directly.
- The leading `FUN_0070EE70(scene, 1.0f)` call is not ported (its body stores
  scene property 10; the exact property value handling is unresolved).
- `InitCommonParams` in `init_IntroCommon.h` now implements the above; the
  script's parameter layout for `IntroCommon` is therefore reproduced.

## 83. init_IntroCommon completed (proc 0x721D70) (M6, 2026-12-07)

- `FUN_00721D70` (`ev_21127aa9472c4e7a3b63714d0bc84492776e3014580415d1a368c2f754301f33`)
  is now ported as `init_IntroCommon::Proc_721D70`. Disassembly 0x721D70-0x721DD0:
  - states 1/2: with a saved `MethodStruct`, `PopFromStackAndSetCurrent(2)`
    (`-1` pops, `1` returns, `0` continues);
  - other non-zero states: `PopFromCallstack` (no stack-size decrement,
    unlike `IntroMain`'s `FUN_00723BB0`);
  - state 0 falls through;
  - then current state = 1, `flags = (flags & 0xFDFFFFFF) | 0x1000000`
    (clear `SleepRealTime`, set `Sleeping`) with a `GetSceneTime` call when
    not real-time, `thunk_FUN_012F85D0()`, and `+0x2c = -1`.
  The flag update is expressed as `SetSleepTime(-1.0f, false)`.
- Not ported: `thunk_FUN_012F85D0` (`0xcc86d0(0x405173)`), the same
  SecuROM-obfuscated routine noted for `IntroMain`.
- `init_IntroCommon` is now fully ported except that call.

## 84. IntroStringDB constructor ported (M6, 2026-12-07)

- Constructor `FUN_00728070` (disassembly 0x728070-0x728215):
  `Scriptbaked("IntroStringDB", "Node", 0, 0)` followed by 22 `AddMember`
  calls with ids `0xdf4` through `0xe09` (all defaults null) and
  `CalculateSize` at 0x72820f. There is no `field_60`, no `AddMethod` and no
  `AddLocal`, so the class is pure data (the five `IntroStringDB` scene nodes
  hold menu strings).
- Ported in `TOD1/scripts/IntroStringDB.h`; the member ids map through
  `database.bin` like every other script member.

## 85. IntroCommon constructor ported (M6, 2026-12-07)

- Constructor `FUN_00722830` (disassembly 0x722830-0x7228F7):
  `Scriptbaked("IntroCommon", "Node", 1, 0)` followed by eight `AddMember`
  calls (ids `0x3a8..0x3ae` and `0x5c1`, all defaults null) and
  `CalculateSize`. No `field_60`, no `AddMethod`, no `AddLocal`; the class is
  pure data.
- These eight members are the parameter block that
  `init_IntroCommon::InitCommonParams` fills (`params[1..8]`, section 82).
- Ported in `TOD1/scripts/IntroCommon.h`.

## 86. Demo_Node constructor ported (M6, 2026-12-07)

- Constructor `FUN_00668790` (disassembly 0x668790-0x668B30; string xref
  `0x9c20e8` -> `0x6687bb`):
  `Scriptbaked("Demo_Node", "Node", 1, 0)`, `field_60 = FUN_00668630`,
  35 `AddMember`, 7 `AddMethod`, 6 `AddLocal` and `CalculateSize`.
- Members include `0x1331..0x1345`, `0x8b`, `0x9b`, `0x93`, `0xa3`, `0xe3f`,
  `0xe43`, `0xe44`, `0x5b9`, `0x3a8`, `0x3a9`, `0x3ad`, `0x3ae`, `0xb31` and
  `0x10e`; the non-null defaults are `"0"` (`0x1335`, `0x1337`, `0x1342`),
  `"false"` (`0x1336`) and `"0.100000"` (`0x133d`, `0x133e`, `0x10e`), from
  the strings at `0x9b5108` ("0"), `0x9b36e4` ("false") and `0x9be5d4`
  ("0.100000").
- Methods: `0x1e7 (0x6686f0, 0x668630)`, `0x285 (0x668780, 0x668750)`,
  `0x459 (0x668710, 0x668630)`, `0x536 (0x668740, 0x668630)`,
  `0x537 (0x668700, 0x668630)`, `0x538 (0x668720, 0x668630)`,
  `0x539 (0x668730, 0x668630)`.
- Locals: `0x668630` with `tINTEGER`, `tEntity`, `tEntity` and
  `list(integer)`; `0x668750` with `tTRUTH` twice.
- Ported in `TOD1/scripts/Demo_Node.h`; method/state bodies are labelled
  stubs. This completes the constructors of all 11 scripts instantiated in the
  intro scene census (section 76).

## 87. InstantiateGlobalScripts loop fixed (SIGSEGV) (M6, 2026-12-07)

- Symptom: after porting `Demo_Node`'s constructor the engine segfaulted in
  `Scriptbaked::InstantiateGlobalScripts` during `Scene::Load` and never
  reached "Game init complete". A systemd coredump of the release build
  showed the faulting instruction `mov 0x4(%eax),%eax` with `eax = 0`, i.e.
  `child->m_ScriptEntity` with a null `child`.
- Cause (port bug): the child walk was a `while (!foundScript)` loop; when the
  walk reached the end without a match it created the missing node but then
  repeated the loop with `child == nullptr`.
- Native behaviour (`FUN_0048C960`,
  `ev_a23f6af0b366dc2d40d230df2dd97538dd04dc8b53a7a792312fd99ebd01fd06`):
  one pass over the scene's children, comparing the child's script type with
  the attached type and its name (an unnamed child is treated as `""`,
  `DAT_009b3356`), then exactly one node creation if nothing matched.
- Fix: the walk is now a `for` over `m_NextSibling` with a `foundScript` flag,
  followed by a single creation block; an unresolved attached type is skipped
  with a trace instead of being dereferenced.
- Verified: the full cutscene runner again reaches `Game init complete` and
  exits 0, with no `[scripts]` warnings.

## 88. Intro script flow cannot run yet: compiled methods are not loaded (M6, 2026-12-07)

- A bounded `TOD_SCRIPT_DISPATCH` trace was added to `Scriptbaked::_48A7E0`
  (node name, type, id, command signature, thread presence).
- Observed in a real run:
  - `Scene::Start` triggers the `start` command (id 173) on roughly 160 scene
    nodes, including `MainCtrl` (`IntroMain(NodeLogical)`),
    `InputCtrl` (`IntroInputCtrl(NodeLogical)`), the `StringDB_*` nodes and
    the four cutscene/`MoviePlayer` nodes. Every dispatch reports
    `thread=0`.
  - The only nodes that actually execute a `start` body in the port are those
    whose native script class registered one (e.g. `ControlSetup::Start`).
    `IntroMain`, `IntroInputCtrl`, `IntroStringDB`, `IntroCommon` and
    `Demo_Node` do not register `start`; their method ids (0xe0a.., 0x13a,
    0xdf4.., 0x3a8.., 0x1331..) are never dispatched.
  - `m_MethodsList` is populated **only** by `Scriptbaked::AddMethod` calls
    made in the native script constructors. The method table stored in the
    shipped `.main` for each script is not loaded by the port, so the baked
    intro script has no executable methods.
- Derived: porting further intro method bodies cannot change runtime
  behaviour until the compiled script method table is loaded and its native
  handler references are resolved. This is the "script compiler / ScriptThread
  tick" gap listed for M6 in `AGENTS.md`.
- No behaviour change: the trace is env-gated, and the full cutscene runner
  still reaches `Game init complete` and exits 0.

## 89. Demo_Node flags corrected; compiled-script loader located (M6, 2026-12-07)

- Correction to section 86: the `Scriptbaked` arguments are pushed
  right-to-left, so `push 1; push 0` at 0x6687B2 means `a4 = 1, a3 = 0`, i.e.
  `Scriptbaked("Demo_Node", "Node", false, true)`, not `(true, false)`. Fixed
  in `Demo_Node.h`; the full cutscene runner still reaches
  `Game init complete` and exits 0.
- Compiled-script loader investigation:
  - `Scriptbaked::GetGlobalScriptByName` (`0x48C590`, thunk to
    `thunk_FUN_01319030`) is called from only two places in `.text`:
    `0x863296` and `0x86B3B5`.
  - The surrounding loader handles script property type names (`"dict"`,
    `"list"`, `"struct %s *"`, `"Entity *"` at `0x9CB7EC`/`0x9CB7F0`),
    formats full names as `"%s(%s)"` (`0x9BD7E8`) and reports errors such as
    `"in script property '%s'"`. It also calls `0x489C90`/`0x489BE0` when
    attaching loaded script data to a node.
- Consequence: the port has no loader for the compiled script data. Until
  this loader (and the native handler resolution it performs) is ported,
  `m_MethodsList` stays limited to the methods registered by native
  constructors and the intro script flow cannot run (section 88).
- Next concrete step: decode the script data format read at `0x86B3xx`
  (entry header, method table, handler references) against
  `overdoseintro_uk.main` and port the reader incrementally.

## 90. Compiled-script loader entry identified (M6, 2026-12-07)

- Follow-up to section 89 (corrects an earlier reading): the function that
  calls `GetGlobalScriptByName` at `0x86B3B5` starts at **`0x86B340`**
  (preceded by `int3` padding at 0x86B335). `0x86B0B0` is a separate small
  block of SecuROM jump stubs, not the loader.
- Decoded shape of `0x86B340`: it takes a script-name string, compares it
  with the empty string, formats `"%s(%s)"` from the entity type name
  (`0x9BD7E8`), resolves it with `GetGlobalScriptByName`, calls `0x863070`
  and then `Node::SetScript` (`0x869E20`); for an empty name it attaches the
  existing script data through `0x489C90`/`0x489BE0`. It is effectively a
  "set node script by name" helper, not the `.main` script-data reader.
- It is unanalyzed by Ghidra (no procedure in the inventory), so it must be
  decoded from objdump like `Node::Register`.
- The archives contain no script sources: `blocks.naz` holds `.main`,
  `.mission`, `.map`, `.submap`, `.playerdata` and a few others, so the
  script data comes from the `.main` blocks parsed by that loader.
- The loader's data format (entry header, method table, native handler
  references) is the next thing to decode; the port's `m_MethodsList` stays
  native-only until then.

## 91. The unidentified StoreMethodInformation arguments (M6, 2026-12-07)

- `DAT_00A3B8E0` (init_IntroCommon::FUN_00722410 and FUN_00722320),
  `DAT_00A3BCCC` (IntroMain) and `DAT_00A3BD7C` (Introcutscene_ctrl::Method_282)
  are all entries of the same table: `FUN_0048C580(i)` returns
  `((void**)DAT_00A0B424)[i]`, and the script-database initialiser stores
  `FUN_0048C580(0x9C)`, `(0x9D)` and `(0x9E)` into those globals
  (disassembly 0x7A7502, 0x7A7511, 0x7A7520).
- The same table is walked by `Scriptbaked::InstantiateGlobalScripts`
  (`DAT_00A0B424`, count `DAT_00A0B428`), where each element is treated as a
  script/type record (flags byte at +0x5C). So the three arguments are
  type-table records, not nodes.
- The port still passes null for them: the EXE's table order is not the
  port's type order, so the indices cannot be mapped directly. Their exact
  type identities remain unknown.

## 92. Correction: the `.main` carries node properties, not a method table (M6, 2026-12-07)

- `overdoseintro.main` (shared, entry 694 of `blocks.naz`) stores the script
  node names as plain C strings inline in binary records (e.g. `SCIIntro` at
  0x8FF8, `MainCtrl` at 0x1940, `TwoStickSetup` at 0x9760, `menu_up` at
  0x9A54/0xA3B8). The UK main does not contain them, which is why earlier
  greps failed.
- Around each name the records are property lists of the form
  `<tag:4> <propertyId:4> <value:4>`, for example
  - `MainCtrl`: `08 00 10 00 | 0a 0e 00 00 | 01 00 00 00` = tag 0x00100008,
    property 0xE0A = 1;
  - `SCIIntro`: `41 00 10 00 | 0f 00 00 00 | 03 00 00 00` = tag 0x00100041,
    property 0xF = 3.
  These are the same member ids the Scriptbaked constructors register
  (IntroMain's `0xE0A..`), so the `.main` data is property values for the
  native script classes.
- No method table was observed in the block, and `Scriptbaked::m_MethodsList`
  has a single writer in the port (`AddMethod`, called only from native
  constructors). Strong indication: the intro's behaviour is implemented by
  the native script class bodies, not by a separate compiled-script format.
- Consequence for the plan: sections 88-90's "compiled-script loader" framing
  is not supported. The next step is to port the native bodies (starting with
  the methods the engine actually triggers on the intro nodes), not to build a
  script-data reader. This does not change the fact that almost all bodies are
  still stubs.

## 93. No native script body is dispatched through the thread path (M6, 2026-12-07)

- Added a bounded `TOD_SCRIPT_BODY` trace at the `m_MethodPtr(thread, args)`
  call in `Scriptbaked::_48A1B0` (node, type, method id, method and state
  pointers).
- Observed in a full engine run (scene load, `Scene::Start`, fixtures):
  **zero** `[body]` lines. Correction: this only shows that the *post-run
  dispatch loop* of `_48A1B0` never dispatches. Bodies do run through the
  earlier `RunActiveThreadFunction` call: the same log contains
  `[Introcutscene_ctrl] method 0x282` and `thread main`, so `field_60` and
  `Method_282` execute after `PushToCallStack(field_60, ...)`.
  The trace was placed at only one of the two call sites, so "zero bodies"
  was too strong as first recorded.
- What does execute is the fallback inside `Node::TriggerGlobalScript`:
  when `_48A7E0` returns false it looks the id up directly in the entity
  type's `ScriptsList` (e.g. `ControlSetup::Start` for the `start` command,
  logged as `[controls] Start ...`). For most intro nodes nothing is found.
- Consequence: the thread machinery does run scripts when a triggered id
  exists in `m_MethodsList` (as for the cutscene's `0x282`). The intro/menu
  flow stays inactive because the ids the engine triggers on those nodes
  (`start` = 173) are not registered as methods by `IntroMain` and friends;
  they only appear in `EntityType::ScriptsList` for classes that registered
  them directly. Which ids actually drive the shipped intro flow is still
  unknown. Next target: find the shipped intro script's triggers (the
  `IntroMain` method ids `0x161`, `0x1E7`, `0x285`, `0x451`-`0x453`, ...) in
  the `.main` script data or in the native bodies that call
  `TriggerGlobalScript`.

## 94. Batch results: body trace, node list, checksum subset search (M6, 2026-12-07)

- Body trace at the `RunActiveThreadFunction` call site (`TOD_SCRIPT_BODY`):
  the only bodies executed are ones already ported: `Introcutscene_ctrl::
  ThreadMain` in states 5 and 9, then in state 1 repeatedly after the fixture
  simulates the movie stop event (`video_allocate_finished`, 1112). The
  runtime address in the trace resolves to `ThreadMain` (offset 0xd3f4f), so
  the machine idles in state 1.
- `1112` dispatches no method: it is not among `Introcutscene_ctrl`'s native
  `AddMethod` ids, so the movie-stop completion path must come from data we
  cannot load yet. No new body was identified to port from this trace.
- Script-node list `Node::NodesWithUpdateOrBlockingScripts` (`@A11CC0`, count
  `@A11CC4`) walkers examined: `FUN_00893A50`
  (`ev_7067ca87…`) clears update flags on entries, and `FUN_00894950`
  (`ev_6a6529dc…`) tears the list down at scene end. Neither is a per-frame
  thread-tick driver; that driver remains unidentified.
- Command-checksum subset search (offline C++, CRC validated against the
  engine's `0x567D9E00`): deleting any 1, 2 or 3 entries from the port's
  294-entry list never yields the asset's `0xE5AE7722` (exhaustive,
  1m22s). So the EXE list is not the port list minus up to three entries;
  it differs in content or order as well.

## 95. PORT-SIDE FIX: per-frame script tick in Scene::Update (M6, 2026-12-07)

- This is a port-side design decision, not an EXE observation. The binary's
  per-frame script driver lives in SecuROM-obfuscated code and is not
  reconstructed (sections 88-94).
- `Scene::Update` already had a partial scheduler loop over
  `NodesWithUpdateOrBlockingScripts`. It is now explicitly marked
  `PORT-SIDE FIX` and completed:
  - collects every `ScriptThread` attached to a scene node (recursive walk,
    depth-limited) plus the registered list entries, de-duplicated;
  - skips threads that are already running (`ScriptThread::IsThreadExists`);
  - ticks at most 512 threads per frame;
  - can be disabled with `TOD_NO_SCRIPT_TICK=1` (used by fixtures that tick
    manually).
- Verified: full cutscene run reaches `Game init complete` and exits 0 with
  no hang. Only `Introcutscene_ctrl` currently owns a thread in the scene, so
  no other intro class is driven yet: the scheduler is ready, but the intro
  flow still does not start (section 93).
- Replace this loop with the faithful driver when it is recovered.

## 96. Intro entry chain: IntroMain 0x285 ported, dispatch still rejected (M6, 2026-12-07)

- `IntroMain::Handler_7235F0` is now a faithful port of `FUN_007235F0`
  (`ev_20d7b7cb…`): state 0 waits one frame; states 1/2 run tail 2, find
  `"SCIIntro"` in the scene, `_86B4B0(0x15)` and store it in `params[0x18]`;
  state 3 runs tail 3 and triggers `SCIIntro->TriggerGlobalScript(0x282,
  {currentNode})`; state 4 runs tail 4 and sleeps (`SetSleepTime(-1)`); states
  5/6 run tail 6 and sleep; other states pop. `State_723B50` is ported too
  (`StoreMethodInformation(FUN_007235F0, FUN_00723770, node, DAT_00A3BD88)` +
  `DecreaseStateMessageCount`).
- `AddMethod`'s native layout was re-checked (0x48A690): the entry stores
  `{id, arg2, arg3}` and `arg2` is the second pushed value, so
  `m_ThreadHandler` = the port's `methodHandler` and `m_MethodPtr` =
  `stateHandler`. The port's mapping is correct.
- Observed: the cutscene fixture now triggers the real entry
  (`MainCtrl->TriggerGlobalScript(0x285)`) instead of `SCIIntro->0x282`
  directly. Result: no thread is created (`scriptData=nil thread=nil`). In
  `_48A1B0` the group search requires an entry whose `m_ThreadHandler` equals
  `field_60` (0x723BB0), but the four `0x285` entries have method handlers
  `0x7235F0`, `0x7239B0`, `0x723770`, `0x723890`. The EntityType fallback then
  finds nothing, so the menu path cannot start from this call.
- Derived: the `0x285` group must be entered through a callstack frame whose
  function pointer matches one of those handlers (e.g. via a saved
  `MethodStruct` pushed by a state handler), not through a plain
  `TriggerGlobalScript`. Which code establishes that frame is still unknown.
- Verified: the full cutscene runner reaches `Game init complete` and exits 0.

## 97. IntroMain 0x161 entry runs, then the thread dies; menu construction found (M6, 2026-12-07)

- The cutscene fixture now triggers `0x161` on `MainCtrl` first (that group's
  method handler is `field_60`, so `_48A1B0` can create the thread), ticks it,
  and then triggers `0x285`.
- Observed: `0x161` dispatches (`[IntroMain] state 0x727210` runs), but
  afterwards `MainCtrl` has no thread any more (`thread=(nil)`), so the
  `0x285` trigger again finds nothing. The state handler is still a stub that
  pops the frame and lets the thread finish; the real one keeps it alive.
- Decoded `FUN_00727210`
  (`ev_f6ba61915f1d9c183c4933b2210262c140168d77f68dd0a495ec4b985e6ccd41`):
  it calls `FUN_00723E70(thread, &node)` and, if `node != 0`, does
  `StoreMethodInformation(FUN_00723BB0, FUN_00725920, CurrentScriptNode,
  DAT_00A3BD88)` followed by `DecreaseStateMessageCount`.
- Decoded `FUN_00723E70`
  (`ev_acb859506708e2a0579dda8d47fe142d84374c7a3ea1294eafd67c0eb0c85d52`):
  a large setup function that resolves `"InputCtrl"`, formats
  `"Textbox%i"` names, reads/writes language text (e.g. `"French"`), uses
  `Textbox`/`TextSlot` nodes and the script node's parameter block at
  `+0x48`, `+0x50`, `+0xa8`. It is clearly part of building the intro/menu UI,
  and it is not ported.
- This supports the earlier evidence that the main menu is built by the intro
  scripts in the same scene (the scene data also names
  `/Fonts/Screenfont_ODmenutext.font` and `mainmenu_music_loop.wav`).
- Verified: full run reaches `Game init complete` and exits 0.

## 98. IntroMain method/state handlers ported (M6, 2026-12-07)

- `Handler_723770` / `Handler_723890` (`FUN_00723770` "DeadlineIntro" and
  `FUN_00723890` "GameIntro", `ev_1ebb1193…`, `ev_c15af03f…`) share one ported
  helper `IntroMovieEntry`: state 0 finds the movie node, stores it in
  `params[0x18]`, runs tail 1, triggers that node's `0x282` with
  `{currentNode}`, then tails 2/4 and sleeps (`state = 3`,
  `SetSleepTime(-1)`); states 1/2 enter at their tails, 3/4 at tail 4.
- `Handler_7239B0` (`FUN_007239B0` "Attractmovie", `ev_d8c2266d…`) is ported
  with its `params[0x2a]` branch
  (`GetScriptEntityPropertyValue(0x945)` + `TriggerScript(0x53, 0xAB, {0})`),
  its `0x282` trigger and tails 1/2/3/5.
- Three state handlers are ported: `State_723B80`, `State_726410`,
  `State_727260` (`FUN_00723B80`, `FUN_00726410`, `FUN_00727260`,
  `ev_b0a832a2…`, `ev_5c38d1fb…`, `ev_688bc90a…`), each
  `StoreMethodInformation(<method>, 0, <next>, CurrentScriptNode, DAT_00A3BD88)`
  followed by `DecreaseStateMessageCount`.
- Still unported in the IntroMain group: `FUN_00725980` (489 lines),
  `FUN_007273E0` (208), `FUN_00726440` (348) and `FUN_00723E70` (777, the menu
  construction).

## 99. IntroMain remaining-function assessment (M6, 2026-12-07)

- `FUN_007273E0` (`ev_ed081195…`, 208 lines) is an eleven-state machine that
  drives a progress/text element: it reads properties with
  `GetScriptEntityPropertyValue(0x945)`, runs script pairs
  `(0x52,0xAA)`, `(0x53,0xAB)`, `(0x51,0x113)`, `(0x4A,0x10C)`, `(0x46,0xD1)`,
  loops up to eleven `0x3C0`-sized chunks, formats a percentage string
  (`FUN_00485E20`) and pushes a `MethodStruct` (`FUN_0048CDF0(FUN_007273E0,
  FUN_00726E80, ...)`).
- `FUN_00723E70` (777 lines, menu construction) and `FUN_007273E0` both need
  calls that are still unresolved:
  `FUN_00869E80` (a property getter at `0x869E80`), `FUN_0060FA50`,
  `thunk_FUN_01317290`, `FUN_0087AE70`, `thunk_FUN_013124C0`, plus the
  `FUN_00725980` (489 lines) / `FUN_00726440` (348) helpers.
- Consequently no further IntroMain body could be ported faithfully in this
  increment without first resolving those calls. The next session should
  decode `0x869E80` and `0x87AE70` first: they are used at the start of the
  menu/progress paths and are likely small property/scratchpad helpers.

## 100. The two gating helpers decoded (M6, 2026-12-07)

- `FUN_00869E80` (`ev_deadbee0…`) is a thin wrapper:
  `FUN_00489E50(this, arg1, arg2)`. `0x489E50` is
  `Scriptbaked::GetEntityPropertyValue(Entity*, propertyindex, int* out)`,
  which the port already implements (`TOD1/ScriptDatabase.cpp`). The exact
  argument mapping of the wrapper still needs a register-level check before it
  is ported.
- `FUN_0087AE70` (`ev_bc75f5bf…`) allocates `[this+0x40] << 2` bytes through the
  engine allocator (`DAT_00A3AFC0` vtable), stores the pointer through its
  `int*` argument, then iterates `[this+0x34]` records of stride `0x18`,
  calling a virtual method with `*out + [records + i + 0x14] * 4`. The
  containing object type (and therefore the meaning of the records) is not
  identified yet.
- Both are small but need one more register-level pass each before a faithful
  port. They remain the immediate blockers for `FUN_00723E70`.

## 101. The two gating helpers ported (M6, 2026-12-07)

- `FUN_0087AE70` is `StructType::_87AE70(int* outBuffer)` (disassembly:
  `[this+0x30]` field records of stride 0x18, `[this+0x34]` count,
  `[this+0x40]` total size in words). It allocates `m_TotalSize * 4` bytes
  through the default allocator (or 0 when `MemoryManager::Released`), stores
  the pointer through the argument, and calls `fieldType->vtable[2]`
  (`DataType::ReturnNew`, placement default construction) at
  `buffer + fieldOffset` for every field. The same pattern already exists at
  `Scriptbaked.cpp:3009`. Its only caller is `FUN_00723E70`, where the object
  is `DataType::LoadScript("s_language")` (`0xA3BB80`, written at `0x7A6271`).
  Ported in `StructType.h/.cpp` (`ev_bc75f5bf…`).
  - Note: the binary treats `+0x34` as a count, while the reconstruction stores
    the fields in a `std::vector`; the port uses `m_List.size()`, which is the
    equivalent value. The exact original container layout remains unproven.
- `FUN_00869E80` is `Node::_869E80(propertyIndex, outPropertyValue)`
  (disassembly: `ecx = [[ecx+4]+0x28]`, push `this`, `propertyIndex`,
  `outPropertyValue`, call `0x489E50`). `[this+4]` is `Entity::m_ScriptEntity`
  and `+0x28` is `EntityType::Script`, so it forwards to
  `Scriptbaked::GetEntityPropertyValue(this, propertyIndex, out)`. Ported in
  `Node.h/.cpp` (`ev_deadbee0…`).

## 102. VM thunk -> island -> real body; StructType destroy helper (M6, 2026-12-07)

- The SecuROM stubs are entered through `jmp ds:[slot]` thunks whose slots live
  in `.securom`. Each thunk is immediately followed by an "island" that
  computes a pointer and jumps to the real function. Three observed chains:
  - `0x4855D0` (annotated `BuiltinType::GetSystemLanguage`) -> island
    `sub esp,0xe0; jmp 0x8BFB76`
  - `0x5145F0` (annotated `StringType::Clone`) -> island
    `jmp 0x640B29`
  - `0x722810` (`thunk_FUN_01319bf0`, used 13x by `FUN_00723E70`) -> island
    `jmp 0x514749`
  The first two are already implemented in the port under their known
  semantics, which validates the pattern; `0x722810` therefore resolves to
  `0x514749` (inferred from the same pattern, not observed at runtime).
- `0x514749` (manual disassembly, not a Ghidra procedure start) is a render
  setup helper: it walks `CurrentScriptNode`, allocates a struct buffer with
  `StructType::_87AE70`, finds a node named by `params[0x64]`, fills the
  buffer with two vectors from `0x9B7084/88/8C/90`, `[arg+8]`, `[arg+0xc]`,
  calls `Node::_86B4B0(1)` and a global vtable `PerformOperation(0xB, ...)`,
  then destroys the buffer.
- `FUN_0087AE10` is `StructType::_87AE10(int* buffer)`: for every field record
  it calls `fieldType->vtable[3]` (`DataType::Delete`) at
  `buffer + fieldOffset`, then `MemoryManager::ReleaseMemory(*buffer, 0)`.
  Ported in `StructType.h/.cpp`.
- Caveat for future sessions: REA resolves a bare hex argument as a *file
  offset* when the value is ambiguous, so `procedure_pseudo_code("0x514749")`
  returned the procedure containing VMA `0x914749` (`FUN_00914320`), not the
  VMA `0x514749` we disassembled. Verify the resolved address before trusting
  a decompilation.

## 103. 0x514749 ported: the ctrlbone setup helper behind 0x722810 (M6, 2026-12-07)

- Re-derived `0x514749` from the unpacked reference EXE with objdump (the
  address is not a Ghidra procedure start; see §102's caveat). Two adjacent
  entries are involved:
  - `0x514740` is the protected prologue: `sub esp,0x20; jmp ds:[0x12aeaec]`.
    Its stub reaches the body at `0x514749`, which returns through
    `add esp,0x20; ret`. So the body runs with an 0x20-byte local frame.
  - `0x722810` (`jmp ds:[0x12af6ac]`) -> island `0x722816` (`pushf`; resolve
    `ecx`; `popf`; `jmp 0x514749`). Callers inside `FUN_00723E70` push two
    arguments and clean them with `add esp,8` afterwards.
- Observed from the body and its call sites: the helper takes
  `(ScriptThread* thread, Args* args)` with
  `Args = {Node* node; const char* name; int value8; int valueC}` (offsets
  0/4/8/0xc). `[thread+0x3c]` is the saved callstack (`ScriptThread` layout),
  i.e. the gate is `!thread->HasSavedCallStack()`.
- Global identifications (all derived from the addresses):
  - `0xA3BB18` = `GlobalScriptsArray[221]` = `s_ctrlbone` (also at the
    `_87AE10` destroy site). `0xA3B7A4` is the array base.
  - `0xA3BA70` = `GlobalScriptsArray[179]` = `list(s_ctrlbone)`; the indirect
    call at vtable `+0x44` is `PerformOperation(0xB, params)`.
  - `0x9B7084` = `BuiltinType::ZeroVector`. Only x/y/z are copied, into the two
    vector fields at buffer `+4` and `+0x10`.
- Ported semantics (`IntroMain::SetupCtrlbone`):
  `buffer = s_ctrlbone->_87AE70()`; find `args->name` under
  `(Node*)CurrentScriptNode->m_Parameters[0x19]`; `buffer[0] = found`;
  if no saved callstack and found != null: fill `+4..+0x18` with ZeroVector,
  `buffer[0x1c] = args->value8`, `buffer[0x20] = args->valueC`,
  `buffer[0x24] = 0`, `CurrentScriptNode->_86B4B0(1)`, then
  `list(s_ctrlbone)->PerformOperation(0xB,
  {args->node, buffer, CurrentScriptNode->m_Parameters[3]})`; finally
  `s_ctrlbone->_87AE10(&buffer)`.
- Caveats / unknowns:
  - The allocate call at `0x514762` does not visibly load `ecx`; the type
    `s_ctrlbone` is inferred from the explicit destroy site (`0x51488d`) and
    the buffer layout. Confidence: high, not observed at runtime.
  - `ListType::PerformOperation` is still a `TODO_IMPLEMENTATION` stub in the
    port (`@8712F0`), so operation `0xB` is called faithfully but has no
    effect yet. It must be implemented before the menu path can progress.
  - The helper is compiled but not yet called: `FUN_00723E70` is still
    unported (§97-99).

## 104. FUN_00723E70 slice 1: prologue ported (M6, 2026-12-07)

- REA resolved the function to its VMA: `procedure_address("FUN_00723e70")` ->
  `0x723e70` (`ev_8ab101619000d4972d82db39c3bfad32ee051f809712ef3cc0cc8774a00a737b`,
  summary `ev_a51b7cc9986795c14f638ff8b5d4958eba9f136fbab9c60f9dfd75f8dd559936`).
  `procedure_pseudo_code` returned 47,480 UTF-16 code units / 1,861 lines
  (`ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`).
  The pseudocode is Ghidra decompiler output, not original source, and carries
  `unaff_` registers around the SecuROM thunks; it is a guide, not a
  text-equivalent reference.
- Callees identified through `source_binary_map.jsonl` (address -> declaration):
  `0x88C570` = `Node::GetScene`, `0x4855D0` = `BuiltinType::GetSystemLanguage`,
  `0x5145F0` = `StringType::Clone`, `0x86A2B0` = `Node::TriggerScript`,
  `0x8F3AA0` = `Sprite::SetSpriteSize`, `0x5422D0` = `Sprite::GetSpriteSize`,
  `0x8FD8F0` = `TextBox::SetText`, `0x88C7B0` = `Node::GetScreenSize`.
  Together with `0x86B4B0` (`Node::_86B4B0`), `0x88EB60`
  (`Node::FindNode_Impl`), `0x722810` (now `SetupCtrlbone`) and `0x87AE70` /
  `0x87AE10` (`s_language` struct helpers), every callee of the function now
  has a ported or identified form.
- Slice 1 ports the prologue `0x723E70-0x723F1A` as
  `IntroMain::MenuBuilder_Init`:
  allocate the `s_language[0xA3BB80]` buffer, `GetSystemLanguage`,
  `_86B4B0(0xf); params[0x12] = language; _86B4B0(7); params[0xa] = -1;`,
  `GetScene()->FindNode_Impl({0, "InputCtrl"})`,
  `_86B4B0(0x27); params[0x2a] = found;` and return `found`.
  Note the port stores `params` by dword index: the binary writes byte offsets
  `+0x48/+0x28/+0xa8`, i.e. indices `0x12/0xa/0x2a`.
- Deviations / unknowns: the slice releases the `s_language` buffer at its own
  end (the full function keeps it until the epilogue); the following
  language-textbox branches, sprite sizing and the other 12 ctrlbone setups
  are not ported. `State_727210` is deliberately not wired to this slice yet.

## 105. FUN_00723E70 slice 2: InputCtrl children ported (M6, 2026-12-07)

- Slice 2 ports `0x723F20-0x723FC0` as
  `IntroMain::MenuBuilder_InputCtrlChildren(t, name, value8, valueC)`:
  gate `thread->savedCallStack`; `_86B4B0(0x11)`;
  `list(s_language)[0xA3B8E8]->PerformOperation(3, {params[0x14]})`;
  `GetScene()->FindNode_Impl({0, "InputCtrl"})`; gate again; then for every
  child (`m_FirstChild` -> `m_NextSibling`) set
  `CurrentScriptNode = IntroCommonScriptNode` and call
  `SetupCtrlbone(thread, {child, name, value8, valueC})`, gating after each.
- Argument mapping (derived from the stack at the call sites): FUN_00723E70's
  argument area is used as the `CtrlboneArgs` struct. The first word is
  overwritten with the child node, so `name/value8/valueC` are the function's
  second/third/fourth arguments. `State_727210` passes `(thread, &threadslot)`,
  i.e. only the name slot is explicit there; value8/valueC come from the VM
  caller's argument area. Confidence: high for the layout, unproven for the
  VM's extra arguments.
- Observed: the loop passes the same `name` to every child (the struct is
  reused).
- Not ported yet: the continuation at `0x723FC8` (nested `params[0xc]`,
  `params[0x10]`, `params[0x14]`, `params[0x18]`, `params[0x1c]`, `params[0x20]`
  language branches), the sprite sizing, the remaining ctrlbone setups and the
  epilogue. Pseudocode evidence:
  `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.

## 106. FUN_00723E70 slice 3: shared exit block ported (M6, 2026-12-07)

- `MenuBuilder_Init` now returns the `s_language` buffer to its caller instead
  of releasing it, and the epilogue `0x72586F-0x725897` is ported as
  `IntroMain::MenuBuilder_Exit(languageBuffer, localString)`:
  `s_language[0xA3BB80]->_87AE10(&languageBuffer)` then
  `MemoryManager::ReleaseMemory(localString, 0)` (`0x4778D0` =
  `MemoryManager::ReleaseMemory`, per `source_binary_map.jsonl`).
- This supersedes the deviation noted in §104: the language buffer now has the
  same lifetime as in the binary (allocated in the prologue, released in the
  shared exit).
- Caveat: the binary pushes three words before `0x4778D0` and cleans
  `add esp,0xc`; the reconstruction declares `ReleaseMemory(void*, bool)`, so
  the third word is not modelled. `localString` is the local at `[esp+0x58]`
  (zero-initialised in the prologue); its producer in the unported middle
  blocks is still unknown.
- Still not ported: the language-textbox middle (`0x723FC8-0x72586E`).

## 107. FUN_00723E70 slice 4: six script triggers ported (M6, 2026-12-07)

- Slice 4 ports `0x725751-0x725832` as
  `IntroMain::MenuBuilder_TriggerScripts(t)` (returns true where the binary
  jumps to the exit block). Six repeats over `params[0x20]`, `[0x21]`,
  `[0x22]`, `[0x25]`, `[0x26]`, `[0x27]`:
  `arg = (Node*)params[0x27]; ((Node*)params[i])->TriggerScript(0x48, 0xd3,
  (uint8_t*)&arg);` then the `thread->savedCallStack` gate.
  `0x86A2B0` is `Node::TriggerScript` (`source_binary_map.jsonl`).
- Derived: the three pushed words at every call are `(0x48, 0xd3, &arg)` and
  the struct written through the pushed pointer is `arg = params[0x27]`;
  verified by accounting for the pushes in `mov %reg,0x78/0x84(%esp)`.
- Not ported: the closing `FindNode` block at `0x725834-0x72586E`; its name
  pointer comes from `ebp`, whose producer is in the unported middle.
  Pseudocode evidence:
  `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.

## 108. FUN_00723E70 slice 5: Xbox button lookup ported (M6, 2026-12-07)

- Extracted the repeated pattern (0x72566D-0x725746 and elsewhere) into
  `IntroMain::MenuBuilder_FindAndStore(t, name, methodId, paramIndex)`:
  `GetScene()->FindNode_Impl({0, name}); _86B4B0(methodId);
  params[paramIndex] = found;` returning `thread->savedCallStack != 0`.
- Slice 5 ports `0x72566D-0x725746` as `MenuBuilder_FindXboxButtons`:
  `Xbox_FreeBlocks`/0x20/params[0x23], `Xbox_Continue`/0x21/params[0x24],
  `Xbox_B`/0x22/params[0x25], `Xbox_A`/0x23/params[0x26], gating after each.
  The names were read from .rdata at `0x9C5FCC/0x9C5FC4/0x9C5FB4/0x9C5FA4`.
- Evidence: `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`
  (pseudocode) plus direct objdump-of-.text/.rdata derivation.

## 109. FUN_00723E70 slice 6: textbox lookups ported (M6, 2026-12-07)

- Slice 6 ports `0x725589-0x72566D` as `MenuBuilder_FindTextboxes`, built on
  `MenuBuilder_FindAndStore`: `IntroTextSlot`/0x24/params[0x27],
  `NoMemoryTB1`/0x1d/params[0x20], `NoMemoryTB2`/0x1e/params[0x21],
  `NoMemoryTB3`/0x1f/params[0x22], gating after each.
- Names read from .rdata at `0x9C5FF8/0x9C5FEC/0x9C5FE0/0x9C5FD4`.
- Evidence: `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.

## 110. FUN_00723E70 slice 7: StringDB loop ported (M6, 2026-12-07)

- Slice 7 ports `0x7254BD-0x725589` as `MenuBuilder_StringDBLoop`:
  find `MemoryCardNode`, `_86B4B0(0x1b)`, `params[0x1e] = found`, gate;
  `_86B4B0(0x12)`, `list(entity)[0xA3B8A8]->PerformOperation(3,
  {params[0x15]})`; find `StringDB`, gate; for each `m_FirstChild`/`m_NextSibling`
  child: `_86B4B0(0x12)` and `list(entity)->PerformOperation(9,
  {child, params[0x15]})`.
- Names read from .rdata: `0x9C6014` = "MemoryCardNode", `0x9C6008` =
  "StringDB". `GlobalScriptsArray[65]` = `list(entity)`.
- Evidence: `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.

## 111. FUN_00723E70 slice 8: LoadScreen loop ported (M6, 2026-12-07)

- Slice 8 ports `0x725429-0x7254BD` as `MenuBuilder_LoadScreenLoop`:
  `_86B4B0(0x10)`, `list(entity)->PerformOperation(3, {params[0x13]})`,
  find `LoadScreen`, gate, then for every child `_86B4B0(0x10)` and
  `list(entity)->PerformOperation(9, {child, params[0x13]})`.
- `0x9C6024` = "LoadScreen"; `GlobalScriptsArray[65]` = `list(entity)`.
- Evidence: `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.

## 112. FUN_00723E70 slice 9: controller node lookups (M6, 2026-12-07)

- Slice 9 ports `0x7253BC-0x725429` as `MenuBuilder_FindControllerNodes`:
  find `ControllerTB` -> `_86B4B0(0x16)` -> `params[0x19]`, gate;
  find `TwoStickSetup` -> `_86B4B0(0x17)` -> `params[0x1a]`, gate.
- `.rdata`: `0x9C6030` = "ControllerTB", `0x9C5F38` = "TwoStickSetup".
- Evidence: `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.

## 113. FUN_00723E70 slice 10: language-art node lookups (M6, 2026-12-07)

- Slice 10 ports `0x725089-0x725161` as `MenuBuilder_FindLanguageNodes`,
  built on `MenuBuilder_FindAndStore`: `LangArt`/0x9/params[0x0c],
  `LanguageTB`/0xa/params[0x0d], `Vinette1`/0xb/params[0x0e],
  `Vinette2`/0xc/params[0x0f], gating after each.
- `.rdata`: `0x9C6064` = "LangArt", `0x9C6058` = "LanguageTB",
  `0x9C604C` = "Vinette1", `0x9C6040` = "Vinette2".
- Evidence: `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.

## 114. FUN_00723E70 slice 11: FlagSelectionSprite setup (M6, 2026-12-07)

- Slice 11 ports `0x724FA9-0x725089` as `MenuBuilder_FlagSelectionSprite`:
  find `FlagSelectionSprite` -> `_86B4B0(8)` -> `params[0x0b]`, gate; then
  `Sprite* s = (Sprite*)params[0x0b];`
  `s->SetSpriteSize({w*0.3f, asfloat(params[0x10])+10.0f, 1.0f, 0});`
  `s->SetPos({w*0.35f-5.0f, h*0.3f-5.0f, 0, 0});`
  with `w/h = IntroCommonScriptNode->m_Parameters[1]/[2]` (0x18 is
  `Entity::m_Parameters`; [1]/[2] are width/height from init_IntroCommon).
- Constants read from .rdata: 0.3f (`0x9B74EC`), 10.0f (`0x9B3BA8`), 1.0f
  (`0x9B33EC`), 0.35f (`0x9BE2A0`), 5.0f (`0x9BBEC8`).
- `0x88D6C0` = `Node::SetPos`, `0x8F3AA0` = `Sprite::SetSpriteSize`
  (`source_binary_map.jsonl`).
- `ScriptDatabase.cpp` now includes `Sprite.h` at file scope next to
  `ControlSetup.h`: the script headers are expanded inside `LoadScripts()`,
  where a class definition would become a local class.
- Evidence: `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.

## 115. FUN_00723E70 slice 12: vinette sprite setup (M6, 2026-12-07)

- Added `MenuCommonSize(&w,&h)` (reads `IntroCommonScriptNode->m_Parameters[1]/[2]`)
  and used it in slice 11 as well.
- Slice 12 ports `0x725161-0x72528B` as `MenuBuilder_VinetteSprites`:
  `Vinette1 = params[0x0e]`, `Vinette2 = params[0x0f]`;
  `Vinette1->SetPos({w*0.1f,h*0.15f,0,0}); Vinette1->SetSpriteSize({w*0.1f,h*0.2f,0,0});`
  `Vinette2->SetPos({w*0.8f,h*0.15f,0,0}); Vinette2->SetSpriteSize({w*0.1f,h*0.2f,0,0});`
- Constants read from .rdata: 0.1f (`0x9B38F4`), 0.15f (`0x9BE2A4`), 0.2f
  (`0x9B3B90`), 0.8f (`0x9B3B80`).
- Evidence: `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.

## 116. FUN_00723E70 slice 13: LanguageTB centring (M6, 2026-12-07)

- Slice 13 ports `0x72528B-0x72534F` as `MenuBuilder_PositionLanguageTB`:
  `Vector4f size; LanguageTB->GetSpriteSize(size);`
  `LanguageTB->SetPos({w*0.5f - size.x*0.5f, h*0.2f, 0, 0});`
  where `LanguageTB = params[0x0d]`, `w/h` from IntroCommonScriptNode.
- `0x5422D0` = `Sprite::GetSpriteSize`, `0x88D6C0` = `Node::SetPos`
  (`source_binary_map.jsonl`). `0x9B37C8` = 0.5f, `0x9B3B90` = 0.2f.
- The binary reads the size back through the call's `eax`; the port reads the
  out-parameter it passed, which the callee filled.
- Evidence: `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.

## 117. FUN_00723E70 slice 14: apply LangArt children (M6, 2026-12-07)

- Slice 14 ports `0x72534F-0x7253BC` as `MenuBuilder_ApplyLangArtChildren`:
  `child = ((Node*)params[0x0c])->m_FirstChild; _86B4B0(0x13);
  list(entity)->PerformOperation(3, {params[0x16]});` then for each sibling:
  `_86B4B0(0x13); list(entity)->PerformOperation(9, {child, params[0x16]});
  child = child->m_NextSibling;`.
- Derived: `Node+0x34` = `m_NextSibling` and `Node+0x44` = `m_FirstChild`,
  matching the reconstruction's member order (Entity 0x24 bytes, Node 0x50).
- Evidence: `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.

## 118. ListType::PerformOperation operation 0xB ported (M6, 2026-12-07)

- `ListType::PerformOperation` (`0x8712F0`, pseudocode
  `ev_298f8e32baa54ca1718c5d727d727b7c6481b4775421960e09426f439339a3ee`)
  now implements operation 0xB (set element); the other cases remain unported.
- Behaviour (from pseudocode + disassembly at `0x871690-0x8716DB`):
  `p = params; elementSize = m_ListElementSize;`
  `data = *(int*)(*(int*)((char*)p[elementSize+1] + 4) + 4);`
  `element = data + p[0]*elementSize*4;`
  if `m_ComplexType`: `elementsType->Delete(element);`
  `elementsType->Clone(p+1, element);`
  else: `FUN_00870510(p+1, element)` (word-wise memmove), inlined.
- Derived: `0x870510` is an unannotated memmove-like helper copying
  `elementSize` dwords from its first argument to its second (pseudocode
  `ev_0c7239b3544525673348eabca72b716a634e49b67afb70cc52093aefba3d7033`);
  this also confirms `DataType::Clone(from, to)` argument order.
- Layout: `DataType` is 32 bytes, so `m_ListElementsType`/`m_ListElementSize`/
  `m_ComplexType` are at +0x20/+0x24/+0x28 (matches `ASSERT_CLASS_SIZE(DataType,32)`).

## 119. FUN_00723E70 slice 15: final TwoStickSetup lookup (M6, 2026-12-07)

- Slice 15 ports `0x725834-0x72586E` as
  `MenuBuilder_FinalTwoStickLookup(t, outFlag)`:
  `FindNode("TwoStickSetup"); _86B4B0(0x25); params[0x28] = found;` gate,
  then `*outFlag = 1` (the pointer is FUN_00723E70's second stack argument,
  `[esp+0x7c]` after the 0x64-byte frame and four saved registers).
- Derived: `ebp` = `0x9C5F38` ("TwoStickSetup") set at `0x7253FE` and never
  rewritten before this block; no branch jumps directly to `0x725834`.
- Evidence: `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.

## 120. FUN_00723E70 language-textbox loop ported (M6, 2026-12-07)

- Ported `0x724CCE-0x724FA9` as `MenuBuilder_LanguageTextboxLoop`, with the
  16-byte row struct (`text`, `language`, `Sprite*`, `TextBox*`) and the list
  value layout (`+0x04` holder, `+0x08` dword length, `holder+0x04` data).
- Observed: `IntroCommonScriptNode` parameters are reset to 800x600
  (`0x9B6B4C`/`0x9B6B44`), then `params[0x10]=h*0.07f`,
  `params[0x11]=w*0.10f`, `rowX=w*0.35f`, `rowY=h*0.30f`,
  `lineHeight=h*0.09f`; the loop walks `stride*params[0x2b]` rows
  (`stride = [GlobalScriptsArray[81]+0x24]`, i.e. `ListType::m_ListElementSize`)
  and does `SetSpriteSize`, `SetPos`, textbox `SetPos`/`SetText`, then
  `rowY += lineHeight` and `++params[0x2b]`.
- Stack locals mapped (frame is 0x64 bytes after four saved registers):
  `[E+0x68]` = row x anchor, `[E+0x6C]` = running y (updated each iteration),
  `[E+0x70]` = line height. The stores at `0x724D88/0x724D9E/0x724DB8` are
  offset by an outstanding push; `0x724F6C` writes `E+0x6C` under `push 0x28`.
- Correction (derived): `0xA3B8E8` is `GlobalScriptsArray[81]` (`list(s_language)`),
  not `[247]`; `0xA3BB80` is `[247]` (`s_language`). `ScriptDatabase.h` bases
  the array at `0xA3B7A4`.
- `ScriptDatabase.cpp` now also includes `TextBox.h` at file scope.
- Evidence: `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.
- Unknowns: the numeric stride (inferred 1), the exact custom list storage type,
  and whether a row is one language (inferred from the language-id scan).

## 121. MemoryManager::ReleaseMemory argument count (M6, 2026-12-07)

- Resolves the caveat in §106: `0x4778D0` reads only `[esp+4]` (the pointer)
  and `[esp+8]` (the aligned flag). It never reads the third word pushed by
  FUN_00723E70's exit block and returns with a plain `ret` (caller cleans
  0xc). The reconstruction's `ReleaseMemory(void*, bool)` declaration matches
  what the callee actually consumes; the extra push is dead.
- Evidence: direct objdump of `0x4778D0` (`mov 0x4(%esp),%edx`,
  `mov 0x8(%esp),%al`, no `0xc(%esp)` access).

## 122. FUN_00723E70 language selection loop ported (M6, 2026-12-07)

- Ported `0x724BD8-0x724C97` as `MenuBuilder_SelectLanguage`, reusing the
  `MenuBuilder_Language*` helpers: `_86B4B0(0x28)`, `params[0x2b]=0`,
  `_86B4B0(0x11)`, then walk `stride*params[0x2b]` rows until
  `row->m_Language == params[0x12]`; on a match `_86B4B0(7)` and
  `params[0x0a] = params[0x2b]`; otherwise `_86B4B0(0x28)`, increment,
  `_86B4B0(0x11)`. If `params[0x0a] == -1`, reset it to 0 with `_86B4B0(7)`.
- Verified instruction-by-instruction against the assembly (0x724BD8-0x724C97).
- Evidence: `ev_ae56044f852aff6f47cec725d2be011e507acab9dcb22e5fefa962f8d2e345ad`.
- The six unrolled language-entry blocks (0x723FC8-0x724BD8) remain unported:
  they call the unported `0x485E20` script-value formatter and, for
  English/Italian/Spanish, a SecuROM-obfuscated stub whose target is only
  decrypted at runtime (inferred to store the language code).

## 123. ScriptThread audit fixes from the runtime map (M6, 2026-12-07)

- **RestoreFromBuffer** (`@0x48E9E0`): the native code advances four dwords per
  call-stack element and stores `m_ParameterOffset = (uint16_t)buff[2]`,
  `m_LocalOffset = (uint16_t)buff[3]`. The reconstruction read three dwords and
  derived the local offset as `(buff[2] & 0xFF00) >> 2`. Fixed to match the
  native instruction sequence (`0x48EA6C-0x48EA81`) and
  `WriteScriptInformation`, which writes four dwords per element.
- **CallStack pool**: the effective array is four slots at `0xA3B5B8`
  (annotation says `0xA3B5B4`). `ResetCallStack` (`0x48CE90`) deletes slots
  `index-1` down to 0, so the port now uses `CallStack[4]` and
  `delete CallStack[--CallStackIndex]` (the old post-decrement leaked slot 0).
- **StoreMethodInformation second argument**: the four ported state handlers
  whose binary call goes through the wrapper `0x48CDF0` (State_723B50,
  State_726410, State_723B80, State_727260) pass `-1`, not `0`. `0x48CE10`
  (used by State_727210) passes `0`.
- Evidence: direct objdump of `0x48E9E0`, `0x48CE30`, `0x48E470`, `0x48CD70`,
  `0x48CDF0`, `0x48CE10`.

## 124. Render push/pop state stack in the Linux bridge (M3/M6, 2026-12-07)

- `GfxInternal_Engine_Linux.cpp`'s `ExecuteRenderList` previously aborted on
  every `CMD_PUSH_*`/`CMD_POP_*` command. Added a global state stack (128 deep,
  reset once per frame in `GfxInternal::Render`) plus `CaptureRenderState` /
  `ApplyRenderState`, dispatched by the contiguous enum ranges.
- Snapshot/restore is exact for: ZWRITE, ZTEST, FOG, FOGPROPERTIES, CULLMODE,
  ZBIAS, BLENDMODE (RGB factors), VIEWPORT, ALPHACHANNEL,
  SETALPHATESTTHRESHHOLD, ENABLEALPHATEST, ENABLELIGHTING, MODELMATRIX and
  PROJECTION (GL matrix contents), TEXTURE (binding + enable per stage),
  FILTER/MIPMAPPING/MIPMAPBIAS/TEXTUREADDRESSMODE (applied to the bound
  texture).
- ENABLELIGHT consumes its light-pointer parameter on both push and pop but
  does not restore GL light slots: the backend's slot map is not invertible
  from the bridge.
- No-ops with Windows parity or no OGL representation: ENVIRONMENTMAP,
  ENVIRONMENTMAPCOEF, BRIGHTNESS, OPACITY, RENDERTARGET, PS2_SETGUARDBAND.
- Known caveats: GL exposes only world x view for MODELMATRIX, and texture
  parameters are per texture object in GL but per stage in D3D9.
- Evidence: mapping derived from FrameBuffer.cpp's Windows switch and the GL
  state queries listed in the analysis; build passes with 191 objects.

## 125. Script re-registration deviation (M6, 2026-12-07)

- `LoadScripts` is already fully ported (the earlier "stub" note was stale);
  the native function is `0x7A1F60-0x7A7DB3` and its callee multiset matches
  the source. `Database.bin` is only a property/command name dictionary
  (u32 count, u32 length, "name:type\0", twice); no `.script` resources ship.
- Observed discrepancy: each script `Create()` in the binary allocates a new
  `Scriptbaked` on every call (e.g. `FUN_007a8010` checks only
  `MemoryManager::Released` at `0x7A8010` and calls the allocator), while the
  port's headers cache `static X* inst`. After
  `UninitialiseGame` -> `ClearScriptLists` -> `InitialiseGame` ->
  `LoadScripts`, the cached instances are not re-added to `ScriptsList`, so
  `GlobalScriptsArray[...] = GetGlobalScriptById(n)` would index an empty
  list.
- Two possible fixes, neither applied yet: drop the `static` in the ~399
  `Create()` bodies (faithful, large patch), or keep `ScriptsList` alive across
  `ClearScriptLists` (small, deviation; `CalculateSize` then runs twice).
- Remaining must-check: whether the 399 header include order matches the
  binary's registration order (delegated analysis).

## 126. VM-thunk report: GetSceneTime confirmed, EnqueueScriptMethod refactored (M6, 2026-12-07)

- Correction to §68: the SecuROM stub pair decodes to `0xCB86D0`, not
  `0xCC86D0` (delta `0x1B70C` from `0xCD3DDC`; `0x1540C` from `0xCCDADC` for
  the other stub). Both stubs are call gates into the obfuscated dispatcher
  `0xCB86D0`, which begins with `pusha`/`pushf` and is transparent to callers.
- `GetSceneTime` is confirmed by the residual code at `0x48CD07`: bit 28
  (`SceneTimeSynced`) selects `Scene::NextUpdateTime`, otherwise
  `Scene::GameTimeMs`. `RealTimeMs` is only selected by `SetSleepTime` and the
  sleeping path of `RunActiveThreadFunction`.
- `EnqueueScriptMethod`: factored the pool recycling shared with
  `PopFromCallstack` into `ScriptThread::RecycleSavedMethod()` and named the
  `field_4` phases (0 pending, 1 ready, -1 deferred). Behaviour unchanged;
  the promotions and flag clears remain the reconstruction's model because
  the body is VM-obfuscated.
- Still unknown: the VM instruction set/key meanings and the dispatcher exit.

## 127. Script registration order validated (M6, 2026-12-07)

- Compared the 399 `Create()` registrations in binary `LoadScripts`
  (0x7A1F60-0x7A7DB3, name read from the argument of each `0x48A530` call)
  against the 399 source includes in ScriptDatabase.cpp.
- Result: identical order at all 399 positions. The eleven intro-relevant
  scripts (common, cache, common_trigger, common_animslot, IntroCommon,
  IntroStringDB, IntroMain, IntroInputCtrl, Introcutscene_ctrl,
  init_IntroCommon, Demo_Node) all match exactly, so the
  `GlobalScriptsArray[i] = GetGlobalScriptById(n)` indices are preserved.
- One spelling mismatch fixed: the binary registers
  "Trigger_Root_Mission" (double g) while the port registered
  "Triger_Root_Mission" at index 30. The string now matches the binary; the
  header/class name keeps the decompiled typo.
- Not checked: each script's parent type argument (`push <base>`), which the
  port currently sets to "Node" for the generic bodies.

## 128. Mesh vertex-layout audit (M3, 2026-12-07)

- The Linux draw path is FVF-based. `BindMeshArrays` decodes the canonical
  D3D element order (position/normal/diffuse/TEX1/TEX2) and its offsets match
  all 12 entries of `VertexBuffer::VertexDeclarations`; rows 10/11 are correct
  only if their extra 16 bytes per vertex are trailing (the FVF does not
  describe them).
- The four `IDirect3DVertexDeclaration9` objects built by
  `MeshBuffer_Dx9::CreateStaticVertexDeclaration` are never bound anywhere in
  this tree (and are compiled out on Linux). They are latent, not a live bug;
  their stream-0 offsets still line up, but multi-stream COLOR0 and
  COLOR1-vs-DIFFUSE cannot be expressed by the current single-stream binding.
- Potential issues found, all unproven in practice:
  `FillFromMesh` selects FVF index 7 (TEX2) when `TexCoordsLevel != 1` but
  writes only `TexCoordsLevel` UV sets, so a 0-UV mesh would leave 16 unwritten
  bytes per vertex; `glColorPointer(GL_BGRA, ...)` is D3DCOLOR-correct in memory
  but GL_BGRA is not universally accepted by `glColorPointer`;
  `DrawPrimitiveMesh` does not wrap XYZRHW draws in `PixelSpaceOrtho`.
- Not determinable from source: which FVF/stride layouts the authored
  intro/menu 3D models actually use (log the `ModelAsset` declaration match
  while running the intro).

## 129. Script parent-type audit (M6, 2026-12-07)

- Compared the `push <base>; push <name>` pair before all 399 `0x48A530`
  calls in `LoadScripts` with the port's constructor arguments.
- Result: the port passes `"Node"` for all 399, while the binary uses `Node`
  for 332 and 28 other engine types for 67 scripts (10 `Model`, 12 `Folder`,
  6 `PlaceHolder`, 4 `NodeSpatial`, 3 `Character`, 3 `MotionAnimSlot`, 2 each
  Camera/AnimLayer/Light/Sprite/Fog/TextBox/NodeLogical, and 15 singles such
  as `SoundEmitter`, `AnimSlot`, `Navigator`, `RigidBody`).
- No binary parent is itself one of the 399 script names, so include order
  cannot affect resolution; all 29 parent names have `EntityType` definitions
  in the port.
- Intro path unaffected: all eleven intro scripts use `Node` in the binary.
- The 67 mismatches are a Batch 14 fix (subagent_batch.md).

## 130. Re-registration decision memo (M6, 2026-12-07)

- `Scriptbaked::CalculateSize` is NOT idempotent: it overwrites
  `m_PropertiesBlocksTotal` but accumulates `m_ScriptSize`
  (`m_ScriptSize += m_PropertiesBlocksTotal`, then adds each property size) and
  calls `AssignScriptToEntity`, which creates a duplicate `EntityType` every
  time. Confirmed statically at `0x48AA60` (reads/writes `[esi+0x20]`).
- Consequences: (a) one-shot statics + cleared `ScriptsList` leaves the list
  empty on the second `LoadScripts`; (b) keeping `ScriptsList` alive is a
  use-after-free of `Property::m_Info` after `ClearGlobalProperties`; (c) re-running
  `Create()` (remove `static`) is the only option matching the binary, which
  allocates a fresh `Scriptbaked` per call (`0x7A8010`) and frees every entry in
  `ClearGlobalScriptList` (`0x48CAA0`).
- Recommended fix (Batch 14), all in one change: remove `static` from the 399
  `Create()` bodies; make `DataType::ClearScriptLists` keep the first 8
  fundamental types (`TypesList` truncation, matching `0x863320`) instead of
  clearing; decide `Scriptbaked` ownership before deleting entries. A
  `scripts_reinit_smoke` test (init -> clear -> init, comparing list sizes,
  per-name `m_ScriptSize` and `GlobalScriptsArray` bindings) is specified in the
  memo.
- Not applied yet: off the intro path and needs the test first.

## 131. Post-process / render-target slice map (M3, 2026-12-07)

- `CMD_RENDERTEXTUREDTRIANGLE` (28 ints: texture, 3 positions, 3 UVs, 3
  colours) has no submitter in the decompiled tree. The existing OGL
  `RenderTexturedTriangle` is the pixel-space shadow path (ortho, depth off),
  not a 3D equivalent; no bridge case exists.
- `CMD_DRAWBRIGHTNESS`/`CMD_DRAWSATURATION` (one float each): Dx9 uses
  ONE/ONE with REVSUBTRACT (b<1) or ADD (b>1), respectively DESTCOLOR/ONE for
  saturation. OGL has neither method nor bridge case, and the Linux
  FrameBuffer_Linux.cpp lacks the submitters.
- `CMD_DRAWVIGNETTE` reads `tex, intensity, rgb, shape, size` (7 ints; the
  decompiled executor omitted the texture). The native body at
  `0x45AE60-0x45BDAB` draws four textured quads with sin/cos-derived
  geometry/colour; the exact formula is not reconstructed.
- `CMD_SETRENDERTARGET` currently just skips its argument. Render targets need:
  a lazily created `Texture_OGL` per engine texture (engine textures have
  `m_Texture == nullptr` on Linux), an FBO + depth renderbuffer per size, a
  real display resolution separate from the viewport, and Y-orientation
  validation. Every draw command targets the current surface, and the
  PUSH/POP_RENDERTARGET state-stack entries should save/restore the FBO and
  viewport.
- The two OGL backend copies (`TOD1/GfxInternal_OGL.cpp` and
  `gfx/GfxInternal_OGL.cpp`) differ only in four diagnostic lines and must be
  kept in sync.
- Causal note: the blank menu is a script-driving problem, not missing render
  commands; these slices improve fidelity once the menu is populated.

## 132. _86B4B0 save/rewind map (M6, 2026-12-07)

- `_86B4B0` is a pre-write notification: it journals the old property value
  and marks the 2-bit "already recorded" slot. It never changes the value.
- Fixed the gate: the binary tests `Node+0x28 & (0x20000000 | 0x20)` = bit 29
  (`_29`) and `Volatile`, matching `_86B560`/`StoreScriptData`; the port tested
  `HasFragment`, which the constructor sets unconditionally, so `_86B4B0` was
  effectively a no-op.
- In the port both journals are inactive (`Scene::RewindBuffer2DataPtr` is
  only ever null and `SceneSaveLoad::m_SavedPlayMode` never leaves 0), so the
  function now correctly reduces to bit-marking. A no-op would not be safe:
  `SaveScriptPropertyData`, `_86B560` and `AddProperty` consume the bits.
- Open discrepancies in `_86AA10` (save journal, inactive today): the binary
  writes the value at base+4 (port: base+8), computes the end pointer as
  base+4+4*n (port: &buffptr[4*n]) and derives the block from `Id` bits 28-30
  (port: `m_Id.BlockId - 1`, always 0). Left for the save/rewind batch rather
  than guessed.

## 133. ListType::PerformOperation operations 3 and 9 (M6, 2026-12-07)

- Decoded from `0x8712F0` (jump table `0x8716E0`: 3 -> 0x87143B,
  9 -> 0x87161A, 0xB -> 0x871690).
- Case 3 (clear): for complex types call `elementsType->Delete(data + i*4)`
  for `i = 0, elementSize, ... < length`; then `list->length = 0`; the native
  trim (`FUN_008BD820`, a shrink-to-fit that frees excess capacity) is
  skipped because it does not change observable contents.
- Case 9 (push_back): native calls the SecuROM VM routine `0x1316A10` with
  `newSize = length + elementSize`; after it, `length` is re-read, so the
  contract is "grow capacity and set length = newSize". The element is
  `data + (length/elementSize - 1)*elementSize*4`, written with
  `elementsType->Clone(params, element)` (complex) or `FUN_00870510`
  (word-wise memmove). The port implements the length update and element
  write, and guards `newSize > capacity` because the growth protocol is
  VM-obfuscated.
- Container layout derived: +0x00 allocator, +0x04 holder (data at holder[1]),
  +0x08 length (dwords), +0x0C capacity, +0x10 flags.
- Refactored the 0xB word copy into `CopyWords` (same memmove).

## 134. DataType virtual matrix (M6, 2026-12-07)

- The save/restore path calls `GetSize`, `CopyAndAllocate`, `CopyNoAllocate`,
  `Clone`, `Delete` and `ReturnNew` on every parameter/property type.
  `RestoreFromBuffer` still has no caller, but `WriteScriptInformation` runs on
  every script wake.
- Many subclass bodies never reach the vtable because of `const`/parameter
  mismatches with the base declaration (`GetSize`, `Clone`, `Copy*`,
  `MakeFromString`, `IsReferenced` in List/Dict/String). This is a cheap class
  of bug separate from missing bodies.
- No tree has implementations for the List/Dict container copy/clone/delete
  virtuals; `StringType::Clone` is broken everywhere (allocates 45 bytes, copies
  nothing) and `StringType::CopyNoAllocate` is missing.
- Fixed the base copy: `DataType::CopyValue` now copies `size` DWORDs with the
  native backward/forward overlap handling (REA @4893C0,
  `ev_df719c665d492bcc65c092a10765abd15b8788f3c7e059677c1f6391edc91fda`,
  ported from the validated sibling commit 6c07fd6).
- Direct intro-menu blockers remaining: `StringType` clone/serialize and the
  List/Dict container virtuals; `StructType` already has `_87AE70`/`_87AE10`.

## 135. Fragment scene-tree linking trace (M5, 2026-12-07)

- Correction: `AssetManager::FindNodeById` searches the flat `m_NodesList`;
  linking the tree affects `Node::FindNode`/render instantiation walks, not it.
- Parent links are applied inline per `parent:Entity` property record through
  `CallPropertySetter` -> `Node::SetParent`; there is no separate link pass in
  the binary. `Node::SetParent` (`0x88E9A0`) also stores the property, breaks
  cycles, propagates position/quad-tree and inserts into the sibling list;
  `Node::Destroy` calls `SetParent(0)`.
- Identified defects in the port:
  1. `Fragment::ApplyFragment` passes only the 15-bit `m_Id.Id`; the binary
     passes `[owner+0x14] >> 8` (the block field is preserved).
  2. `FragmentAsset::ApplyFragmentResource` hardcodes block 1 when mapping
     owner id 0 (`(1 << 20)`), wrong for owners outside block 1.
  3. No buffered post-walk parent pass, so records that cannot resolve during
     the walk (nested fragments swap `m_EntityIdsMap`) are lost.
- Data check on the intro fragment: 102 create records and 102 parent records,
  parent-before-child ordering holds, all non-zero parents are themselves
  children.
- Planned fix (12.2): pass the composite owner id, drop the hardcoded block,
  buffer `(child,parent)` during the walk and re-apply after it, with
  debug-only tree invariants (reachable == created, no cycles).

## 136. Script-thread semantics batch: layout, buffer order, clocks (M6, 2026-12-07)

- Call-stack layout confirmed against the EXE: count +0x20, capacity +0x24,
  element data at [holder+4], element stride 0x14 with fields +0 node,
  +4 func, +8 current, +0xC param offset, +0xE local offset, +0x10 on-param
  offset. The std::vector model differs in ownership details, not element
  semantics.
- Serialization fixes (WriteScriptInformation/RestoreFromBuffer, native
  `0x48D07A`/`0x48EBA7`): write/read `m_SleepDeadlineMs` (+0x2C) before
  `m_FrameWaitUntil` (+0x30); write `Sleeping` before `SleepRealTime`;
  initialize the size accumulator from `4*count + 3`; return the computed
  consumed size from Restore; construct the parameter vector with reserve
  instead of 100 null elements (also in IsReferenced, whose loop was
  infinite without `++paramInd`).
- `CopyTo` no longer memcpy's std::vector internals and then clears the
  source (double free); it moves both containers before the raw copy, matching
  the native ownership transfer at `0x48F220`.
- Sleep gate fixed to the native UNSIGNED deadline comparison
  (`cmp [esi+0x2c],eax; ja`), so the -1 sentinel parks the thread.
- `EnqueueScriptMethod` (island `0x895CC0-0x895E26`) and `RunRestAndReset`
  (`0x48EDB4`) reset `m_FrameWaitUntil` (+0x30), not `m_SleepDeadlineMs`.
- Clocks: `Scene::Update` on Linux never advanced RealTimeMs/GameTimeMs/
  NextUpdateTime. Added a documented port-side advance from the monotonic
  timer (native `0x8974FD`/`0x897E41`); the faithful driver remains open.
- Caller contract confirmed across 6,236 call sites: -1 pops the frame,
  1 returns, 0 continues.

## 137. Script parent types corrected (M6, 2026-12-07)

- Implemented the §129 fix: 67 script headers now pass their real engine base
  type instead of "Node". Histogram applied: Folder 12, Model 10, PlaceHolder 6,
  NodeSpatial 4, Character 3, MotionAnimSlot 3, and 2 each for
  Camera/AnimLayer/Light/Sprite/Fog/TextBox/NodeLogical plus 15 singles.
- Verified by the script-wide histogram: 323 inline `Node` registrations plus
  the 9 dedicated subclasses whose constructors also pass `Node` = 332, i.e.
  exactly the binary's Node count; all other bases match §129.
- Build passes (191 objects). All 29 parent EntityTypes are registered in
  KapowEngineClass::InitEntitiesDatabase before LoadScripts runs.
- The intro path is unaffected (all eleven intro scripts are `Node`).

## 138. IntroMain Handler_7273E0 state map (M6, 2026-12-07)

- 0x7273E0-0x7276F5, frame 0x3C + four saved registers; 11-state jump table
  at 0x727900. `esi` = thread, `edi` = node->m_Parameters, `ebx` = frame
  parameter array, `ebp` = current call-stack node (reused as row height).
- Shape: state 0 adjusts 4 stack slots and triggers (0x52,0xaa) with
  {params[0x27], element->_869E80(0x13)}; state 1 triggers (0x53,0xab);
  state 2 lays out up to 10 rows, triggering (0x4A,0x10C) three times per row
  and (0x51,0x113), comparing a fixed-point time against row height*1024 and
  bailing through StoreMethodInformation(Handler_7273E0,-1,Proc_726E80,
  node,0xA3BD88); states 3-4 convert the remaining time to a formatted number
  via 0x485E20("%i") and trigger (0x46,0xD1); state 5 sets the textbox slot and
  calls the 0x7227F0 VM thunk on IntroCommonScriptNode; state 6 sleeps
  (`SetSleepTime(-1,false)`) and returns. States 7-10 are wake-up tails.
- Cleanup drops the 4 slots and pops the frame; tail pattern is the standard
  -1 cleanup / 1 return / 0 continue.
- Blocked for porting: 0x485E20 formatter, the 0x7227F0 VM target, the
  DAT_00A3BD88 symbol, and whether TriggerScript writes outputs back into the
  passed argument blocks (inferred).

## 139. IntroMain Handler_726440 state map (M6, 2026-12-07)

- 0x726440-0x726D3A, frame 0x20 + four saved registers; 23-state jump table
  at 0x726D3C. `edi` = thread, `ebp` = current call-stack node,
  `esi` = node->m_Parameters, `ebx` = frame local slot.
- State 0 adjusts one slot, reads the region (`tBuiltin->GetRegion`), fetches
  property 0x945 and the list(entity) element at `stride*params[0x17]`, then
  triggers (0x52,0xAA) with `{params[0x27], element->_869E80(region==0?0x12:0x15)}`.
  Region 0 continues at state 1, otherwise state 2; both then trigger
  (0x53,0xAB) and wait one frame (state 3 sets +0x30 = frame+1 and returns).
- States 4-13 run the (0x44,0x106) / (0x4E,0x110) / (0x51,0x113) /
  (0x4A,0x10C) retry loop, set textbox slots 0-5 from list elements, and call
  the 0x7227F0 VM thunk on `params[0x20..0x22]`; states 9 and 13 publish
  StoreMethodInformation(...Handler_725980 / Handler_726440...); states 14-22
  end with `SetSleepTime(0.2f,false)` at state 0xF or 0x15.
- Resolved: `0xA3BD88` = cached `ScriptDatabase::GetGlobalScriptById(0x9a)`
  (written at 0x7A74E4), the `a5` argument of StoreMethodInformation.
- Blocked for porting: the 0x7227F0 VM target (unknown); 0x722810 is the
  already-ported SetupCtrlbone.

## 140. IntroMain Proc_726E80 state map (M6, 2026-12-07)

- 0x726E80-0x7271D6, frame 0x10 + four saved registers; 11-state jump table
  at 0x7271E0. `esi` = thread, `ebp` = current call-stack node,
  `edi` = node->m_Parameters, `ebx` = frame local slot (recomputed after calls
  that can reallocate the stack).
- State 0 picks a random language-row index (`Rand_integer`, max =
  list(entity) length/stride), stores it in params[0x2b], reads property 0x945
  (CurrentCtrl) and triggers (0x53,0xAB). States 1-5 find "LoadingTB"
  (0x9C61CC), trigger (0x48,0xD3), fill its text slot from a list element
  (`_869E80(0xF)`), call the 0x7227F0 VM thunk, then trigger (0x46,0x120) and
  global 0x11E on the selected element. State 6 waits one frame; states 7/8
  request "/data/overdose_the_game/overdose.scene" (0x9C61A4) and sleep;
  9/A unwind.
- Corrections: the list stride here is `[GlobalScriptsArray[65]+0x24]`
  (`list(entity)`), not `[81]`; `_86B4B0(0x28)` takes 0x28 as its argument.
- VM-blocked: 0x7227F0 (slot 0x12B0910 -> .securom 0x1317290).

## 141. s_language layout and script string representation (M6, 2026-12-07)

- A script `string` value in a parameter buffer is one dword: a `char*`
  (`StringType::ReturnNew` writes one NULL dword, `Delete` frees `*(char**)`).
  The 16-byte `String` class is metadata only.
- Resolved the L4c contradiction: `L4c` always holds the s_language buffer
  pointer. `mov 0x58(%esp),%ecx` executes with three pushes outstanding, so it
  addresses the same slot but LOADS its value (the buffer pointer); the write
  goes to buffer[0], not to the slot.
- s_language layout (5 dwords, 20 bytes): +0x00 LanguageName (string),
  +0x04 Language (integer), +0x08 Flag (entity), +0x0C TextB (entity),
  +0x10 LanguageCode (string). The port's `MenuLanguageRow` was 4 dwords; it
  now has all five fields.
- Fixed `StructType::_87AE10`: native `0x87AE4B-0x87AE56` releases the pointer
  stored in the slot (`mov (%ecx),%edx; push edx`), while the port passed the
  slot address itself (leak + invalid free).
- Open: `StructType::Clone` is not overridden, so `PerformOperation(9)` on
  list(s_language) may shallow-copy the struct and double-free; the real
  `StringType::Clone` body is a SecuROM VM thunk (0x1312880); the
  English/Italian/Spanish code strings are inferred from the .rdata table.

## 142. Script-value formatter 0x485E20 (M6, 2026-12-07)

- 0x485E20 is the real formatter (not a thunk), 0x485E20-0x4861CE, cdecl
  variadic: `char* fmt(const char* format, ...)` returning a heap string that
  the caller frees with ReleaseMemory(ptr,0). Inline SecuROM stub at
  0x485E2D obscures only the prologue.
- Grammar: literals copied; `%%` emits "%%" (observed quirk); `%[width][.prec]`
  packs `(width<<16)|precision`; each conversion consumes a `(DataType*, value)`
  pair. Value sizes: i/t/s/z/e/l/d = 4, n = 8 (double->float), v = 12, q = 16,
  x = 4 (sprintf "%x"). The DataType performs the text via
  `PrintFormattedValue(out, &value, packed)` at vtable+0x14 (single-destructor
  MSVC layout).
- `%i` -> IntegerType::PrintFormattedValue (0x8643B0, "%d" or "%%%dd"); `%s` ->
  StringType::PrintFormattedValue (0x87A810, not declared in the port header,
  internals not fully reversed).
- Result ownership: the accumulator String is duplicated to the heap by
  0x488290(..., allocator 0).
- A C++ sketch is in the analysis; implementation belongs to Batch 4.3.

## 143. FormatScriptValue implemented; 4.3 blocked on Clone (M6, 2026-12-07)

- Added `FormatScriptValue` (the 0x485E20 formatter) at file scope in
  ScriptDatabase.cpp so the function-scope script headers can call it: literal
  copy, `%%` quirk, width/precision packing, (DataType*, value) pairs with the
  observed value sizes, `%x` accumulator assignment, and a heap result owned by
  the caller.
- It is unused until the six language-entry blocks are ported, hence a
  -Wunused-function warning (not an error).
- 4.3 (consolidate FUN_00723E70, wire State_727210) is blocked: the language
  entries call `StringType::Clone` (real body is a SecuROM VM thunk at
  0x1312880; the port's body is a decompiler artifact) and
  `list(s_language)->PerformOperation(9)` relies on `StructType::Clone`, which
  is not overridden (shallow copy / double-free risk, §141). Guessing either
  would be unsafe; they need VM deobfuscation or a documented behavioural
  reconstruction.

## 144. Fragment scene-tree linking implemented (M5, 2026-12-08)

- Fragment::ApplyFragment now passes a composite owner id
  `(m_Id.Id & 0x7FFF) | ((m_Id.BlockId & 7) << 20)` (the port's convention),
  and FragmentAssetResource keeps the owner's real block for id 0 instead of
  forcing block 1. Scene::Reset used the same 15-bit id and was updated too.
- Added a buffered post-walk parent pass: each `parent:Entity` record buffers
  `{childId, rawParentId}` (the raw id is buffered because nested fragments
  swap m_EntityIdsMap), then one deterministic pass re-resolves with
  FindEntityById and calls SetParent, skipping nulls, self-links, correct
  links and cycles. The inline setter call is unchanged.
- `TOD_TREE_CHECK=1` dumps BFS invariants. On the real intro fragment:
  `TREE_CHECK 'OverdoseIntro.scene' created=102 visited=102 unreachable=0
  maxdepth=6 cycles=0 links=102` (twice, both apply passes).
- Verified: build passes, tod_smoke runs, and `tod_native --engine` with
  TOD_NO_MOVIE reaches `Game init complete!` (~98 s).
- Not yet exercised: a nested fragment that actually swaps the id map (the
  second-block probe is still the next step).

## 145. Script re-registration fixed (M6, 2026-12-08)

- Removed the one-shot `static` from all 399 `Create()` bodies (390 generic +
  9 dedicated subclasses), so each LoadScripts() allocates and registers fresh
  Scriptbaked instances, matching FUN_007a8010.
- `DataType::ClearScriptLists` now truncates TypesList to its first 8 entries
  (the fundamental types created in InitScriptTypes) instead of clearing it,
  matching the native type-list clear at 0x863320. Guarded by size > 8.
- Added `--script-selftest` to tod_native: it runs init/load, snapshots
  ScriptsList/TypesList sizes, every script name and m_ScriptSize and ten
  GlobalScriptsArray bindings, clears, re-runs, and compares. Result: all 14
  assertions PASS (399 scripts, 574 types, 0 per-name size mismatches, all
  bindings preserved), exit 0.
- Not changed: Scriptbaked ownership/deletion (destructor contract unknown), so
  re-init leaks the old instances and dropped EntityTypes by design.

## 146. FBO render targets implemented (M3, 2026-12-08)

- Added `RenderTarget_OGL` (FBO + RGBA8 colour attachment + 24-bit depth
  renderbuffer, completeness check, lazy creation) in gfx/Texture_OGL, plus
  `Texture_OGL::BindAsRenderTarget/UnbindRenderTarget/FramebufferHandle`.
- `GfxInternal_OGL::SetRenderTarget(void*)` binds the FBO or framebuffer 0 and
  restores the display viewport; `m_DisplayResolution` is now separate from
  `m_ViewportResolution`.
- The bridge handles `CMD_SETRENDERTARGET` (lazily creating the Texture_OGL)
  and saves/restores framebuffer binding, viewport and resolution for
  `CMD_PUSH/POP_RENDERTARGET`.
- Validated: build passes (191 objects); `gfx_smoke` reports
  `FBO ok (handle=1, colour=2)` on Mesa software GL; tod_smoke runs.
- Unknown: Y orientation (not flipped; GL bottom-left vs D3D top-left),
  depth/stencil format, FBO recreation on texture size change, and render
  target leaks when the owning engine Texture is destroyed.

## 147. MenuBuilder slice verification (M6, 2026-12-08)

- Independently re-derived all 17 ported MenuBuilder_* slices from the
  assembly and .rdata. Three defects found and fixed:
  1. `MenuBuilder_InputCtrlChildren` searched "InputCtrl"; the binary loads
     `0x9C6108` = "Textboxes" (0x9C6114 "InputCtrl" belongs to slice 1).
  2. `MenuBuilder_TriggerScripts` has five targets, not six: the binary has
     five `TriggerScript` calls (0x725770-0x725828) over params
     [0x20],[0x21],[0x22],[0x25],[0x26]; params[0x27] is the argument.
  3. `MenuBuilder_FindXboxButtons` names were reversed: the binary order is
     Xbox_A/0x20/0x8c, Xbox_B/0x21/0x90, Xbox_Continue/0x22/0x94,
     Xbox_FreeBlocks/0x23/0x98.
- All other slices PASS: parameter indices, method ids, script pairs, floats
  and globals re-derived clean.

## 148. Post-process overlays implemented (M3, 2026-12-08)

- `RenderTexturedTriangle3D` (CMD_RENDERTEXTUREDTRIANGLE): 3D variant using the
  current modelview/projection, stage-0 texture, GL_TRIANGLE_FAN, per-vertex
  colour/UV, restoring the previous binding and enables. The bridge case reads
  the 28-int layout in push order. No submitter exists in the tree.
- `DrawBrightness`/`DrawSaturation` (CMD_DRAWBRIGHTNESS/SATURATION): save and
  restore the actual GL blend equation/factors and blend/depth/lighting/texture
  enables, draw two full-viewport triangles, ONE/ONE (brightness) or
  DST_COLOR/ONE (saturation) with REVSUBTRACT/ADD per value. Bridge cases and
  the missing FrameBuffer_Linux submit functions added.
- Validated: build passes; gfx_smoke with TOD_BRIGHTNESS/TOD_SATURATION runs
  both branches and logs the restored blend state
  (`blend disabled, GL_FUNC_ADD, ONE/ZERO`); tod_smoke runs.
- Unknown/left: CMD_DRAWVIGNETTE is still unhandled (native geometry not
  reconstructed); visual output and triangle-fan winding are not exercised;
  the alpha blend equation is not separately saved.

## 149. Save/rewind journal map (M6, 2026-12-08)

- `m_SavedPlayMode` (SceneSaveLoad+0x30) is transient during a save/rewind
  flush: 4 (mode 4, in-memory undo) or 3 (rewind, when arg2 != 0), then back to
  2 (paused) on completion/failure; reset to 0 on scene reset. No write was
  found in LoadSavePointData.
- Per-mode `GetEntityDataBuffer`: mode 2 -> field_0 for block 1 only; mode 3 ->
  end of m_RewindDataBuffer; mode 4 -> inside m_SaveInfo_1 transaction buffer.
  `SaveEntityToDataBuffer` stages into the rewind buffer and, once >= 8 KiB
  (0x12AF038 = 0x2000), deflates it to the savepoint.
- Concrete port deviations found:
  1. SceneSaveLoad ctor stores the 0x96000 TransactionBuffer in m_SaveInfo_1
     (+0x48); the binary stores it in m_SaveInfo (+0x04).
  2. Node journal callers pass the 15-bit m_Id.Id; the binary passes the full
     id word shifted right 8.
  3. `_86AA10` header/value/end-pointer math and `StorePropertyData` header
     differ (§132 and here).
  4. EntityId::BlockId is modelled at bits 23-25, but serialization reads it
     from bits 28-30 (`(m_Id>>16)&0x7000`).
  5. CompressAndWriteSaveData, LoadSaveInformation and UncompressSaveDataBuffer
     are declared but not defined; LoadSavePointData/ResetGame/_874940 are
     stubs.
- Tier-1 plan: reconcile the id/header packing, fix the ctor, implement
  GetEntityDataBuffer/SaveEntityToDataBuffer faithfully, then the save/load
  file path and the replay consumer (RestoreFromBuffer). First milestone: an
  in-memory mode-4 save -> load of one scripted node's thread snapshot.
- VM-protected and unknown: GetEntityDataBuffer (0x873BA0), _874940,
  SaveScriptThreadData, and parts of the replay chain.

## 150. Script checksum reconciliation (M5/M6, 2026-12-08)

- Re-derived both checksum loops (properties 0x873440, commands 0x871DD0) and
  the CRC (0x4657C0): CRC starts at 0, bits are consumed LSB-first, polynomial
  0x04C11DB7, no final XOR, and four zero salt bytes are appended. The message
  per entry is `LE32(index) + strlen(name:type)` with no NUL or separator.
- The algorithm was validated exactly: inverting the salt from the 711-entry
  gate 0xE99606BA, then feeding the 5283 database.bin entries with indices
  711..5993, reproduces the loaded gate 0x65C37710 exactly. This also proves
  database.bin is byte-consistent with the shipped data.
- The database side is faithful: properties.txt == database.bin, and the
  port's 711 runtime entries equal kCanonicalBuiltinProperties with 0 string
  differences. Therefore the discrepancy is entirely in the 711 built-in
  entries' content or order (kCanonicalBuiltinProperties differs from the
  native runtime list).
- The 10,000-byte cap covers only 406/711 entries; removing it gives
  0x077BFC27, still not the native value, so the cap is not the only cause.
  The cap is a workaround for allocator starvation, not native behaviour.
- Ruled out (bounded): one adjacent swap, one deleted entry, simple orderings,
  and index-offset shifts. Arbitrary multi-entry/reordering differences remain
  unsearched.
- Next: recover the native built-in registration order (InitEntitiesDatabase
  is virtualised) or make the uncapped checksum allocation-safe; then diff and
  correct the canonical list. The mismatch is currently benign for gameplay.

## 151. Texture-stage and lighting parity (M3, 2026-12-08)

- OGL backend now has real sampler address-mode mapping (wrap/clamp/mirror/
  border), stage-0 texture-coordinate scroll, an 8-entry scene-light registry
  with `ToggleLight`/`GetLightStatus`/`RemoveLightFromScene`, and a real
  reflection-map environment stage (GL_TEXTURE_GEN_S/T + GL_REFLECTION_MAP on
  stage 1, scoped to the draw and restored).
- Bridge: CMD_SETTEXTUREADDRESSMODE, CMD_SETTEXTURESCROLL and stage-1
  CMD_SETCURRENTTEXTURE implemented; the §124 stack now captures/restores
  FILTER, MIPMAPPING, MIPMAPBIAS, TEXTUREADDRESSMODE, ENVIRONMENTMAP,
  ENVIRONMENTMAPCOEF and ENABLELIGHT (the pop re-applies ToggleLight with the
  saved status instead of discarding the pointer).
- Validated: build passes (191 objects), tod_smoke no crash, gfx_smoke FBO ok,
  and a throwaway harness passed 16/16 checks for the new state APIs and the
  light registry.
- Unknown/not validated: rendered parity. The documented TOD_LIGHT capture
  needs an Overdose.scene fixture that is not in the workspace; the Dx9
  ToggleLight is itself a stub and m_SceneLights is never populated, so
  ambient-vs-directional parity cannot be checked. The envmap stage is not
  exercised because all compiled texture submits use stage 0.

## 152. Entity-type graph audit (M6, 2026-12-08)

- The real InitEntitiesDatabase body is a SecuROM stub chain starting at
  0x12E6A00 (0x93C950 is only a jmp stub, already marked missing). Traced by
  following its push-return/jmp pattern and validated by content: Entity,
  GetProperty("block_id:integer"), Node, then every type Register in order,
  ending with the checksum/size getters.
- All 65 port EntityTypes match the binary exactly: same list, order, names
  and parents (Node/NodeSpatial/NodeLogical/Camera/Model/Folder/Scene/...,
  MotionAnimSlot<-AnimSlot, MotionLayer<-AnimLayer, OverdoseVehicle<-RigidBody,
  TextBox<-Sprite, RealtimeFolder<-Folder, placeholders<-PlaceHolder, ...).
  Mismatch list is empty.
- InheritFrom/PropagateProperties mechanics and ordering match the binary
  (parent first, own scripts/properties override), and AssignScriptToEntity
  sets Script before propagation.
- No fix needed. The remaining intro/menu risks are elsewhere: property-table
  content/order (§150), the unported script tick, and fragment scene linking.
- Not exhaustively checked: per-type property sets (unknown).

## 153. Clone bodies reconstructed (M6, 2026-12-08)

- `StringType::Clone` now has the base signature (`const int*, int*`,
  override) and a reconstructed deep copy: null source -> null destination;
  otherwise allocate strlen+1 and copy. `to` is write-only (callers Delete it
  first or pass uninitialised storage) and pairs with Delete's delete[]. The
  native body is SecuROM VM code at 0x1312880, so this is invariant-derived.
- `StructType` now overrides ReturnNew/Delete/Clone, wired to _87AE70/
  _87AE10/0x87AD80. `StructType::Clone` allocates m_TotalSize words, stores the
  pointer through `to`, and field-wise clones into it; it never reads or frees
  `to`. The native vtable at 0x9C7768 confirms slot 4 is 0x87AD80 (a real
  override, contrary to the earlier shallow-copy assumption).
- Call-site invariants (derived from 0x489F3F, 0x87161A, 0x871690, 0x87189A,
  0x87ADF5, 0x868AD2): `to` may be uninitialised or dangling; `from` is live and
  may hold null for strings; both sides are later deleted, so the copy must be
  independent.
- Still open: ListType/DictType Clone signatures still do not override (their
  bodies are stubs anyway), and the native String clone internals remain
  unknown.

## 154. Skinning and particle map (M3/M6, 2026-12-08)

- Skinning: the native path is CPU software skinning (`SWSkin` at 0x462690
  blends position+normal from a 255-entry bone palette filled by
  `SetBoneMatrix` at 0x44F640), then a 0x112 (XYZ|NORMAL|TEX1) indexed draw.
  The port discards CMD_SETBONEMATRIX, treats character-render commands as
  no-ops, and draws skinned meshes rigidly per pivot; no skin weights reach the
  renderer (ModelAsset builds a plain MeshBuffer with m_Mesh=nullptr).
- Proposed: OGL bone palette + CPU SWSkin into a 32-byte vertex scratch, then
  the existing DrawIndexedMesh; populate weights in ModelAsset.
- Particles: the OGL backend has no particle state and the bridge has no
  particle cases, so any particle command hits default and ABORTS the rest of
  the render list (highest-risk gap). The emitter (`ParticleSystem::Render`
  is empty in source; 0x8E9BB0/0x4256B0 real in binary) is unported;
  EndParticleSystem is VM-protected and RenderParticle's source body is a stub.
- Ranked: (1) parameter-consuming bridge cases for all particle commands,
  (2) skin data + CPU skinning, (3) OGL RenderParticle, (4) the emitter.
- Neither subsystem is needed to reach the 2D menu (inferred); skinning matters
  for the first level and animated menu previews.

## 155. Build/CI/patch hygiene checkpoint (2026-12-08)

- Clean configure + full rebuild: PASS, 191 object files, 202 targets, 0
  errors. ~24.8k warning lines (dominated by -Wignored-qualifiers,
  -Wconversion-null, unknown DirectXMath pragmas, -Wunused-function), repeated
  per translation unit.
- The regenerated scaffold patch (503 tracked-file diffs) applies cleanly to a
  pristine 47d5832 checkout (`git apply --check` exit 0).
- Mirror audit: all untracked Linux files matched scaffold except
  platform/linux/File_Linux.cpp (scaffold 873 lines vs TOD_tools 216). Since CI
  builds from the scaffold copy, the scaffold version is canonical: synced it
  into TOD_tools, rebuilt (pass) and ran the engine, which still reaches
  `Game init complete!` (~96 s). No regression.
- CI: the five latest runs are successful; the latest is for the pushed
  checksum-docs commit. Annotation: actions/checkout@v4 Node 20 deprecation.
- Smoke: timer/audio/gamepad PASS; tod_smoke TIMEOUT (interactive by design);
  pcm/stream/video/movie SKIP (require media arguments).

## 156. Particle commands no longer abort the render list (M3, 2026-12-08)

- Added bridge cases for CMD_SETAXISALIGN, CMD_SETPARTICLE,
  CMD_BEGIN/ENDPARTICLESYSTEM, CMD_SETPARTICLESIZE/ORIENT/ALIGN/COLOR/OPACITY
  and CMD_RENDERPARTICLE, consuming exactly the pushed parameter counts
  (1/1/0/1/1/4/1/1/1/3). They are no-ops until OGL particle rendering exists,
  but a particle list now continues instead of hitting the default abort
  (Batch 11's highest-risk finding, §154).
- Build passes (191 objects); tod_smoke unchanged.

## 157. CtrlboneArgs call-site model corrected (M6, 2026-12-08)

- Verified from 0x514749: it reads +0x00 (generic value -> PerformOperation
  param 0), +0x04 (FindNode name), +0x08 (-> buffer+0x1C), +0x0C (-> buffer+0x20).
  The port's CtrlboneArgs layout and SetupCtrlbone body are faithful.
- But FUN_00723E70 is `(ScriptThread*, int* outFlag)` at both call sites
  (0x727222 State_727210, 0x7258F7 0x7258A0), with exactly two pushed dwords.
  Inside the function only m_Node is written before each SetupCtrlbone call;
  m_Name therefore points at the argument struct's own bytes and m_Value8/C are
  adjacent caller-frame words. FindNode cannot match, so no ctrlbone record is
  appended.
- §105's mapping (name/value8/valueC = the function's 2nd-4th arguments) is
  not supported by the binary. The eight fully-initialised 0x514740 calls in
  0x5148B0 (skeleton bones "Head"/"Neck"/...) are the only intended examples.
- Port change: MenuBuilder_InputCtrlChildren no longer takes the phantom
  name/value8/valueC parameters and omits the call as behaviourally equivalent.
- The out-flag at arg1 is the `*outFlag = 1` written by the final block
  (already ported in MenuBuilder_FinalTwoStickLookup).

## 158. Six language-entry blocks ported (M6, 2026-12-08)

- Added `MenuBuilder_LanguageEntry` and `MenuBuilder_LanguageEntries`
  (0x723FC8-0x724BD8). Override path (params[k] != 0): free/set/Clone the
  LanguageName, set the language index, find the flag node, format
  "Textbox%i" via FormatScriptValue, free/set the temporary name, find the
  textbox, free/set/Clone the LanguageCode, increment the counter,
  `_86B4B0(0x11)`, then `list(s_language)->PerformOperation(9, {row, params[0x14]})`.
- Constants: params 3..8; names English/French/Italien/German/Spanish/Danish;
  indices 0..5; flags FlagEnglish..FlagDanish; codes uk/fr/it/de/es/dk (the
  three tail-jump codes remain inferred from the .rdata table).
- Fallback path (params[k] == 0) performs the two node lookups only; its
  SetupCtrlbone call is under-initialised and cannot match (§157).
- `ScriptDatabase.cpp` also includes StringType.h at file scope.
- Still open in Batch 4.3: consolidate the slices into one MenuBuilder with
  the binary's control flow (including the 0x724C9A-0x724CCE gap) and wire
  State_727210.

## 159. MenuBuilder consolidated and State_727210 wired (M6, 2026-12-08)

- Added `MenuBuilder(t, outFlag)`: calls the slices in binary address order
  (Init, InputCtrlChildren, LanguageEntries, SelectLanguage, gate at
  0x724CC8, LanguageTextboxLoop, FlagSelectionSprite, FindLanguageNodes,
  VinetteSprites, PositionLanguageTB, ApplyLangArtChildren,
  FindControllerNodes, LoadScreenLoop, StringDBLoop, FindTextboxes,
  FindXboxButtons, TriggerScripts, FinalTwoStickLookup) and then the shared
  exit block. Gates are only where the binary has them; the void helpers have
  no trailing gate.
- Documented gaps: the 0x724C9A-0x724CCE GetScreenSize block is skipped (its
  results were not used by the following loop), and the out-flag slot is
  zero-initialised in the port while the binary reads it uninitialised.
- `State_727210` now calls MenuBuilder and, when the flag is set, does
  StoreMethodInformation(ThreadMain, 0, Proc_725920, savedNode,
  GetGlobalScriptById(0x9a)) then DecreaseStateMessageCount - matching
  wrapper 0x48CE10 (second field 0).
- Required a file-scope `#include "BuiltinType.h"` in ScriptDatabase.cpp:
  including it inside LoadScripts created a local BuiltinType whose
  GetSystemLanguage had no definition (link error).
- Validation: build passes (191 objects), tod_smoke runs, and the engine
  probe (TOD_NO_MOVIE, 180 s timeout) runs without crashing (exit 124) with
  the builder path executing. Whether the menu now displays was NOT verified
  headlessly.

## 160. Intro->menu capture probe (M6, 2026-12-08)

- Ran `tod_native --engine` with TOD_NO_MOVIE and TOD_SCREENSHOT/…_2
  (offscreen video + software GL), capturing frames 60 and 300 to PPM. The
  run reached `Game init complete!` (130 s) and exited only on timeout.
- Both captures are byte-identical in content: 1.35% non-black, mean RGB
  (2.0,1.6,1.2). An ASCII downsample shows a rectangular UI outline plus small
  marks, i.e. a sparse HUD/textbox frame, not a populated menu.
- Conclusion: the consolidated MenuBuilder runs without crashing, but the
  menu does not display yet. Batch 6's acceptance criterion is NOT met.
  Next: trace which script/state after init should populate the menu and
  whether the cutscene must play first (TOD_NO_MOVIE may skip a required step).

## 161. Regression matrix (M6, 2026-12-08)

- tod_smoke: timeout 124 (interactive loop by design)
- timer_smoke, audio_smoke, gamepad_smoke: PASS (rc 0)
- gfx_smoke (offscreen/software GL): timeout 124 after `FBO ok`
- pcm_smoke, stream_smoke, video_smoke, movie_smoke: rc 2 (require media
  arguments; no designated fixtures in the workspace)
- `tod_native --script-selftest`: PASS (399 scripts, 574 types, 0 size
  mismatches, all sampled bindings preserved)
- Engine fixtures (TOD_SCRIPT_*, TOD_LIGHT, TOD_SHADOW, TOD_ENVMAP,
  TOD_NOISE) were not run this round: each is an ~130 s engine run and some
  need scene content; the two engine probes run today both exited only on
  timeout.

## 162. Movie path prefix mismatch (M6, 2026-12-08)

- Observed in a TOD_SCRIPT_TRACE run: MoviePlayer::OpenMovie requests
  "/data_pcequences/cutsequence_final/..." for the intro/attractmode/deadline/
  sci movies, then the engine tears down and no menu scripts run.
- Cause (derived): the .main data stores those movie names as
  "/Cutsequences/..." (found in blocks.naz), while
  AssetManager::GetPlatformSpecificPath does `strcat(buff, res_dir + 5)`,
  assuming a "/data" prefix. Stripping five characters from "/Cutsequences/"
  yields "equences/". The videos00.naz entry is actually
  "data/cutsequences/cutsequence_final/...".
- Experiment: guarding the strip with `strncmp(res_dir,"/data",5)==0` caused a
  SEGFAULT (exit 139) in the next engine probe during scene/light setup, so it
  was reverted. The crash may be a second bug exposed by a now-matching lookup,
  or the changed path may resolve to wrong data - not yet determined.
- Next: establish the canonical path mapping (case, "/data" vs "/data_pc") and
  investigate the crash before touching this code again. Do not blindly change
  the +5.

## 163. Intermittent engine segfault is a Mesa/EGL crash (2026-12-08)

- Reproduced the segfault (exit 139) on the UNMODIFIED build, so it is not
  caused by the path experiments of §162 (those were reverted).
- gdb backtrace: SIGSEGV inside libgallium (Mesa 25.2.8) called from
  driCreateNewScreen3 <- libEGL_mesa <- SDL2 <- Platform_Linux::CreateWindow
  <- Platform::Platform <- KapowEngineClass::Init. It is a software-GL/EGL
  driver crash in this headless environment, not game or port code.
- Consequence: full `--engine` runs are not a reliable validation gate here;
  prefer build + smoke + targeted unit tests, and treat engine runs as
  best-effort.
- The movie path prefix mismatch (§162) remains open and benign for the
  bootstrap (the intro falls back to a known-good path).

## 164. Save/rewind Tier-1 implemented (M6, 2026-12-08)

- SceneSaveLoad ctor now matches 0x874510: the 0x96000 TransactionBuffer lives
  in m_SaveInfo (+0x04), m_SaveInfo_1 (+0x48) stays null, and +0x30/+0x38/+0x3C/
  +0x40 are zeroed.
- Added Entity::GetCompositeId() (index | (block&7)<<20) and used it at the 12
  journal call sites instead of the 15-bit id. A TODO records the binary's
  bits 28-30 block observation; the EntityId bitfield was deliberately not
  changed.
- Reconstructed GetEntityDataBuffer for modes 2/3/4 from §149 and the
  SaveEntityToDataBuffer consistency (the native body is VM-protected).
- The round-trip self-test also exposed two serialization bugs, now fixed:
  WriteScriptInformation advances past the stack-size dword before parameter
  payloads, and RestoreFromBuffer's returned size includes it.
- `--save-selftest` passes all 17 assertions (ctor layout, modes 2/3/4, outer
  play-mode guard, sleep/frame/sleeping/flags/call-stack/stack-size/serialized
  size round-trip); `--script-selftest` still passes; tod_smoke runs.
- Unknown/deferred: GetEntityDataBuffer body (VM), _874940, compression, and
  the bits 28-30 vs 23-25 id encoding.

## 165. Intro scripts are never dispatched (M6, 2026-12-08)

- Ran the engine with SDL_VIDEODRIVER=dummy (avoiding the Mesa EGL crash, §163)
  and TOD_SCRIPT_TRACE. The run reaches init and exits only on timeout, but
  there are ZERO traces from IntroMain or IntroInputCtrl state handlers.
- Since State_727210 now performs real work when called, the absence means the
  IntroMain script thread is never invoked at all - the menu scripts do not
  run, which explains the empty menu. This is the next core M6 problem:
  find how IntroMain is triggered from scene data and why no thread is created
  or ticked.

## 166. Intro scripts run: five root causes behind the menu path (M6, 2026-12-08)

Follow-up to §165. Tracing `TOD_SCRIPT_TRACE` + gdb + objdump of the reference
EXE found a chain of independent defects; after fixing them the engine runs the
intro script state machine for 200+ frames without crashing (it used to die in
the first `MenuBuilder`).

1. **Missing method registration** (`init_IntroCommon`, observed 0x722440):
   the ctor must do `field_60 = 0x721D70` and
   `AddMethod(0xAD, 0x721D70, 0x722410 = ThreadMain)`. Without it `Scene::Start`'s
   `start` (0xAD) trigger never created the IntroMain thread.
2. **List values were never constructed** (`ListType::ReturnNew` was a stub
   returning null). Every list-typed script property therefore held
   uninitialised heap words; `IntroMain`'s `list(s_Language)` parameter at
   byte offset 0x50 was garbage and `PerformOperation(3)` crashed. ReturnNew
   now allocates the native empty-list shape (5-dword header, 2-dword holder,
   holder[1] = element data), and Delete/Clone plus case-9 growth are
   implemented. Growth is the obfuscated native 0x48F110; the port uses a
   plain doubling allocation with the same observable semantics.
3. **`String` short buffer was 1 byte** (`StringsPool`): the decompiled
   `m_ShortStr` is a single char, but every writer stores up to 4 bytes at
   `&m_ShortStr` (`strcpy_s(..., m_Length + 1)` for `m_Length < 4`), spilling
   into adjacent stack objects. That corrupted formatted node names
   ("T?tbox1"). Added a 3-byte tail and made the grow/clear paths use 4 bytes.
4. **`StringType::Clone` skipped in-place clones**: the menu builder assigns a
   literal and then clones the same slot (`from == to`). The old early-out
   left the literal in place, so the later release freed read-only data.
   The source is now read before the destination is written.
5. **`StructType::_87AE10` treated the value slot as the struct buffer**:
   the native (observed 0x87AE10) dereferences its argument
   (`mov (%ecx),%edx`), deletes the fields at that buffer and releases it.
   The port deleted fields at the slot address and released `*buffer`, which
   aborted in `MenuBuilder_Exit`. It now loads the buffer from the slot and
   clears the slot.

Also: `MenuBuilder_InputCtrlChildren` now restores `CurrentScriptNode` after
its ctrlbone loop (the native keeps using the entry node in `esi`), and the
textbox counter starts at 1 because the shipped OverdoseIntro scene names its
six language textboxes TextBox1..TextBox6 (extracted shared .main, local only)
- this last one is inferred, not directly observed in the EXE.

Result: `--engine` (SDL dummy driver) runs to the 230 s timeout with no crash,
`--script-selftest` and `--save-selftest` pass, `tod_smoke` still times out as
expected. Menu pixels are not yet verified: the OpenGL path is still stubbed and
the headless Mesa/EGL driver is unreliable (§163).

## 167. Reference repo review: NivedV1/tod_tools @ linux-port 12ff9d66 (2026-12-08)

The reference repo's default branch is now `linux-port` (HEAD `12ff9d66`,
2026-12-08); `master` is still the old `47d5832` base our tree starts from.
Recent commits relevant to this port:

- `5db484c5` ListType and `5ffdc070` tests/step8_tests.cpp (with DictType):
  the reference stores list/dict values as `std::vector<char>` /
  `std::map<String, std::vector<char>>` and implements the remaining
  DataType operations. Our ListType keeps the native 5-dword header layout
  (observed 0x8712F0) and only ops 3/9/0xB, so the reference is not
  drop-in portable - but its operation semantics and tests are a useful
  cross-check.
- `d7cbd726` SceneSaveLoad: completed save summary and save-point loading
  (zlib inflate, block loading). Our Tier-1 work (PORT_NOTES §164) covers a
  subset; the reference's `GetEntityDataBuffer(nodeid)` signature differs
  from our play-mode helper.
- `afe25a48` AssetManager: rebuild the defragmentator list on asset load.
- `4afa44f0` GfxInternal_Dx9: text, quad and mesh rendering paths (+817).
- `12ff9d66` StaticLighting, `7746d7e4` Light, `079ab0c5`
  DynamicSurroundGeometry (audio), `e424c207` PhysSystem, `4a37c780`
  Character, `58ef402b` RigidBody, `54bc897c` AuxQuadTree, `faedca10`
  Navigator, `d2291863` OverdoseVehicle, `08ea6bb3`/`694d87ab` Model,
  `0fc8fb61` MotionLayer, `ba8f9f84` AnimLayer, `ecc25fa1` ParticleSystem,
  `54986d3f`/`9af6a6f9` streamed audio.

Notably the reference has NOT ported `init_IntroCommon`'s constructor
registration (its file still says "unported 1 method handler(s) ... field_60
handler"), so our §166 fix is ahead of it. The reference also still has the
1-byte `String` short buffer and the old `StructType::_87AE10` shape.

## 168. Intro frame capture after the script fixes (M6, 2026-12-08)

- With the §166 fixes, the engine runs to timeout under both the dummy and the
  offscreen/software-GL drivers, and `TOD_SCREENSHOT` writes 800x600 frames.
- Two captures of the same build differ between runs: one frame 60 was 18.19%
  non-black (a left text column, a large artwork region and a bottom text
  block), another run's frames 60 and 300 were identical and only 0.94%
  non-black (a sparse outline). Frames 60 and 300 are identical within a run,
  so the captured screen is static; which intro screen is reached by frame 60
  depends on run timing (the init took 122 s vs 129 s).
- This is evidence that the intro UI now renders real content, not proof that
  the language-selection menu is on screen: the captured state is not yet
  identified. Next step is to log the render/text draws or force a known
  script state at capture time.

## 169. Language-selection menu text is built and drawn (M6, 2026-12-08)

- Added an env-gated `TOD_TEXT_TRACE` in `TextBox::SetText` and ran the engine
  with it. The trace shows the language menu being populated:
  `LanguageTB = 'Please Select Language'` and
  `TextBox1..6 = English, French, Italien, German, Spanish, Danish`.
- The captured 800x600 frame is text-only: 1.25% non-black, identical at
  frames 60 and 300. That matches the trace: the menu text is submitted but
  the background/art paths are still renderer stubs.
- The earlier 18.19% frame (§168) is a different intro screen; which screen is
  reached by a given frame depends on run timing.
- Open observation: the first text pass sets `TextBox2..6` all to `'Danish'`
  (the last row) before a later pass sets them correctly. That looks like row
  aliasing during the first pass; not yet diagnosed.

## 170. The language-selection menu renders (M6, 2026-12-08)

- Added an env-gated `TOD_RENDER_TRACE` in the Linux render bridge
  (`ExecuteRenderList`) that counts every consumed render command and the
  `CMD_RENDERTEXTUREDQUAD2D_3` texture outcomes, printed at exit.
- In a 340 s capture run: BEGINTEXT 1.47M, RENDERTEXT2 22.9M, ENDTEXT 1.47M,
  RENDERTEXTUREDQUAD2D_3 1.26M, plus state commands (lighting, z-test, cull,
  blend, alpha). No mesh, vertex-buffer or fullscreen-texture commands.
  All 1,258,974 textured quads had both a texture object and texture data.
- The captured 800x600 frame is sparse but real: a title box, the
  "Please Select Language" line, and six language rows. 2.21% of pixels are
  coloured (yellow/red/cyan flag colours) and the rest is text on black.
- Conclusion: the language-selection menu is built and rendered; the black
  background is the missing background/decoration art, not a menu failure
  (this layer submits no fullscreen or mesh draw). The text trace (§169) names
  the six rows as English/French/Italien/German/Spanish/Danish.

## 171. Background art check (M6, 2026-12-08)

- Extended `TOD_RENDER_TRACE` to log each distinct quad texture's size and
  average colour once. The full-screen backdrop quad uses a 16x16 texture with
  average (0,0,0,255) - it is `/Textures/Black.bmp`, loaded successfully, so
  the black background is an intentional backdrop in this state, not a
  missing/failed upload.
- The flag textures are real: e.g. 64x32 orange (211,123,31), 32x32 red
  (108,19,22), 32x32 green (39,92,25), and the Flag_* assets all load.
- No large background artwork texture is submitted in this render layer. If
  the original menu shows the intro movie or artwork behind the language
  list, it comes from another layer (movie/FBO) that this TOD_NO_MOVIE run
  does not exercise. Row positions still need to be verified against the
  original.

## 172. Background art comes from the intro movie (M6, 2026-12-08)

- Follow-up to §171. With TOD_NO_MOVIE=1 the backdrop is the loaded
  16x16 `/Textures/Black.bmp` (average 0,0,0,255) and the frame is 0.87%
  non-black: text plus flag quads only.
- The same capture with the movie enabled (no TOD_NO_MOVIE) is 33.33%
  non-black - the intro movie frame is the background art behind the UI.
  So the black background in the earlier captures is expected, not a
  missing asset.
- The movie-enabled run segfaulted after writing the frame (it had just
  created a Sprite). Not diagnosed; could be the intermittent Mesa/EGL issue
  (§163) or a movie-path bug. The frame itself was written before the crash.

## 173. List values deserialize; the movie-enabled run no longer crashes (M6, 2026-12-08)

- Root cause of the movie-path segfault: list properties in a fragment were
  applied without a deserializer. `ListType::CopyAndAllocate` was a stub (and,
  like several other `ListType` virtuals, had a signature that did not match
  `DataType`'s, so it was not an override at all and dispatch fell back to the
  base implementation). `nodePropertyData` then held stale stack words and
  `ListType::Delete` dereferenced them (observed value 0x7).
- Implemented `ListType::CopyAndAllocate` (native 0x8711A0: serialized
  `[count][element...]`, allocate the header, deserialize each element through
  the element type, return consumed dwords) and `StructType::CopyAndAllocate`
  (allocate the field buffer and deserialize every field in order).
- Fixed the `ListType` virtual signatures (`GetSize`, `Clone`, `MakeFromString`,
  `CopyNoAllocate`, `CopyAndAllocate`, `AsString`, `NotEqualTo`,
  `IsReferenced`) to match `DataType`.
- Result: the movie-enabled `--engine` run now reaches the 340 s timeout
  instead of segfaulting during fragment application, and the captured frame
  is unchanged (33.33% non-black, movie background + menu UI).
  `--script-selftest` and `--save-selftest` still pass.
- Note: `DictType` has the same signature-mismatch pattern and mostly stub
  bodies; it should get the same treatment when dict properties are needed.

## 174. Language-row layout verified at runtime (M6, 2026-12-08)

- Added an env-gated `[menu-pos]` line (TOD_TEXT_TRACE) to the language
  textbox loop and ran the engine. The six rows are:
  flag x=280 (=800*0.35), y=180+54*i; text x=376 (=800*0.12+280),
  y=rowY+8.4 (=42*0.2); sprite size 80x42 (=800*0.10 x 600*0.07).
- The rows are evenly spaced (54 px apart, larger than the 42 px sprite
  height), in order 0..5 and fully inside the 800x600 design area (last row at
  y=450..492). This matches the design-size arithmetic derived from the EXE.
- Limitation: the original game cannot be run here, so this verifies the
  formula and layout consistency, not a pixel-for-pixel comparison with the
  retail build.

## 175. Rewind collection/read-back slice in Scene::Update (M6, 2026-12-08)

- **0x897F20 is not a function entry.** The procedure inventory places it
  inside `Scene::Update` (0x897450..0x8980C0; the next procedure is
  `Scene::Load` at 0x8980C0). The address is the tail of the
  `Scene::SoundEmittersList` update loop (`0x89C050` per emitter); the rewind
  code starts at 0x897F38. Observed by direct objdump.
- **Rewind collection (0x897F38..0x89805D), observed.** Only when
  `m_PlayMode == MODE_INGAME`, `RewindBuffer1DataPtr != 0` and
  `GameTimeMs >= field_B4`:
  - `field_B4` is `GameTimeMs + 200` (@0xA12080 = 200) and
    `m_NextRewindUpdateTime` is `GameTimeMs + 2000` (@A12084 =
    `RewindCollectInterval`). `field_BC`/`field_C0` store the previous
    collection time.
  - `_893A50(this, collectSecond)` runs before the buffers are committed
    (`collectSecond` = "2000 ms elapsed").
  - The staged offset is `(ptr - BufferData)/4 + _f20` when
    `TransactionBuffer::_f20 != 0`, else `(ptr - BufferData)/4 - Size`
    (@0x897F82..@0x897FA4). The same arithmetic is repeated for
    `m_RewindBuffer2` (@0x897FD4..@0x897FF4).
- **0x8AAE20 is VM-protected.** The commit call
  `0x8AAE20(offset, 0, previousTime, GameTimeMs)` (@0x897FB8, @0x898007) is
  entered by `jmp *0x12B0080`, a pointer into the `.securom` section, and its
  body is obfuscated. The following `RewindBuffer*DataPtr = BufferData + Size`
  resets (@0x897FCA, @0x89801A) therefore cannot be reproduced safely; the port
  computes the offsets but leaves the commit and the reset as a TODO.
- **@0x893A50 journal bookkeeping, observed + derived.** It iterates
  `Node::NodesWithUpdateOrBlockingScripts` (raw NodeInfo flag bits 0x80000 and
  0x40000, above the declared 16-bit union member): bit 0x80000 clears
  `Entity::m_ScriptSlots[1..4]` and all but bit 0 of slot 0; bit 0x40000 (only
  when the argument is set) clears slots 0/4 and runs
  `andl $0xAAAAAAAA` over the parameter bookkeeping dwords, i.e. it clears the
  bit-0 "recorded in rewind buffer" mark and keeps the bit-1 "recorded in save
  point" mark set by `Node::_86B4B0`. The dword count comes from
  Scriptbaked+0x44, identified as `m_PropertiesBlocksTotal` by layout/usage
  (derived, medium-high confidence, not a symbol).
- **0x89805F..0x8980A4 tail, observed.** `testb $0x20, Entity::m_Id` (bit 5 =
  `m_Id._3 & 4`) triggers a subtree collision-cache drop: the scene itself is
  cleared through `CollisionProbe::ClearCache_Impl` (@0x8B6130) when its script
  type chain reaches `tCollisionProbe`, then every child is walked with
  `@0x892F50` (a recursive subtree walk with the same type-chain test), and
  finally bit 5 is cleared with `andb $0xDF, [scene+0x14]` (@0x8980A0).
- **Read-back record decode, observed.** In the transaction-buffer consumer
  @0x8AA855..@0x8AA87F the header written by `Node::_86A930`/`_86AA10`
  (@0x86A94B..@0x86A981: raw id bits 8..22 << 8, block bits 28..30 biased by
  -1 in header bits 12..15, property in bits 0..11) is decoded as
  `block = ((header & 0xF000) + 0x1000) >> 12`, `index = (header >> 16) & 0x7FFF`,
  `property = header & 0xFFF`. A 0x80000000 header is the chunk sentinel
  written by `TransactionBuffer::_8AA1F0`.
- **Port.** `Scene::UpdateRewindBuffers`, `Scene::GetRewindBufferWriteOffset`,
  `Scene::ResetRewindJournalMarks`, `Scene::ClearJournalMarks`,
  `Scene::ClearCollisionCacheFlag`, `Scene::ClearCollisionCachesInSubtree` and
  `SceneSaveLoad::DecodeRewindJournalHeader` were added; the two Scene::Update
  slices are called from the Linux path. `--save-selftest` grew from 17 to 30
  assertions (journal write/read-back round trip, sentinel, offset branches,
  mark clearing, EntityId bit clear); `--script-selftest` and `tod_smoke` are
  unchanged.
- **Unknown.** The VM-protected commit 0x8AAE20, the exact Scriptbaked+0x44
  field identity, the bits 28..30 vs 23..25 id encoding (TODO in Entity.h), and
  the producers of NodeInfo flag bits 0x40000/0x80000 (not ported).

## 176. DictType implemented and self-tested (M6, 2026-12-08)

- **Signature mismatch fixed (derived from the headers).** `DictType`'s
  virtuals had parameters that did not match `DataType`'s (`GetSize` lacked
  `const`, `Clone`/`MakeFromString`/`CopyNoAllocate`/`NotEqualTo` differed,
  `IsReferenced` took `int` instead of `int*`), so they never overrode the base
  methods. Every declaration now carries `override`; a standalone compile of
  `DictType.cpp` with `-Woverloaded-virtual` emits no such warning (the full
  build stays warning-clean for this file).
- **Value representation (decision, not a native claim).** The native dict
  header layout is not decoded, so a dict value is a single pointer to a
  `std::map<String, std::vector<char>>` (element value bytes from
  `m_ElementsType->Size`). The serialized form is `[count][key][value]...`
  with keys written as `[dword count][string bytes]`, matching what
  `StringType::CopyAndAllocate` reads. This follows the reference
  `NivedV1/tod_tools` port (`5ffdc070`), adapted to our tree; our
  `StringType` does not override `MakeFromString`/`CopyNoAllocate`, so the key
  encoding and the `key => value` text form are handled locally in
  `DictType.cpp` instead of through `tSTRING`.
- **Implemented:** `GetSize`, `ReturnNew`, `Delete`, `Clone`,
  `PrintFormattedValue`, `MakeFromString`, `CopyNoAllocate`,
  `CopyAndAllocate`, `NotEqualTo`, `ParseOperationString`, `PerformOperation`
  (ops 0-8: merge, equality, inequality, erase, size, insert, haskey, lookup,
  assign) and `IsReferenced`. Null map slots are handled in
  `GetSize`/`NotEqualTo`/`IsReferenced`.
- **Verification:** new `--dict-selftest` in `platform/linux/main_native.cpp`
  exercises a `dict(integer)` through the public virtuals only: insert two
  entries, size, haskey (present/absent), lookup, formatted value
  (`{alpha => 42, beta => -7}`), `CopyNoAllocate` -> `CopyAndAllocate`
  round trip with equality, inequality after an extra insert, `MakeFromString`
  round trip, erase and `Delete`. All 16 assertions pass. `--script-selftest`
  and `--save-selftest` still pass and `tod_smoke` runs to its 5 s timeout.
- **Observed (local objdump of the unpacked EXE, no REA evidence ID):**
  `Delete` @0x868630 is plain (non-VM) code: it loads the value pointer, walks
  a node chain through `[node+0x20]`, calls the element type's virtual
  `Delete` on `node+0x10`, and releases the nodes. `ReturnNew` @0x869800 is
  also plain code that allocates a 0x10-byte object and initializes a header
  (dwords at +0x0/+0x4/+0x8/+0xC). Both are consistent with a native
  tree/header container whose exact layout is still undecoded; they do not
  match the port's `std::map` representation, which is an explicit
  placeholder.
- **Unknown / limitation:** the native map header layout, the exact native
  parameter order for `PerformOperation` (taken from the reference), and
  element types that do not implement `MakeFromString`/`CopyNoAllocate`
  (only integer is covered by the self-test). No REA evidence IDs; the only
  binary claims are the two objdump observations above.

## 177. Intro flow after the language menu (M6, 2026-12-08)

- Movie-enabled run with TOD_TEXT_TRACE: the language menu is populated,
  then `ControllerTB = 'PLEASE CONNECT THE ANALOG CONTROLLER (DUALSHOCK2) TO
  CONTROLLER PORT 1'`, then `SpeedDisplay = '0.0 kph'` and
  `InMenu = 'TEXT IN MENU :'` are set - the intro chain continues past the
  language screen instead of stopping there. The run reached the timeout with
  no crash.
- The first text pass still sets TextBox2..6 all to 'Danish' (the last row)
  before a later pass corrects TextBox2..5; TextBox6 is legitimately Danish.
  This looks like row aliasing/use-after-free in the first pass and is still
  undiagnosed (see §169).

## 178. The "first pass" language text is not the menu list (M6, 2026-12-08)

- Follow-up to §169/§177. Instrumented the language textbox loop and list
  push (op 9). The first six `[text]` lines (TextBox1='English', TextBox2..6=
  'Danish') are emitted BEFORE the textbox loop runs (there are no matching
  `[menu-pos]` lines) and before the six list elements are appended.
- The list inspected at the textbox loop entry holds six DISTINCT structs with
  DISTINCT string fields, so there is no row aliasing in the list itself; the
  earlier "rows alias" reading was wrong.
- The remaining question is which earlier slice/script sets TextBox2..6 to
  'Danish'. It is superseded by the correct pass a moment later, so the final
  menu is correct. Not chased further.

## 179. Movie paths resolve (M6, 2026-12-08)

- `MoviePlayer::SetMovie` no longer feeds the movie name to
  `GetPlatformSpecificPath` (which produced `/data_pcequences/...` for
  `/Cutsequences/...`). It normalizes the name to a `/data`-relative path and
  tries `/data/<rel>.bik` then `/data/cutsequences/<rel>.bik` with
  `FileBuffer::FindFileEverywhere`, falling back to the first form.
- The engine run now reports ZERO "OpenMovie: failed" lines (previously 5:
  attract mode, deadline/sci vignettes and the two uk_mm010 movies - all of
  which silently fell back to the intro). The run reaches the timeout with no
  crash and the self-tests still pass.

## 180. Render command protocol audit (M3, 2026-12-08)

- Enumerated every compiled producer (`platform/linux/FrameBuffer_Linux.cpp`
  is the only compiled producer; `TOD1/FrameBuffer.cpp` is in no CMake source
  list) against every consumer read in `ExecuteRenderList`. All compiled
  commands match word-for-word; no desync exists in the current build.
- Hardened the executor: it now stops (with a message) if a command reads past
  the end of its list instead of silently consuming the next buffer's words.
- Added parameter-consuming no-op cases for `CMD_DRAWLIGHTBLEEDING` (1 word)
  and `CMD_DRAWVIGNETTE` (7 words, EXE-verified at 0x4340E0 / 0x434080), so
  effect commands cannot abort the rest of a frame.
- `RenderList::push_back` now clears the destination word before the typed
  store; a `bool`/`unsigned short` used to leave stale high bytes that the
  executor's 32-bit `Bool()` would read.
- Reference-only mismatches (in the uncompiled `TOD1/FrameBuffer.cpp`): the
  3-colour `CMD_RENDERTRIANGLE` overload pushes 21 words but the consumer reads
  13 (the EXE itself is inconsistent at 0x43183D), and the vignette producer
  pushes 6 where the EXE pushes 7. Fix producers before ever compiling that
  file.
- Verified: build passes, `gfx_smoke` reaches its event loop with the FBO OK,
  `tod_smoke` does not crash, the three self-test suites pass.

## 181. The main gameplay scene loads and initializes (M6, 2026-12-08)

- `TOD_SCENE=/data/Overdose_THE_GAME/Overdose.scene TOD_LOAD_BLOCKS=1` with the
  dummy video driver: the 14 MB shared + 16 MB uk `overdose.main` blocks load,
  the scene applies, and the engine reaches "Game init complete!" with no
  crash (the process was only stopped by the timeout).
- The dummy driver has no GL context, so rendering is skipped in that run; a
  render capture of the same scene is the next check.
- This is the first full gameplay scene (not the intro) driven through the
  native loader, and it exercises the M5 block loading at real scale.

## 182. The main scene renders 3D content (M6, 2026-12-08)

- Same run as §181 but with the offscreen/software-GL driver and
  `TOD_SCREENSHOT`: frames 30 and 120 were written (800x600) and the process
  reached the timeout without crashing.
- Both frames are 13.08% non-black and identical to each other (a static
  screen). The layout is not a text-only HUD: a large region of the frame has
  varied 3D-like shading, i.e. the mesh path draws scene geometry, alongside
  some UI elements.
- This is the first capture of the full gameplay scene (not the intro). It
  does not yet prove gameplay is playable - only that load, script setup and
  the 3D draw path produce a stable frame.

## 183. Main scene state: HUD-only text, static frames (M6, 2026-12-08)

- TOD_TEXT_TRACE on the main scene shows only two text updates:
  `SpeedDisplay = '0.0 kph'` and `InMenu = 'TEXT IN MENU :'` - HUD elements,
  the same pair the intro sets after the language menu. No menu or mission
  text is set.
- Together with §182 (frames 30 and 120 identical) this points to the scene
  being in an idle in-game/HUD state whose world update does not visibly
  advance without input. It is not yet known whether the world logic ticks
  and the frame is simply static, or whether an update gate waits for input.
- Next: instrument Scene::Update / input to distinguish those two cases, and
  inject a key event to see whether the state reacts.

## 184. Main scene diagnosis: no script-bearing nodes; input pump added (M6, 2026-12-08)

- Added env-gated diagnostics: `TOD_UPDATE_TRACE` (Scene::Update counters,
  game time, node updates, script/thread counts), `TOD_INJECT_KEY` (writes
  DirectInput state for a bounded window) and a bounded `[scripts] instantiate`
  summary under `TOD_SCRIPT_TRACE`.
- Main scene (Overdose.scene): `Scene::Update` runs continuously - 554,100
  frames, game time monotonic to ~599 s, 1909 node Update dispatches per frame -
  but every tree node has null `m_ScriptData`, `NodesWithUpdateOrBlockingScripts`
  is empty and ZERO ScriptThreads are ever created (the intro has 2 script
  nodes and keeps 2 threads alive). Injecting Return at frame 300 changed
  nothing. The global baked-script list is identical in both scenes (399
  entries, 1 compiled), so registration is not the difference: the loaded main
  scene simply has no script-bearing nodes. The static frame/HUD-only text is
  therefore "no script world", not an update gate.
- Input: the Linux `Platform::Process` never pumped input (the Win32 loop calls
  mouse/keyboard Process, gamepad Process, then Reset). Implemented the same
  order in `Platform_Engine_Linux.cpp`; `InputKeyboard_Linux::Process` now
  fills the current-state buffer (0x80 while held, like DirectInput) and
  derives the per-frame edge bits (1 pressed, 2 released) from the previous
  state, sets m_Acquired (SDL needs no acquire), and `Reset` clears only the
  edge buffer like the native code. The port's skip-intro checks in
  KapowEngineClass now read the current-state buffer.
- Open: why Overdose.scene has no script-bearing nodes. Next: compare main
  scene node names/types against script entities and trace entity creation for
  the main block (the gameplay entry flow may never run).

## 185. Main scene script entities are stub classes (M6, 2026-12-08)

- Added an env-gated `TOD_NODE_DUMP` in the fragment loader that logs every
  script entity created (node id + script name).
- The main scene creates 1909+ script entities including the gameplay
  controllers `master_mission_ctrl`, `master_game_pulse_ctrl`,
  `master_game_time_ctrl`, `master_control_*`, `trackMoveCtrl`, `DoorRoot`,
  `Door_AICtrl`, `Trigger_*`, `SoundSlot`, `Track`, ...
- But the ported classes for these (e.g. TOD1/scripts/master_mission_ctrl.h)
  contain ZERO `AddMethod` registrations - they are generated stubs with only
  member declarations. So `Scene::Start`'s `start` (0xAD) trigger finds no
  matching method and no ScriptThread is created (§184).
- Conclusion: the main scene is inert because the game-script method tables are
  not ported, not because of a scene/asset/update bug. Making gameplay run
  requires porting the script classes' constructors/methods (the 402-script
  "team-scale" M6 work), starting with the entry controllers.

## 186. Input injection reaches the state, but the intro does not react (M6, 2026-12-08)

- The TOD_INJECT_KEY hook used the update-trace frame counter, which only
  advances when TOD_UPDATE_TRACE is set; it now has its own counter.
- With the fix, the intro run logs `[inject] frame=300 set DIK 0x1c for 5
  frames` / `cleared DIK 0x1c`, but no text or state change follows: the intro
  scripts do not observably consume Return in this state.
- The injection writes 0x80 (current state) only; some script paths read the
  edge bits (m_ButtonStates & 1 / & 2), so this does not yet prove the scripts
  ignore input. The Linux input pump itself (Process/Reset) is wired (§184).
- Inconclusive: needs a script known to read a specific input bit, or an
  injection that sets the edge bits too.

## 187. Entry controller registrations: init_cache starts a thread (M6, 2026-12-08)

- `start` is runtime id 0xAD. Among the main-scene scripts only `init_cache`
  (and cutscene scripts not present in Overdose.scene) registers a 0xAD
  method, so `init_cache` is the scene's start entry controller - not the
  master_* controllers.
- Ported registrations: `init_cache` (0xAD -> 0x70EEB0/0x721B90, 0x1E7,
  0x3BF, 0x49C, 0x509, field_60 = 0x70EEB0) with the small 0x721B90 state
  handler; `master_control` (37 AddMethod), `master_mission_ctrl` (26),
  `master_game_time_ctrl` (1). `master_game_pulse_ctrl`'s constructor was not
  located.
- Unported handlers are registered to trace-stub handlers (bounded
  `TodScriptStub` sink in ScriptDatabase.cpp) so dispatch is observable.
- Main scene after the change: `liveThreads=1 madeThreads=1` across 80k frames
  - a ScriptThread now exists for InitCache - but it is not in
  NodesWithUpdateOrBlockingScripts (`threads=0 ticked=0`), so it never ticks.
- Next: model enough of the init_cache state machine 0x721820 to keep the
  thread alive and get it scheduled, then repeat for the other controllers.

## 188. InitCache thread is scheduled and ticked (M6, 2026-12-08)

- Native blocking-list append recovered from 0x47D570: stores Node* + a flag
  word at 0xA11CC0, increments the count at 0xA11CC4 and records the index in
  Node+0x2C. Ported as Node::AddToBlockingList and called from SetScriptData
  when a live EntityScriptData thread is attached (the native call site is
  VM-protected, so the placement is inferred).
- At runtime Scene::Reset clears the list immediately afterwards, so the
  effective scheduler is the port-side per-frame tree collector in
  Scene::Update. The main scene now reports threads=1 ticked=1
  (frameWait=1) across 82k frames - the InitCache thread persists and ticks.
- init_cache state 0x721B90 is fully ported; the 14-state machine 0x721820,
  the shared body 0x70EEB0 and the other handlers remain trace stubs that
  keep the thread attached. master_control / master_mission_ctrl /
  master_game_time_ctrl registrations are ported but not reachable until the
  init_cache machine sends commands.
- Next: port 0x721820's reachable states and 0x70EEB0 so the entry controller
  drives the master_* controllers.

## 189. The entry controller dispatches to MasterControl (M6, 2026-12-08)

- Ported init_cache's shared body 0x70EEB0 (branch shape observed; the park
  is a one-frame wait because the external wake command is not modelled) and
  the reachable prefix of 0x721820: state 0 finds "MasterControl", state 3
  finds "UberBlackScreen", state 5 calls
  MasterControl->TriggerGlobalScript(-0x1E). States 6-13 remain stubs.
- -0x1E resolves to method index 0x1C (28) = master_control method 0x448
  (handler 0x72BCE0, state 0x72C630), whose transition shape is ported.
- Main-scene trace: InitCache keeps ticking and MasterControl receives a
  command and creates a second thread (madeThreads=2, liveThreads=2) stable
  over ~78k frames. The MasterControl thread unwinds after its stubbed state
  handler, so it is not yet persistent.
- Remaining: 0x719070 (cache property batch), 0x72AFC0 (MasterControl
  cache/HUD setup), init_cache states 6-13, and the master_control handlers.

## 190. Two controller threads persist and tick (M6, 2026-12-08)

- MasterControl now stays attached: its state 0x72C630 (observed: call
  0x72AFC0 then DecreaseStateMessageCount) leaves a Proc_72BCE0 method frame
  on the call stack, which keeps RunRestAndReset from detaching the thread.
  This is a documented port aid, not a native claim.
- Main-scene trace: scriptData=2 threadNodes=2 threads=2 ticked=2
  (frameWait=2) stable over ~80k frames - InitCache and MasterControl both
  alive and ticked simultaneously, no crash.
- 0x72AFC0 is observed to write only CacheScriptNode properties via _86B4B0
  (no TriggerGlobalScript in 0x72AFC0-0x72B2CD), and its body remains a stub.
  No HUD/menu text change is evidenced yet: no observed MasterControl->HUD
  trigger exists (HUD ids are triggered from HUD code around 0x6FAEAD).
- Remaining: 0x72AFC0 body, the other master_control handlers, init_cache
  states 6-13.

## 191. Reference repo backlog: NivedV1/tod_tools commits after 12ff9d66 (2026-12-08)

`linux-port` HEAD moved 12ff9d66 -> 617b06bb -> a5353e25. The first group is
in §167; these are the later commits, grouped by the port area they help.
They are reference only: port specific hunks into ../TOD_tools, never vendor.

Renderer / gfx:
- a4ed71d7 MeshBuffer_Dx9: recover the software skinning pass (we are rigid-only)
- 26eae690 MeshBuffer_Dx9: define the (void*, int) constructor
- c03e611a FrameBuffer_Linux: add the emitters used by ported render code
- d83ea023 Shadow: recover render flow
- a67bb0d3 IndexBuffer: recover CreateFromAssetData
- f3406600 FontAsset: complete the asset data adapter
- 93445d08 DecalManager: define DecalInfo::_430760

Save/rewind:
- 631fa9bc TransactionBuffer: recover DeleteChangesInBlocks

Assets / loading:
- 079ce259 Defragmentator: recover DefragmentMemory
- 9e6be5ce Progress: recover the load-screen update
- a79a410b BaseAsset: document GetInfoFilePath as a SecuROM hook
- 2d215c21 ModelAsset: document _856E60 after tracing the SecuROM stub
- 2b4481b1 MemoryCards: document UnPrepareCardForSavegames_Impl limits

Scripts / UI / gameplay:
- fd3ff0b1 TextBox: document ParseFormattedText as a SecuROM splice
- aafdd4a6 Placeholder: recover collision pivot setup
- a5353e25 Character: define physics init and animation update
- 6eb86fa0 Bullet: recover Shoot_Impl
- 633c3480 KapowEngineClass: document CreateProbes evidence
- 53ec61eb DieselPowerSound: initialise the DieselPower placeholder
- 7b43ff8a StreamedSoundBuffers_Linux: define GetMaxDistance

## 192. MasterControl cache setup partially ported (M6, 2026-12-08)

- Ported the observed front of 0x72AFC0: IsWideScreen, SetVirtualHudScreenSize
  (640 or 853 x 480), and the cache property writes 0/1/2/3/5/6
  (width, 480, width/2, width/2, and param[0x90] scaled halves).
- Not decoded: the trailing prop 7/8 vector writes (0x72B1A2-0x72B2C9).
- Blocker: scripts/cache.h is still a stub (m_ScriptSize == 0), so the cache
  property writes go to a local holder instead of CacheScriptNode's parameter
  block ("MasterControl cache params=0 bytes native=0"). That blocks HUD text
  propagation from these values.
- No evidenced MasterControl->HUD text path was found; the next step is
  reconstructing cache.h and the HUD consumer, not inventing a trigger.
- Both controller threads still persist and tick across ~80k frames.

## 193. cache script class recovered; no HUD consumer yet (M6, 2026-12-08)

- cache constructor 0x4ABA20 (observed): Scriptbaked("cache", "Node", 1, 0),
  344 AddMember ids 0x2D7-0x4FE (unique, a3=0), CalculateSize at 0x4ADB06.
  Ported in native order into scripts/cache.h; the parameter block is now
  1464 bytes (366 dwords).
- Main-scene run: "MasterControl cache params=1464 bytes native=1" and the
  values read back from CacheScriptNode offsets 0x80/0x84 as 640x480 - the
  0x72AFC0 writes now land in the real script parameter block.
- No HUD/menu text change: nothing in the ported code READS
  CacheScriptNode->m_Parameters (only writes in Introcutscene_ctrl and
  master_control). The native HUD consumer is not reconstructed.
- Both controller threads persist and tick (~80k frames). Remaining:
  0x72AFC0 prop 7/8 writes, the HUD consumer, other master_control handlers,
  init_cache states 6-13.
- Consumer search (observed): 0x72AFC0 is the ONLY caller of
  SetVirtualHudScreenSize (0x485480) in the EXE; VirtualHud does not reference
  CacheScriptNode (0xA3B58C), and a register scan found no direct reader of its
  parameters at 0x80-0xA0. master_control_rewind_ctrl (0x767750) reads other
  offsets (+0x254, +0x2B0, +0x3F0, +0x3FC). Whether the 0x80/0x84 values are
  consumed through a generic property API, VM code, or not at all is unknown.

## 194. init_cache states 6-13 walked (M6, 2026-12-08)

- State 6 is ported in shape: it triggers MasterControl->TriggerGlobalScript
  (-7), which resolves to master_control method 0x183 (handler 0x72C650).
  No thread is created: master_control's field_60 is 0x72BCE0 and no handler
  in that method group equals it (derived from _48A1B0's check); the run shows
  no 0x183 stub line.
- States 7-10 are trace stubs (blocked by 0x720C80, local 0x713440,
  0x48CDF0); 11-13 are parked to keep the entry controller observable.
- Both existing controller threads stay stable (threads=2 ticked=2) for
  ~54k frames. No HUD text change.
- Blockers: 0x719070 (state 4 cache setup), 0x720C80 (state 7),
  0x48CDF0 (states 9/10), 0x62E110 and the state-6 property setters.

## 195. master_game_time_ctrl method body ported from disassembly (M6, 2026-12-08)

- Decoded statically with objdump (REA's Ghidra provider hit its 330 s
  startup deadline on the 24 MB EXE, so no decompiler pseudocode or evidence
  id is claimed; the finding is "observed from disassembly", not inference).
- `0x7883B0` (master_game_time_ctrl method 0x356 thread handler): reads the
  current callstack element's state (+0x8). State 0 falls through; state 1,
  when a saved MethodStruct exists (+0x3c), calls 0x48E8F0(2)
  (`PopFromStackAndSetCurrent`) and branches on its result (-1 -> pop,
  1 -> return, else fall through); any other state pops. The shared tail sets
  the state to 1, clears bit 25 (SleepRealTime), sets bit 24 (Sleeping), tests
  bit 26 (Suspended), and sets the deadline (+0x2c) to -1. The call to
  0x48CD00 in the tail is a SecuROM import stub; only its observable field
  writes are reconstructed. Ported fully in scripts/master_game_time_ctrl.h.
- `0x788420` (state handler, stdcall): `CurrentScriptNode->_86B4B0(0)`, then
  `node->m_Parameters[1] = *(uint32_t*)args` (node+0x18 is Entity::m_Parameters),
  then `DecreaseStateMessageCount`. The `_86B4B0(0)` call is ported; the
  parameter write is not, because it needs the native 2nd argument, which the
  port's one-argument `void(ScriptThread*)` state-handler thunk does not pass.
- `Node::_86B4B0` now performs the native 2-bit property-presence test before
  indexing `m_PropertiesList[propertyId]`: a field value of 3 means the
  property is absent and the call returns. This was the missing guard that
  previously crashed `--script-selftest`; port-side null and range checks were
  added for safety (the native code has none).
- 0x719070 (init_cache state 4) spans to 0x71C214 (thousands of bytes of cache
  property writes through _86B4B0) and 0x720C80 (state 7) is comparably large;
  both write the cache parameters that section 193 found have no evidenced
  consumer, so they remain stubs rather than unverifiable bulk ports.

## 196. Parallel port batch: 8 reconstructed units (M3/M6, 2026-12-08)

Eight subagents ported disjoint units (all validated with objdump, since REA's
Ghidra provider still hits its startup deadline on this EXE; no ev_ ids). The
parent integrated them and fixed cross-file issues:
- `Bullet::Shoot_Impl` (ref 6eb86fa0): shell/probe selection, basis math from
  `inVec2` + `BuiltinType::UpVector`, random spread, probe setup. `@8CA120`.
- `PlaceHolder::SetCollisionPivotFromModelRes` (ref aafdd4a6): `>=` bounds
  test, pivot matrix, translation -> SetPos, matrix->quat -> SetOrient.
  `@67FB80`, conversion `@46BB10` (only the trace branch is ported; residual
  risk documented).
- `IndexBuffer::CreateFromAssetData` (ref a67bb0d3): ParseInfo + per-AssetType
  dispatch + D3D buffer creation. `@4609D0`.
- `Character::InitPhysicsSystems` / `UpdateAnimation` (ref a5353e25):
  `@908490` / `@90B3F0`. Two adaptations: `PhysSystem::m_UseNormals` is absent
  (ref e424c20 not ported), and the game-pivot index is read from `+0x64`
  bits 23..29 (`shl 2; sar 25`) because the header bitfield does not match.
- `MeshBuffer_Dx9`: `Skin` layout (0x60 bytes), `(void*, int)` constructor,
  `SWSkin()` (ref a4ed71d7/26eae690) `@462690`. Inert on Linux OGL; `@4618D0`
  base constructor is still undefined.
- `Shadow`: constructor + full `Render()` flow (ref d83ea023) `@8EEF50`;
  `m_Flags` verified against byte writes at +0x94..+0x97.
- `init_cache` states 4 (`0x719070`) and 7 (`0x720C80`): observable prefixes
  only; the multi-thousand-instruction remainder stays documented stubs.
- `master_control` `0x72AFC0` tail (`0x72B1A2-0x72B2C9`): screen size ->
  cache params 0x9C/0xA0, gated on `m_CallStackRef == null`.
- `FrameBuffer_Linux.cpp` (scaffold, ref c03e611a): added the missing
  `SubmitEnableZWriteCommand` and `SubmitRenderMeshBufferCommand_1` emitters
  that `Shadow::Render` links against.
- Fix during integration: `FUN_00719070`'s scene argument is `Scene*`
  (`SetTimeMultiplier` is `Scene::@70EE70`), not `Node*`.
Result: full build links, `--script-selftest` passes, and `tod_native --engine`
reaches `Game init complete!`.

## 197. Parallel batch 1: 8 more reference commits ported (2026-12-08)

Eight subagents ported one NivedV1/tod_tools (linux-port) commit each into
disjoint scopes; the parent integrated. All validated with objdump (REA still
times out on this EXE; no ev_ ids):
- 2513eee5 ScriptDatabase dispatch: NO edit - our `_48A7E0` is already a full
  local re-derivation and matches the binary more closely than the reference
  (correct false-on-no-dispatch return, null m_MethodPtr handling).
- 2f9ec8e7 CreateProbes (KapowEngineClass) + Probes.h/Probes.cpp classes; the
  Probes hunks were applied by the parent since they were out of the agent's
  scope.
- 05e18ae3 MockupBox render/collision (model matrix now collision-owner gated).
- 452d6cfb SkyBox render pass + static mesh creation; the parent switched the
  truncated-data 1.0 placeholders to the observed @9B6634=1/3, @9D2EE0=2/3 for
  meshIndex<4 && vertexIndex<2.
- ba505bc3 GfxInternal_Dx9 DrawVignette + _4516A0 quad emitter; the two heavy
  passes are documented, not stubbed.
- b93bc5d2 Navigator PathFind_Impl + A* core (cutscene-active global A3D891
  still undeclared, documented).
- b220e498 AnimationAsset pivot lookup (slerp).
- c1cc00a7 QuaternionType rotatey/rotatez-into-vector.
- FrameBuffer_Linux (scaffold): added _436030, _431510, UpdateMatrixAtIndex
  that SkyBox links against.
Result: full build links, --script-selftest passes, --engine reaches
Game init complete! (gfx_smoke needs a real GL context; not runnable under the
dummy driver).

## 198. Parallel batch 2: 8 more reference commits ported (2026-12-08)

Eight subagents ported NivedV1/tod_tools (linux-port) commits into disjoint
scopes; the parent integrated. objdump-validated where noted (REA still times
out on this EXE):
- ce54d098 + 2b4481b1 MemoryCards UnPrepareCardForSavegames_Impl (@927060).
- 579c2a78 BuiltinType QuadTreeQuery/AuxQuadTreeQuery. NOTE: the binary computes
  a 3D distance (dx^2+dy^2+dz^2) in the truth branch, while the reference port
  uses 2D (dx/dz); kept verbatim for now because QuadTree bounds seeding and
  Node::GetBounds (@484DC0) are still unported, so the path is not faithful
  either way. Revisit when those land.
- 617b06bb SignPost connection list (@920EA0/@921360); layout unchanged.
- 3efb5fe6 SoundSlot streamed playback (@89D970) - recovered body is the
  non-Linux branch; our PLATFORM_LINUX Play_Impl kept verbatim.
- 47a406e0 Surface PS2 color conversion (@408AE0/@409050).
- 93445d08 + aaf52daa DecalManager _430760/SetDecal/SetDecal_A (SetupParameters
  @430B50 still unported, so decals cannot submit yet).
- 079ce259 Defragmentator DefragmentMemory (@47B4C0).
- 9e6be5ce Progress load-screen UpdateProgress (@87B830).
- File_Linux (scaffold, 0cb8945c): added FileBuffer::RemoveDirectory_ and
  EnumerateFolderFiles wrappers, needed by MemoryCards.
Result: full build links, --script-selftest passes, --engine reaches
Game init complete!.

## 199. Parallel batch 3: 8 more reference commits ported (2026-12-08)

Eight subagents ported NivedV1/tod_tools (linux-port) commits into disjoint
scopes; the parent integrated. objdump-validated (REA still times out):
- 2d215c21 ModelAsset _856E60 (documented from the traced SecuROM stub; the
  plaintext body @858840 releases a tagged field_54 pointer).
- a79a410b BaseAsset Asset::GetInfoFilePath (@851800 is an IAT thunk).
- f3406600 FontAsset adapter (RelativeTarget/FontRecordEnd/ApplyAssetData),
  keeping our local materialization block.
- 53ec61eb DieselPowerSound placeholder init (the class is only ever made by
  the DLL factory; no constructor procedure in the EXE).
- fd3ff0b1 TextBox ParseFormattedText documented as a SecuROM splice.
- 631fa9bc TransactionBuffer DeleteChangesInBlocks (@8AA350-@8AA4E2).
- dbbde00d SoundFile CopySoundPropertiesFromStreamedWav_1 documented as a thunk.
- SignPost ~SignPost from reference HEAD (44f1e0d): std::find + erase from
  SignPostList (@920F60). The binary's connection-cleanup tail
  (@920FD9-@92102D) is not ported.
Result: full build links, --script-selftest passes, --engine reaches
Game init complete!.

## 200. Parallel batch 4: 8 more reference commits + a String fix (2026-12-08)

Eight subagents ported NivedV1/tod_tools (linux-port) commits into disjoint
scopes; the parent integrated and debugged a runtime regression:
- 573a04e6 Scene Update/LoadMap/BuildSceneTree/_895F50; 8725019a Node
  matrix/position ops; e424c207 PhysSystem passes (adds m_UseNormals, bit 17 of
  +0x74); 54bc897c AuxQuadTree contact ops (4 documented binary corrections);
  08ea6bb3 Model ctor/dtor/pivot (partial: field_F8 skipped, our Model.h has the
  old m_PivotHideList layout); 8c382025 SurroundGeometry; ecc25fa1
  ParticleSystem; 7a2e4f12 Font baked creation/drawing (non-Linux branches).
- Runtime regression found and fixed: after batch 4, `--engine` crashed in
  Node::SetPos with a null node. Root cause: `String::EqualIgnoreCase` was a
  case-SENSITIVE `strncmp`, but the native @4177C0 folds ASCII case
  ((c1^c2)&~0x20, stops at null terminators). Node::FindNode lowercases the
  query for its CRC, so mixed-case node names (e.g. the language textbox)
  never matched, leaving MenuLanguageRow::m_TextB null. Fixed StringsPool.cpp
  to the native semantics. A PORT guard was added to Scene::_894810 (bounds +
  null check on the collision-list index, which is derived from an uncertain
  field reinterpretation).
- Known issue (open): after reaching `Game init complete`, a later SIGSEGV
  occurs in Scene::Render during the game loop (backtrace: Scene::Render <-
  KapowEngineClass::UpdateGame). Whether it is new in batch 4 or pre-existing
  is UNKNOWN, because earlier runs were cut off by the timeout shortly after
  init. Not yet fixed; needs a focused investigation.
- Build links, --script-selftest passes, --engine reaches Game init complete!
  before the later crash.

## 201. Post-intro collision list crash

On the Linux build at c170088, skipping the intro reproduced a SIGSEGV in
`Scene::Render` after the next scene instantiated. GDB recorded index 3 for
a vector of size 3. The reverse loop started one past the end.

Static inspection of the reference EXE at 0x896609–0x896630 shows a forward
walk from the first slot. Bit zero on the slot marks a pending collision.
The code clears that bit from its local pointer value before reading the
owner. The Linux port now represents the flag separately in each scene list
entry. Adding an entry assigns its zero-based index, removing one updates the
shifted indices, and committing clears the pending flag using the stored
global index. This preserves the owner pointer across toggles.

With the fix, both normal intro playback and `TOD_SKIP_INTRO=1` reached
`Overdose.scene` and completed 60 nonempty collision passes under GDB.
The runs stopped at that breakpoint. The interactive menu was not tested.
The script self-test passed with `--game-dir /tmp/tod-game`. With the game
directory omitted it failed in `Scriptbaked::CalculateSize` during startup.

## 202. Intro continuation 0x725920/0x723C30 ported; scripted cutscene starts (M6, 2026-12-08)

- `FUN_00725920` (`ev_9a4e613645fc880deb4f3b3ca863fba57f2df5d3160ee80fa488c9c07be32993`)
  is a small continuation: state 0 sets its state to 1 and
  `PushToCallStack(0x723C30, 0, node, 0xA3BD88)`; states 1/2 pop a saved frame
  to index 2 and return only on result 1; other results and states pop.
- `FUN_00723C30` (`ev_f64475ac9b0da44dba6f80d578ea68a50544939b9464b8eac0029ea96b5ea4cd`)
  scans `list(s_language)` for the row whose `LanguageCode` equals
  `Script::GetCurrentCountryCode()`, stores that row's `Language` in
  `params[0x17]`, and falls back to `SetCountryCode("uk")`. It then stores
  `(0x723C30, 0x7235F0)` as the continuation. State 3 is the resume tail; any
  other state drops two stack words and pops.
- The comparison goes through `StringType::PerformOperation(1)`. The
  `StringType` vtable at `0x9CC358` (found by searching for the `GetSize`
  pointer; `ev_87b0c7abfed32ca5177b7364ca105e70631c9754328d3b2cc8db38e935a408a9`)
  has slot `+0x44 = 0x87A380` (`ev_dc75da671d7d60fca0e6bc2544881968560796174d966e8264daefdb9e5d8434`),
  not the `DataType` no-op. Operation 1 calls `AreEqual(params[2], params[1])`
  and stores the low byte in `params[0]`. `AreEqual` negates virtual
  `NotEqualTo`; String's body is `0x879FD0`
  (`ev_62d00a886fb70bd1813f6e35dbcc4b7fd3e41ea2d873682ac150845c893f0352`).
  Both are now ported (`StringType::PerformOperation` handles operation 1 and
  defers other operations to the base, and `StringType::NotEqualTo` compares
  the two `char*` slots with null/empty equality).
- `FUN_007258A0` (`ev_d5e0686855fc77bc89dc0af02cba8fbe6e28d54c5a7f7c34562c94270e35269f`),
  the state handler of method `0x1e7`, is ported too: it compares the trigger
  argument with `"UpdateSprite"`, and on a match re-runs `MenuBuilder` and
  writes the out flag into `m_Stack[CurrentParameterOffset]`.
- Runtime (dummy video driver, `TOD_NO_TRANSITION=1`, `TOD_SCRIPT_TRACE=1`):
  before the port the two `0x725920` calls were logged by the stub and
  `Introcutscene_ctrl` never ran. After the port the trace shows
  `[IntroMain] 0x723C30 language=0 matched=1 -> 0x7235F0`, then
  `[Introcutscene_ctrl] state 0x0` and
  `[movie] PlayWithStopEventAllocated stopEvent=1112 stopped=1 playing=1`.
- The movie stop event is delivered (`[movie] deliver stopEvent=1112 on
  'SCIIntro'` in a `TOD_NO_MOVIE` run), but command 1112 has no registered
  method on `Introcutscene_ctrl` or its `MoviePlayer` parent, so the
  `TriggerGlobalScript` dispatch has no effect and the cutscene thread does
  not advance. With the bootstrap movie playing, the Linux fallback still
  calls `StopAndClear` and requests `Overdose.scene` at end of stream.
- An independent assembly review of the two functions found two fidelity
  details, now corrected: `StoreMethodInformation` is called with phase `-1`
  (wrapper `0x48CDF0`, not the `0x48CE10` wrapper used by `State_727210`), and
  the language row is re-derived after the `_86B4B0` journal calls instead of
  reusing the earlier pointer.
- Open: the 1112 handler (or the script data that binds it), the
  language-screen input path, and replacing the fallback transition with the
  authored handoff. The interactive title menu has not been reached.

## 203. Stop-event dispatch frame dump and a cutscene wake bridge (M6, 2026-12-08)

- Added a bounded `[dispatch-fail]` dump in `Scriptbaked::_48A7E0` when an id
  cannot be resolved (thread frames, function pointers, states and offsets).
  The first run resolved the runtime pointers through the executable's symbols
  (`nm`): at stop event `1112` the thread has `ThreadMain` state 2 and
  `ThreadCutscene` state 5.
- The cutscene machine is asleep at state 5 waiting for state 6, and no method
  with id `1112` exists. Added a documented port-side bridge in
  `Introcutscene_ctrl`: register the `video_allocate_finished` id to a handler
  that wakes a sleeping state 5/6 (`SetSleepTime(0,false)`). This is a bridge,
  not a recovered authored binding.
- With the bridge, the same run advances: state 5 runs, publishes
  `cutscene_finished` (1113), and opens the second movie
  (`sci_vignette_pc_lores.bik`). The next stop event `1113` is delivered
  immediately, before the second movie can play; the frame dump then shows
  `ThreadCutscene` state 9. `PlayAllocated` (native `0x442A80`) only restarts a
  movie when `m_MovieStopped` is set, and the instance is not in that state.
- Added an env-gated `TOD_NO_MOVIE_FALLBACK` switch around the Linux
  `StopAndClear` + forced-scene block. Disabling the fallback did not change
  the outcome: the second movie still receives its stop event immediately.
- `MoviePlayer::BinkHandle` is a single shared static (native `@A35ED8`).
  Opening every `MoviePlayer` at scene init therefore made all instances share
  the last-opened stream. `MoviePlayer::Update` now opens lazily, only when the
  node has been asked to play or has a stop event to deliver.
- With lazy opening and both stop ids bridged, the chain advances further:
  `sci_vignette` -> a second `sci_vignette` open -> `DeadlineIntro`. The stop
  script is observed on `SCIIntro`, but the replay still delivers `1113`
  immediately because `PlayAllocated` does not restart the instance.
- Result: multiple cutscenes now chain, but the intended order
  and per-instance playback state are not yet reproduced.

## 204. Full intro cutscene chain observed (M6, 2026-12-08)

- User-provided retail PC order: `sci_vignette` -> `deadline_vignette` ->
  `intro_vignette` -> first-mission video -> first jungle mission
  (`mm092_escapejungle`), with no language selector or main menu.
- Port trace after the stop-event bridge and single-owner movie fix:
  `sci_vignette` (647 frames) -> an immediate `sci_vignette` replay ->
  `deadline_vignette` (211) -> an immediate replay -> `intro_vignette` (3371)
  -> an immediate replay -> `IntroMain` handler `0x725980`.
  The order of first plays matches the retail order; each is followed by a
  zero-length replay of the same movie before the next handler.
- `MakeMovieActive` stops the previous active MoviePlayer before a new one
  takes the shared Bink handle. This let `deadline_vignette` and
  `intro_vignette` actually decode; before it they opened and never advanced.
- The immediate replays come from the next queued `0x285` handler re-entering
  the same movie. They deliver their stop event at once, so they do not add a
  full second viewing, but they do restart the same stream/audio.
- After `intro_vignette`, `Handler_725980` is a stub; the first-mission video
  and mission entry are not driven yet. `0x725980` is the next unported body.

## 205. Handler_725980 (StartScreen) ported; property-map crash fixed (M6, 2026-12-09)

- `FUN_00725980` (`ev_f177a7a4ead8ee9f74d2b1f240577de040eb94229458366b54592f65f8e4c1fd`)
  is now ported in `IntroMain.h`: state 0 allocates 7 locals, finds
  `StartScreen`/`StartScreenSound`, clones the sound path into local 5 and
  starts the global streamed sound (`mono=false, loop=true`); states 3-5 find
  the three remaining start textboxes into locals 1-3; states 6-9 trigger
  script `0x48/0xD3` on locals 0-3 with `params[0x27]`; state 10 fills text
  slot indices from `list(entity)[params[0x17]]` properties 8/0x14; state 14
  sets property `0x28=1.0` on locals 0/1; state 15 sets the 90 s countdown;
  states 16/17 fade the sound volume; states 19/20 pulse property `0x28`
  between 0.20 and 1.0. When the countdown expires it stops/deallocates the
  sound and stores `Handler_7239B0` (Attractmovie) as the continuation.
- The `0x7227F0` VM thunk calls in that handler are documented no-ops; their
  receiver order (local2, local3, local0, local1, StartScreen) is kept. A later
  decode shows the island at `0x7227F6` jumps to the `0x476280` quantizer tail,
  which reads no stack args at all, so the no-op is behaviourally equivalent
  at these under-initialised call sites.
  An independent assembly review found no provable defects in the ported
  state machine, sound arguments or epilogue.
- `Handler_7239B0` receiver bugs fixed against the assembly: property `0x945`
  is read on `params[0x2a]`, script `(0x53,0xAB)` is sent to the returned node,
  and `0x282` is triggered on the found `Attractmovie` node (previously on
  `MainCtrl`).
- The first traced run then segfaulted in `Handler_7239B0`. The core stack is
  `GetMappedPropertyValue <- EntityType::GetPropertyValue <-
  Node::GetScriptEntityPropertyValue <- Handler_7239B0`. Root cause was a
  pre-existing bug in `Scriptbaked::GetMappedPropertyValue`: it indexed
  `m_PropertiesList` with the global property id (`it->first`) instead of the
  mapped local index (`it->second`), and its copy loop incremented the index
  twice per iteration. Both are fixed, with bounds/null checks. (The same
  first/second confusion was already fixed in `AddPropertyByReference`.)
- Verification: build passes; `--script-selftest` (14/14),
  `--save-selftest` (42) pass. A 700 s traced run then completed without
  crashing (timeout only): `sci_vignette` -> `deadline_vignette` ->
  `intro_vignette` -> StartScreen -> `attractmode` (1895 frames), after which
  the idle attract loop repeats StartScreen <-> Attractmovie.
- `Proc_726E80` and `State_727290` are now ported: fast-forward during the
  start screen stores `Proc_726E80`, which picks a random `list(entity)` row,
  updates `LoadingTB`, triggers `(0x46,0x120)` and global `0x11E` on that row,
  then calls `BuiltinType::LoadScene("/data/overdose_the_game/overdose.scene")`.
  The four under-initialised `SetupCtrlbone` calls in `State_727290` are
  omitted (their `FindNode` cannot match, as in `MenuBuilder_InputCtrlChildren`).
  Runtime input verification of this path is still pending; the select handler
  `0x7273E0` remains a stub.

## 206. Scripted input polling fixed (M6, 2026-12-09)

- `IntroInputCtrl` captured control ids `-1` for all five controls, so
  select/fast-forward could never fire. Root causes, in order:
  1. `DataType::GetTypeByName` did a prefix match, so querying `"Control"`
     returned the earlier-registered `"ControlSetup"`; every control leaf was
     mistyped and `ControlSetup::Start_Impl` (which walks type parents looking
     for `tControl`) found nothing. The match is now exact (case-insensitive).
  2. `ControlSetup::GetControlId_Impl` returned `NULL` (0) instead of `-1` on
     no match in a non-empty list (native `or eax,-1` @0x925155), collapsing
     every distinct control name onto entry 0. Fixed.
  3. `ControlSetup::GetControlPressForce_Impl` returned early for valid ids
     (`controlid < size`); native @0x925241 returns for `controlid >= size`.
     Fixed.
  4. `IntroInputCtrl::Method_13A` can run before `ControlSetup::Start`
     populates the list (Scene::Start traversal order). It now populates via
     `PopulateControlsForScript` first; `Start()` still clears/rebuilds later.
- With those fixed, leaves type as `Control`, `Start_Impl` finds all 10 leaf
  nodes, and Method_13A captures ids `4,3,2,0,1` for
  up/down/select/fast-forward/freeblocks.
- Typing leaves correctly exposed a load crash in `Control::SetKeyStr`:
  the Linux keyboard-name table was a 16-entry placeholder, so native key
  names (`ESCAPE`, `RETURN`, `SPACE`, `UP`, ...) never matched and the
  fall-through loops called `strcmp` on `nullptr` returns from the
  gamepad/DPad helpers. The Linux `KeyboardButtonToStr` now uses the full
  native DIK name table extracted from the EXE (@43A7D0: byte table
  0x43ACA0 + jump table 0x43AAC0 stubs; out-of-range returns `""`), and
  `SetKeyStr` guards every comparison against null.
- The `TOD_INJECT_KEY` diagnostic now also sets the pressed-edge bit (`0x81`)
  that `Control::GetStateInfo` reports, not just the held bit.
- Runtime verification (700 s traced run, Space injected in the start-screen
  window, `TOD_NO_MOVIE_FALLBACK=1`): `[inject] set DIK 0x39` is followed
  immediately by the `StartScreenClick` trigger (State_727290) and `LoadingTB`
  (Proc_726E80), and the log then shows a second
  `Scene instantiate all completed.` — the authored path
  `0x451 -> State_727290 -> Proc_726E80 -> LoadScene(Overdose.scene)` works.
  The run later segfaults during shutdown destruction
  (`StringType::Delete <- ClearEntityProperties <- Entity::~Entity <-
  Scene::Destroy <- UninitialiseGame`, invalid free in `free()`), a separate
  bug in destroying the gameplay scene's nodes; the intro scene's own
  destruction at the transition did not crash.

## 207. Jungle-mission entry chain, first slices (M6, 2026-12-09)

- Mission-load research: there is no second `LoadScene` for the mission.
  `Overdose.scene` already contains the `MM092_EscapeJungle` mission Folder
  (in `shared/overdose.main`); gameplay nodes live in
  `shared/mm092_escapejungle.mission` and load only when that Folder is
  activated by `master_mission_ctrl`. Chain: `init_cache` state 5 ->
  MasterControl `-0x1E` (method `0x448`, cache setup `0x72AFC0`) -> local
  `0x713440` (MasterControl `-15`, `SetLoadedBlock(StartMap)` +
  `UpdateLoadedBlocks`, then `-13`, then `-7` with `{missionId, flag}`) ->
  `master_mission_ctrl` method `0x208` (`0x788520`/`0x78EBD0`) activates the
  mission entry. There is no `-7` in `init_cache` state 6 (earlier §194
  mislabel corrected).
- Ported in this batch: `init_cache` states 6, 9–13 and the `0x719070` /
  `0x720C80` remainders (helpers `0x70F360`/`0x70F150` decoded; a few tail
  helpers remain documented stubs); `master_control` `Proc_72BCE0` faithful
  (port-aid removed), `0x72AFC0` prop-3 source corrected to `param[0x84]*0.5`,
  and proof that `-7` invokes nothing (scan fails, as in native);
  `master_mission_ctrl` `Proc_789900` ThreadMain, entry state `0x78CDA0`
  (broadcast id `0x13b`), `Proc_788520`/`Proc_7886A0`/`Proc_788590` and the
  small store-state handlers. Big machines (`0x78A7C0` mission start,
  `0x789E20`, `0x78ED80`, table-walking states) remain documented stubs.
- `Proc_713440` (the `StartMap` block loader) is still a stub; porting it and
  decoding `master_control_load_ctrl` (`0x746C40`) are the next slices.
- Verification: build passes; `--script-selftest` (14/14),
  `--save-selftest` (42), `--dict-selftest` (16) pass. A 300 s
  `TOD_SCENE=Overdose.scene` traced run now survives `Scene::Start` (previously
  crashed in `FUN_00720C80` op-0xB writes, in `_48A1B0` dispatch, and in
  `FillFastFindNodeVector` recursion — all fixed: list-capacity growth in
  op 0xB, no direct `State_721820` call from `State_721B90`, child recursion
  fix, plus `isKnownNode` guards on `MasterControl` param targets whose slots
  are not yet populated). It times out cleanly except for a shutdown crash in
  `ListType::Delete` while destroying gameplay-scene nodes (garbage list slot;
  the `StringType` analogue is guarded). Follow-up fixes since: `IntegerType`
  gained its missing `CallSetterFunction` override (integer engine setters
  such as `Folder::SetBlockId` were hitting the empty base), the Linux
  keyboard-name table was replaced with the full native DIK table, and
  `GetTypeByName`/`GetControlId_Impl`/`GetControlPressForce_Impl` bounds bugs
  were fixed. A 300 s `TOD_SCENE` run now reaches `0x713440` state 10 with
  `blockId=1` and fires `setloadedblock`/`updateloadedblocks` (Scene ranks
  74/75); it still segfaults only during shutdown destruction
  (`ListType::Delete` registry erase). Mission activation beyond the map
  block load is not yet verified.

## 208. Per-movie sound timing and remaining entry fixes (M6, 2026-12-09)

- User graphical check: Space skipping works; movies had no audible sound.
  Log analysis (`/tmp/tod-manual.log`): each `*_Sound` slot allocated fine,
  but its play trigger (state 7) fired only **after** end-of-stream (then was
  immediately stopped by state 0b), because `video_allocate_finished` (1112)
  was delivered by `MoviePlayer::Update` only when playback ended. Fixed by
  delivering 1112 once when the stream opens and removing the bridge's
  stop-script call (which would have killed the just-started movie).
  Verified in a dummy trace: `opened` -> `deliver allocateFinished (at open)`
  -> state 5 -> sound play (rank 124) -> `deliver stopEvent=1113` at EOS.
  Graphical audio confirmation pending. The black screen + theme music after
  the intro is the StartScreen (black backdrop texture is intentional, §171;
  music is the global streamed sound started by `Handler_725980` state 2).
- Startup crashes fixed along the way: list op 0xB capacity growth in
  `ListType::PerformOperation`; `_48A1B0` frame-search bounds guard plus
  removing the direct `State_721820` call from `State_721B90` (native only
  stores + decreases; the scheduler promotes it); `FillFastFindNodeVector`
  recursing on `baseNode` instead of `child`; `GetEntityPropertyValue`
  null/bounds guards; `Character::GetTextureSetSize` bounds +
  registered-asset check (exposed by enabling integer setters during
  fragment apply).
- Missing `AddMember` lists recovered and added: `master_control` (72),
  `master_mission_ctrl` (43), `init_cache` (7) — all verified against ctor
  assembly push order and defaults. `FUN_0078C720` (mission-table init) and
  `Proc_713440` (StartMap block load) are ported; `State_721820` case 8 now
  pushes the `0x713440` frame via `PushToCallStack` as native does.
- `ListType::Delete`/`DictType::Delete` shutdown crashes: ownership registries
  mirroring `StringType` (registered allocations freed; untracked pointers
  skipped with a bounded log). A 300 s `TOD_SCENE` run still ends in
  `free(): invalid next size` during destruction, indicating earlier heap
  corruption from a bad write somewhere in the entry chain; runtime
  (non-shutdown) behaviour is unaffected.
- StartScreen backdrop (user screenshot reference): the scene render pass was
  gated on `!MoviePlayer::Instance`, which is never cleared on the scripted
  path, so the start screen rendered pure black (music still played). The
  pass now runs regardless of movie state, skipping only the active
  `MoviePlayer` node itself (rendered explicitly on layer 23; submitting it
  twice cycles the frame-buffer list in `_41F950`). `Sprite::Render`/
  `TextBox::Render` no longer early-return on `Disable` (fragment UI nodes
  carry `flags=1`). `TextBox::Render` now resolves text-slot strings via
  `GetGameString` (indices are string-table offsets, not pointers), and
  `TextAsset` dictionary walks are range-guarded. Captured frames during the
  countdown are now ~29% non-black (vignette/text elements) but the
  full-screen `start_loadscreen.bmp` artwork sprite still does not draw —
  remaining gap is that sprite's texture/size application. `Proc_713440`,
  `master_control_load_ctrl` (queue/consumer/final link) and the
  `0x78D3F0` mission-table walk are ported; mission activation past the map
  block load is not yet verified end-to-end.

## 209. Backdrop fixed; skybox/heap guards; mission consumer still missing (M6, 2026-12-09)

- StartScreen backdrop **fixed** (observed: offscreen capture frame 6000 now
  44.1% non-black, centre pixel artwork colour; `TOD_SPRITE_SKIP=License_UK`
  probe showed 45.8%). Root causes, in order: (1) `Sprite::Render` resolved
  its texture at property-apply time and never re-resolved — the Linux
  `/data`-prefix retry goes through the defrag-index `FindLoadedAsset`,
  which misses permanently; render-time re-resolution added (precedent:
  `Model::ResolveModelTexture`). (2) The full-screen `License_UK.BMP` plate
  (256×128 DXT1, 83% opaque black, 0% transparent by decoded histogram) was
  submitted at layer 25 over the artwork (layer 24) because the `Disable`
  gate had been removed from `Sprite`/`TextBox::Render`. Native `_88C310`
  gates on flag bit0|bit16 or Invisible (asm-verified 0x88C310). The gate is
  restored, and `Handler_725980` now clears `Disable` on the StartScreen
  sprite (state 14) and the four start textboxes (states 6–9) — port bridge;
  the native clearing mechanism (likely the `0x48/0xD3` trigger) is not yet
  identified. `License_UK` therefore never displays (license phase shows
  text on black) — accepted gap. (3) `GfxInternal_OGL::RenderTexturedQuad2D`
  now alpha-blends (SRC_ALPHA/ONE_MINUS_SRC_ALPHA) like the triangle/noise
  paths; no pixel change for the plate (opaque texels) but correct for
  fading sprites.
- `Scene::UpdateLoadedBlocks_Impl` (Linux): dropped the once-only guard;
  every call now loads any desired slot (0–7) whose folder lacks block data
  and was not already loaded (pointer-keyed guard, since `hasBlockData` is
  not reliably set by `LoadFragment`). Mission slot 2 can now load.
- Mission links ported (REA `ev_760bf51c…`, `ev_e70a8e79…`,
  `ev_2247a7bf…`, `ev_3283984c…`, `ev_b5e6c83e…`): `State_74C2A0` now stores
  the consumer frame (`Proc_746410` group, method `0x13a`) instead of
  unwinding; `Proc_74A8F0` states 0–5 (filtered-list build) implemented and
  exit pops correctly; latent unwind-stub destructors on load-ctrl replaced
  with decrease-only handlers. Runtime proof still missing: in an
  engine-flow run with Enter injected at StartScreen, `loadctrl`'s
  `0x13a` store trace never fires (broadcast reaches other nodes), so the
  consumer thread is likely never created — next step is tracing
  `TriggerGlobalScript`/`_48A7E0` dispatch for the load-ctrl node.
  `713440 state22` target (`MasterControlParams[0x60]`) reads nil — that
  trigger is only the UberBlackScreen fade, cosmetic.
- Shutdown heap corruption localised (static audit, ASan-blind due to
  `MemoryManager` pools): `init_cache` stores use native offsets (word
  ≤528) against a 366-word port `cache` allocation (344 members) and a
  0-word `common` allocation — every store lands +10 words late, several
  past the allocation, exactly matching the `0x3f733333` string-slot and
  `[dict]`/`[list]` destroy signatures. Mitigation: `CopyScriptParameters`
  allocates +1024 zeroed slack words (typed deletes only visit real
  offsets). Real fix remains reconstructing native `cache` (≥497) and
  `common` member lists. `ScriptThread::ResetCallStack` off-by-one fixed.
- `SkyBox::Render` crashed on the newly loaded StartMap skybox
  (unresolved model asset, garbage pivots vector / framebuffer / matrix
  index — same serialized-garbage pattern as `TextAsset`). Guards added:
  vector-storage plausibility, unresolved-asset skip, bogus framebuffer
  discard, index bounds in `UpdateMatrixAtIndex`/`PushMatrix`. Direct
  300 s `TOD_SCENE` run now completes with no corruption report.
- Diagnostics added (env-gated, zero cost unset): `TOD_SPRITE_TRACE`,
  `TOD_SPRITE_SKIP`, `TOD_TEX_TRACE`, `TOD_MISSION_TRACE`.

## 210. Thunk-as-enable; native cache/common reconstructed; LoadCtrl unreachable (M6, 2026-12-09)

- `0x7227F0` correction (asm-verified): call sites enter the VM thunk
  itself, not the `0x7227F6` island; the earlier "proven no-op" conclusion
  was based on the wrong entry. No `AND flags+0x28` bit0-clear exists in
  .text; the five Handler_725980 thunk sites (4 TBs after slot-index set,
  sprite at state 14) are the only operations on exactly those nodes.
  Port now implements every `0x7227F0` site as `Disable = 0` on its
  receiver (Handler_725980 via `startScreenThunk`, Handler_726440 tails,
  Proc_726E80 LoadingTB), replacing the §209 state-6–9 bridge clears.
  `settextslot` (0x48/0xD3) does not touch flags. License plate: no native
  enable site exists — it never displays in PC retail (inferred).
- Native script sizes corrected (ctor disasm): `cache` has **508**
  members (not 344; port list was truncated at 0x4fe, header 22 vs native
  32 words → the +10 shift), allocation 540 words, stores satisfy
  `word = 32 + localId` (max 528). `common` has **167** members,
  allocation 205 words (locals 11/13/17 = words 33/35/39 match the
  hardcoded stores). Both lists reconstructed in `scripts/cache.h` /
  `scripts/common.h` (common compiled flag fixed `(true,false)`).
  `params` in `init_cache` stores is confirmed the cache node's
  `m_Parameters` (native reloads CacheScriptNode global per store).
  The +1024 slack stays (other scripts' lists still stubs).
- Mission sender found: positive `0x369` is never triggered natively
  (whole-.text asm scan). `State_72D870` (master_control 0x1EF, now
  ported with the `State_72EDE0` frame install) sends **-26** to
  `params[0x30]`; negative ids index the target's method list, so -26 on
  a mission node selects index 24 = `0x369` → `Proc_78D3F0`.
  `State_78FE50` (writes params[0x64] for the b35d/0x354 branch) and the
  `Proc_72C650` body remain stubs; `params[0x30]` = MissionCtrl is
  inferred, not proven.
- Dispatch instrumentation (`TOD_DISPATCH_TRACE=1`): `_48A7E0` exit
  reasons + per-node `0x13a` outcomes. Engine-flow proof: the `0x13a`
  DFS completes (736 dispatch lines, no broadcast abort), yet the
  load-ctrl node is never visited. Direct tree walk at `713440` state 1
  (env probe): 439 nodes visited, `MasterControl` found with **zero
  children linked**, node `LoadCtrl` (present in `overdose.main` data)
  unreachable. Blocker is fragment child-linking/timing for the
  MasterControl subtree, not dispatch. Next: probe the walk again at
  state 22+ (linked late vs never) and inspect the fragment post-walk
  parent pass for Overdose.main composite chunks.
- SkyBox ctor now initialises `m_ModelMatrixIndex = -1` (native leaves
  +0x100 uninitialised — objdump @8F2360; assets are placement-over-
  serialised-bytes by design, nodes are ctor-created, so per-class
  guards remain the pattern).

## 211. Backdrop orientation, TOD_NO_MOVIE, banner + selector test (M6, 2026-12-09)

- StartScreen artwork was rotated 180° (world matrix −1/−1 with UVs fixed
  to named corners). `Sprite::Render` now swaps opposite-corner UVs for
  axis-aligned 180° rotation. Verified: frame matches rot180(previous)
  at 94.1%. Window-resize viewport mismatch remains (run at 800×600).
- `TOD_NO_MOVIE=1` was honoured nowhere (only `TOD_NO_MOVIE_FALLBACK`
  existed); headless runs only appeared to skip via fast dummy decode.
  `MoviePlayer::Update` now skips Bink open under `TOD_NO_MOVIE=1`,
  delivers allocateFinished, and finishes as EOS (verified: 0 opens).
- Banner `PLEASE SELECT LANGUAGE` is `LanguageTB` (branch-1 `m_Text`),
  not StartScreenTB (slot indices 85/97 from the language element are
  correct). MenuBuilder now hides the selector group (LanguageTB,
  FlagSelectionSprite, Vinette1/2, LangArt children) when
  `SelectLanguage` matched a row — the retail-PC preselected path.
  Verified: LanguageTB no longer renders in preselected flow.
- Interactive selector testable via `TOD_FORCE_LANGUAGE_SELECT=1`:
  `SelectLanguage` reports not-preselected and `State_727210` installs
  `Handler_726440` instead of the movie chain (no native PC entry
  dispatch to 726440 was found). Bugs fixed en route:
  `ControlSetup::SetWaitForControllerText` dereferenced `args[1]` (the
  integer index) as a Node; `TextBox` slot-list deletes double-freed
  (no null-out/plausibility) and `Handler_726440::setTextSlot` called
  through stale/wrong-type params slots. Headless forced run now sits
  in the selector polling input without crashing; graphical key
  response untested.
- Space-skip regression localised: sci-stage `0x451` dispatch to
  MainCtrl fails `no-frame-match` (group first=6 grouplen=5; top frame
  differs by stage) while the intro stage dispatches `handled` and
  fast-forwards. `FastForwardMovieState` movie pointer is non-nil.
  Next: compare frame funcptrs at sci dispatch vs the five `0x451`
  group handlers (symbolise offsets) and check the `0x285` install
  chain that should place a `Handler_7235F0` frame on the stack.

## 212. Forced selector removed from final build; preserved as patch (M6, 2026-12-09)

- Per user decision, the interactive-selector test wiring
  (`TOD_FORCE_LANGUAGE_SELECT=1`: `MenuBuilder_SelectLanguage` reporting
  not-preselected + `State_727210` installing `Handler_726440` instead
  of `Proc_725920`) is **removed from the shipped flow**. The game is
  back to the retail-PC in-game state: language preselected by country
  code (uk), selector group hidden, movies → StartScreen → game.
- The removed hunks are preserved in
  `scaffold/forced-language-selector.patch` (applies cleanly to the
  reverted tree; re-enable with `git -C ../TOD_tools apply
  ../tod-recomp-repo/scaffold/forced-language-selector.patch` + env
  flag). `Handler_726440` remains ported in-tree (dead on PC, as in
  native). Bug fixes exposed by the forced path stay in-tree:
  `ControlSetup::SetWaitForControllerText` args validation, TextBox
  slot-list delete guards/null-outs, `Handler_726440::setTextSlot`
  receiver type guard.
- Forced-selector screenshot (user-local capture, not committed):
  `~/Pictures/language_selector_forced.png` — prompt + vinette flags
  visible, language-name TBs not rendering headless (branch-2
  dictionary unresolved at capture timing), flag sprites rotated.
  Graphical key response (arrows/confirm) was never tested before
  removal.

## 213. Fragment linking fixed; Space-skip fixed; mission ports (M6, 2026-12-09)

- Nested fragments never applied: authored fragment properties are bare
  relative names (`MasterControl.fragment`, `HUD.fragment`, …) but
  `AssetManager::GetResourcePath` returned the path unchanged, so
  `FindLoadedAsset` exact-missed every nested fragment (3085-node
  tree was really 439). Relative resolution added (absolute untouched;
  unique-basename match over the resident registry, else last-loaded
  dir candidate). Tree now walks 10388 nodes; `LoadCtrl` found under
  `MasterControl` (`master_control_load_ctrl(NodeLogical)`), consumer
  store fires (`74C2A0 store consumer`). Collateral guards for newly
  applied fragments: `MotionAnimSlot` anim-info index bounds (ctor −1
  sentinel tripped truthy-check setters) and `GeometryEffect::
  AddKeyFrame` append OOB (manual shift → `vector::insert`).
- `Node::FindNode` named compares used `strlen(nodeName-of-node)` as
  the compare length — prefix match made `Start` win a `StartMap`
  query in the full tree. Full-length equality required now (model
  alias branches unchanged). `StartMap` Folder loads via state 10/11.
- Space-skip: dispatch was always healthy (injection frame 2000 landed
  in GameIntro, after sci ended at frame 647). Real blocker was
  `Method_3D9` (`0x722F20`): port had `waiting_for_allocation`
  (params[9]) test inverted — native `je` takes the body on zero
  (playing state). Fixed; verified headless injection at frame 300:
  `0x723750` → `0x3d9` → movie stop script → teardown → next vignette,
  no natural EOS.
- Ported `Proc_72C650` (master_control main-loop body, asm
  0x72C650–0x72D45D) and `State_78FE50` (writes params[0x64] from
  mission-table entry+8, installs `Proc_78D0E0`). Deviations in-file:
  `0x72A870` stubbed inline, clone-aliasing via port Clone guard,
  list op4 still no-op in port, bitcast control queries via public
  `*ForScript` helpers.
- Remaining mission blocker: `0x1EF` dispatch to MasterControl (which
  sends −26 → mission `0x369`) never occurs; no `78E8B0` entry trace.
  Consumer is stored and StartMap loads, so next hunt is the `0x1EF`
  sender (authored StartMap trigger vs `Proc_788590` −13 chain).

## 214. Mission chain reaches RealTimeInputCtrl; realtime methods missing (M6, 2026-12-09)

- `MasterControl params[0x30]` is member 7 `RealtimeInputCtrl`
  (property `0x6C6`, Entity), **not** MissionCtrl — the earlier
  inference was wrong (both lists have an index 24). Writer is
  `State_72C580` via helper `0x72B530` (FindNode by name + `_86B4B0(7)`
  store); only the member-7 store is ported (rest of helper pending).
- `Proc_713440` state20/21 sends −13 → MasterControl index 11 =
  `0x1EF` → `State_72D870` sends −2/−26 to RealTimeInputCtrl.
  Verified runtime: −13 `handled`, `72D870` trace shows correct
  target after the store landing (below).
- `Node::FindNode` fast path returned nil without slow-walk fallback
  when the FastFind vector was stale/empty for the scene (early
  broadcasts) — slow recursive fallback added. This was why the
  member-7 store read nil at broadcast time.
- Negative-id dispatch now traced (`TOD_DISPATCH_TRACE` includes
  `scriptId < 0`; dedupe key includes id+result). −26 to
  RealTimeInputCtrl exits `index-oob` (first=24): port registers
  ≤24 realtime methods, native ctor has 35. Next: port realtime
  registrations + index-24 (`0x3F1`) body and its thread-creation
  path (`_48A1B0` field_60 group walk for the −26 group).
- No authored StartMap trigger exists (fragment is Light/SkyBox/
  Sprite only); player spawn completes at scene load. Alternate
  native −26→MissionCtrl sender exists in load_ctrl cluster
  (`0x74B5FC`, function `0x748840`, port stub `Proc_748840`).

## 215. Realtime-input registrations restored; −26 handled (M6, 2026-12-09)

- `master_control_realtime_input_ctrl` was an empty stub (0 members,
  0 methods, wrong compiled flag). Reconstructed from native ctor
  `0x75DB40`: 52 members, **35 methods**, 44 locals, `field_60 =
  Proc_7552C0`. Port `CalculateSize` groups contiguous same-id runs:
  `0x3F1` group is first=24 len2 (entries idx24/25, handlers
  `0x75BD00`/`0x7563F0`).
- Thread creation for −26 cannot come from `_48A1B0(node,24)` (neither
  group handler is `field_60`); it comes via idx0 (`-2`/`0x13B`,
  handler == `field_60`): body `0x75D7E0` stores `Proc_75D760`, which
  pushes a `Proc_7563F0` frame; later −26 matches entry 25.
- Verified runtime: `-2` and `-26` both `dispatched=1 why=handled`;
  `75D8E0` body fires (Cache254 params[0xA8]=0, stores deferred
  `Proc_758D60`). `Proc_758D60` (46-state machine, jump table
  `0x759B34`) is the next slice — mission forwarding presumably there.
- `Node::FindNode` slow-walk fallback added (fast path returned nil
  on stale/empty FastFind at early broadcasts, no fallback).

## 216. Proc_758D60 ported (poll loop); entry via Trigger_Root_Mission next (M6, 2026-12-09)

- `Proc_758D60` ported (46-state realtime poll machine, realtime
  header). Verified runtime: init states run (shutters, scene
  trigger), then it sits in the state-45 poll loop (188k entry
  traces in 400 s) — arm states 41–43 (`MissionCtrl params[0x80]=1`)
  unreachable headless, likely because the realtime `params[0x10]`
  controls node is never assigned (polls skip to poll-9 via null
  guards). No mission send exists in `758D60`; its only MissionCtrl
  touch is the `params[0x80]=1` store, and no ported reader of that
  word exists in `master_mission_ctrl.h`.
- Automatic entry candidate (native asm, subagent E): 
  `Trigger_Root_Mission` `FUN_7FFD60` sends `-5 {missionIndex,1}` to
  MissionCtrl when `CommonParams[0x84]==params[0x04] &&
  params[0x1C]==1 && params[0x08]==2` — port header is a stub.
  `State_78EBD0` (0x208) with args[1]!=0 and a nonzero mission word at byte offset +0x08 installs `Proc_788590`,
  whose state 0 sends `-13` mode 5 to MasterControl (→ `0x1EF` →
  realtime chain already verified). Next: port `FUN_7FFD60` and its
  dispatch entry (`Scene::Start` broadcast scope).

## 217. Trigger_Root_Mission ported; 0x13A start body next (M6, 2026-12-09)

- `FUN_7FFD60` ported in `Triger_Root_Mission.h` (filename keeps the
  decompiled typo) with full native registrations (field_60
  `0x7FFB60`, 11 members, 8 methods, 5 locals). Gate: this
  `params[0x04]` (Method) == CommonScriptNode `params[0x84]`
  (PLAYER_NODE); sends `-5 {Start_Mission(member4, default -1), 1}`
  to MissionCtrl when `Trig_on==1 && mode==2`, or `Trig_on==0 &&
  (mode==1||mode==0xB)`. Dispatch entry installers `0x204/205/20A/
  20B/20C` (stamp Method/mode, install `0x7FFCF0` frame) ported.
- Unreachable yet: the `0x13A` start body (`State_8003D0` →
  `FUN_8001F0`, stores `0x7FFCF0`/`0x7FFBD0`) is still a stub, so no
  `0x7FFCF0` frame exists for positive `0x204`-group dispatch.
  `Scene::Start` broadcast (`start`=0x13A) itself matches native.
- No `Trigger_Root_Mission` node instance in the scenes loaded so
  far (bounded grep of verify logs); node may live in the mission
  block fragment itself. Next: port `State_8003D0`/`FUN_8001F0`.

## 219. Proc_748840 ported; −26 send is in Proc_74A8F0 tail (M6, 2026-12-09)

- Correction: the native `-26` → MissionCtrl send (@0x74B5FC) is in
  **Proc_74A8F0** (tail, gates 0x11/0x12), not Proc_748840.
  `Proc_748840` (37 states, fade/alloc prep + queue scan) is now
  ported and wired as the state-0 push from `Proc_74A8F0` (only
  native pusher besides stub `Proc_74B760`). It never enqueues.
- First-enqueue circle: the only `0x273` sender in port+native grep
  is `Proc_78D3F0` (needs −26 first); consumer queue `params[0x0C]`
  initial fill is unlocated — likely authored/script-seeded before
  `Proc_713440` state20. Runtime: no `748840` entry traces (consumer
  never dequeues), no crash.
- Next: port `Proc_74A8F0` states 0xA–0x13 tail (name walk → gate
  0xF `TS(0x4D,0x52)` → gate 0x10 `−9` → gate 0x11 `−26` send →
  gate 0x12 → push `Proc_7478E0`) and find the `params[0x0C]` fill.

## 221. Queue seeding is script-side (State_7469C0); sender in FUN_6CA2D0 (M6, 2026-12-09)

- Decoded `MasterControl.fragment` (asset 825): LoadCtrl record has
  **no** `Load_pending_list` (0xCEE) property and no list payload —
  fragment seeding verdict (d) script-side. Stream = 34 creations +
  1169 property records, global ids confirmed by sibling props.
- Receiver `State_7469C0` (0x406) now ported: gates (Master
  params[0x128]==0, arg!=0, no saved stack), `-51` to Master
  params[0x3C] node, temp s_blockload named from arg node, op-9
  appends to CacheParams[0x460] (local prop 3) and [0x464] (prop 2)
  lists when GetBlockId!=0, wake + Decrease. Trace
  `[mission-trace] 7469C0 enqueue`.
- Sender located: `FUN_006CA2D0 @0x6CC1C7` pushes `0x406`,
  `TriggerGlobalScript(0x86A340)` on MasterControl `params[0x4C]`
  node, arg = element of its `params[0x23C]` list at index
  `params[0x24C]`. Owning file `HUD_intermission.h`; the segment
  (`0x6CC141–0x6CC1D0`) and its dispatch entry are the next slice.
  Queue stays empty until that sender runs (consumer re-checks on
  wake, so late enqueue still drives the chain).

## 223. HUD dispatchers ported; realtime controls unassigned (M6, 2026-12-09)

- `Thread_6CECE0` state 0 (call `Proc_6CA2D0` when `params[0x2C0]`
  armed, gate 3) and `Proc_6CE3C0` state 3 (timer-guarded call) plus
  `State_6D3190` (0x3C2 body: `params[0x180]=arg`, arg8→4 remap,
  calls `Proc_6CE3C0`) ported in `HUD_intermission.h`. Other states
  park/stub as documented.
- Runtime: chain still silent — `758D60` sits in poll-9 (state 45),
  no `0x3C2` sends, queueLen=0. Blocker moved upstream: realtime
  `params[0x10]` (ControlSetup node) never assigned, so all
  Down/Pressed polls in `758D60` skip via null guards. HUD thread
  creation also unresolved (no 0x13A/0x13B group; −3 would create
  via idx1 group 0x161 if ever sent).
- Next: realtime thread-init audit (`Proc_7552C0` field_60,
  `Proc_7552C0` field_60,
  `Proc_75D760`, `Proc_7563F0` states) for the `params[0x10]`
  ControlSetup assignment source.

## 235. Segment B ported; population is Proc_6C8D06 (M6, 2026-12-09)

- `Proc_6C5FE0` segment B ported (B1 menu-option colour/pos loop +
  tail gates; B2 loop C over `[0x240]`/`[0x23C]` lists with
  taxi-colour + `[0x70]` SetPos, exit calls `Proc_6C3A10` unless
  `[0x174]==6`). Verified runtime: B2 entry (294/2A4/29C all 0,
  `[0x244]`=6 items), loopC exit, 6C3A10 call trace. No `[0x2FC]`
  store in B (native-verified).
- Population verdict: `[0x28C]=1` + `[0xB4]` op-9 appends live only
  in `Proc_6C8D06` (@0x6C9ABA store before `call 6C5FE0` @0x6C9ACB),
  called from `Proc_6CA2D0` kind branches (@0x6CAB6F..0x6CB07D,
  8 sites) + wrapper @0x612733. Fragment is not the source.
  `Proc_6C3A10` reads both slots, stores neither. Next slice:
  `Proc_6C8D06` + its kind-branch callers.

## 227. HUD 0x161 installs 6AEeb0; 6D62D0 store next (M6, 2026-12-09)

- `State_6C0BA0` (0x161) ported: helper `0x6BDA80` stubbed to its
  slot contract (param population + `0x468` trigger missing),
  `Dispatch62E140` inline, saved-stack gate, then
  `StoreMethodInformation(6AE490, 0, 6AEeb0, …)` — the installed
  next handler is `6AEeb0`, **not** `6CECE0` (corrects §226 guess).
- Verified runtime: `HUD161 install 6AEeb0` fires; HUD thread
  created via 0x161 broadcast (`frames=2`); `0x3C2` dispatch now
  exits `no-frame-match` (was `no-thread`). Remaining chain:
  `6AEeb0` frame → `0x482` body `6D62D0` store
  `(6AEeb0,-1,6CECE0,…)` → promotion pushes `6CECE0` → `0x3C2`
  handled → `6D3190` → `6CE3C0` → `6CA2D0` → `0x406` send.

## 228. Thread_6AEeb0 + State_6D62D0 ported; 0x482 sender is HUD_root (M6, 2026-12-09)

- `Thread_6AEeb0` entry segment ported (Adjust(1), Cache[0x264]
  params[0x50]=0, Cache params[0x84C]=0, park state 1; gate-2 pop
  tail with StackSize dec). Verified: entry trace fires, frames=2.
- Correction: `Thread_6AEeb0` never calls `6D62D0`. The `0x482`
  senders are HUD_root bodies `@0x6FA230` (method 0x280, handler
  0x6FA1E0) and `@0x6FAA90` (0x280, handler 0x6FA290), both sending
  `0x482` to the node's `params[0x30]` (InterMission_HUD) guarded by
  `params[0x50]!=0`. Those bodies are still stubs in `HUD_root.h`.
- `State_6D62D0` ported (full cascade: Cache[0x84C]=1, −3/−9 sends,
  param block incl. `[0x2D4]=1` + `[0x174]=Cache[0x264].params[0x50]`,
  −14, Cache[0x264] sub-node sends, store tail
  `(6AEeb0,-1,6CECE0)`). `Proc_6BC580` helper stubbed (fills
  `[0x150]/[0x13C]/[0x154]/[0x14C]/[0x140]/[0x144]/[0x148]` from
  Cache[0x25C] — likely needed later). Promotion phase −1 needs two
  Enqueue passes (Tick converts, gate-2 pushes) per port model.
- Next: port HUD_root `0x280` bodies (0x6FA230 + 0x6FAA90) and find
  their sender; also `Thread_6CECE0` state clearing `[0x2D4]`
  (@0x6CF2AF) since `State_6D3190` early-exits while set.

## 234. Proc_6C5FE0 ported; runtime takes segment B (M6, 2026-12-09)

- `Proc_6C5FE0` ported in `HUD_intermission.h` (entry gates, path-A
  loop progression modelled, SET/CLEAR flag segments with exact
  store order, converge segment; segment B + sprite loops +
  helpers `0x6C5780`/`0x6C3A10` documented deviations). All 5
  Thread_6CECE0 branch call sites wired (b1/b6/b7/b8/b9).
- Verified runtime: writer entry trace shows `28C=0 countB4=0
  250=0 CC=0` — both entry gates fail, so native takes segment B
  (@0x6C6E88, no `[0x2FC]` store there). `[0x28C]`/`[0xB4]`-list
  population source unlocated (candidates: fragment defaults,
  `Proc_6BC580`/`Proc_6C3A10` helpers stubbed in 6D62D0/6C5FE0
  ports, Thread_6CECE0 branch predecessors). Next slice.

## 233. 6CE3C0 arg4 block ported; [0x2FC] writer missing (M6, 2026-12-09)

- `Proc_6CE3C0` `[0x180]==4` block ported: `[0x2FC]==1` gate →
  `−19 {0x5A,1.0f}` to Master params[0x3C] → saved gate →
  `[0x330]==1 || [0x29C]==1` → `Proc_6CA2D0` call; fallback
  `0x4A0/0x4A1` self-sends. Verified runtime: block entry trace
  shows `2FC=0 330=0 29C=0` — gate fails every time (47112 body
  calls / 250 s), Tail51 exit.
- `[0x2FC]=1` writer is `Proc_6C5FE0` (@0x6C67F0, with `[0x414]=1`;
  clearing store @0x6C689F) — unported, currently deviation no-op
  at Thread_6CECE0 branch sites. Next slice: port it + call sites.

## 232. Thread_6CECE0 [0x2D4] clear ported; 6D3190 passes gate (M6, 2026-12-09)

- `Thread_6CECE0` rewritten as goto-resume machine: state-0 segment
  (existing) falls through gates 1–5, Cache[0x314] gate-6 block,
  `[0x2EC]` gate-7/8 blocks, mark-0xBA sprite block, `params[0x174]`
  switch converging on the clear block (`[0x2D4]=0` @0x6CF2AF,
  62E110Clear), gate 0x58 → tail gates 0x59/0x5A → park 0x5B.
  Secondary clear (@0x6CFD6D, state 0x14 branch) also ported.
  Unported states 0x15–0x39/0x3A/0x3B keep park stub.
- Verified runtime: `6CECE0 clear2D4 state=0 174=1` fires;
  `State_6D3190` now passes its entry gate (`arg=4 180=4` traces
  repeat under held Enter) but `Proc_6CE3C0`'s `[0x180]==4` block
  (@0x6CE735, requires `[0x2FC]` check, `−19` send to
  Master[0x3C], then `[0x330]==1||[0x29C]==1` → call `6CA2D0`)
  is unported — no `6CE3C0 call` trace, queue still empty.
  Next slice: that block.

## 231. Realtime −5 senders ported; chain reaches 0x3C2 handled (M6, 2026-12-09)

- `Proc_756640` (16 states), `Proc_756FF0` (states 0–12; analog
  tail stubbed), `Proc_759DC0` (states 0–21; tail stubbed) and
  installers `State_75DA00/75DA60/75DAC0` ported in realtime header.
  All four native −5 sends target the Cache[0x264] HUD node itself;
  `758D60` gate11 port target corrected accordingly (was
  params[0x30] child).
- Verified runtime chain: `758D60 −5` → HUD_root `handled` (Alt2
  frame) → Body B `0x482` send → `6D62D0 install 6CECE0` →
  `0x3C2 dispatched=1 why=handled`. `State_6D3190` then silently
  Decreases (its `[0x2D4]!=0` entry gate; `6D62D0` set it to 1).
- Next: `Thread_6CECE0` segment clearing `[0x2D4]=0` (@0x6CF2AF),
  after which held polls should drive `6D3190 → 6CE3C0 → 6CA2D0 →
  406 send → enqueue → BLOCK LOAD (3)`.

## 230. HUD_root Method_161/284 ported; −5 senders in realtime cluster (M6, 2026-12-09)

- `Method_161` ported: eight `0x11E` sends (params[0xC..0x3C]
  nodes), `Dispatch62E140` (clear bit0 only, no `|1`), saved gate,
  `Store(ThreadMain,0,ThreadAlt2)`. `Method_284` judged bounded
  (straight-line, like 280_B) and ported full: `0x11F` entry send,
  62E110Clear chains, SetFlags `−4` segment, `0x399`/`0x260` sends,
  `Store(Alt1,-1,Alt2)` tail.
- Verified runtime: `HUDroot161 install Alt2` fires; HUD thread
  frames=2; realtime −5 to InterMission_HUD exits `no-frame-match`
  (needs 6CECE0 frame — still circular via 748840 hud_m5, which
  itself needs a dequeue).
- Remaining first-send candidates (native asm): realtime-cluster
  functions `0x756640` (@0x75670F, @0x7572AE) and `0x759DC0`
  (@0x75A1A5) send `−5` to HUD_root. `0x759DC0` is a registered
  handler (methods 0x13D idx2, 0x3EF idx22). Next slice.

## 229. HUD_root 0x280 bodies ported; Method_161 install next (M6, 2026-12-09)

- Body A (@0x6FA230): `params[0x50]!=0` → `0x482` send on
  `params[0x30]`, Decrease tail. Body B (@0x6FAA90): 62E140 chains,
  `0x484` send, SetFlags segment, nine 62E140 param clears, `0x482`
  send if `params[0x50]!=0`, then installs Alt1 frame
  (`Store(Alt2,-1,Alt1)`). Both ported in `HUD_root.h`.
- Sender is negative: `−5` → HUD_root index 3 (0x280/A). No native
  positive-0x280 sender exists (whole-.text scan). Ported −5 sender
  already exists in `Proc_748840` (hud_m5) — but that runs only
  after a dequeue… and in `758D60` B-waits (gate 11, target differs).
- Frame installs remaining: `Method_161` tail
  `Store(ThreadMain,0,ThreadAlt2)` (@0x6FAFCF) and `Method_284`
  tail `Store(Alt1,-1,Alt2)` (@0x6FAA79) — both still stubs.
  Without 0x161, −5 dispatch no-frame-matches. Next slice.

## 226. HUD params[0x30] stored; 0x3C2 thread creation fails (M6, 2026-12-09)

- `HUD_root` member 10 = `InterMissionHUD` (0x7D4). Store site is in
  the Method_13A helper (SecuROM-dispatched fragments @0x8297CD):
  `FindNode("InterMission_HUD")` → `_86B4B0(10)` → `params[0x30]`.
  Bounded slice ported in `Method_13A`; remaining 18 helper stores
  still stubbed. Verified: store trace fires, `params30` non-null.
- Chain now: `758D60` poll6 fires under held Enter → `0x3C2` sends
  to `InterMission_HUD` — but dispatch exits
  `no-thread->48A1B0 result=0` (group first=8 len2, neither handler
  is field_60). HUD thread is never created: the `0x161` broadcast
  (713440 state3) should create it via field_60-walk, but its body
  `State_6C0BA0` is a Decrease-only stub and presumably installs the
  `6CECE0` frame natively. Next slice.

## 225. database_input_ID mistyping fixed; HUD params[0x30] next (M6, 2026-12-09)

- Root cause of −1 control ids: `LoadScript` resolves parent types
  via prefix `GetScriptEntityByName`, so `database_input_ID(Control)`
  nodes were mistyped `…(ControlSetup)` (registered first) and never
  registered by `Start_Impl` (chain contains `tControl` only).
  `GetScriptEntityByName` now exact-length case-insensitive (native
  @0x862C70; `GetTypeByName` was already fixed). Authored bindings
  are in `.main` (`key=28/RETURN` for menu_select,
  `Specific_ID(0xA9F)`, `AllowReMapping(0xE9D)` — members added to
  `database_input_ID.h`, plus guarded `tControl`-inheriting type
  attach). Verified: ids resolve (menu_up=27, menu_select=22,
  pause=34), poll6 `pressed=1` under held Enter.
- Poll sends now fire but target is null: `Cache[0x264]` HUD node's
  `params[0x30]` (HUD_intermission child) is never stored —
  `HUD_root` method bodies are stubs. Next: port the HUD_root
  body that stores it (handlers 0x6FA1E0/0x6FA290, methods
  0x280/0x284).
- `758D60` lazy controls fallback has a bail-context caveat: helper
  rows truncate if `HasSavedCallStack()` in that frame representation
  (native 7563D0 context has none) — passed null thread there;
  remove once a real `0x3ED` dispatch is proven.

## 224. Controls assigned; ids −1 (database_input_ID registration) (M6, 2026-12-09)

- Assignment source found: helper `FUN_007559B0` (Cache[0x304] "PC"
  ControlSetup → realtime `params[0x10]`, then 34 name→id rows),
  called only from `State_7563D0` (method 0x3ED). Ported
  (`AssignControlsFromCache`) + lazy s0 fallback in `758D60`
  (non-native, documented; no 0x3ED sender located in port).
  InitCache already stores Cache[0x304] (`init_cache.h:738`).
- Poll helpers bitcast control ids (native Impl reinterprets float
  bits as index; port Impl truncates value) — `idValue` conversion
  added in realtime poll helpers.
- Verified runtime: assign trace fires (`PC`, `Controller_input`),
  but all stored ids are **−1**: menu leaves under PC are
  `database_input_ID(ControlSetup)` nodes, which `Start_Impl`
  skips (it only registers `Control`-derived types; PC list has
  16 entries, none of the menu_* names). `TwoStickSetup` instance
  (5 controls incl. menu_select) is a different node. Next:
  database_input_ID node class/registration in `Start_Impl`
  (native type global @@0xA3E158, creator @0x924590).

## 222. FUN_6CA2D0 ported (dispatchers still stub) (M6, 2026-12-09)

- `HUD_intermission.h` was a bare stub; now full ctor (248 members,
  32 methods, 31 locals, field_60 `ThreadMain_6AE490`) +
  `Proc_6CA2D0` ported: entry cascade to kind-switch, `0x406` segment
  (arm-tail when `params[0x32C]==0`, else send on MasterControl
  `params[0x4C]` LoadCtrl), `-19` segment (@0x6CB82B, kind==5),
  `-20` segment (derived dead code, ported in place). Other kind
  branches documented no-ops.
- Reachability gates for 0x406: `params[0x29C]==0`, `[0x280]==
  [0x284]==0`, `[0x294]==0`, `[0x330]==0`, `params[0x174]!=5,3`,
  element kind `[elem+0x10]==0xB`, `[elem+0x20]!=0`.
- Dispatchers `Proc_6CE3C0` (called from method 0x3C2 body
  `0x6D3190`) and `Proc_6CECE0` state 0 remain stubs — `Proc_6CA2D0`
  uncalled at runtime. `758D60` sends `0x3C2` to HUD `params[0x30]`
  (inferred HUD_intermission instance) on control presses; headless
  idle never sends (controls node unassigned → polls skip to poll-9).
  Next: port `Proc_6CECE0` state-0 fallthrough + `Proc_6CE3C0`
  state-3 call sites in the same header.

## 220. 74A8F0 tail ported; queue seeded empty (M6, 2026-12-09)

- `Proc_74A8F0` tail (states 0xA–0x14) ported in
  `master_control_load_ctrl.h`: element walk (clone → FindNode →
  −43/−20 sends), exit `−9`, **`−26` send to MissionCtrl** (@0x74B5FC,
  index24 = 0x369), push `Proc_7478E0` (still stub), tail-clear.
  `Proc_748840` state-0 push wired from `74A8F0`.
- Runtime probe at consumer store: queue list pointer valid but
  `queueLen=0` — fragment seeding of member 0
  (`Load_pending_list`, prop `0xCEE`, verified against
  properties.txt) never lands elements. Consumer therefore never
  dequeues; tail never runs. Next: decode LoadCtrl fragment record
  property stream vs port fragment-apply for list members.

## 218. 0x13A start body ported; mission-entry via load_ctrl cluster next (M6, 2026-12-09)

- `State_8003D0` + `FUN_8001F0` ported (Triger_Root_Mission.h):
  at scene start (0x13A broadcast) FUN sends `-4` to MissionCtrl when
  `Start_Mission==0x46 && entry[+8]==2` or `Start_Mission!=0x46`,
  optionally flags-diffes the parent (0x62E140 → SetFlags), attaches
  first child named `actionsound*` as SoundEntity (params[0x24]),
  then installs park frame `0x7FFCF0` (or `0x7FFBD0` if Trig_on==2).
- Node search: `Trigger_Root` strings (50) exist only in
  `mm092_escapejungle.mission` (extracted locally, not committed) —
  no instance in OverdoseIntro/Overdose/StartMap scenes loaded so
  far. So the trigroot path cannot fire before the mission block
  loads; entry must come from elsewhere first. Native candidate:
  load_ctrl cluster function `0x748840` sends `-26` directly to
  MissionCtrl (@0x74B5FC) — port stub `Proc_748840`. Next slice.

## 244. Frame-counter deadlock fixed; authored path reaches Overdose (M6, 2026-12-09)

- Long runs stalled after Enter at StartScreen: load screen enabled,
  no scene change, main loop ticking normally (gdb samples:
  `Scene::Update`/`NodeTick`). Traces showed `Proc_726E80` ran
  states 0–6 (all gates no-saved), set state 7 + `WaitOneFrame`,
  and never re-entered.
- Root cause: `WaitOneFrame` for non-scene-time-synced threads waits
  on `Scene::NewFrameNumber` (@A3DCE0), whose only increment was at
  the tail of `Scene::Render` (native inc @89663B confirmed in
  `FUN_00896370`). `UpdateGame` skips `Render` while
  `g_LoadScreenInfo->m_Enabled` — set by `Proc_726E80` state 2's
  LoadingTB trigger in the same dispatch — so the counter froze at
  45000 while `TotalFrames` climbed, and the state-7 wake
  (`45001 <= 45000`) never fired. `LoadScene` was never called.
- Native checks (objdump on unpacked EXE; REA provider unavailable
  this session — Java probe timeout): `Scene` vtable @9CE810 slots
  +0x18=`FUN_00897450` (Update), +0x20=`FUN_00896370` (Render);
  `UpdateGame @93CEB0` gates Render on byte `[g_LoadScreenInfo
  ([0xA3D7E0])+0x14]` (`m_Enabled`, offset confirmed by String size
  0x10 layout) and increments TotalFrames @A3DCE4 unconditionally;
  wake logic @48E3DA selects A3DCE4/A3DCE0 by thread bit28 exactly
  as ported. How retail avoids the same freeze is unresolved
  (candidates: Enable timing/flag differences in the scripted
  dispatch chain) — the port fix preserves the observable outcome.
- Fix: `NewFrameNumber++` moved from `Scene::Render` tail to
  `KapowEngineClass::UpdateGame` right after `TotalFrames++`
  (once per frame, unconditional; single Render caller verified).
  Env-gated traces added (`TOD_TRACE_726E80`, `TOD_TRACE_WAKE`).
- Verified: `Proc_726E80` state 7 entered next frame, `LoadScene`
  called, Overdose scene loads via authored path (consumer stored,
  `BLOCK LOAD (1) StartMap`, `segmentB` with [0x174]=1, `clear2D4`,
  arg4 block entered). Still blocked downstream: [0x2FC]=0 keeps
  arg4 from enqueueing (406), [0x174]=1 not 2 for [0x330] — see
  next slice. No heap errors in the 900 s run; selftests 14/42/16.

## 245. Proc_6C3A10 continuation ported (M6, 2026-12-09)

- Ported the slotB-switch continuation @0x6C3B5B–0x6C43D8 from
  objdump (REA provider down): eax test (2/7 → traced
  `Proc_6B1320` stub), saved-stack gate, cases 0/6 (`Dispatch62E140`
  on params[0x58]/[0x78]), 4/7/8 (sprite/text triggers + 62E110
  clear) ported; cases 2/5/9 bounded traced stubs. Per-branch
  pre-jump eax modelled (branch D runtime: eax=0 → case 0).
- Bounded scan: continuation writes no HUD params (no 2FC/330/174)
  and never calls `Proc_6CA2D0` — so set2FC/406 must come from
  downstream of segment B return, not this slice.
- Verified: case0 trace fires in engine run; arg4/arg3 blocks still
  gated (2FC=0, 28C=0, 108=0). Next link is `Proc_6CA2D0` first
  entry via mouse-hover chain ([0x388]) or `Thread_6D32E0` arm.

## 246. SpriteState union bug fixed; 6CD890/6C5CE0 ported (M6, 2026-12-09)

- `Sprite::m_SpriteState` was a union of four `unsigned char`
  fields (all aliasing one byte). Native is a dword bitfield
  @+0xA0: bit0 MouseEventsEnabled (`test @8F4AF5`), bit1 MouseOver
  (`test @8F4C11`); ctor clears bits 0-1 (`and ~3 @8F6BE8`).
  Effect: with byte=1, gate passed but MouseOver also read 1 —
  mouse-over dispatched every frame, mouse-enter NEVER fired.
  Fixed to bitfield struct (size/offsets unchanged, 164 assert).
- Ported `Proc_6CD890` (all [0x174] case arms) and `Proc_6C5CE0`
  from objdump; wired 6 call sites. Neither writes [0x398]/[0x174].
  Writer scan (0x6C0000–0x6D7000, constant-disp): [0x398] has ZERO
  stores (authored/indexed, unlocated); [0x174] writers are
  `State_6D62D0` (ported; value = Cache[0x264].params[0x50]) and
  `Thread_6D3A30 @0x6D3D9D` (unported ParkThread stub; value =
  frame slot [esp+0x20], provenance untraced) — prime [0x174]==2
  candidate.
- Headless mouse injection added (`TOD_INJECT_MOUSE_X/Y`,
  `TOD_INJECT_MOUSE_SWEEP=1` 8x6 grid in `InputMouse_Linux::Process`;
  scaffold copy synced). Verified: enter events fire (One_TB…
  Seven_TB, entry, ValueArrow*), 0x3FF×5278, gate cell
  Cache[0x264][0x50]=1, mode4 0x3C3×526. Still blocked:
  [0x398]=0 gates FUN_6CC920 case4 ([0x388] never set). Next:
  port Thread_6D3A30.

## 247. Thread_6D3A30 ported; still undispatched (M6, 2026-12-09)

- Ported `Thread_6D3A30` (0x6D3A30–0x6D4270, jump table 25
  entries) from objdump. Its [0x174] store @0x6D3D9D also writes
  Cache[0x264].params[0x50] (frame-slot provenance traced) — no
  ==2 source; no [0x398]/[0x2C0]/[0x388]/[0x330]/[0x2FC] writes in
  any form. Tail installs Thread_6CECE0 continuation.
- Runtime: thread never dispatched in current flow (no entry
  trace); chain unchanged (arg4block 2FC=0). Remaining ParkThread
  stubs in cluster: Thread_6D4270, Thread_6D3860, Thread_6AE540.
- Circle analysis (from file headers + code): Proc_6CA2D0 first
  entry via Thread_6CECE0 state0 [0x2C0] arm (Thread_6D32E0 ←
  0x4A1 fallback when [0x414]!=1 && [0x2A4]==0 — both true at
  runtime, but sender blocks are state-4 ([0x2FC]==1 gate) and
  state-8 ([0x180]==8, [0x38C]==6/3/4 sub-dispatch). Runtime
  0x3C2 arg is always 4 → [0x180]=4 → only state-4 block runs,
  gated by [0x2FC]. State-8 needs [0x180]=8 (0x3C2 arg 8?) or
  [0x38C] via [0x394] hovered entity prop3 / FUN case4 ([0x398]
  gate). Next: sibling stubs + mouse-button injection probe.

## 246. `0x35e` mission-start pair ported: `Proc_78A7C0` + `State_78E930` (M6, 2026-12-10)

- `Proc_78A7C0` is a **24-state** machine (jump table `0x78B3A8`, states
  `0..0x17`, method `0x35e`). States `1..23` share one gate: the saved
  MethodStruct test `t[0x3C]` then `0x48E8F0`
  `PopFromStackAndSetCurrent(state)`; a result of `-1` runs the release tail,
  `1` continues into the state body. Read from the disassembly of the gate
  block following the jump table.
- The release tail is **only** `ReleaseMemory(local 0, false)` plus
  `DropStackSlots(8)`: the native's `call 0x48E470` (PopFromCallstack) is
  already performed inside `DropStackSlots`, so no second pop was added.
  `Proc_78A7C0` never calls `DecreaseStateMessageCount`; `State_78E930` does.
- State flow (property sends are `-N` script ids on cached nodes): s0 clears
  properties, resolves the mission's `%s_movie` node by name; s1 resolves
  `%s_player` under it into `params[0x7C]`; s2 `-9` on `0x260→0x0C`;
  s3 `-7{1.0f}` on `0x280`; s4 `-7{1}` on `0x258→0x24` only when the mission
  entry's `+0x08` field is 2 and `params[0x3C] != 0x3C`, else jumps straight to
  s11; s5 `-8` on `0x254`; s6 reads property 5 into local 4 and sends `0x2AB`
  on it; s7 sets `CurrentScriptNode` and calls stub `0x62e140`; s8
  `-0xA{local3}` on `0x254→0x40`; s9 looks the `params[0x5C]` entry's `+0x10`
  node's property 9 up in the scene; s10 `-0x14{local5}` on `0x84→0x48`;
  s11 `-0xA` on `0x260→0x14`; s12 `-9{Common→0x254→0x2C→0x150, 0}` on
  `0x260→0x14`; s13 `-5` on `0x2C4`; s14 (only when `params[0x78]` is set)
  clears `0x1F4` on `Common→0x2B0` and sends `-4{holder, 0x16, 3.0f}` on
  `0x254→0x50`; s15 either ends the loop when `params[0x3C] == 0x46` or walks
  `params[0x84]`; s16 marks `0x1E` and sends `0x216{list, 6}` per element;
  s17 either jumps to s20 when `params[0x7C] != 0` or sends `-0xE` on
  `0x260→0x14`; s18 `-0xF{0.01f}` and s19 `-0xA{0.01f}` on `0x260→0x14` /
  `0x260→0x0C`; s20 marks `0x1E`, runs
  `GlobalScriptsArray[65]->PerformOperation(3, {params[0x84]})` and resolves
  `"Conveyor"` when `params[0x38] == 0x1C`; s21 re-sends `0x35D` on it;
  s22 re-sends `0x35E` on this node; s23 releases.
- Corrections to earlier readings: s5's receiver is the single node at
  `0x254`, not the `0x254→0x40` chain (that chain belongs to s8); s5 falls
  through into gate 6 rather than jumping to state 11; s14's float is `3.0f`
  (`0x9B3798`), not `255.0f`; s18 and s19 both push `0.01f` (`0x9B342C`);
  s15's cursor reset is `-1`.
- s0 runs `tSTRING->PerformOperation(2, {name, ""})` (native `0x5145F0`) and
  branches on the result; this is ported as "the name is set", because the
  operation's return convention for an empty string is not modelled.
- The `%s_movie` / `%s_player` names are formatted into a stack `char[256]`
  with `snprintf` and the native `ReleaseMemory(formatted)` is skipped. This
  is a deliberate deviation: the native allocates the formatted string from
  the script heap and frees it immediately; the stack buffer needs no
  ownership.
- s1 formats `%s_player` from the movie node's authored `m_Name`, because the
  native reads the receiver as a string while a `Node*` is not text.
- `Node::TriggerScript(uint16_t rankIndex, uint16_t id, const uint8_t*)`
  (`Node.cpp:342`) takes the **rank** as its first argument, i.e. the lower of
  the two native pushes. `State_78E930`'s `push 0x4c; push 0x47` is therefore
  `TriggerScript(0x47, 0x4c, nullptr)`, matching the existing callers
  `init_cache.h:1264` (`0x4c, 0x51`) and `master_control_load_ctrl.h:419`
  (`0x45, 0x4a`). Recorded because the argument order is easy to invert.
- `State_78E930` sends `-0x22` on `CacheParamNode(0x254)→0x3C`, then arms the
  movie chain only when `params[0x7C] == 0`: mark `0x1D`, `params[0x80] = 1`,
  clear `params[0x0C]` on `CacheParamNode(0x274)`, script `0x47`/`0x4c`,
  `-7{1}` on `CacheParamNode(0x264)`, scripts `0x45`/`0x4a` and `0x46`/`0x4b`
  with a zero argument, stub `0x789030`, `-0x10{4.0f}` on
  `CacheParamNode(0x254)`; then `StoreMethodInformation(&Proc_78A7C0, -1,
  &Local_78B410, ...)` and `DecreaseStateMessageCount()`.
- Deviation in `State_78E930`: it returns early when the call-stack node or
  its parameter block is null. The native performs no such test; the guard
  only prevents a null dereference when `CurrentCallStackNode()` is unset.
- `0x78a943`, referenced from the state-1 gate region, lands inside a SecuROM
  trampoline area of the unpacked EXE; that boundary was taken from the
  surrounding `0x78A7C0` listing rather than from a decoded instruction.
- Still stubs, and therefore still blocking the stage transition:
  `State_78CE00` (`0x206`), `Proc_789E20`/`Proc_78ED80` (`0x208` bodies),
  `Proc_78D0E0` (`0x2ed`), `Proc_78A540` (`0x36a`) and `Local_78B410` in
  `master_mission_ctrl.h`; `FUN_6D32E0` states 1/2 in
  `HUD_intermission.h`; and the empty `database_Mission_ID` rows.
- Coverage limit: these two functions were ported from a static listing. The
  engine still never reaches `Proc_6CE3C0` (the intermission gate that would
  send `0x406`), so no runtime evidence of this machine executing exists yet.

## 243. QuadTree insert chain + State_72C100 ported (M6, 2026-12-09)

- Ported upstream `0f8a501` QuadTree insert chain verbatim
  (`GetCellCenter` @8A6500, `InsertDescend` @8A67F0, `InsertEntry`
  @8A6A30, `InsertEntryChecked` @8A6B20, `UnlinkEntry`) + `_8A3320`
  gated wiring. Local adaptations: no `SeedBox`/`CollectNodes`
  locally (insert block placed after `GetNextNode`), `field_20..`
  are `int` locally (cast kept, -m32), local `_894810` correction
  and `_89A3E0` free-list kept. Upstream step8 tests not ported.
  Runtime risk: `InsertDescend` holds `Scene::QuadTreeNode& cell`
  across `_89A3E0()` allocations (native static array; port vector
  — watch for invalidation on first heavy insert load).
- `State_72C100` (0x447) ported in master_control.h: SecuROM
  preamble stubbed, bare saved-stack gates, sends −3/−9/−12 to
  params[0x28]/[0x2C]/[0x30] (CheatCtrl/InputCtrl/RealtimeInputCtrl
  members 5/6/7). Sender of 0x447 itself still unlocated (bounded
  asm/port search negative; likely script bytecode).
- Diagnostics added: `6CE3C0` arg3/arg4 gate-value traces,
  `6C5FE0` entry trace, `ControlSetup` populate trace, PC subtree
  dump in realtime assign trace.

## 242. Ported heap-fix set from NivedV1/TOD_tools linux-port (M6, 2026-12-09)

- Reviewed user's `NivedV1/TOD_tools` `linux-port` branch (15 commits
  dated 2026-12-09). Already present locally: `Node::SetName`
  sized alloc, `TextBox::SetTextresMode` delete+null, `Node::Destroy`
  first-child loop, collision-list range-for, SDL mouse/keyboard
  `Process()` wiring in `Platform_Engine_Linux`.
- Ported now: `MemoryManager::FindAllocatorByRange` routing
  (ReleaseMemory/GetAllocatorByMemoryPointer by containing range,
  DEFAULT fallback — replaces sorted-start walk, trace60 class);
  `DefragmentatorBase::FreeChunk` exclusive delete/release branches
  (trace59 double-free); `Asset::GetName` ring-slot placement
  reconstruct (1f68975); `Node::GetFragment` registry-occupant
  guard (5ba04a6); `GetResourcePathSceneRelative` null pass-through
  (f717807); `DestroyDanglingAssets` count-bounded scans (c00ddd0);
  `SoundSlot` streaming-name buffer sized `strlen+5` (eb96022;
  Folder/Fragment sites already fixed locally).
- Skipped deliberately: `40ccd15` init_cache registration regen
  (our init_cache port already covers the chain; wholesale replace
  would lose local slices), `6b73b25` menu-confirm device poll
  (our authored State_727290 path verified working), SDL wiring
  commits (already equivalent locally).
- Verified: build pass; short run shows no free()/invalid lines
  through load + StartScreen Enter. Full chain re-verification
  pending the long background run (old binary) + a fresh run.

## 241. Command-id shift regression fixed via name resolution (M6, 2026-12-09)

- Regression from the casing dedupe (7897ce1): port command ids
  shifted (video_allocate_finished 1112→1108,
  playwithstopevent_allocated 242→241 in ScriptsList), so numeric
  TriggerScript resolution called `AllocateStream` for authored
  242 — movies stopped opening. Lookup-side fix retained
  (exact→lowercase→scan in `GetCommandByName_Impl`, insert back to
  original case); `TriggerScript` now resolves authored ids by
  native-index→signature-name→port-id (`authored>=241` uses
  index−1, subsuming the 222→223 legacy path). Verified: allocated
  PMF executes, movies complete, StartScreen loads.
- Also fixed en route: premature `0xE5` stream-delivery dispatch
  (SoundSlot stream-finished id collided with Introcutscene method
  0xE5 after shifts; Body() popped the machine frame) — guarded
  MoviePlayer stream delivery on an opened BinkHandle and made
  `Method_E4/E5` wake-only in sleeping states. Bridge registration
  moved before Method_454/455 (id collision after shift).
- Ports since 240: `Proc_7478E0`, `Thread_6CECE0` gate states +
  `Proc_6C3A10` pre-jump, realtime `0x3ED` sender
  (`State_72C100`, in master_control — still stub), pressure
  wrapper. Full chain verification pending a long uncontended run
  (machine load made short runs time out during Overdose load).

## 240. Mouse sender is engine hover walk; command-name casing bug (M6, 2026-12-09)

- Sender identified: `Sprite::TriggerMouseCallbacks` (already
  ported, called from Scene update) dispatches OnMouseEnter/Exit/
  Over (ids loaded from memory — no immediates in asm, explaining
  all negative scans). HUD fragment has no trigger records (433
  creations + 21455 props, 0 other kinds; native fragment apply
  has no trigger branch).
- Runtime bug: `GetCommandByName_Impl` lowercases the query but
  `GetCommand` inserted original-case keys → `OnMouseEnter` etc.
  resolved to −1 (observed `[dispatch13a] id=-1` on mouse nodes,
  sender firing but rejected). Insert now lowercases the key
  (both plain and `name:type` branches), mirroring the property
  insert path. Expected ids 1023/1024/1025 (733/734/735 + 290
  preregistered; dump only covers first 580 — unverified there).
- GUI verification pending: hover a menu item whose
  `MouseEnterAction==4` → `0x3FF` → `0x3C3` mode 4 → FUN case4
  sets `[0x388]=1` → realtime arg8 poll → state-8 fallback →
  `0x4A1` → arm `[0x2C0]` → `6CA2D0` → enqueue → BLOCK LOAD (3).

## 240. Mouse-input + 0x3C3 receivers ported; sender unlocated (M6, 2026-12-09)

- `master_control_mouse_input_ctrl` reconstructed from native ctor
  `0x74D430`: 8 members, 4 methods (0x161 install, 0x3FF/0x400
  senders, 0x401 park-send), handler `74D140` park machine.
  Bodies: HUD params[0x50]!=0 → `0x3C3 {mouseNode, word}` to HUD
  params[0x30]; else `−26` to MasterControl params[0x5C].
  Thread creation via 0x161 broadcast (verified: store traces on
  Save* mouse nodes).
- `State_6CD7F0/840` (0x3C3 bodies) + `FUN_6CC920` cases 4/5 ported:
  case4 sets `[0x384]=-1`, `[0x390]=arg0`, `[0x38C]=prop3(arg0)`,
  `−19 {0x5A,0.5f}`, colour segments, `[0x388]=1`. Case5 clears
  `[0x388]` in its equal subcase. (Correction: `[0x388]=1` is
  case-4 tail, not case 5.)
- Runtime: no `0x3C3` dispatch occurs — no native positive/negative
  sends or direct calls to mouse bodies exist (bounded asm scans).
  Sender is likely authored fragment triggers (HUD fragment) or
  unported `Thread_6CECE0` states 1..0x5C. Next slice.

## 239. Circle-breaker via mouse-input 0x3C3 chain (M6, 2026-12-09)

- No native `[0x41C]=1` store exists (whole-EXE scan); that path is
  dead. `[0x2C0]=1` writers are only inside `Proc_6CA2D0` itself
  (12 sites) + `Thread_6D32E0` arm. Wrapper @0x612733 has zero
  static refs (downstream artifice, not an entry).
- Real chain (asm): `master_control_mouse_input_ctrl` bodies
  `0x3FF`/`0x400` (handler 74D140) send `0x3C3` to HUD
  `params[0x30]` (gated HUD params[0x50]!=0, args = {mouseNode,
  mouseParams[4]/[8]} → `[0x380]`) → `State_6CD7F0/840` →
  `FUN_6CC920` case5 sets `[0x388]=1` (case4 sets `[0x38C]`=prop3)
  → realtime poll7 arg8 → `State_6D3190` [0x180]=8 (no arg8→4 remap
  while `[0x384]=-1`) → `Proc_6CE3C0` state-8 `[0x38C]==6` fallback
  (`[0x414]!=1 && [0x2A4]==0`) → `0x4A1` → `State_6D6A90` →
  `Thread_6D32E0` arm `[0x2C0]=1` → Thread_6CECE0 calls `6CA2D0`.
- Both ends unported: mouse-input file is a bare stub;
  `State_6CD7F0/840` + `FUN_6CC920` are Decrease stubs. Next slices
  in parallel (disjoint files).

## 238. Arg4 gate blocks fallback; first-entry still open (M6, 2026-12-09)

- Runtime diag: `6CE3C0 arg4block entry 2FC=0 330=0 29C=0 414=0`
  every call — `[0x2FC]!=1` → Tail51 before the `0x4A0/0x4A1`
  fallback (fallback is *behind* the gate, not an alternative).
  Arg3 block likewise blocked (`28C=0 108=0`, timer=0 at entry).
- `InterMission_HUD` authored record: only builtin Node props —
  all script members at ctor defaults (`[0x28C]`=false,
  `[0x41C]`=0, `[0x434]` ForwardKey=−1, `[0x38C]`=0 by true
  offset-711 mapping). Thread_6CECE0 state-0 self-trigger passes
  −1 → dead dispatch natively too.
- Only native `0x4A1` sends are registrations + the arg4 fallback
  itself. Remaining first-entry candidates: `[0x41C]`/`[0x2C0]`
  writers in Thread_6CECE0 branches, `6CD890` helper (state-6
  deviation no-op), wrapper @0x612733 callers. Next slice.

## 237. State-6/8 ported; circle-breaker is FUN_6D32E0 arming [0x2C0] (M6, 2026-12-09)

- True member mapping (offset-711 property ids): `[0x28C]` =
  InsideOptionsMenu (m147, false), `[0x38C]` = CurrentMouseClickAction
  (m205, authored 0), `[0x41C]` = CancelUserChosenControlInput (m237,
  false), `[0x434]` = ForwardKey (m243, −1), `[0x108]` = isOptionValue
  (m50), `[0x184]` = LastKeyInput (m81). Thread_6CECE0 state-0
  self-trigger therefore passes −1 → dead dispatch natively too.
- `Proc_6CE3C0` direct state-6 (@0x6CE6D0) and state-7 ported
  (`[0x300]`/`[0x304]==1` gates, −19 {0x5A,0.5f} sends); state-8
  entry + second dispatch ported (`[0x388]==1` shortcut else
  `[0x394]` prop3 refresh of `[0x38C]`; sub-6 requires
  `[0x330]==1||[0x29C]==1` — same guard as state 4, no circle break).
- Circle-breaker (inferred, asm): `FUN_6D32E0` states 1/2 set
  `params[0x2C0]=1` (@0x6D37F7) → Thread_6CECE0 state-0 `[0x2C0]`
  path calls `Proc_6CA2D0` ungated. Reached after `State_6D6A90`
  (0x4A1 body) installs the 6D32E0 frame; 0x4A1 is sent by the
  arg4 fallback when `[0x414]!=1 && [0x2A4]==0` (runtime values
  satisfy this). Both bodies still stubs — next slice.

## 236. First-entry circle: 6CA2D0 entry paths all gated by 6C8D06 outputs (M6, 2026-12-09)

- Runtime diag: arg4block entry `2FC=0 330=0 29C=0 414=0`; arg3block
  `28C=0 108=0 130=0 184=0 188=15 timer=0`. Both `Proc_6CE3C0`
  call paths to `Proc_6CA2D0` are gated by values only `Proc_6C8D06`
  writes (`[0x28C]=1`, `[0x108]=1` in its [0x284]!=0 branch).
- `InterMission_HUD` fragment record (node 0x10113) authors only
  builtin Node props — no script members. Ctor defaults:
  `[0x28C]` member147=false, `[0x41C]` last member=0, `[0x38C]`
  member214='81', `[0x188]`='15'. Word→member mapping past
  multi-word members unverified (`[0x434]` out of member range).
- Remaining candidate first-entries: `Proc_6CE3C0` state-6 block
  (@0x6CE4FC, `[0x38C]==6` under state-8, call @0x6CE579, sets
  `[0x180]=4` first), `Thread_6CECE0` state-0 `[0x41C]` self-trigger
  (`{[0x434]}` arg), wrapper @0x612733 callers. Next slice: port
  state-6 block + pin `[0x38C]`/`[0x434]` writers.

## 243. Reliable intro skip for testing + lazy font materialization (2026-12-09)

- `--skip-intro` CLI flag (main_native.cpp sets TOD_SKIP_INTRO=1) and the
  existing TOD_SKIP_INTRO env hook in KapowEngineClass::UpdateGame now form
  the reliable test-mode skip: latched, logged once, stops the intro movie
  via MoviePlayer::StopAndClear and transitions straight to
  /data/Overdose_THE_GAME/Overdose.scene, without depending on the intro
  script thread, physical key state, or frame timing (the previous mlai
  harness injected DIK_RETURN at frame 45000). Verified: with --skip-intro
  the run logs "[MoviePlayer] intro skipped (TOD_SKIP_INTRO)" and reaches
  the gameplay scene directly.
- Text invisibility (artwork OK, no text anywhere) root-caused via gdb on a
  live run: TextBox::Render was called every frame but Font::DrawText never
  fired; the bound FontAsset's m_Font held the serialized relative offset
  (0xc15a0ff3 in two separate runs), not a live Font*. FontAsset::
  ApplyAssetData only materialised the Font for AssetType::ZERO, while scene
  fonts arrive via the THREE instantiate path. Fix: FontAsset::
  EnsureLiveFont() materialises lazily and idempotently (tracked in a
  MaterializedFonts set), called from ApplyAssetData (all types) and from
  TextBox::Render before drawing. After the fix: baked-font creations rose
  6 -> 16 per run and TOD_TEXTSLOT_DUMP shows score textboxes resolving
  strings (BronzeScoreTB_number='3000' etc.).
- Build links, --script-selftest passes.

## 244. Spacebar skips the current video only (2026-12-09)

- The port-side movie fallback conflated Space/Enter/Escape and natural
  end-of-stream with a full intro skip (StopAndClear + jump to
  Overdose.scene), so pressing Space during a vignette skipped the whole
  intro including the press-enter screen straight into gameplay.
- Fix: Space now calls the new MoviePlayer::SkipCurrentMovie(), which stops
  playback only (FrameInfo::Stop) and leaves Instance, MovieClosed and the
  armed stop event untouched, so the next MoviePlayer::Update delivers the
  stop event exactly as at natural EOS and the cutscene script advances to
  its next state. Enter/Escape are no longer intercepted by the fallback
  (IntroInputCtrl owns them), and end-of-stream no longer triggers a
  port-side scene transition either. TOD_SKIP_INTRO/--skip-intro retains
  the explicit full test-mode jump to Overdose.scene.
- Verified live: Space skipped SCIIntro, then DeadlineIntro, then GameIntro
  in sequence (log: "[MoviePlayer] video skipped (spacebar)" +
  "[movie] deliver stopEvent=1109" per video), landing on the press-enter
  screen instead of gameplay. --script-selftest passes.

## 245. Start screen shows the English prompt: child list order fixed (2026-12-10)

- Symptom: on the press-enter screen the ©2005 line appeared (slot 97,
  language-neutral) but the prompt box resolved `StringDB_SP` (slot 85,
  Spanish), so no English "Press ENTER to Start" text was ever drawn.
- The start screen (IntroMain state 10) reads its language rows from a
  different list than the language menu builder fills: `params[0x54]`, whose
  elements are the scene children of `StringDB` in child order.
  `MenuBuilder_StringDBLoop` clears that list and appends each child walking
  `m_FirstChild` -> `m_NextSibling` (`PerformOperation(3)` then `(9)`).
- Measured order in the port was `StringDB_SP, _DE, _IT, _FR, _UK`, the exact
  reverse of the authored `UK, _FR, _IT, _DE, _SP`. Cause: the `PLATFORM_LINUX`
  block in `Node::SetParent` (@88E9A0) prepended each child
  (`m_NextSibling = parent->m_FirstChild; parent->m_FirstChild = this;`),
  because the retail attach path is not reproduced in the port.
- Index 0 must be English: objdump on the unpacked EXE (base 0x400000) shows
  each language entry storing its name then its index —
  0x723fe7 name 0x9c6100 / 0x724007 `$0x0`; 0x7241e9 / 0x724209 `$0x1`;
  0x7243eb "Italien" 0x9c60cc / 0x72440b `$0x2`; 0x7245eb / `$0x3`;
  0x7247ef / `$0x4`; 0x7249f1 / `$0x5`. So the languageIndex arguments were
  already correct and the child order was the defect.
- Fix: the Linux `SetParent` block appends at the tail (walk to the last
  sibling) instead of prepending. No change to languageIndex values,
  `Script::LanguageStringsOffset`, text assets or slot numbers.
- Verified: traced run now reports `StringDB_UK, _FR, _IT, _DE, _SP` and
  `[starttb] slot=0 prop=0x8 value=81` (slot 81 = English prompt), and a
  captured 800x600 frame (`TOD_SCREENSHOT`) shows both "PRESS ENTER TO START"
  and "©2005 SCi Games Ltd. All Rights Reserved." rendered.
- Still open (visual, not language): the backdrop art occupies only the left
  ~500 px of the 800 px window, so the prompt's authored position (522,430)
  lands on black, and the copyright line runs to the right screen edge and
  clips its final period. Both are sprite-quad/font-metric issues, not data.
- Boundary note: 0x88E8A0/0x88E9A0 are SecuROM-obfuscated (the attach is
  reached via `call 0x88e8a0` at 0x88EA25 and jumps into 0x48EED6), so the
  retail attach semantics were not read directly; append is derived from the
  index-0-must-be-English evidence above, not observed in the binary.

## 246. Why no stage transition happens: the sender of 0x35e is script bytecode (2026-12-10)

- Question: after the intro videos and the press-enter screen, nothing loads
  `mm092_escapejungle` and no mission block is ever requested.
- Byte-scan method (no REA needed, REA's analysis provider is unavailable in
  this environment): scan `unpacked_no_dvd/TOD.exe` for `68 5e 03 00 00`
  (`push 0x35e`) and for the bare dword `5e 03 00 00`, mapping file offsets to
  VAs through the PE section table (`.text` VA 0x401000 raw 0x1000, so
  VA = off + 0x400000 for `.text`).
- Result: only **three** `push 0x35e` sites exist — `0x62EE61` inside
  `FUN_0062E2F0` (class `common` registration), `0x790EB6` inside
  `FUN_00790A70` (`master_mission_ctrl` registration), and `0x78B34D`, which is
  `Proc_78A7C0`'s state-22 body (already ported). Every other dword match is a
  `0f 8x rel32` jump displacement or a `.securom` `xor`/`mov` constant. No
  `.rdata`/`.data` table holds `0x35e`, so there is no table-driven native
  sender either. `common.h:174` maps member `0x35e` to script name `"14"`, so
  the real sender is script bytecode invoking method `"14"`, not x86 code.
- Runtime chain measured with `TOD_MISSION_TRACE=1`, `TOD_NO_MOVIE=1`,
  `TOD_SKIP_INTRO=1`, `TOD_INJECT_KEY=28 TOD_INJECT_KEY_FRAME=2000`
  (`/tmp/run_enter3.log`): after Enter, `6CE3C0 arg4block entry 2FC=0 330=0
  29C=0 414=0` fires once and returns; `Proc_6CA2D0` — 0 calls;
  `Proc_6C8D06` — 0 calls; `6C5FE0 entry ... countB4=0 250=0`; `0x35e`/`0x208`/
  `0x36a` — 0 sends; still only `OverdoseIntro` + `Overdose` block reads.
- Causal chain: `6CE3C0` state 4 requires `params[0x2FC]==1`
  (`HUD_intermission.h:1250`). `0x2FC=1` is written only at
  `HUD_intermission.h:2354`, inside `Proc_6C5FE0`, gated on `params[0x250]==6`
  and an element word `prop6==0x14`. `0x250=6` is written only by
  `Proc_6CA2D0` case 7. `Proc_6CA2D0` is entered only after its kind switch
  reads `[elem+0xC]` from the list at `[0x17C]`/`[0x178]`, and the only callers
  of `Proc_6C8D06` (which fills `[0xB4]`/`[0x28C]`) are `Proc_6CA2D0` cases
  5/6/7/8/C/D/E/F. So `[0xB4]` stays empty and the gate never opens.
- Root cause: nothing ever dispatches the mission-side ids. `ScriptDatabase.cpp`
  still stubs script bodies (`[script-stub]`, line 36: "bodies are not ported
  yet"), so the scene script that calls method `"14"` (`0x35e`) on
  `master_mission_ctrl` never executes. The `0x35e` circle is therefore not a
  missing native function — `Proc_78A7C0`, `State_78E930` and `State_78EBD0`
  are all ported (commit 63db66b); the missing link is the script-body
  compiler/executor, i.e. the M6 item, not another `master_mission_ctrl` proc.
- Diagnostic note: `TOD_INJECT_KEY` is parsed with `std::atoi` at
  `TOD1/Scene.cpp` (~line 390), so a hex literal such as `0x1C` yields DIK 0.
  Pass decimal (`28` = DIK_RETURN); earlier "Enter does nothing" runs were this
  parse, not the game.
- Not claimed: that retail rejects a transition. No mission ever ran in these
  traces, so this is "the code path does not exist yet", established from the
  stub plus the measured absence of sends.


## 247. Property/command checksums reconciled: both CRCs now exact (M5, 2026-12-10)

Reference: `NivedV1/tod_tools` commit `8d71068` (crossblendframes
`number` -> `integer`), ported as a two-line change; the remaining
difference was ours, not the table's.

- Change 1 — `TOD1/AnimSlot.cpp` `RegisterProperty(tNUMBER, "crossblendframes",
  ...)` -> `tINTEGER`, and the matching `"crossblendframes:integer"` entry in
  `TOD1/ScriptDatabase.cpp`. Aligns our 711-entry built-in table with the
  canonical one (tables verified byte-identical afterwards by
  `grep -o '"[A-Za-z_0-9]*:[A-Za-z_<>()0-9]*"'` over both trees' property
  registrations).
- Change 2 — `TOD1/ScriptDatabase.cpp`: `GetGlobalPropertyListChecksum()` and
  `GetGlobalCommandListChecksum()` rewritten to accumulate names into one
  `std::string` (with `reserve`) instead of `std::vector<char>` plus a
  temporary `String` insert per entry, and the `>= 10000`-byte truncation cap
  removed. The cap existed because per-entry temporaries starved the String
  allocator; single-buffer accumulation removes the need for it, so the
  checksum is now computed over the full table.
- Measured: the type fix alone moved the builtin checksum only from
  `0xFCF3D02A` to `0x644E0758` — the cap was the actual blocker. After the
  rewrite: builtin `0xE99606BA` == `SCRIPT_PROPERTIES_BUILTIN_CRC`
  (`ScriptDatabase.h:11`), exact. Loaded list measured `0x65C37710` ==
  `SCRIPT_PROPERTIES_LOADED_CRC` (`ScriptDatabase.h:28`) via a temporary
  probe added at the `ScriptDatabase.cpp:1689` gate and removed afterwards
  (the gate itself is silent); the reference repo still reports `03943ED4`
  against the same expected value, so this tree is ahead there.
- Verification this session: clean build 0 errors; `tod_native
  --script-selftest` PASS (399 scripts, 0 mismatches); `[props] builtin
  count=711 checksum=0xE99606BA` re-printed from a fresh `--engine` run with
  `TOD_DUMP_PROPERTIES=1`; `tod_smoke` opens and exits on the harness timeout
  as designed.


## 248. Four reference-fork fixes ported: arg float bits, unaligned store, struct stride, callstack guard (M6, 2026-12-10)

All four are small, targeted ports from `NivedV1/tod_tools` (now at
`429407d`), each checked as genuinely absent here before applying.

- `TOD1/Node.cpp` `SetWorldPos` (reference `8dffe76`) — was
  `(float)args[0..2]`, i.e. a numeric int→float conversion. Script vector
  arguments are marshaled as float **bit patterns** in the int buffer, so
  every call wrote a wrong position. Now reinterprets the bits.
  Observed: `unpacked_no_dvd/TOD.exe` at `0x88e600` (true entry, prologue
  `sub esp,0x20`) reads the first component with `movss xmm0,[eax]` at
  `0x88e607` — no `cvtdq2ps`/`cvtsi2ss` anywhere in the function.
- `TOD1/Node.cpp` `GetWorldOrient` (reference `f24051b`) — was
  `*(DirectX::XMVECTOR*)args = quat`, which MSVC compiles to a 16-byte
  `movaps` store; callers pass a plain 4-byte-aligned `int[4]`, so this is a
  latent `movaps` fault. Now `XMStoreFloat4`. Observed: the same EXE function
  at `0x88cae0` writes the quaternion as four scalar `movss` stores
  (`0x88cb03`, `0x88cb0d`, `0x88cb18`, `0x88cb23`) — unaligned-safe by
  construction, matching the fix.
- `TOD1/StructType.cpp` (reference `d3c4ea5`) — the constructor passed the
  `TYPE_STRUCT_SIZE` placeholder (1 dword) to `DataType` and never overrode
  `Size`, so `ListType` used a one-dword element stride for struct elements.
  Now `Size = fields.m_TotalSize` when the field total is positive.
- `TOD1/ScriptThread.cpp` `_48E8A0` (reference `85fdc7d`) — the entry guard
  `if (!m_CallStack.size())` did not cover the stack being emptied **by**
  `RunActiveThreadFunction()`, so `m_CallStack[0]` at the tail could index an
  empty vector. Added the same size re-check before indexing.

Verification after all four: build 0 errors; `--script-selftest` 14 PASS,
0 FAIL, 399 scripts, 0 mismatches; `--engine` still reports
`[props] builtin count=711 checksum=0xE99606BA` and completes scene load.


## 249. The reference's load_ctrl dispatcher batch is already present here (M6, 2026-12-10)

- Question: the reference clone (`/tmp/todref`, `d76f782`) gained
  `429407d load_ctrl: port Proc_7478E0 final blockload dispatcher` (+370 lines)
  after the survey point of finding 246, and the load controller is the link
  that must request a mission block. Is that the missing piece?
- Answer: no. `TOD1/scripts/master_control_load_ctrl.h` here (2512 lines)
  already defines every function the reference's five load_ctrl commits
  (`418c335`, `f50c8dc`, `bf75c01`, `0966fab`, `429407d`) add: `State_74C100`,
  `State_746880`, `State_7469C0`, `State_7465C0`, `State_7464D0`,
  `Proc_74A8F0`, `State_74C2A0`, `Proc_7478E0` — one definition each, same
  names, an independent second port of the same ground. Nothing was re-ported.
- Measured reachability: full 200 s `TOD_MISSION_TRACE=1 TOD_NO_MOVIE=1` run
  (`/tmp/mission_trace2.log`, 6921 lines) still shows **0** `mission-trace`
  lines and only two block reads (`OverdoseIntro` shared + `uk`). So these
  ported procs remain dead code; the block enqueue is never reached.

## 250. The reference's database_* / *_ctrl state wave is not applicable yet (M6, 2026-12-10)

- Surveyed 16 commits, all per-class script-database ports (a park handler in
  `field_60`, a paired `0x13A` state, `AddMethod`/`AddMember` registrations):
  `fc94a82`, `fd8afc4`, `405137b`, `a5bd342`, `47871f6`, `6b474bf`,
  `ccfd47e`, `beb63aa`, `6bd2463`, `352c519`, `cb918b7`, `48d3033`,
  `c21582a`, `86e076b`, `0d251eb`, `2071623`.
- None applies as a patch: `git apply --check` fails on all 16 because this
  tree carries the Linux adaptations. They are mechanically portable though —
  the API mapping needed is: reference `SetField60(&H)` → assign our plain
  public `Scriptbaked::field_60`; `GetCurrentStackElement()->m_Current` →
  `CurrentStackState()` / `SetCurrentStackState(int)`; `HasCallStackRef()` →
  `HasSavedCallStack()`; `SetSleepFlags(true,false)` + `SetSleepUntil(-1)` →
  `MarkSleepingNoFrameWait()`. `PopFromStackAndSetCurrent`,
  `PopFromCallstack`, `DecreaseStateMessageCount`, `GetSceneTime`,
  `Node::_86B4B0` (Node.h) and `BuiltinType::GetRegion` all already exist.
- Not added because, measured, it cannot run. Baseline
  `TOD_DISPATCH_TRACE=1 TOD_NO_MOVIE=1` 200 s run (`/tmp/dispatch_base.log`,
  6921 lines): the only script id dispatched to scene nodes is 314 (`0x13A`),
  as 18 distinct `(node, exit)` entries, of which exactly **1** succeeded
  (`InputCtrl`, `no-thread->48A1B0`). The 17 failures are
  `Introcutscene_ctrl` ×4, `IntroStringDB` ×5, `IntroMain`, `IntroCommon`,
  `init_IntroCommon`, `Demo_Node`, `common`, `common_trigger`, `cache`,
  `common_animslot`. **No** wave target class appears in any `0x13A` dispatch;
  grepping the log for each class name gives 0 hits except `MemoryCards`
  (6 hits), whose dispatch line reads
  `scriptNull=1 ... dispatched=0 fallback=1 scriptinfoFound=0` — the node
  carries no script data, so a registered handler could not fire either.
- Correction to the earlier `0x13A` figure recorded during the finding-246
  investigation: that run counted 14 742 dispatch attempts with 5 successes.
  This trace de-duplicates per `(node, exit)`, so the distinct picture is
  18 entries / 1 success. The two are not contradictory (attempts vs distinct
  outcomes) but the smaller number is the one that shows *which* classes miss.
- The 17 `not-found` results are correct game behaviour, not a port defect:
  neither tree registers `0x13A` on `IntroMain`, `IntroStringDB`,
  `Introcutscene_ctrl`, `IntroCommon`, `Demo_Node`, `common` or
  `common_trigger` (`AddMethod(0x13a` count = 0 in both), and the reference's
  `common_animslot.h` has none either. The only micro-delta found is that the
  reference's `common_animslot.h` adds `AddMember(0x5c0, nullptr, 0)`
  (ours is a bare stub) — a property-table entry that cannot change behaviour
  without a tick, so it is not ported on its own.
- Structural reason the wave stays dead here: `GlobalCommandsList` is only
  read for names, checksums and `_48A7E0` lookups (`ScriptDatabase.cpp:30`,
  `:121`, `:151`, `:1000`, `:1018`, `:1065`, `:3051`); nothing walks it per
  frame, so no registered handler is ever ticked. Same blocker as finding 246,
  now with a second independent measurement.
- Held, not rejected: when the command tick exists these become the queue for
  script-state coverage. Runtime-relevance order for that day: `cb918b7`
  (`MemoryCard`, method `0x3B9`), `48d3033` (`cutscene_camera`), `6bd2463`
  (`Controller_input` `0x521`), then the property-only ones.

## 251. The mission blocker is the mission *request*, not a missing bytecode executor (M6, 2026-12-10)

- Question: findings 246/250 concluded the stage transition stalls because the
  sender of method `14` (`0x35e` on `master_mission_ctrl`) "is script bytecode"
  and the port has no bytecode executor. That premise decides the whole work
  plan, so it was re-tested before any executor port was attempted.
- **Observed (local source):** there is no bytecode VM to port. The call stack
  stores resolved native entry points — `ScriptThread.h` `MethodStruct` holds
  `void (*m_FuncPtr)(ScriptThread*)`, `m_CallStack` is an array of those, and
  `ScriptThread::EnqueueScriptMethod` / `RunActiveThreadFunction`
  (`ScriptThread.cpp:766`, `:257`) call the pointer directly. Shipped script
  bodies are the `Proc_*` / `State_*` functions this port reconstructs by hand;
  "porting a script" means porting its compiled native body.
- **Observed (retail EXE, objdump byte-scan of `unpacked_no_dvd/TOD.exe`,
  `call 0xADDR` sites, enclosing function derived from `int3` padding):** the
  retail callers of `Proc_6CA2D0` are exactly `0x6CE3C0` and `0x6CECE0`; the
  only caller of `0x6CE3C0` is `0x6D3190` (body of method `0x3C2`). All three
  are already ported here (`scripts/HUD_intermission.h`, `State_6D3190`,
  `Proc_6CE3C0`). `Proc_6C8D06` has no direct `call` site — it is reached
  through a jump-table case, which matches finding 246's switch reading.
- **Observed (runtime, `tod_native --engine`, `TOD_NO_MOVIE=1
  TOD_INJECT_KEY=28 TOD_MISSION_TRACE=1`, 200 s):** Enter now works end to end.
  `OverdoseIntro.scene` is unloaded and `Overdose.scene` is created in its place;
  `[mission-trace] 6D62D0 install 6CECE0 node='InterMission_HUD'` and
  `6CECE0 clear2D4 state=0 174=1` fire, and the HUD tick `6C5FE0` is entered and
  branches into `6C3A10 -> case0 6C4388`. So the intermission HUD *is* running.
  After that the frame settles at 74/78 threads sleeping, 0 running, game clock
  frozen at 882 ms.
- **Observed (local source):** the `0x2FC=1` store that opens the gate is
  already ported — `HUD_intermission.h:2349` (`@0x6C67F0`), with the clear at
  `:2372` (`@0x6C689F`). It sits behind `params[0x250]==6` plus a populated
  `[0xB4]` element list and `[0xC8]`/`[0xCC]` counters, i.e. behind the mission
  being in progress.
- **Derived:** the chain is complete up to a gate whose input is "a mission is
  running". The HUD waits for the mission and the mission is never requested —
  not an executor gap. Consistent with the same run showing no `.mission`
  resource access at all: `blocks.naz` does contain
  `data_pc/overdose_the_game/overdose/de/mm092_escapejungle_de.mission`
  (19 916 bytes, entry 34) and `intermission_after_jungle_de.mission` (45 872
  bytes, entry 7), listed with `tools/naz_extract.py --list`, and the only
  level-load builtin the port wires is `BuiltinType::LoadScene` (`.scene`).
- Correction to 246/250: the phrase "the bytecode executor does not exist in
  the port" is wrong in its premise — no such executor exists in retail either.
  What is missing is (a) a `.mission` block load and (b) whatever requests it.
  The queue in finding 250 changes accordingly: script-body coverage is still
  the long pole for gameplay, but it does not gate the first mission *load*.
- Method note for future scans: `objdump -d --no-show-raw-insn` prints PE
  calls as `call   0xADDR` and emits no function labels, so an enclosing
  function must be recovered from the `int3` padding runs. Retail addresses in
  the port's `// @XXXXXX` comments are VAs (image base `0x400000`), e.g.
  `GlobalCommandsList @A11470` lands inside `.data`.
- Not claimed: which function requests `mm092` in retail (not located this
  session), and whether `LoadResourceBlock` can already parse the `.mission`
  kind (untested — the only proven block kind is the intro's).

## Finding 252 — the `.mission` block kind loads and instantiates (proven at runtime)

- Question: does `AssetManager::LoadResourceBlock` already handle the mission
  block kind, so that the only remaining gap for the first jungle mission is
  whatever *requests* the load?
- **Observed (container bytes, all three block kinds):** `.main` and `.mission`
  share one layout — 24-byte header `<6I>` (timestamp, checksum1, checksum2,
  totalResources, resourcesInfoSize, maximumAssetSize), then the info buffer,
  then a `totalResources*4` size table, then the payload. Sizes are exact:
  - `overdoseintro.main` 413 476 B: `24 + 3232 + 15*4 = 3316`, table sums to
    410 160 = payload bytes, all 15 entries non-zero.
  - `mm092_escapejungle_uk.mission` (localized) 19 916 B: `24 + 19568 + 81*4 =
    19916` exactly, all 81 entries zero, `maximumAssetSize=0` (info-only).
  - `mm092_escapejungle.mission` (shared) 1 087 060 B: `24 + 292752 + 11*4`,
    7 of 11 entries non-zero summing to 794 240 = payload bytes.
  All three carry the same timestamp `0x0AF79AB1` and checksums
  `0x65C37710`/`0xE5AE7722`, so the loader's version/checksum gates pass for
  missions by construction. Correction to finding 251's open item: the size
  table is **not** at `0x18`; it sits at `0x18 + resourcesInfoSize`.
- **Observed (local source):** `File_Linux.cpp:649` `SetPosAligned(0)` is a
  no-op (`AlignmentArray[0]==1`, `~(1-1) & (1+pos-1) == pos`), not a seek to
  zero. So `AssetManager.cpp`'s info read lands right after the 24-byte header
  and its size-table read lands right after the info buffer — which is exactly
  the layout above. The existing code order is correct, not a placeholder bug.
- **Observed (runtime, local build):** with the folder inventory enumerated
  from the live scene, `Overdose.scene` carries **5 414** `Folder_` nodes:
  4 730 with block id 0, 384 with id 3 (mission), 126 with id 2 (submap), 114
  with id 5 (playerdata), 60 with id 1 (map). The 384 mission folders equal
  the archive's 384 `mission` entries exactly, and `MM092_EscapeJungle` is
  among them. Forcing that one folder into the loader's mission slot produced:
  - `Read asset block file: /data_pc/overdose_the_game/overdose/shared/
    mm092_escapejungle.mission` and the `uk` localized counterpart, both
    resolved from `blocks.naz` through the mounted-archive search — no
    extraction to disk needed;
  - `Done. Loading 11 resource` (shared) and `Done. Loading 81 resource`
    (localized) — matching the headers' `totalResources` (`11`, `81`) and the
    intro main's `15`;
  - a full `CompiledAssetInfo`/`AssetLoader`/`Fragment`/`Entity`/`Model`/
    `PlaceHolder` cascade, i.e. the mission fragment instantiated its scene
    graph and pulled its referenced characters (`default_enemy`),
    animations, weapons and vehicles. The run ended by timeout with no fault.
  A folder name -> path mapping detail that makes this work: the Linux block
  path is built from the lowercased node name (`Folder.cpp`), so
  `MM092_EscapeJungle` resolves to `mm092_escapejungle[_uk].mission`.
- **Derived:** the block load is not the blocker. Both halves of a mission
  (shared data + localized strings) load, parse and instantiate from the
  shipped archive into the live scene. What is missing for the first jungle
  mission is only the *request*: something has to set the mission slot from a
  mission folder the way the map slot is set today. This keeps finding 251's
  conclusion and narrows it.
- **Not claimed:** which retail function issues that request for `mm092`
  (still not located), and whether the mission's script-side start handlers
  then run to completion — the load was forced through the debug block path,
  not through gameplay. The forced-load probe was removed before commit and
  the regenerated `scaffold/patches/linux-adaptations.patch` is byte-identical
  to the committed one, so no probe code survives in the tree.

## Finding 253 — after Enter the load-control chain is never entered (measured)

Question: with the block loader working (finding 252), why does a post-Enter
run still request no mission block?

Observed in the unpacked reference EXE (`objdump -d --no-show-raw-insn`,
`/tmp/tod.dis`):
- `Scene::UpdateLoadedBlocks_Impl` @`0x8986E0` opens with
  `and $0xfffffff8,%esp` then `jmp *0x12ae7bc` — a SecuROM VM dispatch, and the
  following bytes jump back into the `0x12ae7bc` region. The body is therefore
  not statically recoverable, which is why this port carries a Linux block
  heuristic instead of a reconstruction. This is the retail consumer that
  turns a block request into `Scene::LoadMap`, so it cannot be ported by
  disassembly in this environment.
- The save path cannot drive it either: `SavePoint.h` stubs every virtual file
  operation (`Read`, `Seek`, `GetPosition`, `RewindFileToBeginning`,
  `IsFileOpen`, `WriteBufferWithSize` all return `NULL`/`false`), and
  `SceneSaveLoad.cpp:132`/`:138` still return `false` for
  `LoadSavePointData` / `ResetGame`. No save could be read even if one existed.

Observed at runtime (`SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
TOD_NO_MOVIE=1 TOD_LOAD_BLOCKS=1 TOD_INJECT_KEY=28 TOD_MISSION_TRACE=1
timeout 220 ./build-linux/tod_native --engine`, exit by timeout, no fault, no
assert — `grep -ci "segmentation|assert|FATAL|Unhandled"` = 0):
- Exactly two block requests, both `BLOCK LOAD: (1) StartMap`; no mission
  folder is ever selected. The `StartMap` fragment then instantiates
  (skybox, meshes), i.e. the world after Enter is real.
- `MasterControl` exists as a node:
  `[mission-trace] 713440 state22 target60=(nil) known=0 master254=0x5ae01410`.
- The loader consumer's queue is empty:
  `[mission-trace] 74C2A0 store consumer saved=1 queueWord=0x5ae731f0 queueLen=0`.
- `Proc_74BE10` — the gate in `master_control_load_ctrl.h:211` that pushes
  `Proc_74A8F0`, the producer of that queue — never appears in the trace.
- `InterMission_HUD` runs exactly one pass and then stays silent:
  `6AEeb0 state=0` -> `6D62D0 install 6CECE0` -> `6C5FE0 entry 28C=0` ->
  `6C5FE0 segmentB loopC exit 174=1` -> `6C3A10 branch=D 28C=0` ->
  `case0 6C4388 eax=0` -> `6CECE0 clear2D4 state=0 174=1`. The
  `params[0x2FC]==1` gate never opens, consistent with findings 246 and 251.

Derived: the missing link is the *entry* into the load-control chain
(`Proc_74BE10` is never ticked), not the block loader (finding 252 proved it
loads) and not the save path (stubbed, and unreachable without `SavePoint`
file I/O). The next target is whatever in retail calls `0x74BE10` or sets
`params+0x60` on the `MasterControl` node — `init_cache` reaches state 22 with
that slot still `nil` (`init_cache.h:1162` guard).

Correction to an inference drawn earlier in this same session: the absence of
"MasterControl" in the node-creation log does **not** mean the node was
missing. Node creation lines carry no names; the `713440` probe now proves the
node pointer is non-null.

Not claimed: that making `Proc_74BE10` run is sufficient to start the mission,
or that the queue consumer path is otherwise correct. Nothing in `TOD_tools/`
was changed to produce this entry, so `scaffold/patches/linux-adaptations.patch`
and the generated dashboard are unchanged.

## 254. The intermission gate is never opened because its 0x3C3 sender does not exist (M6, 2026-12-10)

Method: byte scan of `unpacked_no_dvd/TOD.exe` (VA = file offset + 0x400000).
`call rel32` targets are computed as `i + 5 + 0x400000 + rel`, not by matching
raw rel32 bytes against a VA. Static observation only; no execution claim.

**Observed — the gate itself (`State_6D3190`, VA 0x6D3190).**
`mov [esi+0x180], eax` at 0x6D31BD stores arg0 unconditionally. For `arg0 == 8`
the value is moved on to 4 only when both `cmp dword [esi+0x384], 0` /
`jl 0x6D31C8` (signed, so `>= 0` required) and `cmp dword [esi+0x388], 0` /
`jne` (0x6D31D2, so `== 0` required) hold. Port parity already present at
`TOD_tools/TOD1/scripts/HUD_intermission.h:4436-4440`.

**Observed — who can set `[0x388]`.** Exactly one store of 1 in the image:
`mov dword [esi+0x388], 1` at 0x6CD173, inside `FUN_6CC920` (0x6CC920–0x6CD523).
`FUN_6CC920` has exactly two call sites, 0x6CD82A and 0x6CD87A, in the
functions starting at 0x6CD7F0 and 0x6CD840; each does
`mov [edi+0x380], args[1]` then `call 0x6CC920`. Both are implemented in the
port, with the 0x6CD173 store at `HUD_intermission.h:4584` (`// @0x6CD173`) and
`FUN_6CC920` at `:4541`.

**Observed — `[0x384]`.** Defaults to −1 (`movl $-1,0x384` at 0x6CC9A2,
0x6CCD65, 0x6CD191). A computed write `mov [esi+0x384], ebx` sits at 0x6CD4F6
and is re-read at 0x6CD4FC; when the value is `>= 0` the function pushes field
id 0xCC and stores `[0x388] = 0` at 0x6CD512. So `[0x384] >= 0` and
`[0x388] == 0` are set together inside `FUN_6CC920`; `[0x388] = 1` is the
state that arms the 8→4 transition.

**Observed — the message the gate waits for.** `Proc_6CE3C0` has exactly one
caller, 0x6D31F8, inside `State_6D3190`. `0x6CA2D0` has exactly four callers,
0x6CE579, 0x6CE7AB, 0x6CE928 and 0x6CEE7F, all inside `Proc_6CE3C0`. Sender
call-site totals over the whole code region below file offset 0x300000:
0x86A340 = 2021, 0x869E60 = 1742.

`push imm32` message-id counts, each site then checked for a send within 60
bytes: 0x3FF = 1 site, no send; 0x400 = 15, no send; 0x401 = 1, no send;
0x3FE = 2 (0x4ABFC1, 0x6D7E1C), no send; 0x4A1 = 3, real send
`push $0x4a1` at 0x6CE7FA → `call 0x86A340` at 0x6CE801; 0x4A0 = 4, real sends
at 0x6CE599 and 0x6CE7D9; 0x3C3 = 3, no send. The non-sending sites are
registration: 0x4ABC11, 0x4ABFC1, 0x4ABFD1, 0x4ABFF1 all `call 0x48AF10`
(`AddMember`); 0x6D7DDA, 0x6D7DF0, 0x6D7E1C all `call 0x48A690` (`AddMethod`).

**Derived.** After Enter, `State_6D3190` cannot move `[0x180]` from 8 to 4
because `[0x388] != 0`. Setting `[0x388] = 1` needs a 0x3C3 message, whose only
plausible senders (`State_74D1B0` / `74D230` / `74D2F0`) deal in ids 0x3FF,
0x400 and 0x401, and none of those three ids has a sending site anywhere in
the retail image. So `Proc_6CE3C0` runs in state 8, takes its bare tail-return,
and state 4 — the only reader of `params[0x2FC]` in that function — is never
dispatched. This is one step *earlier* than findings 251 and 253 framed it
("waiting for a mission request"): the branch that waits for the request is
never reached. Every function on the path is already ported, so this is not a
missing port. Faking it by poking `[0x388]` or `[0x2FC]` from C++ would produce
a screen that cannot be trusted and was deliberately not done.

**Observed — runtime counts, same build, 220 s engine run.**
`TOD_NO_MOVIE=1 TOD_LOAD_BLOCKS=1 TOD_INJECT_KEY=28 TOD_INJECT_MOUSE_SWEEP=1
TOD_INJECT_MOUSE_BUTTON=700 TOD_INJECT_MOUSE_PULSE=30 TOD_MISSION_TRACE=1
TOD_CTRL_TRACE=1`: 4266 `0x3c2 body arg=8` hits, 0 `0x3c3` hits, 24 entries
into `6CE3C0`, over 537 348 log lines (the process ends by the 220 s timeout,
exit 124). The 0x3C2 traffic is the menu builder's own path; the missing 0x3C3
is the same absence the byte scan shows statically.

**Withdrawn.** Earlier numbers from this session are wrong and must not be
reused: sender counts 3194 / 2668 (they came from comparing raw rel32 bytes to
VAs — real values 2021 / 1742); `push imm32` counts 2 / 110 / 2 for
0x3FF / 0x400 / 0x401 (real 1 / 15 / 1); and the claimed pairing
`push $0x3fe` at 0x34D2C8 → send at 0x34D2D5, which does not exist. Also
withdrawn: 0x439A50 is not `GamepadButtonToString`; it is speaker-configuration
code, and the PS2-style button strings at 0x9B3FF8–0x9B4060 have zero dword
references in the file, so the button-name index order stays unestablished.

**Housekeeping.** `scaffold/input/InputMouse_Linux.cpp` was stale against
`TOD_tools/input/`; the fixed file was copied over it (CI builds the scaffold
copy, so the mouse fixes would not otherwise have reached CI). The two TEMP
probe blocks (`[ctrlprobe]` in `ControlSetup.cpp`, `[mouseprobe]` in
`InputMouse_Linux.cpp`) were removed. The `MissionTraceOn`-gated entry print in
`HUD_intermission.h` was kept: that file already has 68 other `MissionTraceOn`
sites, so it is convention rather than temporary debug code.

Not claimed: ids passed in registers or loaded from tables were not scanned, so
`[0x384] >= 0` cannot be shown impossible by other routes; the two stores of 1
into `params[0x2FC]` (0x5F74A1, 0x6C67F2) were not inspected beyond their
addresses; and finding 253's missing load-control entry remains the live
blocker behind this one.

## 255. The mission block is reachable but never requested: input works, no `.mission` load exists (M6, 2026-12-10)

**Observed — input reaches the menu-select handler (traced engine run).**
`TOD_NO_MOVIE=1 TOD_LOAD_BLOCKS=1 TOD_SCRIPT_TRACE=1 TOD_MISSION_TRACE=1
TOD_INJECT_KEY=28 TOD_INJECT_KEY_FRAME=1200 TOD_INJECT_KEY_FRAMES=40 timeout 110
./build-linux/tod_native --engine`, 176 288 log lines, ends by timeout (exit 124).
`ControlSetup::Start_Impl` binds **259** nodes (`[controls] found …`) including
`menu_select`; the id table that finding 254 could not observe did print this run:
`controls ids menu_up=42 menu_select=47 pause=35 r3=-1`. The late Enter produced
`poll6 menu_select pressed=1 raw=0x2f` — so control-id resolution, SDL key state
and the `paramF(0x94)` poll all work; the earlier "no key can ever act" hypothesis
is refuted for this path. Traffic that followed: `0x3c2 hud30 arg=4` ×33,
`6D3190 0x3c2 body arg=4 180=4` ×33, `6CE3C0 entry saved=0` ×24.

**Observed — the menu_select path stops at one value.**
`State_6D3190` (`TOD_tools/TOD1/scripts/HUD_intermission.h:4418`) stores the control
id into `params[0x180]` and tails into `Proc_6CE3C0`. Its arg-4 block prints
`6CE3C0 arg4block entry 2FC=0 330=0 29C=0 414=0 2A4=0 1A0=0 saved=0` once and falls
into `Tail51`: the block requires `params[0x2FC]==1`. That store is at
`HUD_intermission.h:2366`, inside `Proc_6C5FE0`, gated on `params[0x250]==6` and on
`_869E80(6,&prop6) == 0x14` for list element `params[0xCC]` of list `params[0xB4]`.
So the gate is a HUD-list selector, not a mission-start signal; nothing in the
measured run drives `0x250` to 6.

**Observed — no mission resource is ever loaded.**
The only asset blocks named in the whole run are `OverdoseIntro.scene` and
`Overdose.scene` (`UNFREED ASSET` lines). `blocks.naz` holds 759 entries and the
first mission is six of them (`0`–`758`), e.g.
`data_pc/overdose_the_game/overdose/shared/mm092_escapejungle.mission` at index 494,
1 087 060 bytes, plus the `uk`/`de`/`es`/`fr`/`it` variants at 19 916 bytes each.
No `.mission` entry is ever requested. `Scene::Load`
(`TOD_tools/TOD1/Scene.cpp:1600`) hardcodes block type
`Asset::BlockTypeNumber::NONE`, which resolves to `.main`, so a scene load can
never ask for a `.mission` file.

**Derived — the block machinery already supports missions.**
`Asset::BlockTypeNumber::MISSION == 3` and `Asset::BlockTypeExtension[3] ==
"mission"` (`TOD_tools/TOD1/BaseAsset.h:131`, `BaseAsset.cpp:50`) both exist, and
`Folder_::LoadAssetBlock` (`Folder.cpp:266`) builds its path from `m_BlockId` on
Linux: `/data_pc/overdose_the_game/overdose/shared/<lowercased m_Name>.<ext>` plus
the `_uk` localised pair. A `Folder_` with `m_BlockId = 3` and
`m_Name = "mm092_escapejungle"` therefore addresses exactly archive index 494 with
code that is already ported. Nothing creates such a folder: there is no level or
mission loader anywhere in `TOD_tools/TOD1/`, and no caller of
`LoadAssetBlock`/`LoadFragment` outside the editor-style block path.

**Observed — the scene-name route cannot substitute.** Running
`TOD_SCENE=/data/Overdose_THE_GAME/Overdose/mm092_escapejungle.mission` fails
explicitly: `Asset shared block not found:
"/data_pc/Overdose_THE_GAME/Overdose/mm092_escapejungle/shared/mm092_escapejungle.main"`
— `ExtractFilePath` folds the dotted last component into the directory and the
extension is forced to `.main`. So the mission cannot be loaded by renaming the
scene; it needs a folder node of block type 3.

**Bounded.** This says nothing about what a loaded mission fragment would do —
whether `mm092_escapejungle.mission` parses under `AssetManager::LoadResourceBlock`
and whether its script bodies would create `master_mission_ctrl` is untested. The
`0x2FC` gate above and this load both remain open; the executor question from
finding 250 is untouched by this entry.

## 256. A mission block mounts and parses, but `.mission` is not a loadable asset type (M6, 2026-12-10)

**Observed — the block machinery works on a mission.** A probe
(`TOD_MOUNT_MISSION=<name>`, `TOD_tools/TOD1/Scene.cpp`, off by default) creates a
`Folder_` with `m_BlockId = 3` and mounts it into the mission block slot, so the
existing block loop runs `LoadAssetBlock()` / `_878030()` / `LoadFragment()` for it.
With `TOD_MOUNT_MISSION=mm092_escapejungle TOD_LOAD_BLOCKS=1` the log shows:

```
BLOCK LOAD: (3) mm092_escapejungle
Read asset block file: /data_pc/overdose_the_game/overdose/shared/mm092_escapejungle.mission
Done. Loading 11 resource took 0.00 secs.
Read asset block file: /data_pc/overdose_the_game/overdose/uk/mm092_escapejungle_uk.mission
Done. Loading 81 resource took 0.00 secs.
```

Both archive members are read and parsed by the ported loader. Every one of the 81
localised records dumps as a `Sounds/Mission/MM092_EscapeJungle/*.stream` path; the
shared block contributes 11 more. No node, mesh or fragment record appears in
`AssetManager::m_AssetsList` for either file.

**Observed — the fragment step cannot resolve.** `Folder_::LoadFragment` then
reports `No asset instance for resource:
/overdose_the_game/overdose/mm092_escapejungle.mission`. `AssetInstance` registration
only maps the extensions the asset classes declare (`FragmentAsset` handles
`scene`/`fragment`), and no class claims `mission`; block files bypass that table
entirely and are read by `AssetManager::LoadResourceBlock`. So a `.mission` block
supplies data, not an asset, and `LoadFragment` has nothing to attach.

**Derived.** A mission block is mission-local *audio*; the world it belongs to is
carried by the map/submap blocks (ids 1/2), which use the same folder route and the
same `LoadResourceBlock`. Loading the first jungle mission therefore does not need a
`.mission` fragment at all — it needs the map/submap folder names, which are authored
data set by `master_control_load_ctrl` (`Proc_7478E0`), and the script tick that calls
it. The executor blocker from finding 250 is untouched by this entry.

**Two port-side crash guards added** (both reachable only through data the shipped
game never produces, but both abort a diagnostic run before its result can be read):

- `AssetManager::LoadNativeResource` (`TOD_tools/TOD1/AssetManager.cpp`) dereferenced
  the `AssetInstance` returned by `GetAssetInstanceByName` without a null check. An
  authored path naming an unregistered extension (`.../mm092_escapejungle.mission`)
  reaches it through `Fragment::LoadResourceFile` → `AssetLoader::LoadAssetByName`
  → `LoadNativeResource`, and that run died at the null dereference (gdb backtrace,
  `build-debug`). The faulting instruction itself was not identified. It now logs
  and returns null, which is what `Fragment::LoadResourceFile` already handles.
- `Node::TriggerGlobalScript` (`TOD_tools/TOD1/Node.cpp`) read
  `m_ScriptEntity->Script` unconditionally. A folder the port creates itself has no
  script entity, and `init_IntroCommon::TriggerOnDescendants` (script 0x13A) walks
  every descendant, so the mount crashed there. It now returns for a node without a
  script entity.

**Bounded.** This proves the block reader and the folder path derivation generalise to
block type 3; it does not prove any mission logic runs. No `0x35E` is sent, no
`Proc_78A7C0` state changes and `Proc_6CA2D0` is still never entered, because nothing
ticks the script bodies that own those transitions.

## 257. Method 0x208 selects the mission index and continuation (M6, 2026-12-11)

Static disassembly of the unpacked x86 executable identifies four writers of
mission-controller parameter `+0x5C`. Each starts with argument 0 and stores
argument 1 at `+0x70`. An invalid mission with a follow-up index other than
`-1` causes a further write to `+0x5C`. The four registrations differ as follows.

| Handler | Saved caller | Marks skipped entries complete | Continuation |
| --- | --- | --- | --- |
| `0x790010` | `0x789E20` | No | `0x78D0E0` |
| `0x78FED0` | `0x78ED80` | No | `0x78D0E0` |
| `0x7908E0` | `0x790180` | Yes | `0x78D0E0` |
| `0x78EBD0` | `0x788520` | Yes | `0x788590` if argument 1 and the selected entry's word at byte offset `+0x08` are both nonzero, otherwise `0x78D0E0` |

The submap handler journals `+0x70` first. The other three journal the index
first. Each saves the script from global slot 194 and decreases the state
message count. The Linux implementation bounds the walk by the mission count
so a cyclic follow-up chain returns control to the engine.

A local fixture exercised the four handlers across seven cases, checking the
selected index, writes to skipped entries, caller, continuation and message
count. It also checked journal order for a one-hop chain. The fixture used
synthetic entries and a recording script thread. Which caller supplies the
first mission index during ordinary gameplay remains open.

REA static disassembly records (GNU GDB, executable loaded as a file)

- `0x790010` — `ev_26d3d8475e8c5cc44b1fdb98117b4ee76c2d5dc40f2eac86311a30232954eb28`
- `0x78FED0` — `ev_792e10f5c90f8ffe5685da35fb0af7a5b65b2aeef3e244a445e598e6782e4bfd`
- `0x7908E0` — `ev_79bd7d39d8d37a75679405e5942e735bc50b0e2b998bf8435f4a83123503487f`
- `0x78EBD0` — `ev_00545b7dc7f0b4c64f83729edf7cacb9d90c1979d4368489f47fdf2d1138ee34`

## 258. No native sender of 0x208; FUN_6CC920 modes 2/3 unported in port (M6, 2026-12-11)

- **Bounded negative (objdump, full `.text` streaming scans):** no
  `push 0x208` (or immediate-store) site feeds a `TriggerGlobalScript
  @0x86A340` / `TriggerScript @0x86A2B0` / `0x869E60` call within 12
  instructions. The only `push 0x208` sites in `.text` are the four
  `AddMethod(0x208, …)` registrations in the `master_mission_ctrl`
  ctor @0x790DDA–0x790E23 (call @0x48A690), plus SecuROM VM junk
  @0xBBAD73/0xCA1DD5/0xF157xx. So the first `0x208` send in retail
  gameplay comes from script bytecode or a computed id, not a native
  handler — same shape as finding 254 (`0x3C3` has no sender at all)
  and finding 246 (`0x35E` is bytecode). Runtime tracing of
  `TriggerGlobalScript(0x208)` in ordinary gameplay remains the way
  to catch its origin.
- **REA (provider restored after raising `ghidra.startup_timeout_ms`
  to 1800000):** `FUN_6CC920` pseudocode
  (`ev_2c8f58999f72b59f0273ec1fc7e2ed2fc6561a4c7c9438806f5ed1f3a0b25fbc`)
  confirms the port's case 4/5 logic and shows the unported cases:
  mode 3 = mark `0xCB`, `[0x384]=-1`, ret — the port plain-returns,
  so `[0x384]` keeps its authored ≥0 value and `State_6D3190`
  rewrites `[0x180]` 8→4, starving the state-8 dispatch; mode 2 =
  selection-index logic writing `[0x24C]`/`[0x17C]`/`[0xCC]`, ending
  `[0x384]=index` (tail clears `[0x388]` when `[0x384]>-1`). Porting
  modes 2+3 is the next slice (AB7).
- **Writer hunts (bounded, objdump):** no constant-displacement store
  to InterMission_HUD `+0x394` anywhere in `0x6C0000–0x6D7000`; the
  last three thread stubs (`Thread_6D4270`/`6D3860`/`6AE540`, now
  ported) contain no writes to `[0x398]`/`[0x394]`/`[0x180]`/
  `[0x38C]`/`[0x388]`/`[0x2FC]`/`[0x330]` in any form. `[0x398]` and
  `[0x394]` therefore remain authored-data candidates (words
  `0xE6`/`0xE5`) or indexed-store targets outside the scanned range.

## 259. AB6/AB7 ported; main-scene probe clean at HEAD (M6, 2026-12-11)

- **AB6**: ported `Thread_6D4270` (0x6D4270–0x6D555B, 0x13 states;
  tail installs `Thread_6CECE0` continuation @0x6D54D7 gated by both
  `IsControlDown` checks == 0), `Thread_6D3860` and `Thread_6AE540`
  from objdump. No watched-offset writes in any of the three (see
  §258). Headless probe: `Thread_6D4270` never dispatched (no entry
  traces) — its dispatch driver is still unlocated.
- **AB7**: ported `FUN_6CC920` modes 2+3 (REA pseudocode
  `ev_2c8f5899…` cross-checked vs objdump): mode 3 =
  `[0x384]=-1`; mode 2 = selection-index logic (`[0x24C]`/`[0x17C]`/
  `[0xCC]` writes, `-19` sends, tail clears `[0x388]` when
  `[0x384]>-1`). The `thunk_FUN_012f9450` calls are direct
  `Proc_6C5FE0` calls (already ported). `DAT_a3b8a8+0x44` op7
  modelled as first-match word0 scan (inferred; port
  `PerformOperation` lacks op7). `ControlSetup::GetKeyPressedStringForScript`
  public wrapper added for AB6's `0x924ED0` call.
- **Main-scene probe at HEAD** (`TOD_SCENE=Overdose.scene
  TOD_LOAD_BLOCKS=1`): `PROGRESS COMPLETE`, `Game init complete`,
  `BLOCK LOAD (1) StartMap` + `(2) SUBMAP01_Map01_DEA_HQ_US_Border`,
  1489 `Model created`, 0 heap errors in 600 s.
- **Pending**: authored-value probe (`State_6D3190` now dumps
  `[0x384]/[0x388]/[0x38C]/[0x390]/[0x394]/[0x398]`) to settle
  authored-vs-written for `[0x398]`/`[0x394]`; AB7 mode traces ride
  the same run. Build + selftests (14/42/16) pass.

## 260. [0x398]=0 is record-authentic; [0x384]=-1 authored (M6, 2026-12-11)

- Authored-value probe (Enter flow + mouse sweep/button pulse):
  first `State_6D3190` dump reads `384=-1 388=0 38C=0 390=0 394=0
  398=0` — `[0x384]=-1` is authored, so a `0x3C2` arg=8 keeps
  `[0x180]=8` (no rewrite to 4) in retail and port alike. No
  mode-2/3 traces fire because the `[0x398]` entry gate returns
  first, exactly as in native.
- Application trace (`TOD_TRACE_AUTHOR`, `Node::CallPropertySetter`):
  `InterMission_HUD` receives only 7 script-property applications
  (propIds 16,17,18,19,27,28,29; mapped 8,9,11,12,20,21,22; all zero
  data) — params values arrive by record copy, not setter calls.
  No application touches member ~208 (word `0xE6`), so `[0x398]=0`
  is the record word, not a dropped application. Static `.main`
  parse to confirm word `0xE6`==0 and `0xE5`==0 remains as a
  belt-and-braces check.
- Consequence: `FUN_6CC920` is dead in retail too (consistent with
  finding 254: no `0x3C3` sender). The live chain to state-8 must
  come via `[0x394]` (writer still unlocated; `Proc_758D60` poll8+
  mouse tracking is the next candidate) or via keyboard arg=4 →
  state-4 → `[0x2FC]` (written by `Proc_6C5FE0` segment A when
  `[0x28C]!=0`).

## 261. Writer hunts exhausted for [0x394]; circle-breaker refined (M6, 2026-12-11)

- `FUN_00743230` (REA pseudocode, parent
  `ev_935ff9a4ddeeac991e49c92ae1cec797485d4134e16dbe30bd32e400245e5d11`):
  an input-ctrl-type state machine writing `[0x384]/[0x388](float)/
  [0x38C]/[0x394]/[0x398](float)/[0x39C]` on its *own* node's params
  gated by `IsControlDown` on control ids at thread-node params
  `+0xF0..+0xFC`. Offset collisions, not InterMission_HUD.
  `init_cache @0x71B9EF` writes cache slot `0xE5`, also unrelated.
- Full-`.text` constant-displacement store scan: every
  `[reg+0x394]`/`[reg+0x398]` store site belongs to another type's
  params (vehicle, cache holder, input ctrls). `[0x28C]` stores in
  `0x6C0000–0x6D7000` exist only in `Proc_6C8D06`/`Proc_6CA2D0`
  (@0x6C9ABA =1; @0x6C9D12/@0x6C9E77/@0x6CA17D =0).
- Circle-breaker refined: `Proc_6CE3C0` state-4 fallback (0x4A1) is
  inside the `[0x2FC]==1` gate; state-8 `[0x38C]==6` fallback is
  not, BUT state-8 entry itself requires `[0x388]==1` or
  `[0x394]!=0`. Both are 0 authored/runtime. So the first
  `Proc_6CA2D0` entry in retail still needs a `[0x394]` (or
  `[0x398]`) writer — indexed store or script bytecode remain
  candidates. REA `trace_native_values` from `Proc_6CE3C0` is the
  queued probe (timeout must be re-raised after server restarts).
- Anomaly: `menu_mouse_select` raw id read 21 in one run and 48 in
  another (`params[0x98]` after `AssignControlsFromCache`) —
  population-order dependent; arg=8 never fired headless either
  way (`pressed=0`). Finding 254's graphical run fired arg=8
  ×4266 with 0× `0x3C3`.

## 262. Writer/sender hunts exhausted natively; chain via -13/78D0E0 (M6, 2026-12-11)

- **Bounded negatives (objdump, full `.text`):** no store to
  `+0x394`/`+0x398` params offsets in any form (constant, indexed,
  computed `lea`/`add`) outside other types' params and stack
  locals; no `push`/mov immediate `0x208` feeding any trigger call
  within 30 instructions; no `StoreMethodInformation @48CDF0`
  install referencing the four `0x208` handlers. Runtime probe
  (`TOD_TRACE_AUTHOR` in `CallPropertySetter`, `_86B560`,
  `AddPropertyByReference`): zero generic-property writes to
  `InterMission_HUD` during gameplay. Remaining explanation for
  `[0x394]`/`[0x398]` and the first `0x208`: fragment script data
  executed by a path the port does not tick (finding 250), or
  authored values are final (both read 0 at runtime, §260).
- **Reframed chain:** `master_control` `Proc_72C650` sends `-13`
  when its `params[0x10C]` timer expires (ported, observed firing)
  → `State_790120` (ported) triggers `0x34E` on HUD `params[0x30]`
  and installs `Proc_78D3F0` under `Proc_78D0E0` — the latter still
  a `TodScriptStub` locally and upstream. Porting `Proc_78D0E0`
  (0x78D0E0–0x78D3A2, 10 states; AB8) is the next slice; it is also
  the saved continuation of all four `0x208` SelectMission handlers.
- `menu_mouse_select` id depends on population order
  (`Start_Impl` DFS first-encounter; `PopulateControlsForScript`
  only fills an empty list): 21 via the lazy fallback path, 48 via
  the `0x3ED` assign path. Headless button pulses produced no
  arg=8 in either population.

## 270. AB12/AB14/AB16 landed; bridge reaches 78D3F0 s0 (M6, 2026-12-11)

- AB12: `FUN_0070F220` (cache 0x460/0x464/0x468 fills), `FUN_0070F320`
  (0x510/0x514 + E280 eight), `FUN_0071C230` (0x414/0x418/0x46C/0x540;
  `FUN_00716050` stubbed at the scrambled boundary).
- AB14: `Helper_78C2F0` + `Helper_788740` ported (VM wake `0x501050`
  traced no-op; `FUN_0062E140` real). Runtime: copies nil→params
  (Cache268 C4/D0 authored-absent, §269), trig1EE targets nil
  (HUD slots authored-absent) — retail-identical.
- AB16: `Combo_Ctrl` 55-member registration harvested (binary-
  verified vs ctor @0x626D92; ctor arg4 fixed false→true).
- Bridge corrected to `SelectMission({0,0})`: with `[0x5C]==0` the
  `78D0E0` retrig2EDb path fires → `State_790120` → `Proc_78D3F0`
  entry with valid entry node (`MM010_ErnestoCruz_award`). It then
  exits before any `0x273` (walkA/walkB silent-fail candidates);
  flow traces inside `78D3F0` are the next probe.

## 272. trig273 fires; blockload queue stride fixed (M6, 2026-12-11)

- With AB12 fills + B43 registration, `walkA` finds its map element
  (`cache[0x460]` filled by `database_Map_ID` Specific_ID) and
  `trig273` fires — but `Cache254[0x4C]` (LoadCtrl slot) is nil
  (authored-absent in MasterControl.fragment application; filler
  unlocated). Env-gated bridge fallback resolves LoadCtrl
  directly, proving the queue path:
  `746C40 enqueue resolved='MAINMAP_Map02_LosToros_Downtown'
  blockId=1 queueLen=2`.
- First real dequeue then segfaulted in `Proc_748840`
  (`StructType::Clone`): `BlockLoadElementSize()` returned the
  list type's `Size` (1) instead of its element stride, and
  dequeue passed the element's first word (folder pointer) as the
  clone source. Fixed: stride from `GetListElementSize()`, new
  `ListElemAt` (element address) at all queue/clone sites,
  mission-list drain uses type-290 stride (17). Same inline-struct
  model as the mission list (§264).
- Correction (probe-driven): blockload elements are buffer
  *pointers* in 2-word slots (op9 clones into a fresh buffer and
  stores its pointer), so dequeue/bufferNode sites use
  `ListWordAt` (buffer ptr) — only the mission-list drain
  (inline 17-word structs) uses `ListElemAt`.
  `ListElementNode` no longer dereferences its word (it read
  vtables as nodes and crashed trace prints).
- Chain status: `746C40` enqueue (queueLen=1) → `748840` dequeue
  (hudTail, queue scan) → `74A8F0` final-link (exit
  updateloadedblocks, tail −9/−26 sends) → push `Proc_7478E0` →
  crash in its `0x11F` send: `params[0x44]` (set by `p58Path`'s
  `elem65(0x38, …)`) holds a garbage node pointer. `GetLoadedBlock`
  and `Entity::HasPropertyId` gained bounds/null guards (native
  dereferences unchecked; port data can go OOB on these paths).
- Correction to the clone-source model (probe-driven): blockload
  elements are buffer *pointers* in 2-word slots (op9 clones into
  a fresh buffer and stores its pointer), so dequeue/bufferNode
  sites use `ListWordAt` (buffer ptr) — only the mission-list
  drain (inline 17-word structs) uses `ListElemAt`.
  `ListElementNode` no longer dereferences its word (it read
  vtables as nodes and crashed trace prints).
- Chain status: `746C40` enqueue (queueLen=1) → `748840` dequeue
  (hudTail, queue scan) → `74A8F0` final-link (exit
  updateloadedblocks, tail −9/−26 sends) → push `Proc_7478E0` →
  crash in its `0x11F` send: `params[0x44]` (set by `p58Path`'s
  `elem65(0x38, …)`) holds a garbage node pointer. `GetLoadedBlock`
  and `Entity::HasPropertyId` gained bounds/null guards (native
  dereferences unchecked; port data can go OOB on these paths).

## 274. Queue stride settled; stale params[0x44] crash localized (M6, 2026-12-11)

- Blockload elements are buffer *pointers* in 2-word slots (types
  trace: 83 elemSize=2, 95 size=2): dequeue clone source is the
  buffer pointer (`ListWordAt`), `bufferNode` derefs to field0.
  An intermediate `ListElemAt` change was reverted outside the
  mission-list drain (inline 17-word structs, where it is correct).
- `Proc_7478E0` crash pinpointed: `params[0x44]` holds the
  Rand_loadscreen_list *header* (word 17), set at instantiation,
  because `p58Path`'s elem65(0x38) found Mission_loadscreen_list
  empty (header exists, len 0) and tail-rand is skipped when
  `params[0x44] != 0`. Author trace: LoadCtrl loadscreen-list
  properties (gids 3084/3319/3320/3321) are **never applied** at
  instantiation — lists stay empty. Their filler (fragment
  list-property application or a script fill) is the next hunt;
  static parse of the LoadCtrl record in `overdose.main` queued.

## 275. Slot-size fix verified; chain reaches 7478E0 segD (M6, 2026-12-11)

- Native slot sizing: struct-typed members occupy **1 word**
  (buffer pointer; `GetTypeSize_Impl` returns 1 for TYPE_STRUCT).
  Port `CalculateSize` used `StructType::Size` (total struct
  dwords), shifting every later member. LoadCtrl params were off
  by one word from `Current_s_BlockLoad` (idx9) onward: port
  word17 (Rand list header) sat where native expects
  CurrentloadScreen (word17). Fixed `CalculateSize` to size
  struct members as 1 (other types unchanged: vector 3,
  quaternion 4, else `Size`).
- AB19: ported `Proc_78A540` (was spinning in `RunRestAndReset`
  via stub WaitOneFrame). Bridge probe now flows:
  `7478E0` entry (p44=0 ✓ slot fix) → segD sends (−0x30, −9,
  −27) → `78A540` states 0→5 sleep → crash on
  `RunRestAndReset` re-entry inside `Proc_78A7C0`'s
  `cacheChain(0x260, 0x0C)` (`ParamNode` on garbage holder).
  Next: trace the re-entry frame provenance (saved-method
  promotion after the sleep segment) + CacheParamNode(0x260)
  holder validity at that point.

## 266. Op9 queue framing fixed; bridge reaches 78D3F0 (M6, 2026-12-11)

- Same op9 framing bug in `master_control_load_ctrl.h`: all four
  `list(s_blockload)` append sites used 2-element pair arrays, so
  the queue appends silently failed (the long-standing
  "queueLen=0" blocker). Fixed via `AppendBlockLoad` (list pointer
  at `params[elementSize]`). HUD_intermission's op9 site uses
  type 65 (elementSize 1) and was already correct.
- Ported `FUN_0071CC80` (AB11; the `cache[0x450]` filler family
  0x434–0x460) and `FUN_0071E280` (AB10). Runtime:
  `cache450bound=80` at populate entry (was -1). Stubs remaining
  on this path: `FUN_0070F220` fills (cache 0x460 maps / 0x464
  submaps / 0x468 player_block), `FUN_0070F320` (0x510/0x514),
  `FUN_0071C230` tail (cache 0x414/0x418), `Helper_78BF60`,
  `Helper_78C2F0`, `FUN_00717820` (SecuROM-scrambled).
- Bridge probe: entry 0 of the mission list is an invalid dummy
  (`Tutorial_award`, valid=0, next=0) — `SelectMission(0)` walks
  in place and `Proc_78D3F0` exits via `finalBlock`. The bridge
  must start at the first valid entry (Phase C now fills entry
  nodes from `cache[0x450]`, e.g. `Tutorial_award`).
- Direct-scene crash fixed: `AddProperty` indexed
  `m_PropertiesList` unchecked; `database_settings_dict`
  registration is incomplete in port (<16 members), so the
  `SettingsSaveNode` prop-15 write read OOB. Bounds guard added
  (port deviation, documented in code; native dereferences
  unchecked and retail data never goes OOB). Bisect confirmed the
  crash pre-dates AB10/AB11 (present with both stubbed).

## 267. B43 registration completion; S11 indices flow (M6, 2026-12-11)

- Award nodes are type `database_mission_award_info`, whose port
  registration was a bare stub (AB13 harvested the sibling
  `database_mission_award` instead). Its members come from
  `database.bin` type records in native; the port's mapping lacked
  gid 2883 (`Mission:integer`), so fragment applications of B43
  silently no-op'd and S11 reads returned 0 for every node
  (~64 writes all landing at index 0).
- Ported the upstream `_info` registration (6 members) and appended
  `AddMember(0xB43)` last (existing offsets unchanged; documented
  port completion). Runtime: S11 now reads sequential indices
  (MM010=0, MM013=1, IM00=2, …) and Phase C fills entry nodes at
  their B43 indices. Bridge probe with first-valid scan then
  reaches `Proc_78D3F0` with a populated entry node.

## 268. AB11/AB12/AB14 fills ported; parked at 78D0E0 sleep (M6, 2026-12-11)

- Ported `FUN_0071CC80` (AB11, the cache[0x450] filler family),
  `FUN_0070F220`/`FUN_0070F320`/`FUN_0071C230` (AB12; fills for
  cache 0x460/0x464/0x468/0x510/0x514/0x414/0x418/0x46C/0x540), and
  `Helper_78C2F0`/`Helper_788740` (AB14; `FUN_0062E140` real port,
  VM wake `0x501050` traced no-op). Note: two sections share the
  number 266 (parallel-session append) — cosmetic only.
- Bridge probe (first-valid = index 15): populate → SelectMission
  → `Proc_78D0E0` → `Helper_78C2F0` (send −22 to PlayerCharacter;
  copies Cache268[C4/D0]→params[0x20]/[0x24] both nil) →
  `Helper_788740` cascade → trig1EEa/b targets **nil** (HUD
  params[0x20]/[0x24] empty), Cache398 prop4=1 → trig−9 target
  **nil** (MasterControl params[0x5C] empty) → sleep park. No
  `Proc_78D3F0` entry, no `0x273`, no `BLOCK LOAD (3)` yet.
- Follow-up probe with bridge args `{0,0}`: retrig2EDb fires,
  `State_790120` installs `Proc_78D3F0`, entry node =
  `MM010_ErnestoCruz_award`; flow exits via `finalBlock` before
  any `0x273` — `walkA` reads prop 0xA=1 but cache[0x460] (maps)
  is empty. Root cause: `HasPropertyId(2719 Specific_ID)` fails on
  Folder nodes — native Folder::Register (@87E810) also registers
  only `block_id`. AB17 refuted the database-merge theory:
  `database.bin` has NO entity section (EOF-exact 2-section walk;
  native reader @48C400 is a SecuROM thunk with no merge call in
  the post-call flow). Per-type members come from compiled
  `Scriptbaked::Create()` ctors (399 ctors / 7265 AddMember sites
  scanned in `.text`). walkA's Folder children carry attached
  `database_Map_ID` / `database_SubMap_ID` scripts (both register
  `0xA9F Specific_ID`); port headers for those (and 10 sibling
  Folder-parent scripts) are zero-member stubs — harvest queued
  (AB18). A by-name RegisterProperty for Specific_ID on Folder was
  tried and reverted: it creates a wrong gid (database loads after
  registrations) and desyncs fragment apply.
  copies Cache268[C4/D0]→params[0x20]/[0x24] both nil) →
  `Helper_788740` cascade → trig1EEa/b targets **nil** (HUD
  params[0x20]/[0x24] empty), Cache398 prop4=1 → trig−9 target
  **nil** (MasterControl params[0x5C] empty) → sleep park. No
  `Proc_78D3F0` entry, no `0x273`, no `BLOCK LOAD (3)` yet.
- Follow-up probe with bridge args `{0,0}`: retrig2EDb fires,
  `State_790120` installs `Proc_78D3F0`, entry node =
  `MM010_ErnestoCruz_award`; flow exits via `finalBlock` before
  any `0x273` — `walkA` reads prop 0xA=1 but cache[0x460] (maps)
  is empty. Root cause: `HasPropertyId(2719 Specific_ID)` fails on
  Folder nodes — native Folder::Register (@87E810) also registers
  only `block_id`. AB17 refuted the database-merge theory:
  `database.bin` has NO entity section (EOF-exact 2-section walk;
  native reader @48C400 is a SecuROM thunk with no merge call in
  the post-call flow). Per-type members come from compiled
  `Scriptbaked::Create()` ctors (399 ctors / 7265 AddMember sites
  scanned in `.text`). walkA's Folder children carry attached
  `database_Map_ID` / `database_SubMap_ID` scripts (both register
  `0xA9F Specific_ID`); port headers for those (and 10 sibling
  Folder-parent scripts) are zero-member stubs — harvest queued
  (AB18). A by-name RegisterProperty for Specific_ID on Folder was
  tried and reverted: it creates a wrong gid (database loads after
  registrations) and desyncs fragment apply.
- Remaining: authored slots HUD[0x20]/[0x24] and
  MasterControl[0x5C] (AB15 static parse), the wake source for
  the parked `78D0E0` thread, and `Cache268` (Combo_Ctrl)
  [0xC4]/[0xD0] slot sources.

## 269. AB15 verdicts: all five slots authored-absent (M6, 2026-12-11)

- Static parse of `overdose.main` (AB15, exact segment closure):
  HUD `MissionHUD` gid2326 (+0x20) and `ObjectiveHUD` gid1967
  (+0x24) absent; MasterControl `SaveCtrl` gid2263 (+0x5C) absent;
  Combo_Ctrl `LargestComboMultiplier` gid2898 (+0xC4) and
  `BestMoveResult` gid2899 (+0xD0) absent. Registration defaults
  (null/0) match runtime — retail-identical.
- `.text` immediates for those gids (2326/1967/2263) are only
  AddMember registrations (HUD ctor @0x6FB578, master_control ctor
  @0x72EFD8) — no native runtime setters exist; fillers, if any,
  are init_cache direct params writes or fragment bytecode.
- `database_mission_award_info` nodes carry B43 (Mission index)
  authored in fragment records (application trace: sequential
  0,1,2,… via AddPropertyByReference). Port registration now
  appends `AddMember(0xB43)` (finding 267) so reads resolve.
  Combo_Ctrl registration harvest queued (AB16).

## 271. trig273 fires; target slot MasterControl[0x4C] nil (M6, 2026-12-11)

- AB12/AB14/AB16 landed (FUN_0070F220/70F320/71C230 fills,
  Helper_78C2F0/788740, Combo_Ctrl 55-member registration
  binary-verified). AB17 refuted the database-merge theory:
  `database.bin` has no entity section; members come from compiled
  `Create()` ctors (399 ctors / 7265 AddMember sites scanned).
  walkA children carry attached `database_Map_ID` /
  `database_SubMap_ID` scripts (both register `0xA9F Specific_ID`);
  AB18 harvested those + 10 sibling Folder-parent registrations.
- Bridge probe: populate (bound 81) → SelectMission(0) walk stays
  at 0 (entry0 valid after B43 fix) → retrig2EDb → `State_790120`
  → `Proc_78D3F0` → dispatch → `walkA` prop0xA=1, cache[0x460]
  elem[1] nonzero (maps filled) → **`trig273` fires** with the
  Map01 folder element. But its target `Cache254[0x4C]`
  (MasterControl params word 19) is nil, so the send is skipped.
- Bounded hunts for the [0x4C] filler: no `[reg+0x4C]` stores in
  init_cache range; the one master_control-range store
  (@0x735D37) is a vector-component copy in another handler.
  MasterControl[0x4C] is authored in `MasterControl.fragment`
  (separate fragment asset; AB15 parse covered Overdose.main
  only) — application trace for that fragment is the next probe.

## 263. Proc_78D0E0 ported; -13 chain clarified (M6, 2026-12-11)

- Ported `Proc_78D0E0` (0x78D0E0–0x78D3A2, 10-state machine) from
  objdump, replacing the `TodScriptStub`: triggers `0x1EE` ×2,
  `-9`, re-triggers `0x2ED` ×2, sleep segment, gates 4/5/6/0x16/
  0x18/0x19 + terminal 0x1A/0x1B. Only callee stubbed: `0x78C2F0`
  helper. Build + selftests (14/42/16) pass.
- Probe: `-13` dispatch fires from `init_cache` Proc_713440
  state20_21 onto **MasterControl** (cache slot `0x254`), mapping
  to master_control registration index 11 = `State_72D870`
  (controls/startup chain: `0x53/0xAB` trigger, `-2`, `-26` to
  RealtimeInputCtrl) — handled, as before. The other `-13` site
  (`Proc_72C650` timer10C → Cache[0x25C]) never fires:
  `params[0x10C]` first-read is `0.000` (authored zero; one-time
  trace added). So `State_790120`/`Proc_78D3F0` install via that
  path is also dead in retail.
- Remaining sender hunt for the first `0x208`/`0x2ED`-to-mission:
  no native site exists (bounded scans §258/262); fragment script
  data is the remaining candidate. An env-gated bridge
  (`TOD_MISSION_REQUEST`) synthesizing `SelectMission(0)` after
  the Overdose scene loads is the next probe to prove the
  downstream chain (`78D0E0` → `790120` install → `78D3F0` →
  folder loads) end to end.

## 264. Op9 framing bug: mission list + blockload queue (M6, 2026-12-11)

- **Root cause (runtime-observed):** `ListType::PerformOperation(9)`
  reads the list pointer at `params[elementSize]` (native
  @871621). `list(s_Mission_data)` (type 290) has elementSize 17
  (inline structs) and `list(s_blockload)` (type 83) likewise >1,
  but port call sites framed appends as 2-element arrays
  `{entry, list}`, putting garbage at `params[elementSize]` — every
  append silently failed its header check. This left both the
  mission catalogue (`MissionCtrl params[0x1C]`) and the load_ctrl
  block queue permanently empty (the Dec-9 "queueLen=0" blocker).
- **Fixes:** dynamic framing via new `AppendBlockLoad` helper and
  the Phase-B append in `FUN_0078C720` (list pointer placed at
  index `elementSize`, from `ListType::GetListElementSize()`);
  `MissionElementAt` now returns the inline element *address*
  (`&data[index*17]`) instead of casting the first word to a
  pointer. `ListType.h` gained the public accessor.
- **Bridge chain proven:** env-gated `TOD_MISSION_REQUEST=1`
  synthesizes `SelectMission(0x208,{0,0})` on MissionCtrl after the
  Overdose scene loads (retries until its Script exists; no native
  sender exists, §258). Observed: populate via `0x13B` dispatch
  (list bound 81 after fix), `SelectMission` → `Proc_78D0E0`
  (trig1EE ×2, retrigger `0x2ED`) → `State_790120` → `Proc_78D3F0`
  entry with valid mission entry. Remaining gap: Phase C source
  `Cache[0x450]` list is empty (header exists, length 0; no
  setter-path applications — static `.main` parse queued, AB9),
  so entry node fields stay null and `78D3F0` exits via
  `finalBlock` before any `0x273` folder trigger.

## 265. Authored verdicts: cache/mission lists absent; targets are registrations (M6, 2026-12-11)

- Static parse of `overdose.main` (blocks.naz entry 498, 14,311,720 B;
  AB9): `cache` node `0x10000A` has **no gid-1179 record**
  (`DB_MISSIONDICT_LIST`, cache word 276/+0x450) — authored empty,
  registration default `nullptr`. `InterMission_HUD` node `0x100113`
  has no gid-4122 (`MouseCurrentOverEntity`, +0x394) and no gid-3774
  (`IsPcPlatform`, +0x398) records — both default 0, confirming
  §260 runtime reads are retail-authentic. `MissionCtrl` node
  `0x10030E` has no gid-2001 (`Mission_List`, +0x1C) record —
  script-populated by `FUN_0078C720` as ported.
- Member→word mapping cross-validated (cache 540 words; six HUD
  mappings from §237 reproduced). `+0x398` = `IsPcPlatform:truth`
  default `"false"`; its only `.text` sites are AddMember
  registrations (@0x6D7A09 in the HUD ctor) — no native setter
  call exists, so `FUN_6CC920`'s gate stays shut in retail too.
- Gid 1179 in `.text`: AddMember @0x4AC9A1 (cache type ctor) and a
  method-1179 AddMethod @0x6DB082 — registrations, not appends.
  The runtime filler of `cache[0x450]` is therefore one of the
  stubbed init_cache helpers (`FUN_00717820` @0x71C1DC tail,
  `FUN_0071E280` @0x72178E tail) or a pair-fill in `FUN_00720C80`;
  AB10 ports the two helpers and reports every cache-slot write.

## 266. Upstream (NivedV1 linux-port) hunks ported: render guards, VirtualHud/session fixes, Trigger_Root_Menu + fade ctrl (M6, 2026-12-11)

- Source: `NivedV1/TOD_tools` branch `linux-port` at `50ae0bfd3`
  (scratch clone `/tmp/opencode/tod_tools_ref`); our base remains
  `Michael0ne@47d5832`. Selected commits were diffed file-by-file
  against the local tree; only hunks missing locally were ported
  (targeted edits in `TOD_tools/TOD1/`, captured by
  `scaffold/patches/linux-adaptations.patch`).
- Ported (engine): `FrameBuffer::_436040` `_5` resubmit guard and
  `GfxInternal::_41F8F0` self-loop guard + `_41F950` chain caps
  (upstream `3518d7643`; applied to both `TOD1/GfxInternal.cpp` and
  the linked `platform/linux/GfxInternal_Engine_Linux.cpp`); 
  `VirtualHud` ctor `CalculateDimensions()` + `IsInitialized()`/
  `InitializeFromScreen()` and the KapowEngineClass else-branch
  VirtualHud init from the configured screen size (`b8ac54d9f`);
  `KapowEngineClass::Init` allocating the empty `m_SessionVariables`
  store and `BuiltinType::GetSessionVariableTruth` corrected to the
  native `int* {out,name}` convention with null guards
  (`38c13a19d`; objdump @0x485350: store at `[g_KapowEngine+0x28]`,
  `IsVariableSet` @0x410080, `GetParamValueBool` @0x410900
  zero-extended into `*out`; local caller in `HUD_intermission.h`
  updated from `(char*)` cast); `Node::TriggerGlobalScript`
  invalid-target guard (heap/alignment check before the
  `m_ScriptEntity` deref, `38c13a19d`); `Sprite::m_Opacity`
  `char`→`unsigned char` (objdump @0x664C57 `and $0xff` zero-extends;
  upstream `7d5a805b3`); `AuxQuadTree` live-node registry + guards in
  dtor/`_8A3320`/`GetForNode`/`UpdateLodDistance` (`b8ac54d9f`,
  adapted to local ctor/dtor).
- **Rejected hunk (binary-verified):** upstream `b8ac54d9f`'s
  `Node::SetPos` blend-polarity "fix" — objdump @0x88D6C0–0x88D721
  decodes (lahf/test `$0x44`/jp-jnp idiom) to early-return iff
  x/y/z unchanged **and** `[0xA11C90] == 1.0f` (`[0x9B33EC]` = 1.0f),
  which is exactly our local code. Upstream's `blend != 1` form
  inverts the `jnp` at `0x88D721`; not ported.
- Deferred (already present locally, or would regress): upstream
  `Scene::Render` walk / iterative `_88C310` (`3518d7643`) — local
  Linux `NodeRenderPass` walk with visit/depth caps already renders
  the authored scene (§38/§48); upstream `Sprite::Render/2D/3D`
  (`334f8ed4b`) — local Linux `Sprite::Render` already handles 2D
  sprites with texture re-resolution our upstream note lacks, and
  upstream's 3D/`_4` quad submits have no Linux execution cases even
  upstream; `Node::Destroy` SetParent-first reorder (`b8ac54d9f`) —
  local teardown already exits cleanly (§58/§59) with the
  quad-ownership guard already present.
- Ported (scripts, stub→ported headers): `Trigger_Root_Menu`
  (upstream `eae2c0977`), `master_control_object_fade_ctrl`
  (upstream `7d5a805b3`, incl. the `Scene::Update` 0x3FC fade bridge
  adapted to the local script pump), `Controller_input`
  (`6bd246372`), and `master_control_input_ctrl` member census
  (`4de3f874d`/`510a198c5`; methods remain unported there, upstream
  TODO unchanged). Supporting accessors ported: `ScriptThread`
  `GetCurrentStackElement`/`HasCallStackRef`/`CallStackNodeAt`/
  `SetSleepFlags`/`SetSleepUntil`/`CurrentLocalSlot`/
  `DecrementStackSize` and `ClearNodePairIfTaggedForUnload`
  (@0x629490, `dd5c295`), `Scriptbaked::SetField60`. Local
  adaptations: `(DataType*)tINTEGER` casts (Demo_Node/IntroMain
  precedent).
- Verification: clean configure + build (191 objects);
  `tod_native --script-selftest` PASS (399 scripts, 0 size
  mismatches); `tod_smoke`/`tod_native` dummy-driver smokes reach
  window/init (timeout 124 as in CI recipe); `timer_smoke`,
  `audio_smoke`, `test_naz_extract.py` pass; `tod_native --engine`
  (dummy driver) reaches `Game init complete!` and clean teardown.
  `gfx_smoke` segfaults in EGL context creation under
  `offscreen` in this environment (links none of today's edits;
  CI marks it continue-on-error). No REA evidence IDs this round —
  objdump on the unpacked EXE was used for the two binary claims
  above (REA startup timed out at the default 330 s deadline;
  `REA_GHIDRA_STARTUP_TIMEOUT_MS=900000` is the recorded remedy).

## 276. Chain reaches 7478E0 segD; crash in 78A7C0 re-entry (M6, 2026-12-11)

- With the slot-size fix (§275), `Proc_7478E0` passes segment C
  (`params[0x44]==0` skips the trigger) and segD sends execute
  (−0x30, −9, −27). The −27 dispatch runs `Proc_78A540` to its
  sleep segment, then `RunRestAndReset` re-entry lands in
  `Proc_78A7C0`, crashing in a `ParamNode` chain call
  (`cacheChain`/`commonChain`): holders are live (`known=1`,
  params valid for the traced calls), fault is on a subsequent
  `ParamNode` with an undersized/foreign params buffer
  (last-good trace: node=0x669c5670 off=0x260 word=1023; crash on
  the next call). Next probe: print node identity for the
  crashing call (name/type via guarded reads) to identify the
  bogus holder.
- `cacheChain` gained a liveness guard (unknown holder → null)
  as a defensive measure; the traced holders were in fact live,
  so the guard alone does not fix this crash.

## 278. ParamNode filter order + Cache/Common swap in Proc_78A7C0 (M6, 2026-12-11)

- Root cause of the §276 crash: the port's `ParamNode`
  registration filter ran AFTER dereferencing `node->m_Parameters`,
  so `commonChain(0x260,0x14)` (inner word = 1023) crashed before
  the filter. Filter now runs first (pointer comparison only).
- Objdump of native `0x78A7C0` proved the port had **Cache
  (0xA3B58C) and Common (0xA3B590) swapped** at 7 chain sites:
  s4 (Cache[0x258], not Common), s11body/s12/s17/s18/s19
  (Cache[0x260]->[0x14/0xC], not Common), s12 chain
  (Cache[0x254]->[0x2C]->[0x150]), s14 holder (Cache[0x2B0]).
  Common[0x260] is RELATION_ANY=1023 (integer constant member;
  PLAYER_NODE Entity sits at Common+0x84 — the inserted member
  0x2C2 accounts for the +1 word vs a naive properties.txt walk).
  Also fixed from the same listing: s4 restructured to native
  shape (load Cache[0x258] child on every path except
  field==2&&[0x3C]!=0x3C; send −7 to the [0x258] node itself,
  child→local3, null child→s11body), s14 args[0]=this node
  (ebp @0x78AFF8), s16 args[0]=Common[0x84] (not params[0x84]).
- With these fixes the bridge probe completes `Proc_78A7C0`
  (all six Cache[0x260] chains), `7478E0` epilogue and
  `74A8F0` tailClear, then aborts on glibc heap corruption
  detected in the next `Scene::Update` collect (malloc in
  vector<ScriptThread*> push_back). Corruption site under
  trace (78A7C0 sends, tailClear op3 clears, s20 op3).
  One `[string] Delete of untracked pointer` (skipped by guard)
  prints during tailClear's op3 element deletes.

## 279. 74A8F0 double-free: local0 must CLONE queue buffers (M6, 2026-12-11)

- Bisect: skipping tailClear's op3 clears (`TOD_SKIP_TAILCLEAR_OPS`)
  lets the probe run the full 900 s with no abort — corruption is
  in the tailClear/epilogue ownership, not the op3 deletes
  themselves (queue element delete path is buffer-pointer correct).
- Native `0x74A8F0` loopA @0x74AA85: per queue element, Clone the
  queue buffer to a stack slot, `_87AE10(&local0)` frees the old
  local0 clone, then local0 = fresh clone. The port assigned the
  queue's own buffer pointer to local0 in loops A/B/C, so
  cleanupAndPop freed it AND tailClear's op3 freed it again
  ("corrupted double-linked list" next frame). Fixed with a
  `cloneToLocal0` lambda mirroring the native idiom; walkInit/
  walkTest already cloned correctly.
- Also added the missing native epilogue slot5 release
  (@0x74B6E8; port equivalent tSTRING->Delete) to cleanupAndPop.
  Probe 46 (real fix, no skip env): zero heap corruptions, full
  900 s run — chain passes tailClear cleanly.

## 280. Descendant broadcasts 745DA0/7458C0 implemented (M6, 2026-12-11)

- REA (ev_a4c6137392…, ev_ccdb586b39…): FUN_00745B50 broadcasts
  script 0x144 depth-first over descendants (children +0x44,
  siblings +0x34), stopping when [thread+0x3C] (saved callstack)
  becomes nonzero; FUN_00745920 broadcasts 0x2BE the same way.
  FUN_745DA0/FUN_7458C0 are SecuROM thunks (VM bodies not in the
  EXE image); 745B50/745920 are the unwrapped equivalents.
  0x48F360 just sets CurrentScriptNode then calls the fn.
- Ported `BroadcastDescendants` (mirrors init_cache.h idiom) and
  wired: walkTail → 0x144 over slot0 folder descendants
  (inferred 745DA0=745B50), exitWalk → 0x2BE over scene
  (inferred 7458C0=745920), State_746780 (0x404) → 0x144 over
  argument node. Mapping is inferred from call shapes — probe 47
  ran both broadcasts with no corruption but still no
  `BLOCK LOAD (3)`: folder load marking is via s6test's
  `setloadedblock` (TriggerScript 0x4A/0x4F), gated on
  HasPropertyId(Cache[0x140]=PROPERTY_BLOCK_ID) — false for the
  MAINMAP folder in the port (probe 48 traces the cache value).
  Mission block (slot 2) enqueue source still unlocated
  (78D3F0 walkB / 78A7C0 Cache260->14 sends are candidates;
  Cache[0x260]=TIME_CTRL whose [0x14]/[0x0C] words are 0).

## 281. s6test elem deref + setloadedblock fires (M6, 2026-12-11)

- `ListElementNode` returns the raw first word; for
  list(s_BlockLoad) elements that word is a buffer POINTER (op9
  Clone), so s6test's elem was a buffer reinterpreted as a Node
  (garbage name, HasPropertyId false). Fixed s6test + queueContains
  to dereference buffer[0] (bufferNode). Cache[0x140] value is 2
  (PROPERTY_BLOCK_ID slot holds prop id 2); MAINMAP folder
  (database_Map_ID(Folder)) HasPropertyId(2)=true →
  `setloadedblock(0, MAINMAP)` fires → BLOCK LOAD (1) MAINMAP
  via the script-marked slot (not just the default working set).

## 282. BLOCK LOAD (3) mission folder via bridge 0x273 (M6, 2026-12-11)

- Static parse (AB20 method, exact segment walk): MissionCtrl
  authored run in overdose.main (segment @0x5420C0, node
  0x10030E) has 20 props, NO Include_in_load_list (0xB3A) record —
  runtime-populated by an unlocated sender (likely fragment
  bytecode; no [reg+0xA8] appends in 78D3F0/78A7C0/HUD native
  ranges; retail award_info ctor @0x647C80 has exactly 6 members,
  so walkB prop reads are out-of-range there too).
- Bridge extension (env-gated TOD_MISSION_REQUEST, documented
  deviation): after SelectMission(0), also send 0x273 to LoadCtrl
  with the entry's mission folder (award node name minus
  "_award" → FindNode). Result: queueLen=2, s6test marks slot 2,
  **`BLOCK LOAD: (3) MM010_ErnestoCruz`** (ID=3, PROGRESS 100%).
  Folder tree: Maps/MAINMAP_*(1), SUBMAP##_*(2),
  Missions/MainMissions/MM###_*(3) incl. MM092_EscapeJungle.
- Remaining: MM092 entry index + selection, player spawn /
  scene-switch link after folder load (78A7C0 Cache-chain sends
  still nil-target), HUD 0x406 thread gating, fragment bytecode
  senders (0x208, Include_in_load_list filler).

## 283. MM092 index + bridge folder derivation (M6, 2026-12-11)

- Mission_List dump: MM092_EscapeJungle_award = index 24
  (MM010=0, MM013=1, IM00=2, …). SelectMission ignores the passed
  index for entry choice (walk settles on MM010 internally;
  idx5C=0 in trace even with TOD_MISSION_INDEX=24), so the bridge
  folder derivation uses the env index only for the 0x273 folder
  enqueue: `BLOCK LOAD: (3) MM092_EscapeJungle` ✓.

## 284. FindParentFolder fix + ListType op4 + ram-taunts model (M6, 2026-12-11)

- Crash chain on MM092's 0x144 broadcast: database_ram_taunts
  State_6505B0 reinterpreted the Cache[0x474] ScriptListHeader as
  std::vector<char>* (garbage elements → crash in
  GetIsTaggedForUnload → FindParentFolder). Rewritten to the
  header model (holder[1] data, +8 dword length).
- ListType::PerformOperation case 4 implemented (native
  @0x871485: params are VALUES {index, list}; delete element,
  memmove tail, length -= elemSize). Callers in ram_taunts and
  master_control_object_fade_ctrl passed pointer-to-values —
  fixed to values. (enemy_speaks Helper_644DE0 still uses
  pointer convention for ops 5/10/4 — currently dead/no-op,
  flagged for the same treatment.)
- Node::FindParentFolder port bugs fixed: script walk used
  this->m_ScriptEntity every iteration and never broke the inner
  loop after ascending (null deref). Rewritten from the port's
  own correct pattern (Node.cpp:2045); Native @88D430 is a
  SecuROM thunk (REA ev_1549b02dff…). Added a registered-node
  snapshot guard (port-side; native unchecked).
- Probe 60 (TOD_MISSION_INDEX=24): full chain clean —
  BLOCK LOAD (1) MAINMAP_Map02 + (3) MM092_EscapeJungle, walk
  broadcasts, 7478E0 epilogue, tailClear, no corruption.
  Post-load: chain goes quiet (78A540/78A7C0 did not run this
  time — segB gate path); player spawn / scene switch is the
  next frontier.

## 285. Dispatch-frame clobber guard (M6, 2026-12-15)

- AB21 trace: exitWalk broadcast 0x2BE reaches MissionCtrl →
  State_78D010 stores pending (789900,0,788520) → RunRest/Tick
  wake pops the parked Proc_78D3F0 frame on the Enqueue mismatch
  (frames end [789900, 788520], confirmed by dladdr-offset
  identification in probe 64) → -26/-27 sends no-frame-match.
  Native Enqueue/RunRest mismatch semantics are SecuROM-VM opaque
  (island @0x895E13 confirms the -1 return + Sleeping clear, but
  retail walk order/suspend state evidently avoids the clobber).
- Documented deviations: (a) RunRestAndReset breaks instead of
  force-waking when the saved method awaits a non-top frame;
  (b) State_78D010 only stores when the awaited Proc_789900 frame
  is on top (new ScriptThread::TopFuncPtr accessor).
- Probe 66: -26 dispatch stores successor → Proc_78A540 runs
  (state0→sleep) → -27 → 78A540 state5 → Proc_78A7C0 completes
  sends (-7 TimeCtrl, -5 DeathPosePlaceholders, -10
  TrafficAdminCtrl; Cache260 holder = GameCamera) → 7478E0
  epilogue → tailClear. Zero corruption. Remaining nil-target
  sends: Cache258 child (s4→s11body skip), Cache260->[0x14/0x0C],
  s5/s8 Cache254 sends — fills unlocated; player spawn /
  scene switch after folder load is the next frontier.

## 286. character_root + camera_root init slices ported (M6, 2026-12-15)

- AB22: ported upstream hunks (66af8b023/1f3c941aa/25993d0f8) for
  character_root Handler_5C3060 + State_5C3670 (method 0x13A) +
  Create (62 members, field_60) into our stub. Native fill
  @0x5C38AA verified by objdump (mark 0x76, Cache[0x258] =
  player params[0x58] when node==Common[0x84]). Probe 69:
  PlayerCharacter/AICharacter1-9 all run State_5C3670,
  p58=AICtrl ptr stored, Cache[0x258] filled. (AICtrl [0x24] =
  vehicle_node — null on foot is retail-correct; s4 skip stands.)
- camera_root ported wholesale-adapted from upstream (275 lines:
  Handler_4B89A0, State_4B8A10 0x13A findStore chain
  MoveCtrl→0x0C/AICtrl→0x14/GfxCtrl→0x10/CameraSoundEmitter→0x18
  + SetCurrentCamera/SetFov/SetNearClip, State_4B8B30 0x161,
  State_4B8CF0 0x2A1 + Handler_4B8B60 FOV animator, 14 members).
  ScriptThread gained SetFrameWait/IsSceneTimeSynced accessors.
- Probe 70: 78A7C0 full send sequence fires — -9 MoveCtrl,
  -7 TimeCtrl, -10/-9/-14/-15 AICtrl, -5, -10 TrafficAdminCtrl.
  No corruption. Next: AICtrl/MoveCtrl handlers for those ids
  (character_player_ai is still a stub here; upstream full port
  is 6178 lines — harvest the teleport-relevant methods next),
  then player spawn/scene switch verification (graphical).

## 287. Player AICtrl/MoveCtrl slices ported (AB23) (M6, 2026-12-15)

- character_player_ai (stub→714 lines): Handler_5ACE10
  (field_60), successors 5B03A0/5B1C30/5B4D10/5B5230,
  Handler_5B5950 + State_5B5B10 (0x18E) + State_5AE1C0 (0x250),
  Handler_5B6E10 + State_5B2F10 (0x19A) + State_5B34F0 (0x21E),
  Create (66 members, 4 methods, 29 locals).
- character_animation_ctrl (stub→290 lines): Handler_50D430
  (field_60), State_50D890 (0x13B), State_50D620 (0x13C),
  Create (49 members, 2 methods, 22 locals).
- Clarification from probe 72: 78A7C0's Cache260(GameCamera)
  chain targets the CAMERA's AICtrl/MoveCtrl
  (camera_basic_ai / camera_move_ctrl — both still stubs,
  dispatch index-oob), NOT the player's. AB24 ports those
  slices (idx7/8/12/13 and idx7/8 respectively).

## 288. Camera AICtrl/MoveCtrl slices ported (AB24) (M6, 2026-12-15)

- camera_basic_ai (stub→1716 lines): Handler_4ADB50 (field_60),
  Handler_4B22E0 + Local_4B21C0, Handler_4B1B40, states for idx0-13
  (0x13A/13B/13C/13D/181/1B6/1B7/1C6/1C7/1CF/2A0/2A2/35B/35C),
  Create (26 members). Handler_4AF220 (idx14 dup 0x35C) stubbed
  park-shaped (upstream deviation retained).
- camera_move_ctrl (stub→799 lines): Handler_4B4000 (field_60),
  Handler_4B7A40 + Handler_4B83F0 dispatcher, states idx0-8,
  Create (42 members).
- Probe 73: MoveCtrl -9/-10 now HANDLED (frames
  [4B4000, 4B83F0?, 4B7A40] match). AICtrl sends still
  no-thread→48A1B0 result=0: Helper_4ADDC0 (successor installer
  in State_4B2470, upstream's own documented no-op stub;
  native @0x4ADDC0 is a SecuROM thunk whose visible loop @0x4ADDD0
  tail-calls the tree-walk FUN_0088E1E0, REA ev_39222d6aab…)
  never stores the 4B22E0 successor. Camera-mode sends lost;
  judged non-blocking for mission entry (MoveCtrl handled).
  Player spawn/scene-switch after tailClear remains the
  frontier (graphical check pending user presence).

## 289. Option B widescreen menu investigation (2026-12-23)

- Observed user report: after adapter modes 1366x768 and 1920x1080 were
  appended in commit 666f452, neither appeared in settings. That change alone
  is insufficient; no selectable widescreen support is claimed.
- REA CLI recovery: fresh Ghidra import exceeded its 330000 ms startup
  deadline. The existing `../rea_proj/TOD.gpr` worked through REA's private,
  read-only project-copy workflow and matched reference executable SHA-256
  `d0335df01150f56d4cc01d390ebc618da2d5a6bb138129f58431fb6f4c3ffab1`.
  Prior project analysis completeness/settings remain unknown.
- Observed static structure: enumerator 0x4508F0 walks candidate pointers at
  object+0x18, count at +0x1C. It marks matching dimensions available and
  updates refresh/format; it does not append candidates. Evidence:
  `ev_f49bf3e3172b245d676a1afa94547581b51852b948a8b0e373fb86d7837f2c08`.
- Constructor analysis at 0x45E620 covers only 195 bytes before a continuation
  at 0x12F0736; this result does not recover the candidate initialization or
  establish a safe append/allocation mechanism. Evidence:
  `ev_47d0d49dcb743c77677fa0c5a86b858a0b958d734a529933bacc50d554bfddaf`.
  No continuation decoding or engine memory patch was attempted.
- Bounded xrefs query for builtin 0x485460 returned only 0x487904 in this
  project: `ev_a0d22c37b1260cf4ab3ac9b4ee024bcf62f4f4d513d323fd8b0e904ed8b82122`.
  This does not establish absence of indirect script callers. Menu population,
  engine-list extension and widescreen rendering remain unresolved.
- Complete REA bundles remain local under `/tmp/tod-resolution-*.json`,
  outside the research repository. No executable or game data was changed.

## 290. Option B startup resolution override

GDB at the enumerator in §289 showed five entries with 1600x1200 last.
Changing that entry and the startup dimensions at +0x328/+0x32c yielded
a 1920x1080 device request. The launcher now does this only on explicit
request, before calling the original enumerator. No list allocation changes.
Four-second offscreen OpenGL runs confirmed device and PPM sizes of
1920x1080, 1366x768 and 800x600 (default). The harness stopped each run.
Menu labels and gameplay framing remain open. Static enumerator evidence
`ev_f49bf3e3172b245d676a1afa94547581b51852b948a8b0e373fb86d7837f2c08`.

## 291. Keep the launch resolution during gameplay

Reproduced an 800x600 gameplay rectangle over stale loading artwork at
1366x768. REA static analysis of the setter at 0x45BF90 shows that it
compares dimensions at +0x328/+0x32c and updates HUD metrics even for
unchanged sizes (ev_2ee1abb79590f5967ce7c0268051aed0d211312ac20c843171cbf227a9577e05).
Option B passes the explicit launch dimensions to that setter throughout
the session. Xvfb OpenGL runs logged an 800x600 request at both sizes.
MM010 screenshots showed gameplay filling each window with the objective
and radar visible. Distant terrain still has streaks. FOV parity is unknown.

## 292. Option B selectable widescreen modes and device reset

- Observed (real game runs and REA-free static disassembly of
  `unpacked_no_dvd/TOD_full.exe`): the shared `HUD.fragment` in
  `overdose.main` has a `Trigger_Root_Menu` node named `screensize`. Its
  option label is property `0x805` (text slot 205, `SCREEN RESOLUTION`), its
  option capacity is `0x5B7` = 5, and its five option pairs are
  `0x807=281/0x808=20`, `0x809=282/0x80A=20`, `0x80B=283/0x80C=20`,
  `0x80D=143/0x80E=20`, `0x80F=144/0x810=20`. Slots 281/282/283/143/144
  decode to `640 X 480`, `800 X 600`, `1024 X 768`, `1280 X 1024` and
  `1600 X 1200`.
- Observed at runtime: the settings UI reads the text-slot list through node
  property `0x14` and the selected option index through property `0x11`
  (calls to `Node::GetPropertyValue` at `0x869E80` from `0x6C4EAC` and
  `0x6C4EC3`), then calls `TextBox::SetTextSlotIndex` (`0x60FA50`). Pressing
  Right on the row triggers `screensize` script `0x214` and updates the slot.
- Observed static: the settings resolution index (0..4) is mapped to
  `(640,480)`, `(800,600)`, `(1024,768)`, `(1280,1024)`, `(1600,1200)` by
  the cdecl function at `0x946920` (two arguments; reads the index pointer
  from `[esp+8]`). Each branch constructs a two-int array and tail-calls
  `BuiltinType::SetScreenResolution` at `0x4853F0`, which calls
  `GfxInternal_Dx9::SetScreenResolution` (`0x45BF90`) and then the frame
  buffer cleanup at `0x875390`.
- Implemented `compat/src/resolution_compat.cpp`:
  - Hooks `GfxInternal_Dx9::EnumDisplayModes` (`0x4508F0`) before the
    original and rewrites the five `DisplayModeInfo` entries (array at
    `GfxInternal_Dx9+0x18`, count at `+0x1C`; each entry is width `+0`,
    height `+4`, available bool `+8`, refresh `+0xC`, format `+0x10`) to
    `640x480`, `800x600`, `1024x768`, `1366x768`, `1920x1080`, then forces
    available/60 Hz/format 22 after the original enumeration.
  - Hooks the index mapping at `0x946920` and calls `0x4853F0` with the chosen
    dimensions, so the settings menu's 1366x768 and 1920x1080 slots apply the
    right back-buffer size.
  - Hooks `TextBox::SetTextSlotIndex` when `TOD_COMPAT_GAME_TRACE` has not
    already hooked it, and displays `WIDTH X HEIGHT` for the five resolution
    text slots. The localized text boxes have `m_Text == nullptr`, so the hook
    calls `TextBox::SetTextresMode(0)` (`0x8FFD70`) before `TextBox::SetText`
    (`0x8FD8F0`); without this, `SetText` returns immediately.
- Implemented the device reset fix in `compat/src/d3d9_shims.cpp`:
  `Dev_Reset` now resizes the back buffer and depth-stencil contents, resets
  render targets/viewport/scissor, and calls `DisplayEnsure(width, height)`.
  `DisplayEnsure` resizes the SDL window and recreates the software texture or
  OpenGL/Vulkan presenter/swapchain.
- Extension: `compat/include/resolution.h` defines the supported mode table;
  `--resolution=WIDTHxHEIGHT` accepts 640x480, 800x600, 1024x768, 1280x1024,
  1600x1200, 1280x720, 1366x768, 1440x900, 1600x900, 1920x1080, 1920x1200 and
  2560x1440. A requested mode not in the five UI defaults is placed in the
  fifth UI slot for that run.
- Verified (local 32-bit build, real game with `DISPLAY=:0`):
  - OpenGL, settings Right twice -> label `1366 X 768`; Return logged
    `d3d9: Reset(800x600 fmt=22) -> 1366x768 fmt=22`; output frames were
    `1366x768`; after confirming, the settings screen remained at
    `1366x768` showing `1366 X 768`.
  - OpenGL and Vulkan, settings Right three times -> label `1920 X 1080`;
    Return logged `d3d9: Reset(800x600 fmt=22) -> 1920x1080 fmt=22` and (Vulkan)
    `render: vulkan swapchain 1920x1080 format=44 images=3`; output frames were
    `1920x1080`.
  - Startup `--renderer=opengl --resolution=1366x768` showed `1366 X 768` in
    SETTINGS (fixing the prior `800 X 600` mismatch); `--renderer=opengl
    --resolution=1600x900` created a 1600x900 device and frames;
    `--renderer=vulkan --resolution=1920x1080` created a 1920x1080 swapchain
    and frames; software default remained `800x600`.
  - `ctest --test-dir ../build-option-b --output-on-failure`: 4/4 passed
    (including new `resolution_tests`).
- Remaining: HUD proportions, camera aspect ratio and mission framing in each
  widescreen mode still need interactive visual review; the software rasterizer
  is very slow at 1366x768 and above.

## 293. Option B MULTIPLYADD texture combiner and save path

- Observed (real game, OpenGL and Vulkan at 800x600): the rewind pickup in
  the first mission rendered as a solid black ellipse surrounded by a white
  glow. The model preview (`tools/main_model.py`) of
  `PickUp_LocoMove_Rewind.model` shows a gold/red medallion, and the texture
  dump of `3D_Icons.BMP` (32x16 DXT1) decoded correctly (mean
  `139.0,121.4,96.1`).
- Root cause (derived from engine source and observed draw state):
  `GfxInternal_Dx9::ToggleEnvironmentMap(true)` sets the second texture stage
  to `D3DTOP_MULTIPLYADD` (25) with
  `D3DTSS_COLORARG0=D3DTA_CURRENT(1)`, `D3DTSS_COLORARG1=D3DTA_TEXTURE(2)`,
  `D3DTSS_COLORARG2=D3DTA_TFACTOR(3)`, and binds an environment map
  (`weapon_texture_evironment_sharp*.bmp`, dark textures with a bright
  center) to that stage. The software combiner and both GLSL shaders had no
  case for op 25 and fell back to `arg1 * arg2`, replacing the stage-0 base
  color with the dark environment texture; `COLORARG0`/`ALPHAARG0` were not
  read at all. This produces a black object with the environment map's small
  bright spot.
- Fix:
  - `compat/include/texture_combiner.h`: shared CPU combiner now takes
    `arg0`, implements `MULTIPLYADD` (`arg0 + arg1 * arg2`), `LERP`,
    `ADDSMOOTH`, 18-21, and `DOTPRODUCT3`; alpha combiner also implements
    `MULTIPLYADD`/`LERP`/`ADDSMOOTH`/15/17.
  - `compat/src/d3d9_shims.cpp`: read `D3DTSS_COLORARG0` (26) and
    `D3DTSS_ALPHAARG0` (27), default them to `D3DTA_CURRENT`, and terminate
    the texture-stage cascade when `COLORARG1` is `D3DTA_TEXTURE` and no
    texture is bound (documented D3D9 rule). Applied in both the software
    `BuildStageInfo` and the GPU `TryGpuDraw`.
  - `compat/include/render_backend.h`, `compat/src/render_backend.cpp`,
    `compat/shaders/draw.{vert,frag}`, `compat/src/vulkan_shaders.h`: pass
    `colorArg0`/`alphaArg0` for both stages and implement the same combiner
    ops in the OpenGL GLSL 120 shader and the Vulkan GLSL 450 shaders
    (regenerated SPIR-V via `compat/tools/embed_vulkan_shaders.py`;
    `VkDrawUniforms` is now 208 bytes).
- Verified: OpenGL and Vulkan first-mission captures now show the rewind pickup
  as the red/gold medallion with its white glow (for example
  `/tmp/opencode/pickup_gl1_32.png` and `/tmp/opencode/final_vk_room_11.png`);
  no GPU draw/upload/fallback errors. `ctest` passes 6/6, including the new
  `texture_combiner_tests`.
- Save/autosave path:
  - Observed with `strace -f -e trace=file`: at startup the game attempted
    `mkdir("/Documents and Settings/")` and got `EACCES`, then failed to
    create `/Documents and Settings/User/My Documents/Total Overdose/`.
  - Root cause: `KapowEngineClass` sets the save folder to
    `GetUserDocumentsDir()` (`SHGetFolderPathA(CSIDL_PERSONAL)`) +
    `/Total Overdose/`; `compat/src/win32_shims.cpp` returned the literal
    Windows path `C:\Documents and Settings\User\My Documents`, which maps to
    a non-existent root-level directory.
  - Fix: `compat/include/win32_paths.h` maps CSIDLs to host-backed Windows-style
    paths (`CSIDL_PERSONAL` -> `$HOME/Documents`, `CSIDL_APPDATA` ->
    `$HOME/.config`, `CSIDL_LOCAL_APPDATA`/`CSIDL_COMMON_APPDATA` ->
    `$HOME/.local/share`, `CSIDL_MYPICTURES` -> `$HOME/Pictures`), and
    `win32_shims.cpp` uses these helpers for `SHGetFolderPathA` and host/Windows
    path conversion.
  - Verified: after the fix, `strace` shows
    `statx("/home/nived/Documents/Total Overdose/") = 0` and zero `EACCES`
    errors; the new `win32_path_tests` checks the mapping and creating
    `$HOME/Documents/Total Overdose/savegames` on the host.
  - Limitation: a complete in-game autosave was not triggered in the automated
    runs because the tutorial pickup/climb sequence requires interactive input;
    the save file writing still needs interactive confirmation in the game.
- Remaining: the distant terrain texture striping (tracked in `work_left.md`)
  is separate and unchanged by this fix.

## 294. Option B direct mission selection and TOD-GOG.exe

- Switched the reference runtime to the DRM-free GOG executable
  `/home/Development/TOD/Tod_recomp/TOD-GOG.exe` (PE32, 6,860,800 bytes, image
  size `0x006B8000`, 5 sections, entry `0x005536C0`, no `.securom` section).
  Its uncompressed `.text` contains the mission loading and save code directly
  (in `unpacked_no_dvd/TOD_full.exe` those functions live in the `.securom`
  section). The neutral hook addresses used by the compatibility layer
  (`0x4508F0`, `0x45BF90`, `0x485CD0`, `0x4853F0`, `0x869E80`, `0x869EA0`,
  `0x86A340`, `0x86A6C0`, `0x8FD8F0`) have identical bytes in both images.
- Root cause of "loading another mission" difficulty: the main menu's New Game
  path starts `MissionCtrl`'s script `0x2ED`, which resets the mission
  variables and then uses `MissionCtrl.Start_Mission`. The `MissionCtrl` script
  object (at `node->m_ScriptEntity (+0x04) -> Script (+0x28)`, property list at
  `script+0`, count at `script+4`, 16-byte property entries with
  `GlobalProperty*` at `+0` and `m_Offset` at `+4`) exposes these variables
  (observed at the `0x2ED` trigger):
  - `Mission_List` (prop `0x7D1`, offset 7)
  - `Current_Mission` (prop `0x803`, offset 14)
  - `Last_Mission` (prop `0x86E`, offset 15)
  - `Start_Mission` (prop `0x7FE`, offset 23)
  - `ConfigMission` (prop `0xB2E`, offset 27)
  - `Start_from_game` (prop `0xB2F`, offset 28)
  - `CheatComplete` (prop `0xB30`, offset 29)
  - `On_Tutorial` (prop `0x873`, offset 30)
  - `Game_Completed` (prop `0x872`, offset 34)
  - `Current_loaded_MainMap` (prop `0xB3C`, offset 44)
  - `Current_loaded_SubMap` (prop `0x6C4`, offset 45)
  Script variables are stored in `Node::m_Parameters` (`node+0x18`) at
  `m_Offset` (4-byte words).
- Implemented `--mission=NAME|INDEX`:
  - `compat/include/mission.h` contains the `Missions.fragment` name/index table
    and case-insensitive lookup/parse helpers.
  - `compat/src/mission_compat.cpp` hooks `Node::TriggerGlobalScript`
    (`0x86A340`) when game trace is disabled (game trace calls
    `CompatMissionApply` from its existing hook), and at the `MissionCtrl`
    `0x2ED` trigger writes the requested index into the `Start_Mission`
    variable found by name in the script property list (fallback offset 23).
- Verified by launching `TOD-GOG.exe` with
  `--renderer=opengl --mission=MM020_ContactMarco`:
  `mission: selecting MM020_ContactMarco (Start_Mission=3, offset=23)` and the
  game logged `BLOCK LOAD: (map) MAINMAP_Map02_LosToros_Downtown`,
  `BLOCK LOAD: (submap) SUBMAP02_Map02_LosToros_Downtown`,
  `BLOCK LOAD: (mission) MM020_ContactMarco`. The mission started with the
  objective "Make contact with Marco AKA the Rat at El Macho Bar" and all
  textures rendered correctly (`/tmp/opencode/gog_mission3_9.png`).
- Verified by launching `TOD-GOG.exe` with
  `--renderer=vulkan --mission=MM030_SmashTheStash`:
  `mission: selecting MM030_SmashTheStash (Start_Mission=5, offset=23)`, and
  the mission started with "Follow the dirt road to the Virgillos Farm" and
  all textures rendered correctly (`/tmp/opencode/gog_vk_mission5_last.png`).
  This confirms the `MULTIPLYADD` fix resolves the black-texture issue in
  other missions as well.
- Observed mission index map (from `Missions.fragment` property `0xB43` and
  runtime block loads): `0 MM010_ErnestoCruz`, `1 MM013_TommyCruz`,
  `2 InterMission_AFTER_Tommy`, `3 MM020_ContactMarco`,
  `4 InterMission_AFTER_Marco`, `5 MM030_SmashTheStash`,
  `6 MM032_GetTheCar`, `7 InterMission_AFTER_GetTheCar`,
  `8 MM040_GetTheTrucks`, `9 InterMission_AFTER_GetTheTrucks`,
  `10 MM050_EscortTheTrucks`, `11 MM055_Ambush`, `12 MM058_Escape`,
  `13 InterMission_AFTER_Escape`, `14 MM061_ElMachoBarMeeting`,
  `16 MM066_BrakeIntoSafe`, `17 InterMission_AFTER_BreakIntoSafe`,
  `18 MM070_ElvezCardealer`, `19 InterMission_AFTER_Elvez`,
  `20 MM075_Hacienda`, `21 MM080_HighwayBridge`,
  `22 InterMission_AFTER_Bridge`, `23 MM090_GetMilitaryInfo`,
  `24 MM092_EscapeJungle`, `25 InterMission_AFTER_Jungle`,
  `26 MM100_GetToTheDEAHQ`, `27 MM110_DEAHQVault`,
  `28 MM120_RunawayTrain`, arcade challenges `30..69` (see
  `compat/include/mission.h`), `70 Tutorial_01`.
- Save path verification after the CSIDL fix (section 293): `strace` shows
  `statx("/home/nived/Documents/Total Overdose/") = 0` with zero `EACCES`
  errors (previously `mkdir("/Documents and Settings/") = -1 EACCES`).
  Interactive autosave confirmation is still outstanding.

## 295. Option B DirectSound output and relative mouse capture

- **Observed (audio):** `compat/src/dsound_shims.cpp` previously copied
  `Lock()` data into one shared in-memory array and never submitted it to an
  audio device, so the game was silent even though `DieselPowerImplementation.dll`
  ("Diesel Power Level One, v.1.2.16.") and the engine created and played
  DirectSound buffers. A host SDL2 audio probe opened the default `pipewire`
  device at 44100 Hz stereo S16.
- **Implemented (audio):** new `compat/include/audio_mixer.h` and
  `compat/src/audio_mixer.cpp` implement a software mixer and lazy SDL2 audio
  device (44100 Hz stereo S16, 1024 samples). `dsound_shims.cpp` now gives
  every non-primary buffer its own PCM storage and implements
  `DSBLOCK_ENTIREBUFFER`/`DSBLOCK_FROMWRITECURSOR` `Lock`/`Unlock`, looping and
  one-shot `Play`, `Stop`, `SetCurrentPosition`, advancing `GetCurrentPosition`
  play/write cursors, `GetStatus`, `SetVolume` (hundredths of dB),
  `SetPan`, `SetFrequency`, `GetFormat`/`SetFormat`, and returns the real
  buffer pointer/size to the game. The callback mixes all playing buffers and
  clears `PLAYING` on non-looping buffers at end of stream. If SDL audio cannot
  be opened, the error is logged once and the game keeps running silently.
  Added `compat/tests/audio_mixer_tests.cpp` (volume/pan math, stereo/mono/8-bit
  conversion, looping, non-looping end, frequency resampling, summing/clipping,
  mute, unregister, recursive lock).
- **Observed (mouse):** DirectInput mouse `SetCooperativeLevel` is called with
  `0x5` (`DISCL_EXCLUSIVE | DISCL_FOREGROUND`), and `Platform::SetCursorReleased(false)`
  calls `ShowCursor(0)` and `ClipCursor(&windowRect)`. The previous shims
  ignored `ClipCursor` and never enabled relative mouse mode, so
  `SDL_MOUSEMOTION` `xrel`/`yrel` stopped when the cursor left the window or hit
  the screen edge, limiting camera rotation.
- **Implemented (mouse):** `compat/src/sdl_input.cpp` now exposes
  `CompatSetMouseCapture`/`CompatGetMouseCapture`. `win32_shims.cpp` maps
  `ClipCursor(rect != NULL)` to mouse capture and `ClipCursor(NULL)` to release;
  while captured and focused, the window uses `SDL_SetRelativeMouseMode(SDL_TRUE)`
  (hiding the cursor and producing unbounded DirectInput deltas). Focus loss
  releases the mouse and focus gain recaptures it. Added
  `compat/tests/input_tests.cpp` covering capture enable/release, focus
  loss/gain, large unclamped motion accumulation, buttons, wheel and keyboard
  mapping.
- **Runtime verification (observed):**
  - Clean configure/build/test in `/tmp/opencode/build-final`:
    `ctest --test-dir /tmp/opencode/build-final --output-on-failure` ->
    `100% tests passed, 0 tests failed out of 10` (including
    `audio_mixer_tests` and `input_tests`).
  - Audio capture on `TOD-GOG.exe`:
    `SDL_AUDIODRIVER=disk SDL_DISKAUDIOFILE=/tmp/opencode/capture_verify.raw
    TOD_COMPAT_BINK_FAST=1 tod_compat --run --renderer=opengl
    --mission=MM020_ContactMarco TOD-GOG.exe` produced a 1,372,160-byte
    (7.78 s) capture with peak 29509, RMS 2881.9 and 438,530 non-zero samples;
    an earlier 11.73 s mission capture had continuous non-zero audio after the
    intro transition (50 ms RMS windows varied between ~200 and ~5000).
  - Default audio driver run on `TOD-GOG.exe` logged
    `audio: SDL2 device opened (pipewire, 44100 Hz, 2 ch, 1024 samples)` and
    `input: relative mouse capture enabled`, then kept rendering
    (`d3d9: Present`).
  - With unavailable audio (`SDL_AUDIODRIVER=alsa`) the game logged
    `audio: SDL_OpenAudioDevice failed: ALSA: Couldn't open audio device: ...
    ` once and kept running/rendering.
- **Limitations / unknowns:** the Xwayland `:0` display in this session does not
  accept synthetic pointer motion from `xdotool` (even in a plain SDL probe),
  so actual unbounded physical mouse rotation was verified at the SDL state
  level (`SDL_SetRelativeMouseMode(SDL_TRUE)` accepted on X11, unit-tested via
  SDL's dummy video driver) rather than with a live physical pointer.
  DirectSound 3D effects (reverb/3D panning/occlusion) and buffer
  notifications are not implemented.

## 296. Option B streamed music/cutscene speed (DirectSound cursor interpolation)

- **Symptom:** after real DirectSound output was added, falling back from
  DirectSound to silence was gone, but intro cutscene audio and in-game
  music/songs played very fast (as if tied to frame rate) while short sound
  effects were fine.
- **Observed root cause:** the DieselPower plugin
  (`DieselPowerImplementation.dll`) wraps each DirectSound buffer and schedules
  two notification events at byte offsets `SoundBufferBlockSize` and
  `2*SoundBufferBlockSize - 8` (for a 144000-byte stream buffer: `72000` and
  `143992`). When the plugin's update method sees the buffer's write cursor
  cross those offsets it signals the game's auto-reset `EventNotify`/`m_EvHandle_2`
  events; `TOD-GOG.exe`'s stream thread (`0x444830`) then calls
  `StreamedSoundBuffer::FillSoundData` (`0x443FC0`) to refill the corresponding
  half. Our `GetCurrentPosition` previously returned a position that only moved
  in 4096-byte jumps, once per SDL audio callback. The plugin update thread can
  poll faster than that and compares consecutive write-cursor values; its
  wrap branch treats `write <= last` (including equality) as a buffer wrap and
  fires upcoming events early. As a result both halves were refilled at the
  plugin update rate (~45 ms per half instead of ~408 ms), replacing audio
  before it was played and speeding streams up by roughly 8-9x. Short one-shot
  sound effects were unaffected.
- **Fix:** `compat/include/audio_mixer.h` and `compat/src/audio_mixer.cpp` now
  track the monotonic timestamp of the last mixer update and expose
  `CompatAudioPlayPositionAt()`, which interpolates the play cursor smoothly
  between audio callbacks and prevents small backwards steps from callback
  jitter while still accepting genuine wraps. `compat/src/dsound_shims.cpp`
  uses it in `DSB_GetCurrentPosition` for both play and write cursors and
  rebases on `Play`/`Stop`/`SetCurrentPosition`.
- **Verification (observed):** decoded `sci_vignette_sound.ogg` (sounds.naz
  entry 2) with FFmpeg and cross-correlated 0.2 s windows of an
  `SDL_AUDIODRIVER=disk` capture:
  - Before the fix the capture's best-matching source time jumped ahead
    (source `0.012 -> 0.312` over the first ~0.3 s, then `1.229`, `3.370`,
    `5.202`, ... and reached `21.449` by capture `t=3.0`, i.e. the 21.6 s
    track finished in about 2.5 s).
  - After the fix windows at capture `t=0.9, 1.4, ..., 7.4` matched
    `sci_vignette_sound.ogg` with normalized correlation `1.000` at a
    constant source offset (`src_t = t - 0.534`), i.e. exact 1x playback over
    the whole 7.8 s capture (peak 25933).
  - A 12 s `--mission=MM020_ContactMarco` disk capture had peak `31973`,
    RMS `2194.0`, and `990395` non-zero samples; the default run logged
    `audio: SDL2 device opened (pipewire, 44100 Hz, 2 ch, 1024 samples)`.
  - Clean build and `ctest --test-dir /tmp/opencode/build-audio --output-on-failure`
    -> `100% tests passed, 0 tests failed out of 10`; `audio_mixer_tests`
    covers cursor interpolation, jitter hold, looping wrap, non-looping clamp,
    frequency scaling and stopped buffers.

## 297. Option B `--fullscreen` launch option

- Added `--fullscreen` (`compat/src/main.cpp`, `compat/include/resolution.h`),
  stored in `requestedFullscreen`. When set, `DisplayInitSoftware` and
  `DisplayInitHardware` in `compat/src/d3d9_shims.cpp` create the SDL window
  with `SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_SHOWN` instead of
  `SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN`; the in-game resolution reset path
  skips `SDL_SetWindowSize` while fullscreen. The D3D9 backbuffer resolution is
  unchanged and is scaled to the fullscreen window by the software, OpenGL and
  Vulkan presenters.
- The Tkinter debug launcher (`compat/tools/debug_launcher.py`) exposes a
  `--fullscreen` checkbox, persists it in `~/.config/tod_debug_launcher.json`,
  and includes it in the command preview; its `--selftest` covers command
  ordering and config round-tripping.
- Verified with the game running on `DISPLAY=:0`: with `--fullscreen` the SDL
  window covers the full 2560x1440 display (`xdotool getwindowgeometry`),
  while the default launch remains the resizable 800x600 window; the OpenGL
  backend started and presented frames in both modes.

## 298. Option B performance profiling and OpenGL/Vulkan fixes

- **Observed with temporary per-operation counters (`TOD_COMPAT_PROFILE=1`,
  reverted after diagnosis):**
  - In `MM020_ContactMarco` at 1280x720, the game issues ~30,000 D3D9 draw
    calls/s (~750 per frame, ~90k vertices/frame). The software rasterizer was
    not used (`swDraws=0`), textures were cached (`texUploads=0`), and there
    were no GPU readbacks.
  - OpenGL: ~740-777 ms/s spent in the GPU draw path (of which ~602-641 ms/s
    in `CompatGpuDraw` and ~81-95 ms/s in vertex decode) while present cost
    only ~44-75 ms/s. The main thread was CPU-bound at ~37 FPS (1.31 cores
    total). `DrawGpu` was setting ~25 uniforms, both texture stages, a new
    VBO upload, eight attribute disables/enables and FBO binds on every draw.
  - Vulkan: draws were cheap on the CPU (~240 ms/s) but present took
    ~520-625 ms/s. `PresentGpuVulkan` called `vkQueueWaitIdle` immediately
    after `vkQueuePresentKHR`, and the swapchain uses `VK_PRESENT_MODE_FIFO_KHR`,
    so the CPU waited on presentation every frame (~33 FPS, 0.52 cores).
- **Fix (OpenGL):** `compat/src/render_backend.cpp` now caches the OpenGL
  fixed-function state applied by `DrawStateToGl` (depth/blend/cull/scissor/
  masks), shader uniforms (`GlDrawUniformCache`), sampler parameters per GPU
  texture, bound textures/framebuffers, and the attribute-array setup for the
  shared draw VBO (configured once per present instead of once per draw).
  External GL users (`PresentGl`, `CompatGpuPresent`,
  `CompatGpuTargetClear`, texture uploads) update/invalidate the cache.
- **Fix (Vulkan):** added `VulkanPresenter::batchBusy` and
  `WaitForVulkanBatch()`; `PresentGpuVulkan` marks the batch busy after
  `vkQueueSubmit` and no longer waits after `vkQueuePresentKHR`. The wait
  happens before the next frame reuses the batch command buffer, descriptor
  pool or vertex/uniform buffers (in `EnsureDrawBatch`, `FlushVulkanBatch` and
  `PresentGpuVulkan`), so presentation no longer blocks the CPU.
- **Verification (observed on `DISPLAY=:0`, `TOD-GOG.exe`, 1280x720,
  `TOD_COMPAT_BINK_FAST=1`, mission driven via `/tmp/opencode/keysend`):**
  - Build and tests: `ctest --test-dir /home/Development/TOD/Tod_recomp/build-option-b
    --output-on-failure` -> `100% tests passed, 0 tests failed out of 10`.
  - `MM020_ContactMarco` OpenGL idle, 20 s measurement: **71.8 FPS mean**
    (median 76.4, min 57.5, max 84.2) vs **37.2 FPS mean** before the cache;
    RSS delta +292 KB, threads/fds stable.
  - `MM010_ErnestoCruz` OpenGL moving, 20 s measurement: **100.5 FPS mean**
    (median 97.7, min 83.4, max 122.3) vs **43.3 FPS mean** before; RSS delta
    +8 KB.
  - `MM020_ContactMarco` Vulkan idle, 45 s measurement: **53.2 FPS mean**
    (median 54.2, min 42.0, max 61.4) vs **36.3 FPS mean** before; CPU 66%.
    RSS rose ~8.2 MB during lazy Vulkan setup and plateaued at ~293.5 MB.
  - Screenshots from the OpenGL (`/tmp/opencode/glfix_shots/frame-0004.ppm`,
    `/tmp/opencode/glfix2_shots/frame-0004.ppm`) and Vulkan
    (`/tmp/opencode/vkfix_shots/frame-0004.ppm`) runs were visually inspected
    and show the correct mission scenes and HUD.
- **Remaining limits:** OpenGL is still dominated by ~750 draw calls/frame
  (each still does a `glBufferData` vertex upload and one GL draw), so further
  gains require batching/sorting draws or reducing per-draw uploads. Vulkan's
  FIFO present-mode limit was resolved in section 299; its remaining limit is
  single-batch CPU/GPU serialization (~63-73 FPS at 1280x720).

## 299. Option B Vulkan present mode (mailbox)

- **Observed:** the Vulkan swapchain was hard-coded to prefer
  `VK_PRESENT_MODE_FIFO_KHR` (`render_backend.cpp` `CreateVulkanSwapchain`),
  so after the batch-wait fix in section 298 Vulkan was still limited to
  ~53 FPS at 1280x720 with ~0.66 cores used. The surface advertises
  `VK_PRESENT_MODE_MAILBOX_KHR` (mode 1).
- **Fix:** prefer `VK_PRESENT_MODE_MAILBOX_KHR`, then
  `VK_PRESENT_MODE_IMMEDIATE_KHR`, then `VK_PRESENT_MODE_FIFO_KHR`; log the
  selected mode as `render: vulkan swapchain WxH format=44 images=4
  presentMode=1`. This keeps the Vulkan path uncapped (matching OpenGL's
  `SDL_GL_SetSwapInterval(0)`) while avoiding tearing when mailbox is
  available.
- **Verification (observed on `DISPLAY=:0`, `TOD-GOG.exe`, 1280x720,
  `TOD_COMPAT_BINK_FAST=1`):**
  - `MM020_ContactMarco` idle, 15 s measurement: **71.9 FPS mean**
    (median 65.9, min 59.9, max 94.7), RSS delta +120 KB, CPU 63.2%.
  - `MM020_ContactMarco` idle, 30 s measurement: **62.6 FPS mean**
    (median 64.2, min 49.3, max 88.6), RSS delta +1.66 MB, CPU 72.9%,
    `presentMode=1`, 4 swapchain images.
  - `MM010_ErnestoCruz` moving, 20 s measurement: **71.2 FPS mean**
    (median 70.1, min 59.0, max 82.7), RSS delta +204 KB, CPU 71.9%.
  - The Vulkan screenshot `/tmp/opencode/vkfix2_shots/frame-0004.ppm` was
    visually inspected and shows the correct mission scene, textures and HUD.
  - `ctest --test-dir /home/Development/TOD/Tod_recomp/build-option-b
    --output-on-failure` -> `100% tests passed, 0 tests failed out of 10`.

## 300. Option B Vulkan double-buffered batch resources

- **Why:** after section 299 Vulkan still waited for the previous frame's
  GPU batch before the next frame could start recording (`WaitForVulkanBatch`),
  serializing CPU draw recording with GPU execution. At ~63-72 FPS the CPU
  frame work and GPU frame work were still added together.
- **Fix (`compat/src/render_backend.cpp`):**
  - Added `VulkanPresenter::VulkanBatchSlot` (`kBatchSlotCount = 2`) holding
    the batch command buffer, descriptor pool, vertex/uniform host buffers,
    a per-slot `imageAvailable` semaphore, a `frameDone` semaphore and a
    `VkFence`. `EnsureDrawBatch` selects slots round-robin and waits only on
    that slot's fence (`WaitForBatchSlotIdle`), so CPU recording of frame N+1
    overlaps GPU execution of frame N.
  - The swapchain now owns one `renderFinished` semaphore per swapchain image
    (`renderFinishedSemaphores`), created/destroyed with the swapchain.
  - `PresentGpuVulkan` submits with the slot fence, waits on the previous
    slot's `frameDone` semaphore (preserving GPU ordering for the shared render
    target), signals the current slot's `frameDone` plus the swapchain image's
    `renderFinished`, and returns without any CPU wait after
    `vkQueuePresentKHR`. Mid-frame flushes/resource updates use
    `WaitForAllBatchSlotsIdle` plus `vkQueueWaitIdle` as before.
  - `VulkanPresenter` cleanup destroys all slot fences, semaphores, buffers,
    and descriptor pools; `DestroyVulkanSwapchain` waits idle before destroying
    per-image semaphores.
- **Verification (observed, `DISPLAY=:0`, `TOD-GOG.exe`, 1280x720,
  `TOD_COMPAT_BINK_FAST=1`, driven into the mission with
  `/tmp/opencode/keysend`):**
  - `MM020_ContactMarco` Vulkan idle, 30 s measurement: **102.5 FPS mean**,
    median 99.2, min 83.4, max 138.4, CPU 112.0% of one core, RSS +1.48 MB
    over the window (plateaued after lazy allocations; threads 14->15, fds
    66->66). Before double buffering (same mission, mailbox): 62.6 FPS mean;
    original FIFO build: 36.3 FPS mean.
  - `MM020_ContactMarco` Vulkan idle, 15 s final check: **107.5 FPS mean**,
    median 111.3, min 89.8, max 128.9, RSS +172 KB, zero error lines.
  - `MM010_ErnestoCruz` Vulkan moving, 15 s measurement: **87.7 FPS mean**,
    median 87.0, min 58.5, max 134.8, CPU 87.0%, RSS +1.54 MB.
  - `MM020_ContactMarco` OpenGL smoke after the shared file changes: **93.1
    FPS mean** over 5 s, no errors (OpenGL cache from section 298 unchanged).
  - Screenshots `/tmp/opencode/vkdb_shots/frame-0004.ppm` and
    `/tmp/opencode/vkdb2_shots/frame-0004.ppm` were visually inspected and show
    the correct mission scene, HUD and textures.
  - `ctest --test-dir /home/Development/TOD/Tod_recomp/build-option-b
    --output-on-failure` -> `100% tests passed, 0 tests failed out of 10`.

## 301. Option B widescreen edge culling (projection aspect)

- **Symptom:** in widescreen modes objects and characters near the left/right
  screen edges disappeared even though the wider viewport should still show
  them.
- **Observed static evidence (TOD-GOG.exe, PE32, base 0x00400000):**
  - `Camera::UpdateCameraMatrix` (`0x0087DE40`) reads the widescreen getter
    `0x00420120` and selects `0x009CC950` (`1.7777778`) when the flag is set,
    otherwise `0x009B38EC` (`1.3333334`), then passes the resulting horizontal
    FOV to `CameraMatrix::SetupMatrix` (`0x00406E60`), which builds the
    camera frustum planes. REA: `ev_cb974cd4f9803fd27a42c1f34bd956ea9277dea904d93c1aadfb730f2707ab17`
    (assembly), `ev_fc2ae3b03d1078a9bd43188c419f92797d9a4d043ff979574cd17d612fad7c98`
    (`SetupMatrix` assembly), `ev_31c71f90f5b2ca5fdbbbd5438b2059f042f09ef116357830a7fb83382039334e`
    (xrefs to `0x009B38EC`: only `0x0041AA51` and `0x0087E050`).
  - `GfxInternal_Dx9::SetProjection` (`0x0044E580`) uses a fixed 16:9
    (`0x3FE38E39`) projection when the widescreen flag is set, and otherwise
    uses `(float)m_ViewportResolution.x / (float)m_ViewportResolution.y /
    aspectratio` (default `aspectratio`/`RatioXY` = `1.0`). REA:
    `ev_80d27b8975efeaf951d03167b1d5d4edce5a6af26a5dcc926bc6d38bac318958`.
  - The renderer's scene draw paths (`0x004540E0`, `0x00454660`) load the
    active `CameraMatrix*` from renderer offset `0x96CC` and test each object's
    bounding sphere through `0x004086A0` against its five frustum planes.
    REA: `ev_f487a091d060d9e83ce3a3e98c358f2bb27ea296f6ba735bd8bde22b2b18a773`
    (load at `0x4541F7`, call at `0x45432F`),
    `ev_9d9c51457d6798104fe6eb192743ad159a124f61e17bcf1a0ca69ef7826e6bfc`
    (plane test loop over 5 planes), plus `ev_de8d042d15f308771a6b22e7bf131ff1cb762c82a683638988c226e59bada822`
    (Scene::Render calls the draw traversal) and
    `ev_278ae94c57dcec80b44b5237bc8703c752320b94fd4984d875ed2e7c02ac50a4`
    (`SetGameCameraMatrix` stores the pointer at `0x96CC`).
- **Derived root cause:** at 1920x1080 the renderer uses a 16:9 projection
  (~82.5 degrees horizontal FOV for the default 70 degree camera), but the
  culling frustum was built with the hard-coded 4:3 constant (~66.6 degrees).
  Objects in the outer side bands were clipped by the culling test before a
  D3D9 draw was submitted, even though they were inside the presented viewport.
- **Fix:** `CompatResolutionSetAspect` in `compat/src/resolution_compat.cpp`
  writes `float(width) / float(height)` to the game float at RVA `0x5B38EC`
  (`0x009B38EC`) whenever `D3D9_CreateDevice` or `Dev_Reset` establishes a
  back buffer (`compat/src/d3d9_shims.cpp`). The active aspect is also written
  to `0x009CC950` and to the `push 0x3fe38e39` immediate in
  `GfxInternal_Dx9::SetProjection` (`0x0044E632`) so the widescreen HUD mode
  in section 302 stays geometrically correct at every supported aspect.
  Added `CompatResolutionAspect` in `compat/include/resolution.h` and aspect
  tests in `compat/tests/resolution_tests.cpp`.
- **Verification (observed):**
  - `ctest --test-dir /tmp/opencode/build-wide --output-on-failure` ->
    `100% tests passed, 0 tests failed out of 10`.
  - Real `TOD-GOG.exe` run with `--run --renderer=opengl
    --resolution=1920x1080 --mission=MM010_ErnestoCruz` logged
    `resolution: projection aspect 1.777778 (1920x1080)` and
    `d3d9: CreateDevice(... 1920x1080 ...)`; the mission loaded and rendered.
    A GDB attach during the mission read `0x9b38ec: 1.77777779`; the pre-fix
    build read `0x9b38ec: 1.33333337`.
  - The active `m_CameraMatrix` side-plane normals changed with the same
    camera orientation; the angle between the side planes moved from 116.0
    degrees (pre-fix) to 100.4 degrees (fixed), i.e. the missing ~15.6 degrees
    of horizontal coverage was restored.
  - `--resolution=800x600` logs `resolution: projection aspect 1.333333
    (800x600)`, preserving the original 4:3 frustum; `--resolution=1366x768`
    logs `1.778646 (1366x768)`. Vulkan at 1920x1080 logged the same aspect and
    reached `MM010_ErnestoCruz`.
- **Remaining:** HUD proportions and framing at each aspect ratio still need an
  interactive visual pass; this change fixes the world culling mismatch only.

## 302. Option B widescreen HUD layout

- **Symptom:** at 1920x1080 the HUD stayed inside the centered 4:3 area
  (radar around x=290 and the health bar's right edge around x=1579) instead
  of anchoring to the left and right edges of the 1920-wide viewport.
- **Observed static evidence (TOD-GOG.exe, base 0x00400000):**
  - The engine's widescreen layout flag is the byte at `0x00A39F12` (RVA
    `0x639F12`). `0x00420120` returns it; REA xrefs to the flag are
    `0x420120`, `0x44e60b`, `0x4511f5`, `0x45c05d`, `0x45d940`, and the
    config writes `0x93e936`/`0x93e984`/`0x93e9d2`
    (`ev_2bf1d0579888a020eeaddfe6dfb301ae9b7ee607a49eb4c5a8f5efe9ecd25cc0`).
  - `GfxInternal_Dx9::SetScreenResolution` reads the flag at `0x0045C05D`
    (`ev_aea7f7fe36145fc05fbc0b1671b9c2e0d1f40d531dff7480037bf436c0f3e04e`):
    when true it passes `(w * 0.0625) / (h * 0.1111)` to the VirtualHud
    (`VirtualHud::SetHudProperties`/`SetVirtualHudScreenSize` at
    `0x00420D90`/`0x00420D60`, dimensions at `0x00420190`), selecting the
    console widescreen layout (radar/health/weapons at the screen edges).
    The same flag is read in the device setup path at `0x004511F5`
    (`ev_90fca6be74f32c4fb7cdbaeac93d39813146d67113aad9c71bce8973aa2f8bef`)
    and by the `project`/camera paths.
  - `GfxInternal_Dx9::SetProjection` reads the flag at `0x0044E60B`
    (`ev_80d27b8975efeaf951d03167b1d5d4edce5a6af26a5dcc926bc6d38bac318958`)
    and uses the 16:9 immediate at `0x0044E631` (`push 0x3fe38e39`).
- **Fix (`compat/src/resolution_compat.cpp`):**
  - `CompatResolutionSetAspect` now writes the active aspect into both camera
    constants (`0x009B38EC` and `0x009CC950`) and into the `SetProjection`
    immediate at `0x0044E632` after checking that the instruction at
    `0x0044E631` is still the expected `push imm32` (`0x68`).
  - It sets `GfxInternal::WideScreen` (`0x00A39F12`) to `1` when
    `CompatResolutionUsesWideHud(width, height)` is true (aspect `> 1.5`),
    otherwise `0`. This enables wide HUD layout for 16:9 and 16:10 while
    leaving 4:3/5:4 unchanged.
  - Called from `D3D9_CreateDevice` and `Dev_Reset` in
    `compat/src/d3d9_shims.cpp`; `CompatResolutionUsesWideHud` and tests were
    added in `compat/include/resolution.h` / `compat/tests/resolution_tests.cpp`.
- **Verification (observed):**
  - `ctest --test-dir /tmp/opencode/build-wide --output-on-failure` ->
    `100% tests passed, 0 tests failed out of 10`.
  - OpenGL, `1920x1080`, `MM010_ErnestoCruz`:
    `resolution: projection aspect 1.777778 (1920x1080), wide HUD enabled`;
    GDB read `0x9b38ec: 1.77777779`, `0x9cc950: 1.77777779`,
    `0x44e632: 1.77777779`, `0xa39f12: 1`. The mission screenshot
    `/tmp/opencode/wide_hud_1920/shots/frame-0034.ppm` shows the radar at the
    bottom-left edge and the health bar at the bottom-right edge, while the
    objective text stays centered.
  - OpenGL, `1920x1200` (16:10): `resolution: projection aspect 1.600000
    (1920x1200), wide HUD enabled`; mission rendered with edge-anchored HUD.
  - OpenGL, `800x600`: `resolution: projection aspect 1.333333 (800x600),
    wide HUD disabled`; mission rendered with the original 4:3 layout.
- **Remaining:** a full interactive pass over every HUD element and message in
  each mode is still recommended; this change selects the game's authored
  widescreen HUD layout and keeps the projection/culling aspects consistent.

## 303. Option B virtual-memory reservation and save-file reopening

- **Observed crash (2026-12-24):** PID 21719 received SIGSEGV at
  `DieselPowerImplementation.dll+0x6A051` after 498 seconds in OpenGL at
  1366x768. GDB records `ECX=0`, `EDX=0xDE3DA00C` and a write to `[ECX+8]`
  inside the DLL's allocator (`0x10069E2B`; return address `0x10066298`).
  REA address context identifies that containing procedure. PE import evidence
  `ev_bed5c9d652f00a5c624d8358b4e6d0a359439f075925f87e8fe05e8b51caa820`
  identifies `VirtualAlloc` at IAT `0x100790D0` and `VirtualFree` at
  `0x100790C8`.
- **Derived:** local objdump shows the allocator reserves 1 MiB at `0x1006A1AA`,
  commits 32 KiB at `0x1006A236`, and decommits 32 KiB at `0x10069D57`.
  The original shim unmapped decommitted pages and reported subsequent
  commits as successful without mapping them; the host could reuse those
  addresses while the DLL still regarded them as part of its heap. This is
  a concrete allocator corruption mechanism consistent with the crash.
- **Fix:** `compat/src/virtual_memory.cpp` keeps reservations mapped, aligns
  their bases to 64 KiB, commits pages with `mprotect`, replaces decommitted
  pages with inaccessible zero-filled mappings, and releases the entire
  reservation for `MEM_RELEASE` with size zero. The shim routes both APIs to
  these routines. The regression exercises 100 decommit/recommit cycles,
  rejects unrelated fixed mappings into the reserved range, checks adjacent
  page data and verifies full release. The original eight-minute gameplay
  sequence has yet to be reproduced after the fix.
- **Observed save corruption:** existing local Slot00 had zero nonzero bytes
  and Slot11 had only four nonzero bytes at its end. The game closes and
  reopens save files to append checksums/padding. The write-only `OPEN_ALWAYS`
  path used `fopen("wb")`, which truncated the previous content.
- **Fix:** `compat/include/win32_file.h` maps creation dispositions to POSIX
  open flags before attaching the stream with `fdopen`. Existing files opened
  with `OPEN_ALWAYS` and `OPEN_EXISTING` preserve their contents, and
  `CREATE_ALWAYS` truncates as requested. A regression reproduces the
  write/close/reopen/append sequence on temporary files. Already erased
  bytes in existing slots cannot be recovered from those slots.
- **Verification:** clean configure and build with `cmake -S compat -B
  /tmp/tod-option-b-fix-clean -G Ninja` and `cmake --build
  /tmp/tod-option-b-fix-clean -j 4` succeeded. Both the clean build and the
  launcher build passed all 11 CTest targets (32-bit tests run outside the
  syscall-restricting sandbox). `win32_path_tests` covers all five creation
  dispositions, checksum append and in-place header updates. The memory
  fix played intro frames through a 45-second dummy SDL smoke run until the
  intentional timeout; the last reported FPS was 18.4. No existing save
  files were edited by the regression tests.

## 304. Option B cutscene audio/video drift at low render rates

- **Observed:** the player reported audio finishing ahead of video/subtitles.
  Local launcher logs use Vulkan at 1366x768 with real-time Bink pacing
  enabled, and several movie sequences run below their authored 30 FPS.
- **Reproduction:** `SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=disk
  SDL_DISKAUDIOFILE=/tmp/tod-cutscene-slow-before.raw
  TOD_COMPAT_SHOW_FPS=1 timeout -k 2s 31s tod_compat --run
  --renderer=software --resolution=1366x768 TOD-GOG.exe` from the game data
  directory. At about 8 FPS the first 647-frame movie (21.57 seconds at
  30 FPS) was still playing at the timeout. The soundtrack had ended and
  the audio capture was silent at samples 25 and 28 seconds. Normalized
  waveform correlations of the local first-clip soundtrack at 1, 5, 10,
  15, 20 and 21 seconds matched source times 0.582, 4.582, 9.582, 14.582,
  19.582 and 20.582 (correlation 0.969–0.991), respectively. The audio was
  advancing at its authored rate.
- **Derived:** the original shim decoded and presented exactly one frame per
  render update, even when a frame deadline was missed. Its wait routine
  prevented fast playback, but could not remove a growing frame backlog.
- **Fix:** `compat/include/bink_timing.h` calculates the latest source frame
  due on the monotonic playback clock. `Shim_BinkDoFrame` consumes overdue
  frames in order to preserve codec dependencies and converts only the most
  recent due frame, exposing the matching source frame number to the game.
  Fast diagnostic mode retains its previous one-frame-per-update behavior.
  The shim logs completed playback duration and dropped presentation frames.
- **Verification:** the same slow-renderer command against the fix progressed
  to the second movie between FPS timestamps 1798074841.248 and
  1798074842.297, approximately 22 seconds after launch, then opened the
  third clip around 7.5 seconds later. First-clip audio correlations were
  identical to the baseline. `bink_timing_tests` covers ordinary pacing,
  lag, end-of-stream bounds, fractional frame rate and a simulated 8 FPS
  renderer. No game binaries or media are added to the repository.
- **Remaining:** later mission dialogue and subtitle alignment require a
  dedicated interactive verification. No binary claims are made here.
- Clean configure/build (`cmake -S compat -B /tmp/tod-cutscene-clean -G Ninja`,
  `cmake --build /tmp/tod-cutscene-clean -j 4`) and CTest passed all 12 targets
  in both clean and launcher builds. Offscreen OpenGL at 1366x768 completed
  all 647 frames in 21.540 seconds with zero skipped frames and opened the
  next movie before the intentional 25-second timeout.

## 305. Option B streamed-audio notification cursor under callback jitter

- **User report:** some audio was missing after the Bad Son ending cutscene.
  The latest launcher log maps the 20,553,564-byte movie to local archive
  entry `uk_mm020_110_rd_pc_lores.bik`. It completed 1,541 frames in 51.357 s
  with zero skipped frames. New 144,000-byte sound buffers were created
  during and immediately after the movie. The log does not record their
  playback/volume or content, so the exact missing cue is still unknown.
- **Derived:** section 296 established that DieselPower treats an equal write
  cursor as a wrap, firing premature stream notifications. The earlier
  interpolation guard deliberately returned an equal cursor when a late audio
  callback moved the estimate backwards, so jitter could still trigger that
  behavior. Inferring wraps from time since the previous poll could also
  suppress a real wrap when the cursor had already been held.
- **Fix:** `audio_mixer.cpp` tracks completed loop lengths from actual mixer
  wraps and interpolates on an unwrapped timeline. During a playing loop,
  a jitter hold reports at least one byte of progress when wall time advances.
  The wrapped position is returned only after applying the guard. New playback,
  seek and loop-mode changes reset the accumulator and reported cursor.
- **Regression:** the audio mixer tests cover a late callback that previously
  returned the same cursor, a callback-confirmed wrap without a spurious
  second wrap, and actual mixer loop accounting. Both clean configure/build
  and the launcher build passed all 12 CTest executables.
- **Runtime check:** offscreen OpenGL at 1366x768 using SDL disk audio and a
  24-second timeout completed the first 647-frame movie in 21.537 s. Local
  waveform correlation sampled at 1, 5, 10, 15, 20 and 21 s matched source
  positions 0.698, 4.698, 9.698, 14.698, 19.698 and 20.698, respectively.
  The audio path preserved its 1x rate with no skipped intervals in these
  samples. The Bad Son ending cue itself has not been independently reproduced.

## 306. Android x86 port of the Option B compatibility layer (A0–A2, 2026-12-30)

All findings below are on the API 30 `x86` emulator (`TodApi30`, Android 11,
SwiftShader Vulkan) running `compat/` as `libmain.so` inside an SDL2
`SDLActivity` APK. No game data is in the APK; the user-supplied
`TOD-GOG.exe` and `.naz` archives were pushed with `adb push` to
`/storage/emulated/0/Android/data/com.todrecomp.compat/files/TotalOverdose/`.

- **Observed A0/A1 launch:** the debug APK (`app-debug.apk`, 3,374,916 bytes)
  contains only `lib/x86/libSDL2.so`, `libc++_shared.so` and `libmain.so`.
  Logcat shows `TODCompat: android entry: SDL_main`, the storage paths, the
  config file `/storage/emulated/0/Android/data/com.todrecomp.compat/files/config.txt`
  (2 tokens, `--renderer vulkan`), the image load and engine initialisation,
  and a Vulkan swapchain `1280x612 format=37 images=4 presentMode=1`
  (MAILBOX). The missing-image path runs the built-in Vulkan render probe.
- **Observed device self-tests:** `selftest teb-fs: PASS`,
  `selftest exec-memory-rw-to-rx: PASS`, `selftest exec-memory-rwx: PASS`
  (Android 11 does not enforce W^X on this image), `selftest
  fixed-mmap-0x400000: PASS`, and `selftest virtual-memory: PASS`.
  `executor.cpp`'s image/thunk mappings are nevertheless created `rw-` and
  switched to `r-x` with `mprotect` once their bytes are final; inline-hook
  trampolines use the same pattern.
- **Derived TEB/ART coexistence:** ART keeps its `Thread` pointer in `%fs` on
  Android x86, so leaving the Windows TEB selector installed while calling
  into SDL/JNI crashes ART. The Windows TEB is installed via
  `set_thread_area` on an abandoned GDT entry (12); `CompatHostFsScope`
  (`compat/include/host_fs.h`) saves the Windows selector, restores the host
  selector for the duration of SDL/FFmpeg/Vulkan calls, and switches back on
  exit. Worker threads created by `CreateThread` get their own TEB and the
  same host-selector handling. `compare`/device logcat shows worker `teb:`
  lines using entry 12 (`fs=0x0073 gs=0x006B hostfs=0x0073`).
- **Derived heap behaviour:** the game's container code compares the pointer
  returned by `HeapReAlloc` against the old pointer and double-frees the old
  block when it moved. `HeapReAlloc` now shrinks (and grows within rounded
  capacity) in place, copies-and-frees only when the capacity is exceeded,
  and keeps a live-allocation map plus a 16-byte trailing guard for stale
  frees and overflow logging (rate-limited to 32 lines). The rounded capacity
  and guard are host-build compatible.
- **Observed crash root cause (Android New Game):** clang emitted
  `movaps 8(%rbp),%xmm0` in stdcall/cdecl shims whose incoming Windows stack
  is only 4-byte aligned. `TOD_COMPAT_GAME_ENTRY_SOURCES` in
  `compat/CMakeLists.txt` are compiled with `-mno-sse` on 32-bit
  (`if(NOT ANDROID OR CMAKE_SIZEOF_VOID_P EQUAL 4)`); `force_align_arg_pointer`
  still realigns `esp` for outgoing calls into SDL/FFmpeg/Vulkan. Verified by
  disassembling `Shim_VirtualAlloc` in the APK: no `movaps`.
- **Observed fixed-base fallback:** the preferred base `0x400000` is not
  always available on Android. `TOD_COMPAT_FORCE_RELOCATE=1` forces the
  fallback; the host relocated run from the game directory using
  `/mnt/usb_hdd/Tod_recomp/TOD-GOG.exe` printed
  `image: preferred base 0x00400000 unavailable; loaded at 0xDD389000`,
  `LoadLibraryA: DieselPowerImplementation.dll -> 0x10000000`,
  `DllMain -> 1`, `d3d9: Present #1` and `bink: BinkOpen(...)`.
- **Observed Vulkan slowdown (Android emulator):** gameplay runs about
  2.3 fps on SwiftShader. Sampling placed the main thread in
  `CompatGpuPresent` -> `vkQueuePresentKHR` ->
  `vkQueueSignalReleaseImageANDROID` -> `qemu_pipe_read`, i.e. blocked in
  the host present path, not in descriptor allocation. The previous
  per-draw `vkAllocateDescriptorSets` cost was reduced with a per-batch-slot
  bulk cache (`kDescriptorChunk=1024`, pool `maxSets=16384`), but
  `EnsureDrawBatch` still resets the descriptor pool and clears the cache for
  every new batch/frame, and `FlushVulkanBatch` still waits synchronously
  (`WaitForAllBatchSlotsIdle`, `vkQueueWaitIdle`). Neither is the measured
  present bottleneck; present remains the next target.
- **Observed MapResolution RVA difference:** in `TOD-GOG.exe` the
  index-to-resolution mapper (`8b 44 24 08 8b 00 83 ec 08 ...`, switch 0..4
  calling `0x853F0` with 640x480/800x600/1024x768/1280x1024/1600x1200) is at
  RVA `0xAB940` (raw file offset 702784); RVA `0x546920` is a different
  function there. In `unpacked_no_dvd/TOD.exe` the expected prologue is at
  RVA `0x546920`, while `0xAB940` contains jump thunks. All other tested
  RVAs (`EnumDisplayModes` `0x508F0`, `TextBoxSetTextSlotIndex` `0x20FA50`,
  `TextBoxSetText` `0x4FD8F0`, `TextBoxSetTextresMode` `0x4FFD70`,
  `BuiltinSetScreenResolution` `0x853F0`, `NodeTriggerGlobalScript`
  `0x46A340`, `NodeTriggerScript` `0x46A2B0`, `NodeCallPropertySetter`
  `0x46A6C0`, `ControlGetStateInfo` `0x524B40`, `BulletShootImpl`
  `0x4CA120`) match between both binaries.
- **Fix:** `compat/src/resolution_compat.cpp` now probes the candidate RVAs
  (`0xAB940`, then `0x546920`) and installs the hook where the prologue
  matches, logging `resolution: MapResolution hook at RVA 0xAB940`. The
  forced-relocation host run of `TOD-GOG.exe` now logs the hook, projection
  aspect and `d3d9: Present` frames without the previous prologue mismatch.
- **Remaining / limitations:** no touch controls yet (A5); saves on Android
  (A3) not yet verified across app restart; emulator Vulkan present is slow
  (A4/A7); ARM Android is out of scope until A8. Host build and all 12 CTest
  targets remain green.

## 307. Android storage layout and save-file checks (A3, 2026-12-30)

- **Observed:** on the API 30 x86 emulator the APK logs
  `storage internal=/data/data/com.todrecomp.compat/files
  external=/storage/emulated/0/Android/data/com.todrecomp.compat/files`.
  `compat/include/android_paths.h` resolves `HOME=<internal>/home`,
  `Documents=<HOME>/Documents`, saves under
  `Documents/Total Overdose/savegames`, external-first `config.txt`, and
  game image candidates (`external/TotalOverdose/TOD-GOG.exe` first). Device
  startup creates the full tree and logs
  `storage check: launch=N savegames=... writable=yes`; the launch counter in
  `<internal>/.tod_storage_launch` incremented across `am force-stop` and
  relaunch (`launch=1`, `2`, `3`).
- **Observed:** the new `android-save-file` device self-test PASSes. It uses
  `CompatOpenFile` on the real Android savegames directory to run
  CREATE_ALWAYS write, OPEN_ALWAYS reopen+seek+append checksum, and
  OPEN_EXISTING read-back, then removes the probe file. The same checks run in
  the host CTest `android_paths_tests` (now 13 CTest targets).
- **Remaining:** an in-game save slot was not written/loaded through the
  menus yet (no touch controls, A5); external-storage unmount is only handled
  by the default-image-not-found log path. Desktop Linux path behavior is
  unchanged (`win32_path_tests` still passes).

## 308. Android A4 presentation: Vulkan, fullscreen, resolution, profiling (2026-12-30)

- **Observed:** on Android `libvulkan.so` is loaded first (falling back to
  `libvulkan.so.1`); the device log shows
  `render: backend=vulkan (Vulkan SwiftShader Device (Subzero) (other))
  (requested=vulkan)` and `render: vulkan swapchain 1280x720 format=37
  images=4 presentMode=1` (B8G8R8A8_UNORM + MAILBOX had been chosen by the
  existing format/present-mode search). `SDL_Vulkan_GetInstanceExtensions` and
  `SDL_Vulkan_CreateSurface` complete on the Android surface.
- **Derived/observed:** Android now defaults to borderless immersive
  fullscreen (`requestedFullscreen = true` in `compat/src/main.cpp` under
  `__ANDROID__`; `--windowed` opts out) and, when no `--resolution` is given,
  picks the supported mode closest to the display aspect (new
  `CompatResolutionChooseForDisplay`, host-tested in `resolution_tests`). On
  the 1280x720 emulator this logs
  `default resolution 1280x720 for display 1280x720` and
  `resolution: projection aspect 1.777778 (1280x720), wide HUD enabled`;
  `dumpsys` still reports `mStable=[0,36][1280,648]`, but a screencap shows
  the full 1280x720 frame with no navigation bar.
- **Observed:** the on-device Vulkan render probe (started when the configured
  image is missing) now also calls `CompatGpuTargetReadBgra` after clearing
  to `0xFF204080`; logcat shows `render probe Vulkan readback: PASS` and
  `render probe Vulkan clear+present: PASS` (BGRA bytes 80 40 20 FF).
- **Observed:** PPM screenshots on device via config
  `--screenshot-every N` / `--screenshot-first` write under
  `/data/data/com.todrecomp.compat/files/screenshots/` (P6, surface size,
  e.g. 800x600 left the 1280x720 swapchain letterboxed in windowed mode).
  Verified content by pulling a frame.
- **Observed (profiling, `--profile`):** the Vulkan presenter logs per-window
  stage timings. At 1280x720 on the SwiftShader emulator (~3.3–3.5 fps
  fullscreen, ~1.7 fps forced `--resolution=1280x720` in windowed, ~4.9–6.5
  fps at 640x480) roughly 750 ms/window is `vk_flush_submit`
  (`vkQueueWaitIdle` after each batch submit, ~190 ms × 4 batches) and
  ~320 ms/window is `vk_present` (`vkQueuePresentKHR`, ~80 ms × 4); our draw
  recording (`vk_draw` ~1.4 ms × 16, `vk_batch_reset` ~2 ms × 8) is ~1–2%.
  The cost is fill-rate bound in SwiftShader and scales with pixel count; it
  is not a compat-layer CPU bottleneck.
- **Remaining / limitations:** no GLES3 fallback yet (optional in A4; Vulkan
  works on the emulator); smooth performance on SwiftShader is not achievable
  and is deferred to A7. Safe-area notch insets are not queried (fullscreen
  landscape uses SDLActivity's default immersive layout); touch controls and
  interactive save-slot verification are still A5/A7.
## 309. Android A5: touch controls, overlay and hardware Back (2026-12-30)

- **Derived/observed:** the touch layer is split into a pure, SDL-independent
  module (`compat/include/android_touch.h`, `compat/src/android_touch.cpp`)
  and the SDL wiring in `compat/src/sdl_input.cpp`. The layout has 13
  hit-tested buttons plus a virtual stick: stick (`kButtonStick`, left bottom,
  radius 0.125 of the smaller dimension), FIRE (mouse button 0), AIM (mouse
  button 1), USE (`F`), RLD (`R`), JMP (`LSHIFT`), DGE (`SPACE`), ESC
  (`Escape`), GO (`Return`) and menu arrows (`Up/Down/Left/Right`). Stick axes
  map to `W/A/S/D` with a 0.35 dead zone; right-half drag produces relative
  mouse `lX/lY` deltas; right-half non-button touches are drag; a short tap
  on the non-button half clicks the left mouse button at the touch point.
  Touch-held state is tracked separately from physical key/mouse state and
  merged into the DirectInput state and event queues only on change; focus
  loss releases all touch input. `--no-touch` / `TOD_COMPAT_NO_TOUCH`
  disables the layer; the hardware Back button always arrives as
  `SDL_SCANCODE_AC_BACK` (mapped to DIK `0x01` Escape) because
  `SDL_HINT_ANDROID_TRAP_BACK_BUTTON=1` is set before SDL video init.
- **Observed (host tests):** `android_touch_tests` covers layout/hit-testing,
  stick axes and key-mask dead zones, drag rounding, RGBA overlay output,
  BGRA blend alpha/untouched pixels, and `ComposeOverlayRgba` composition;
  CTest is 14/14 passing on the host build.
- **Observed (device, API 30 x86 emulator, SwiftShader):** with only
  `adb shell input` events the touch overlay renders over both the intro
  cutscene and the in-mission scene (Vulkan present path, single composed RGBA
  overlay quad), tapping GO launches the game from the title screen, LMB taps
  select New Game in the main menu, the stick sends W/A/S/D (DIK 0x11/0x1E
  logged), FIRE sends mouse button 0 (GetDeviceState buttons=0x80 and buffered
  GetDeviceData offset 12 0x80), right-half drags emit mouse deltas, GO sends
  DIK 0x1C, ESC button and hardware Back send DIK 0x01, and USE/RLD/JMP/DGE/AIM
  send DIK 0x21/0x13/0x2A/0x39 and mouse button 1. ESC pause/objectives opens
  with a hold; a sub-frame quick tap can be missed at the emulator's ~0.5–2 fps
  mission rate. Screenshots (`adb exec-out screencap`) show the overlay
  aligned to the 1280x720 surface; diagnostics/`--screenshot-every` PPM frames
  stay raw.
- **Remaining / limitations:** settings and save/load menus were not exercised
  with touch yet (A5/A7); physical gamepad mapping (A5 optional) is not done;
  stick sensitivity/dead zone feel has not been tuned on real hardware; no
  GLES3 fallback (A4 optional).

## 310. Android A6: audio, Bink cutscenes and background/resume (2026-12-30)

- **Observed (FFmpeg):** the prebuilt Android `x86` FFmpeg 6.1.1 static
  libraries (`libavformat.a`, `libavcodec.a`, `libswscale.a`, `libavutil.a`,
  `android-deps/ffmpeg-android-x86`) were configured with
  `--disable-everything --enable-demuxer=bink --enable-decoder=bink
  --enable-decoder=binkaudio_dct --enable-decoder=binkaudio_rdft
  --enable-parser=bink --enable-protocol=file --enable-swscale`; the
  symbols `ff_bink_demuxer`, `ff_bink_decoder`, `ff_binkaudio_dct_decoder`
  and `ff_binkaudio_rdft_decoder` are present and linked into `libmain.so`
  (APK contains only `lib/x86/libSDL2.so`, `libc++_shared.so`, `libmain.so`).
- **Observed (AAudio):** on the API 30 `x86` emulator the game logs
  `audio: SDL2 device opened (AAudio, 44100 Hz, 2 ch, 1024 samples)` and
  `dumpsys audio` reports `type:AAudio ... state:started` for the app's
  player. `AAudioStream_requestPause/requestStart` fire on background and
  resume, so SDL's AAudio backend owns the pause/resume of the output stream.
- **Observed (callback jitter, `--audio-trace`):** the new
  `TOD_COMPAT_AUDIO_TRACE` / `--audio-trace` trace logs callback intervals:
  callbacks arrive in pairs (two fills per buffer, ~0.1 ms apart) with a
  stable mean period of 23.20 ms (1024 frames / 44100 Hz) and observed max
  jitter ~83 ms on the SwiftShader emulator (callbacks delayed by the software
  rasterizer's `vkQueueWaitIdle`). The cursor interpolation in
  `CompatAudioPlayPositionAt` holds and advances at 1x over these intervals;
  `audio_mixer_tests` covers the jitter-hold and wrap cases, and streamed
  `mainmenu_music_loop.ogg` / cutscene audio play at 1x (Bink real-time pacing
  `frames=647 elapsed=21.9s skipped=624` and `frames=211 elapsed=7.0s` on
  the slow emulator).
- **Observed (audio failure is non-fatal):** with
  `--audio-driver tod-no-such-driver` the game logs
  `audio: SDL_InitSubSystem(SDL_INIT_AUDIO) failed: Audio target
  'tod-no-such-driver' not available` and
  `audio: SDL audio init failed; using silent mixer clock (1024 frames at
  44100 Hz)`; no AAudio player is created, the game keeps running and reaches
  the title screen. The new silent fallback thread in `audio_mixer.cpp` mixes
  into a scratch buffer at the callback cadence so buffer positions, loop
  wraps and end-of-stream flags still advance without a device.
  `--audio-driver NAME` / `--audio-driver=NAME` and `--audio-trace` were added
  to `compat/src/main.cpp`; `audio_mixer_tests` now covers the silent fallback
  (start without a device, cursor advance, stop, restart with `dummy`) and
  CTest is 14/14.
- **Observed (background/resume crash fix):** previously returning from HOME
  destroyed the `VkDevice` because the Android `surfaceDestroyed()` invalidates
  the `VkSurfaceKHR`; the SwiftShader emulator then crashed with
  `FATAL | Failed to unbox VkImage ...` when the game reused its old-device
  GPU textures. Fix in `compat/src/render_backend.cpp`: the presenter now
  tracks the `ANativeWindow` the surface was created from, resolves
  `vkCreateAndroidSurfaceKHR`, and on
  `SDL_WINDOWEVENT_RESTORED` / `SDL_APP_DIDENTERFOREGROUND`
  (`CompatHardwarePresenterNotifyWindowRestored`, hooked in
  `compat/src/sdl_input.cpp`) or on `VK_ERROR_SURFACE_LOST_KHR` /
  `OUT_OF_DATE` / `SUBOPTIMAL` rebuilds only the `VkSurfaceKHR` and swapchain
  while keeping the `VkDevice` and all GPU textures/targets alive. A transient
  missing-window state between `surfaceDestroyed` and `surfaceCreated` marks
  `CompatHardwarePresenterSurfaceTransient`, and `d3d9_shims.cpp` skips the
  frame instead of tearing down the presenter / falling back to software.
  Logs: `render: vulkan surface recreated for new Android window 0x...` and
  `render: vulkan swapchain 1280x720 format=37 images=4 presentMode=1`.
- **Observed (device verification, API 30 x86 emulator, SwiftShader):**
  repeated HOME → `am start com.todrecomp.compat/.TodActivity` cycles kept
  the same process (`pid` unchanged): the emulator log shows one
  `Created VkDevice` at startup and no `Destroyed VkDevice`/`FATAL` line on
  resume; logcat shows `render: vulkan surface recreated for new Android
  window 0xecdd4788` followed by `render: vulkan swapchain 1280x720
  format=37 images=4 presentMode=1`, AAudio `state:paused` →
  `state:started`, and the game continued from the intro to the title screen
  (screenshot verified) with `mainmenu_music_loop.ogg` playback. The final
  build was rebuilt and re-verified for another HOME/resume cycle with the
  same result.
- **Remaining / limitations:** no dedicated in-game sound capture/loopback was
  recorded on the emulator (audio verified via `dumpsys audio`/AAudio state and
  the host `SDL_AUDIODRIVER=disk` captures in §296/§304/§305); latency is
  the AAudio buffer (~2×1024 frames at 44.1 kHz ≈ 46 ms plus device latency,
  measured from the callback trace); interactive save/load and full menu
  playthrough remain A7; no GLES3 fallback (A4 optional).

## 311. Android A7: playthrough, direct missions, performance and packaging (2026-12-31)

- **Observed (touch-only playthrough, API 30 `x86` emulator, SwiftShader,
  1280x720):** with the touch overlay only (`adb shell input` swipes) the app
  went title screen → `GO` → main menu → `OPTIONS` → `SETTINGS` (changed
  `HORIZONTAL AXIS` to `INVERTED` with `<` and back with `>`) → back → `NEW
  GAME` → tutorial → first mission. The log shows
  `BLOCK LOAD: (mission) MM010_ErnestoCruz` with the 3D scene rendered and the
  objective "Get to the plane on the airstrip"; `ESC` opened `OBJECTIVES` and
  `GO` the pause menu, and `LOAD GAME` reported "No save data present"
  before any slot existed.
- **Observed (load path):** the host-produced slot `~/Documents/Total
  Overdose/savegames/Slot00` (327680 bytes) was pushed to
  `/data/data/com.todrecomp.compat/files/home/Documents/Total Overdose/savegames/Slot00`
  (owner `u0_a167`, mode 600). `LOAD GAME` then listed
  `AUTO SAVE — LOS TOROS / ZONA INDUSTRIAL / Global Score: 67971`, and
  selecting it printed `Loading...` followed by
  `BLOCK LOAD: (map) MAINMAP_Map03_LosToros_Industrial`,
  `(submap) SUBMAP03_Map03_LosToros_Industrial`,
  `(mission) InterMission_AFTER_GetTheCar` and
  `(playerdata) PlayerData_Conquistador`; the screenshot shows the mission
  running with HUD, score 61911 and the touch overlay, and pause → Resume Game
  returns to gameplay.
- **Observed (direct mission from `config.txt`):** `--mission=MM020_ContactMarco`
  in `files/config.txt` logs `mission: selecting MM020_ContactMarco
  (Start_Mission=3, offset=23)` at the `MissionCtrl` start script and then
  `BLOCK LOAD: (map) MAINMAP_Map02_LosToros_Downtown` /
  `BLOCK LOAD: (mission) MM020_ContactMarco`, rendering the mission at
  1280x720 with the objective and FPS overlay. `--mission` alone does not
  bypass the intro: the hook fires when `MissionCtrl`'s script `0x2ED` runs,
  which still needs `NEW GAME`/`GO` (the first `GO` launches the game from the
  title screen, the second confirms New Game).
- **Observed (widescreen):** `--resolution=1280x720` (and the Android default on
  the 1280x720 display) logs `resolution: projection aspect 1.777778
  (1280x720), wide HUD enabled` and `render: vulkan swapchain 1280x720
  format=37 images=4 presentMode=1`. With `wm size 1920x1080` and
  `--resolution=1920x1080` the same lines report `(1920x1080)` and
  `vulkan swapchain 1920x1080`; a screencap of the cutscene shows the full
  1920x1080 frame with the touch overlay scaled to the larger surface. The
  display was returned to 1280x720 with `wm size reset`.
- **Observed (performance, `--show-fps` / `--profile`):** on SwiftShader the
  intro/title runs at 1.6–1.7 fps at 1280x720 and ~4.3–4.5 fps at 640x480
  (1080p: 0.7 fps). One 1280x720 profile window (`window=1.18s`) is dominated
  by `vk_flush_submit=736.3ms avg=368.17 x2 max=373.7ms` and
  `vk_present=381.9ms avg=190.96 x2 max=192.6ms`, while our recording is
  `vk_draw=10.8ms avg=1.35 x8`, `vk_batch_reset=8.1ms` and
  `vk_wait=0.6ms`; the cost scales with pixel count, so it is the software
  rasterizer (fill rate/Vulkan queue), not compat-layer CPU work. Startup
  asset loading and the first Bink frames are likewise dominated by the same
  present path (`bink: playback complete frames=3371 elapsed=112.577s
  skipped=3188` on a full-length intro run).
- **Derived/observed (packaging):** new `scripts/check_android_apk.sh` fails on
  game extensions (`.naz/.main/.mission/.fragment/.playerdata/.bik/.ogg/.dll/
  .exe/...`), any `assets/` directory, non-`lib/x86` or unexpected native
  libraries, a non-x86 `native-code` manifest, a wrong package/activity, and
  on tracked game files or `.so/.a/.o/.apk` in git. It passes for the
  Gradle-wrapper build (`./gradlew --no-daemon assembleDebug`, 3,399,044-byte
  debug APK, 14 entries: `lib/x86/{libSDL2,libmain,libc++_shared}.so`, dex,
  manifest, `resources.arsc`, launcher icons). `android/THIRD_PARTY_NOTICES.md`
  records SDL2 (zlib), FFmpeg 6.1.1 (LGPL-2.1-or-later; the dependency build's
  `config.h` reports `FFMPEG_LICENSE "LGPL version 2.1 or later"`,
  `CONFIG_GPL 0`, `CONFIG_VERSION3 0`), `libc++_shared` (Apache-2.0 with LLVM
  exceptions) and the Gradle wrapper, plus how the static-FFmpeg relinking
  obligation is met (unmodified upstream source, published build script, all
  of `libmain.so`'s object code shipped as source).
- **Derived:** `.github/workflows/android-build.yml` reproduces the APK build on
  a stock runner (NDK `26.3.11579264`, `scripts/build_android_deps.sh` cached
  by script hash, Gradle wrapper `assembleDebug`, the packaging script, and a
  7-day debug-APK artifact). It needs no game files and only runs on
  `workflow_dispatch` or changes to `android/`, `compat/` or the two Android
  scripts, so `linux-build.yml` stays unaffected. The same recipe was run
  locally through the wrapper (`BUILD SUCCESSFUL in 45s`) to confirm the
  wrapper path, not just the system Gradle install.
- **Remaining / limitations:** *Total Overdose* exposes no manual save slot in
  its menus (only `LOAD GAME`); saves are written by the authored
  `SAVEPOINT`/autosave scripts, so a save produced by playing a mission to its
  checkpoint was not captured. The write path is covered by the
  `android-save-file` self-test (§307) and the load path is verified above
  with a real slot. `1920x1080` was only tested through `wm size` on the same
  emulator (no native 1080p device); no GLES3 fallback (A4 optional); physical
  gamepad mapping (A5 optional) still open; smooth performance still requires a
  real Vulkan device rather than SwiftShader.

## 312. Android A8 gate: x86→ARM translator vs native arm64 (2026-12-31)

Design note: `ANDROID_ARM_DESIGN_NOTE.md`. Analysis only — no ARM code, no
dependency, no build change; the x86 APK path is untouched.

- **Observed (guest image shape, `objdump -f/-h/-d TOD-GOG.exe`):** PE32 i386,
  5 sections, `.text` 5,970,836 bytes; 1,688,711 decoded instructions across 459
  distinct mnemonics. Mix: `mov` 551,133, `push` 215,124, `movss` 140,312,
  `call` 111,323, `int3` 94,661 (padding), `lea` 55,291, `je` 46,775,
  `pop` 46,238, `movaps` 11,190. SSE-family instructions 218,139; x87 24,157
  (`flds` 8,347 / `fstps` 6,054 / `fmuls` 4,812). Legacy forms still present:
  `lahf` 865, `sahf` 70, `daa` 150, `aaa` 33, `into` 31, `loop` 31,
  `shld` 11, `shrd` 4, `fsin` 8, `fcos` 5, `fpatan` 16, `f2xm1` 10, `fprem` 7.
  Consequence: an interpreter/JIT must cover SSE2 plus an x87 stack with
  80-bit semantics that arm64 hardware does not provide.
- **Observed (compat surface reused by option 1):** `grep -c
  "__attribute__((stdcall"` gives 202 (`win32_shims`) + 121 (`d3d9_shims`) +
  81 (`dsound_shims`) + 87 (`dinput_shims`) + 7 (`bink_shims`) = **498
  guest-facing stubs**, plus 199 import-table entries in `win32_shims.cpp`, the
  `pe_image.cpp` loader (rejects anything but `kMachineI386`), and the `%fs`
  TEB/PEB with `ExceptionList = 0xFFFFFFFF` (`executor.cpp:541`). A translator
  inserted into `compat/` keeps all of this; the native reimplementation keeps
  none of it.
- **Observed (guest CPU budget, `--profile` on the API 30 x86 emulator with
  KVM):** subtracting the instrumented `vk_*` phases from each window leaves a
  resolution-independent residual: 1.18 s window / 2 frames at 1280x720 with
  `vk_flush_submit` 736 ms and `vk_present` 382 ms → ~21 ms/frame; 1.12 s
  window / 5 frames at 640x480 with `vk_flush_submit` 636 ms and
  `vk_present` 316 ms → ~23.6 ms/frame. That residual is guest + frontend CPU;
  the 90%+ GPU share is SwiftShader. **Inferred:** a mid-range arm64 phone is
  roughly 2–4× slower for this single-thread mix, so a JIT at 1.5–3× penalty
  would be ~10–25 fps at best — the decisive number must be measured on real
  arm64 hardware before any engine work.
- **Observed (translator landscape, this session's reading of upstream):**
  Box64 translates Linux x86_64 ELF and its 32-bit path is the experimental
  `BOX32` option (issue #196); FEX states it runs "x86 applications on ARM64
  Linux devices", needs an x86-64 rootfs, and reaches Windows through
  Wine/Proton (an open discussion `fex#5367` asks for a Windows-on-ARM variant);
  QEMU user-mode i386 is Linux ELF-only; Android's native bridge
  (`libhoudini`/`libndk_translation`) maps ARM guests onto x86 hosts and is not
  available to apps in reverse. None can be combined with a PE32 loader of our
  own, so option 1 means writing the CPU engine in-house (or accepting QEMU
  TCG's GPL-2.0 in the APK).
- **Observed (native arm64 audit surface, `../TOD_tools`):** 155 `.cpp` + 160
  `.h` in `TOD1/`, 31 Linux backend files, 338 TODO/FIXME/stub markers, 214
  `PLATFORM_LINUX` conditionals, 12 files using `__rdtsc` (e.g.
  `Utils::UniqueId` in `TOD1/Globals.h`), 46 using `XMMATRIX`, 8 inline `__asm`
  blocks. `AGENTS.md` §3 still lists the script compiler/`ScriptThread` tick
  (M6) and the renderer's scene/effect/shader slices as unported, so option 2
  has no playable baseline to port to arm64 today.
- **Derived outcome:** decision deferred; if ARM is pursued, option 1 (guest
  CPU engine in `compat/`, identity-mapped 4 GB guest arena, `TPIDR_EL0` for
  the TEB base, 498 thunks) is preferred over finishing the native port first.
  Gate conditions recorded in the note: arm64 device measurement, engine
  licence decision, a `guest` `--profile` phase, arm64 exec-memory/`TPIDR_EL0`
  probes, and an x87 fidelity policy.

## 313. A8 gate: physical arm64 phone install attempt (2027-01-01)

- **Observed (device):** `adb connect 192.168.1.3:38379` (wireless debugging;
  no code needed because the host was already in `Paired devices`) reaches a
  Xiaomi Mi 11X `M2012K11AI`, Android 17 / SDK 37, build `1792056465`,
  `ro.soc.manufacturer QTI` / `ro.soc.model SM8250` (Snapdragon 870, 8 cores,
  cpu0 1.71 GHz / cpu7 2.55 GHz), `ro.product.cpu.abilist
  arm64-v8a,armeabi-v7a,armeabi`, `abilist32 armeabi-v7a,armeabi`, and **no**
  `nativebridge`/`houdini`/`ndk_translation` properties. GPU: Adreno 650,
  `OpenGL ES 3.2 V@0502.45`, `android.hardware.vulkan.version=4198400`
  (Vulkan 1.1), level 1, compute. 1080x2400 @ 420 dpi, 35 GB free in `/data`.
- **Observed (install):** `adb install -r app-debug.apk` fails with
  `INSTALL_FAILED_NO_MATCHING_ABIS: Failed to extract native libraries,
  res=-113`; `pm list packages` shows nothing installed. The APK contains only
  `lib/x86/*` (aapt: `native-code: 'x86'`, `abiFilters x86`), so the failure is
  structural and not a packaging defect — Android has no x86→ARM translation
  for app native libraries, so an arm64-only phone can never run this build.
- **Derived:** the x86 APK remains an emulator/Chromebook artifact, as the plan
  states. The phone is a valid gate-1 target (real Vulkan 1.1 + GLES 3.2) but
  the guest-CPU measurement needs an arm64 build first, so it cannot be taken
  before the A8 gate opens. The same device is a target for the optional GLES3
  renderer. Both facts are recorded in `ANDROID_ARM_DESIGN_NOTE.md` §2.4 and in
  gate item 1.

## 314. Reinstall test: adb uninstall wipes external files; SELinux label trap

- **Observed (device, API 30 x86 emulator):** `adb uninstall
  com.todrecomp.compat` removes `/sdcard/Android/data/com.todrecomp.compat/files`
  (config and game copy), so a reinstall needs a full re-push. Re-pushing via
  `/sdcard/...` created every file with SELinux label
  `u:object_r:storage_file:s0` while the parent directory was
  `u:object_r:media_rw_data_file:s0`; the app logged
  `E TODCompat: game image missing at .../TotalOverdose/TOD-GOG.exe; running
  render probe` and only ran the Vulkan clear/present probe, although
  `ls`/`md5sum` as shell showed the file present and byte-identical. `logcat`
  carried `avc: denied { getattr } for path=.../TOD-GOG.exe
  tcontext=u:object_r:storage_file:s0`.
- **Observed (fix):** `restorecon -R` on the directory did nothing (file_contexts
  maps the path to a label the push already claims); `chcon -R
  u:object_r:media_rw_data_file:s0` plus
  `chown -R u0_a167:ext_data_rw` fixed it, after which the game launched
  normally.
- **Observed (verification):** with `files/config.txt` =
  `--renderer vulkan --resolution=640x480 --show-fps`, the reinstall reaches the
  title screen (`TOTAL OVERDOSE`, "PRESS ENTER TO START", touch overlay with
  ESC/GO, arrows, USE/AIM/FIRE/JMP/RLD/DGE and stick) at a steady
  `fps: 4.7–5.3`; all 13 pushed files verified by md5 against the host copy and
  `am start -n com.todrecomp.compat/.TodActivity` reports
  `mResumedActivity: com.todrecomp.compat/.TodActivity`.
- **Derived:** the "game image missing" message is a SELinux-visibility failure,
  not a missing file, so the compat layer should keep the probe fallback but the
  README now documents the `ls -Z`/`chcon` check (reproducible trap after every
  uninstall).

## 315. A8 slice 1: portable x86-32 guest CPU core and its measured coverage

- **Observed (host build):** `compat/include/guest_x86.h`,
  `compat/src/guest_x86_decode.cpp` and `compat/src/guest_x86_exec.cpp` implement
  an x86-32 decoder and interpreter over an abstract `FlatMemory` address space
  (guest state lives in plain arrays; no host pointer is ever dereferenced), so
  the same code compiles for x86_64 and arm64. `compat/CMakeLists.txt` overrides
  the directory-wide `-m32` for these targets only, and the host `ctest
  --test-dir build-option-b` stays **15/15 green** (`guest_x86_tests` is the new
  target, `guest_x86_scan` the coverage tool).
- **Observed (coverage, reference `.text`: 5,968,788 B at VMA `0x401000`):**
  `guest_x86_scan /tmp/opencode/gx/text.bin 401000` reports 1,696,910
  instructions, **1,686,003 executable (99.357%)**, 16,907 not executable,
  46 undecodable bytes, 163 distinct mnemonics. The scanner and the interpreter
  share one decoder, so this number is what `Interpreter::Step` runs, not merely
  what decodes.
- **Observed (remaining gaps):** `invalid` 9,184 are data islands, not missing
  instructions (`0F 0F` fill runs, rel32 bytes after a `9A`, the `D4`/`D5` BCD
  tables); the real gaps are MMX `0F 62/6A` 893, packed-integer SSE2 281, `x87?`
  413, `iret` 57, `into` 53, `cpuid` 12, `fnstenv` 9, `pcmpeqd` 5.
- **Observed (this slice's new instructions):** `moffs` forms `A0`–`A3` as real
  moves with an absolute-displacement r/m operand (this is what FS/GS-prefixed
  absolute accesses in the image use), `movs/stos/lods/cmps/scas` with
  `rep`/`repne` and DF stepping plus FS/GS source override, `pusha/popa`
  (16/32-bit, skipping the saved-ESP slot), `rcl/rcr`, `wait` as a no-op,
  `movlps/movhps` (and their register forms `movhlps/movlhps`), `unpckhps`,
  and the scalar-double set `movsd/movapd/movupd/addsd/subsd/mulsd/divsd/
  minsd/maxsd/sqrtsd/comisd/ucomisd/cvtsi2sd/cvttsd2si/cvtss2sd/cvtsd2ss`.
- **Observed (execution, not just decoding):** `guest_x86_tests --roundtrip
  <blob> <base>` executes every instruction the scanner counts as executable and
  asserts the interpreter consumes exactly the decoded length:
  `executed 1,686,003 / trapped 264,283 / length mismatches 0`, where the traps
  split into 160,328 memory faults (registers point at a scratch area, so pointer
  operands leave the mapped region) and 94,731 halt traps — 94,695 of those are
  the `INT3` fill the image is padded with, and the rest are `ud2`/`hlt`. The sweep
  found one real bug in the harness itself (a `continue` that skipped the length
  advance) and confirmed decode/execute agree on the whole image.
- **Observed (arm64):** building the same three files with
  `aarch64-linux-android26-clang++ -O2 -static` yields an aarch64 ELF; under
  `qemu-aarch64` the 112-assertion unit suite passes, the round-trip sweep reports
  the same 1,686,003 executed / 0 mismatches, and `guest_x86_scan` prints the
  same 99.357%. `RDTSC`'s counter was moved from `thread_local` to a process-wide
  `std::atomic` so the core has no TLS segment; the Android static linker still
  emits an 8-byte-aligned `PT_TLS` that `qemu-aarch64` refuses, so the host-side
  harness patches that header field to 64 before running (the NDK build itself is
  unaffected).
- **Derived:** the interpreter is now the piece that decides whether option 1 can
  work at all, and it covers the image without any host-specific code. What it
  does *not* do is execute the Win32/D3D9 environment: `libmain.so` still runs the
  guest natively on x86 through the existing `%fs`-based TEB path, and on arm64
  that path has no equivalent yet (needs the interpreter-driven TEB, import
  thunks and the D3D9 → GLES/Vulkan bridge, each of which already exists as a
  host-side implementation).
- **Inferred / open:** per-frame cost of the interpreter is unmeasured (no
  `guest` phase in `--profile`); the physical phone went unreachable this session
  (`No route to host` on both wireless-adb ports), so arm64 evidence is
  qemu-user, not silicon.

## 316. A8 slice 2: MMX and SSE2 packed integers (2027-01-01)

- **Observed (host build):** `compat/src/guest_x86_decode.cpp` now decodes the
  packed-integer `0F 60`–`0F FE` group in both encodings (no prefix → MMX,
  `66` → XMM), the `0F 71/72/73` shift-by-immediate group, `0F 70`
  `pshufd`/`pshufw`, `0F C4/C5` `pinsrw`/`pextrw`, `0F AE /5,/6,/7` fences and
  `0F 2B`/`0F E7` non-temporal stores. `compat/src/guest_x86_exec.cpp` executes
  them; `compat/include/guest_x86.h` gained `Instruction::mmx`,
  `Instruction::gprOperand`, `Instruction::shiftImmediate`, the `VectorState::mm`
  register file and const accessors for `Vectors()`/`X87()`. Both files compile
  warning-free with `-Wall -Wextra` and `ctest --test-dir build-option-b` stays
  **15/15 green**.
- **Observed (coverage, same `.text`: 5,968,788 B at VMA `0x401000`):**
  `guest_x86_scan` reports 1,694,444 instructions, **1,686,623 executable
  (99.538%)**, 7,821 not executable, 46 undecodable bytes and 218 distinct
  mnemonics — up from 1,686,003 / 99.357% / 163 in §315.
- **Observed (round trip):** `guest_x86_tests --roundtrip` executes all
  1,686,623 with **0 length mismatches** (271,975 traps: 168,114 memory faults,
  94,715 halts, of which the great majority are the image's `INT3` padding).
- **Observed (remaining gaps):** `invalid` 7,313, `x87?` 358, `iret` 51,
  `into` 44, `sse?` 34, `cpuid` 12, `fnstenv` 9. Filtering the sweep to
  everything outside the `0x970000–0x9B0000` data region leaves 2,283 gaps of
  which 1,953 are `invalid`, so the residual instruction gaps in actual code are
  a few hundred (`iret`, `into`, `cpuid`, `cvtps2pd`/`cvtdq2ps`/`cvtpi2ps`,
  `ldmxcsr`). The `invalid` sites inspected are data: `9A` (2,742) is the first
  byte of rel32/table bytes, `0F 0F` (1,265) is the image's alignment fill, and
  the `D4`/`6D`/`6E`/`6F`/`27`/`1E`/`1F`/`62`/`63` runs are ASCII literals and
  jump tables. Bounded to the sites sampled this session, not a proof that no
  `9A` in the image is a real far call.
- **Derived:** MMX is modelled as a separate `mm[8][8]` file rather than aliased
  onto the x87 stack. Real hardware aliases them, so the two models differ only
  for code that mixes x87 and MMX without `emms`; the image's MMX helpers are
  `emms`-delimited, and keeping the files separate keeps `X87State` (which the
  x87 executor uses) out of the packed executor's way. `movntps`/`movntq` store
  like ordinary stores and the fences are no-ops because the interpreter is
  single-threaded and strictly sequential in program order.
- **Observed (arm64):** the same three files built with
  `aarch64-linux-android26-clang++ -O2 -static`, `PT_TLS p_align` patched to 64
  for the host-side `qemu-aarch64` harness: 154/154 assertions pass, the scanner
  prints the identical 99.538%, and the full round-trip sweep reports 0 length
  mismatches.
- **Inferred / open:** the interpreter now covers the packed maths but is still
  not linked into `libmain.so`, so there is no arm64 per-frame measurement; the
  physical phone stayed unreachable this session, so all arm64 evidence is
  qemu-user rather than Snapdragon 870 silicon.

## 317. A8 slice 3: full x87 encodings, control transfers and SSE conversions (2027-01-01)

- **Observed (host build):** `compat/src/guest_x86_decode.cpp` now decodes every
  x87 memory form (`D8`–`DF`, `DecodeX87Memory`) and every x87 register form
  (`D9`/`DA`/`DB`/`DC`/`DD`/`DE`/`DF`, `DecodeX87Register`) — `fcmov*` against
  the integer flags, `fnclex`, `fninit`, `fcompp`, `ftst`, `fxam`, `fprem1`,
  `fxtract`, `frndint`, `fscale`, `fyl2xp1`, `fldl2t`/`fldl2e`/`fldlg2`/
  `fldln2`, the `DA`–`DF` integer-arithmetic groups (`fiadd`…`fidivr`),
  `fbld`/`fbstp`, `fisttp`, `fnsave`/`frstor`/`fldenv`/`fnstenv` — plus the SSE
  conversion forms `0F 2C/2D` (`cvttps2pi`/`cvtps2pi`) and the prefixed
  `0F 5A/5B` (`cvtps2pd`/`cvtpd2ps`/`cvtdq2ps`/`cvtps2dq`/`cvttps2dq`)
  and `0F AE /2,/3` (`ldmxcsr`/`stmxcsr`, backed by a new `VectorState::mxcsr`
  that only has to round-trip: nothing in the interpreter consults its rounding
  or mask bits). `guest_x86_exec.cpp` executes all of them. `IsExecutable` no
  longer denies `iret`, `into`, `cpuid`, `fnstenv`, `fldenv`, `fsave`, `frstor`,
  `fincstp`, `fdecstp`: the deny list is now only `invalid`, `sse?`, `x87?`,
  the port I/O family, `daa`/`das`/`aaa`/`aas`, `fstsw` (the `fstsw ax` form is
  the one implemented), `bswap`, the SSE compare/reciprocal forms and
  `lock`/`prefix`, so the scanner's percentage and the interpreter's capability
  are the same measurement.
- **Derived (x87 destination rule):** in the register forms the `D8` group writes
  `st(0)` and reads `st(i)`, while `DC` and `DE` write `st(i)` and read `st(0)`.
  That is recorded as `Instruction::resultInRm` (true ⇒ `st(i)` is the
  destination) and consumed by the shared `fadd`–`fdivr` executor, rather than
  special-casing opcode bytes.
- **Observed (two interpreter bugs the new tests caught):**
  `kCvtps2pi`/`kCvttps2pi` read their source through the MMX-aware `ReadVector`,
  which followed `Instruction::mmx` into `mm[]` instead of `xmm[]`; and
  `kFadd`–`kFdivr` took the `DC` form's destination from the wrong operand. Both
  are fixed and pinned by assertions.
- **Observed (coverage, same `.text`: 5,968,788 B at VMA `0x401000`):**
  `guest_x86_scan` reports 5,968,742/5,968,788 bytes decoded (**99.999%**),
  1,694,444 instructions, **1,687,101 executable (99.567%)**, 7,343 not
  executable, 46 desynced bytes and **247 distinct mnemonics** — up from
  1,686,623 / 99.538% / 218 in §316.
- **Observed (round trip):** `guest_x86_tests --roundtrip` executes all
  1,687,101 with **0 length mismatches** (272,095 traps: 168,247 memory faults,
  94,721 halts). Unit suite: **206 assertions**, `all guest x86 tests passed`;
  `ctest --test-dir ../build-option-b` **15/15**; all four guest-CPU sources
  compile warning-free under `-Wall -Wextra`.
- **Correction to §316 (observed):** §316 called `0x970000–0x9B2000` a data
  region. It is **code** — a bundled MMX/3DNow! library. Evidence: function
  prologues (`mov edi,edi / push ebp / mov ebp,esp / sub esp,…`), `… femms;
  ret imm16` epilogues, `0F 6F 35 <abs32>` global loads, ordinary 32-bit helpers
  (`0x970202` is `mov eax,ecx` + five zeroed dwords + `ret`) and — decisively —
  53 distinct entry points reached by 146 direct `call`/`jmp` from below
  `0x970000` (engine `0x463798` → `0x963FA3` → `0x970202`, then everything else
  from inside). §316's "`0F 0F` is alignment fill" also holds only for one
  188-byte `0F` run at `0x97E069`; the rest of the `0F 0F` sites are the 3DNow!
  escape.
- **Observed (what is actually left):** counting `0F 0F /r ib` sites whose
  opcode byte is a real AMD 3DNow! opcode gives **967** instructions (`0xB4`
  pfmul ×362, `0x9E` pfadd ×282, `0x9A` pfsub ×87, `0xAE` pfacc ×51, `0xB6`
  pfrcpit2 ×42, `0x96` pfrcp ×23, `0x90` pfcmpge ×22, `0xA6` pfrcpit1 ×17,
  `0x97` pfrsqrt ×14, `0xAA` pfsubr ×13, `0x0D` pi2fd ×11, `0xBB` pswapd ×9,
  `0x1D` pf2id ×8, `0x8E` pfpnacc ×6, `0xA0`/`0xA7` ×6, `0x0C`/`0x8A`/`0x94`/
  `0xA4`/`0xB0` 1–3), plus 109 `0F 0E` `femms`: **1,076** in total, all in that
  tail. The other 298 of the 1,265 `0F 0F`-opening entries carry an opcode byte
  outside the 3DNow! set and are desync debris (the escape currently decodes as
  a 2-byte `invalid`, so the following `modrm`/`ib` are decoded as unrelated
  instructions). Mnemonics were confirmed by encoding `0F 0F C1 <imm8>` for every
  opcode found and reading `objdump`'s output; the counts above are decoder-level,
  not raw byte matches.
- **Observed (data sites, re-checked this session):** all 30 non-`invalid`
  unsupported entries and the 46 undecodable bytes were re-read with their raw
  surroundings. They are 4-byte little-endian offset tables (e.g. `0x49DA31`
  inside `d8 49 00 | 6a d8 49 00 | a7 d8 49 00`, with real code resuming at
  `0x49DA3F: sub esp,0x58`; `0x52B96C` inside `xx 83 52 00`; `0x9AC189` inside
  `xx 6b 9a 00`), the `0F` fill run, or table-adjacent landings (`0x61EDF0`,
  `0x7508AC`). Also confirmed in data: `0x66EE2D`, `0x756B68`, `0x6ADFA1`,
  `0x561C48`, `0x5C0061`. Bounded statement: these are the sites inspected, not
  a proof that no other address in the image is similar.
- **Observed (arm64):** the four guest-CPU sources built with NDK r26
  `aarch64-linux-android21-clang++ -O2 -static` (`PT_TLS p_align` patched to 64
  so the host `qemu-aarch64` accepts the binary) produce identical results:
  unit suite 206 assertions pass, scanner prints the same 1,694,444 / 1,687,101
  / 99.567% / 247 mnemonics, and the full round-trip sweep reports 1,687,101
  executed, 272,095 trapped, 0 length mismatches.
- **Inferred / open:** 3DNow! is only selected if the guest advertises it; this
  core's `cpuid` returns basic leaf 1 with no extended leaves, so a CPU dispatch
  in that library should take its SSE path — inferred from the `cpuid` result,
  not observed at run time. The interpreter is still not linked into
  `libmain.so`, so there is no per-frame cost measurement; the phone stayed
  unreachable this session, so all arm64 evidence is qemu-user, not Snapdragon
  870 silicon.

## 318. A8 slice 4: the 3DNow! family (2027-01-01)

- **Observed (host build):** `0F 0F` is now decoded as an escape: `DecodeTwoByte`
  consumes the ModRM (+SIB/displacement) bytes *first* and then the operation
  selector byte, which is where 3DNow! puts it, so an operand form
  `0F 0F 45 08 9E` (`pfadd mm0, [ebp+8]`) is 5 bytes and a register form is 4.
  `ThreeDNowMnemonic` maps the 24 selectors the image contains and
  `0F 0E` decodes as `femms` (2 bytes, no ModRM). The result sets `mmx = true`
  and `vectorSize = 8`, so the existing MMX `ReadVector`/`WriteVector` path is
  reused without new register plumbing.
- **Observed (undefined selectors):** a byte outside the AMD set still yields a
  4-byte length but `Mnemonic::kInvalid`, so the ~1,200 stray `0F 0F` bytes in
  tables and `0F` fill runs cannot desync the sweep. This is asserted in the
  unit suite (`DecodeOne` returns 4 and `kInvalid`).
- **Observed (semantics, cross-checked against Bochs `bochs_3dnow.cc`, 86Box
  `box3d.h`, QEMU `qemu_ops_sse.h` and the AMD 21928 tables):** `pfadd`/`pfsub`/
  `pfsubr`/`pfmul`, `pfmin`/`pfmax` (plain ordered compare, no NaN
  special-casing), `pfcmpge`/`pfcmpgt`/`pfcmpeq` (all-ones / all-zero lane
  masks), `pfacc`/`pfnacc`/`pfpnacc` (horizontal pair sums/subtractions),
  `pi2fw` (sign-extend two signed words) / `pi2fd`, `pf2iw` (truncate then
  saturate to a signed word *and* sign-extend into the dword) / `pf2id`
  (truncate, saturate to signed dword), `pmulhrw` (`(a*b + 0x8000) >> 16`),
  `pavgusb` (`(a + b + 1) >> 1`), `pswapd`, and `femms` as a no-op (there is no
  MMX state tag in this model, so `emms`/`femms` only have to be legal).
- **Derived (reciprocals):** `pfrcp`/`pfrsqrt` read only the low lane and
  duplicate the result into both, keep the source sign, and map a zero-exponent
  source to the largest normal (`0x7F7FFFFF` / `0xFF7FFFFF`) per AMD table 14,
  with an underflowing reciprocal held at zero; `pfrsqrt` roots the magnitude
  (`|x|`) and re-applies the sign. `PFRCPIT1` the real hardware would refine,
  but these ops return the full IEEE quotient/root instead of a 14–15-bit table
  estimate (the choice QEMU and 86Box make), so `pfrcpit1`/`pfrcpit2` pass the
  second operand through and `pfrsqit1` leaves the destination unchanged. The
  documented AMD sequences still behave correctly: a test runs
  `PFRCP`/`PFRCPIT1`/`PFRCPIT2`/`PFMUL` and checks it yields `a/b` (10/4 = 2.5).
  This is a deliberate accuracy trade-off, recorded here rather than hidden.
- **Observed (coverage, same `.text`: 5,968,788 B at VMA `0x401000`):**
  `guest_x86_scan` reports 5,968,742/5,968,788 bytes decoded (**99.999%**),
  1,692,655 instructions, **1,687,323 executable (99.685%)**, 5,332 not
  executable, 46 desynced bytes, **250 distinct mnemonics** — up from
  1,694,444 / 1,687,101 / 99.567% / 247 in §317. 2,751 3DNow! instructions now
  execute (`pfmul` 1,321, `pfadd` 745, `pfsub` 158, `femms` 129, `pfacc` 99,
  `pfrcpit2` 52, `pfrcp` 33, `pfsubr` 32, `pfrcpit1` 31, `pfcmpge` 25,
  `pfrsqit1` 21, `pfrsqrt` 21, `pswapd` 19, `pi2fd` 17, `pfcmpgt` 15, `pf2id`
  10, `pfpnacc` 9, `pfnacc` 7, `pfcmpeq` 3, `pfmin` 2, `pfmax` 2) — more than
  the 967 §317 predicted only because that count could see at most one
  candidate per 2-byte `invalid` entry.
- **Observed (round trip):** `guest_x86_tests --roundtrip` executes all
  1,687,323 with **0 length mismatches** (271,249 traps: 167,466 memory faults,
  94,704 halts). Unit suite: **254 assertions** (48 new), all pass; `ctest` 15/15
  in `../build-option-b`; the four guest-CPU sources are warning-free under
  `-Wall -Wextra`; `../build-linux` is untouched (`scaffold/CMakeLists.txt` does
  not reference `compat/`).
- **Observed (remaining 5,332 = 0.315%, counted by a throwaway categoriser):**
  5,222 one-byte leads, dominated by bytes that are not code — `9A` far call
  2,808, `D4`/`D5` `aam`/`aad` 321, `27`/`2F`/`37`/`3F` decimal adjust 300,
  `06`/`07`/`0E`/`16`/`17`/`1E`/`1F` push/pop segment 522, `6C`–`6F` 354,
  `E4`–`E7`/`EC`–`EF` port I/O 292, `62`/`63` 186, `8C`/`8E` 104, `C4`/`C5` 64,
  `CA`/`CB` 65, `D6`/`D7` 61, `F1` 45, `EA` 18, `FF`/`FE`/`F6`/`F7` 64, and a
  few x87 escape remnants; 110 two-byte entries, of which 63 are the `0F` fill
  run at `0x97E069` and **30 are real SSE forms still denied on purpose** —
  `F3 0F 52` `rsqrtss` 12, `0F 53` `rcpps` 8, `F3 0F 53` `rcpss` 3,
  `F3 0F E6` `cvtdq2pd` 1, `66 0F C2` packed-double `cmppd` 6. Nothing was
  made "executable" just to raise the number.
- **Observed (arm64):** NDK r26 `-O2 -static` build (`PT_TLS p_align` patched to
  64 for `qemu-aarch64`) passes the 254-assertion suite and reproduces the
  scanner line-for-line (1,692,655 / 1,687,323 / 99.685% / 5,332 / 250) and the
  round-trip (1,687,323 executed, 271,249 trapped, 0 mismatches).
- **Inferred / open:** the next slice is the remaining real forms — full-
  precision `rcpps`/`rcpss`/`rsqrtss`/`rsqrtps` and packed-double compares
  (`cmppd`/`cmpsd` with an imm8 predicate) — after which the residual is data.
  Still open from §317 and unchanged: `FlatMemory` is not a real guest address
  space, the interpreter is not linked into `libmain.so`, and the phone remained
  unreachable, so every arm64 figure above is qemu-user, not Snapdragon 870.
