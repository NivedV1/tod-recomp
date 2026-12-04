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
- Unknown: the loader has not yet been exercised natively on a local `.main`
  block. `KapowEngineClass::Init` remains unported, so there is no integrated
  scene-load path to validate yet.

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
- Verification: `cmake --build ../build-linux` completed all 140 build steps;
  the local tree now contains 168 object files. No runtime tests were run.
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
- Limitation: the bridge does not execute `FrameBuffer` command lists, draw
  game meshes, or implement effects/screenshot capture. The current
  `GfxInternal::Render` only clears and presents. It is a linkable porting layer,
  not a playable renderer.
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
