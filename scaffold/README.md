# Linux build scaffold (step 2 of `LINUX_PORT_STEPS.md`)

This directory contains the files needed to start compiling `TOD_tools`
natively. They are kept here as research artifacts; the live copies are applied
to `../TOD_tools/` locally (that public source tree is not committed to this
repo).

## Files

- `CMakeLists.txt` → copy to `TOD_tools/CMakeLists.txt`
- `cmake/linux_core_sources.cmake` → copy to `TOD_tools/cmake/linux_core_sources.cmake`
- `stdafx_linux.h` → copy to `TOD_tools/TOD1/stdafx_linux.h`
- `sal.h` → copy to `TOD_tools/TOD1/sal.h` (DirectXMath compatibility)
- `windef.h` → copy to `TOD_tools/TOD1/windef.h` (shim for `Platform.h`)
- `platform/linux/` → copy to `TOD_tools/platform/linux/`; also copy
  `File_Linux.cpp`, `FileBuffer_Linux.cpp` and `Timer_Linux.cpp` into
  `TOD_tools/TOD1/`
- `patches/linux-adaptations.patch` → applied to a fresh `TOD_tools` clone by CI
- `linux-build.yml.example` → copy to `.github/workflows/linux-build.yml` to
  enable CI (the current GitHub OAuth token lacks the `workflow` scope)

Applying the scaffold also makes three small edits to
`TOD_tools/TOD1/stdafx.h`:

1. `#include "stdafx_linux.h"` when `PLATFORM_LINUX` is defined, otherwise the
   original Win32/DX9 includes.
2. `ASSERT_CLASS_SIZE` becomes a no-op on Linux until struct layouts match.
3. The Windows-only `nop()`/`hook()` helpers are compiled out.

## Build

```bash
sudo apt-get install -y cmake ninja-build g++-multilib
cd TOD_tools
cmake -S . -B ../build-linux -G Ninja
cmake --build ../build-linux
```

The build is forced to **32-bit** (`-m32`) because the decompiled code stores
pointers in `uint32_t` and relies on Win32 struct sizes. `-fpermissive` is used
temporarily for pointer truncation in allocator code; these are real porting
bugs to fix rather than permanent settings.

## First target

`tod_core` is an OBJECT library of **116 sources**: allocators, string/type
containers, assets/entities, logging, decals, fonts, effects, memory manager,
animation, characters, vehicles, save points, script threads/database, the
virtual HUD and game-facing sound/control classes. It does **not** include
`Platform.cpp`, `File.cpp`, `GfxInternal*.cpp`, the local `GfxInternal_OGL.cpp`
shim (built in the gfx target), the original DInput `InputKeyboard.cpp`
(replaced by `InputKeyboard_Linux.cpp`) or any DirectX implementation.

Result: 116 core object files (167 total with shims and smoke tests) compile on
Linux with no Windows headers and no DirectX SDK. Two classified-neutral
candidates are intentionally excluded; the game-facing sound/control classes
compile with placeholder COM types and are not functional ports.

Local source patches applied while growing the target (each is a real porting
fix, not a workaround to keep hidden):

- `TOD1/Types.h` — `Quaternion(XMVECTOR)` uses `reinterpret_cast<const float*>`
      on Linux because GCC's `XMVECTOR` is `__m128` without the MSVC
      `m128_f32` union; also fixed a pre-existing `a`/`w` typo in `Inverse()`.
- `TOD1/Globals.h` — MSVC inline assembly in `IsSSESupported()` returns `true`
      on Linux; `__cdecl` function pointer and `__declspec(selectany)` static
      are guarded.
- `TOD1/Node.h`, `ModelAsset.h`, `GfxInternal_Dx9.h` — Windows-style
      `directxmath\include\DirectXMath.h` paths changed to forward slashes.
- 21 `TOD1` headers/sources — `float_t` → `float` in 193 places. MSVC's
      `float_t` is `float`; GCC's is `double` here, which silently changed
      class layouts. This is an ABI fix, not a gameplay change.
- `TOD1/MemoryCards.cpp` — `args = false` → `*args = false`, confirmed by REA
      pseudocode for `0x9287e0`.
- `TOD1/AssetManager.cpp` — MSVC `byte` → `uint8_t`, added `<algorithm>`,
      iterator bound by value.
- `TOD1/ScriptDatabase.h` — PC platform constants also defined for Linux.
- `scaffold/stdafx_linux.h` (copied, not patched) — `_stricmp` and `strncpy_s`
      shims for MSVC CRT calls.

Two untracked shims are copied by CI rather than patched into upstream files:
`scaffold/thirdparty/ogg/config_types.h` supplies the generated header missing
from the bundled libogg, and `stdafx_linux.h` forwards `OutputDebugString` to
the engine's `debug()` logger.

## Classification

`tools/classify_sources.py` produced `source_groups.json`:

| Group | `.cpp` files |
| --- | ---: |
| `neutral_candidate` | 118 |
| `d3d9` | 27 |
| `win32` | 5 |
| `dinput_dsound` | 2 |
| `opengl` | 0 |

These are keyword-based estimates, not proof a file compiles. The next step is
to grow `tod_core` file by file until the platform-neutral subset is complete,
then add `tod_platform` (SDL2 + POSIX `File`) and `tod_gfx_opengl`.

## Step 3: native platform layer

- `Platform_Linux` wraps SDL2 window creation, event polling, title changes,
  XDG config path and keyboard state. It deliberately does not emulate
  `HWND`/`WindowProc`.
- `main_linux.cpp` is a smoke test: it opens a window, prints the config path
  and exits on quit/Escape/Q.
- `File_Linux.cpp` implements the `FileBufferImpl` static POSIX helpers
  (`stat`, `open`, `opendir`, `rename`, `unlink`, `statvfs`) used by game code.
- `Platform_Engine_Linux.cpp` implements the original `Platform` class API
  (`QuitGame`, `ProcessMessages`, window/title/cursor helpers, language
  detection, message boxes) by delegating to `Platform_Linux`.
- `FileBuffer_Linux.cpp` implements the buffered I/O path (`CreateFile_`,
  `ReadBlock`, `Read`, `WriteBuffer`, `Seek`, `FlushAndClose`) with POSIX fd.
- Loose-file reads resolve names against the working and game directories.
  Byte reads, bulk reads, and seeks share one logical position. Text reads
  translate CRLF and retain the position in bytes on disk. The Linux reader
  also handles a file opened on descriptor zero.
- Static Windows reference checks show that `GetPosition` (`0x436df0`)
  returns the stored position and `ReadBlock` (`0x4370c0`) refills the
  128 KiB buffer when exhausted. The local 32-bit regression check covered
  path lookup, mixed reads, seeks, EOF, CRLF, and writes.
- The Linux `FileBuffer` wrapper mounts stored `.naz` entries with `OpenZip`
  or `ReadZipDirectories` and looks them up by name. Each open entry has a
  position relative to its payload and a read limit at the end of that
  payload. The Windows wrapper at `0x417980` also checks the entry size before
  reading. The index layout comes from the converter analysis documented in
  `NAZ_FORMAT.md`.
- A 32-bit local check mounted a synthetic archive and the local
  `uk_sounds.naz`, and read a stored Ogg entry through the original
  `FileBuffer` interface. Standard ZIP support and localized archive
  selection remain open.
- `tod_timer` provides the original `Timer` API on Linux. Run `timer_smoke`
  to check elapsed-time units and x86 cycle calibration.
- CMake targets: `tod_platform` (OBJECT), `tod_core` (OBJECT) and `tod_smoke`
  (executable); a clean build produces 79 object files.
- 32-bit SDL2 is required: install `libsdl2-dev:i386` and use
  `i686-linux-gnu-pkg-config`.
- Headless CI uses `SDL_VIDEODRIVER=dummy`; the smoke test then skips the GL
  context and still verifies window/config/event plumbing.

## Step 4: OpenGL backend (started)

- `gfx/GfxInternal_OGL.h/.cpp` replace the 3-line stub with a real SDL2/OpenGL
  backend: window + GL context creation, FSAA attributes, clear colour,
  `glClear`, `glViewport` and buffer swap.
- `gfx/main_gfx_linux.cpp` is a rendering smoke test: animated clear colour,
  exits on quit/Escape/Q.
- CMake targets: `tod_gfx_opengl` (OBJECT) and `gfx_smoke` (executable), linked
  against SDL2 and GL via `i686-linux-gnu-pkg-config`.
- `Texture_OGL` wraps `glGenTextures`/`glTexImage2D`; `MeshBuffer_OGL` wraps
  interleaved vertex/index buffers (`glGenBuffers`, `glDrawElements`).
  `GfxInternal_OGL` also maps D3D9 render states (Z test/write, alpha blend,
  culling, lighting, wireframe), fog, alpha test/threshold, Z bias, mip/filter
  state, flag-based `Clear`, `BeginScene`/`Present` and line/triangle/quad
  primitives. `VirtualHud` reads `m_ViewportResolution` from the GL backend on
  Linux. The separate `GfxInternal_Engine_Linux.cpp` wrapper forwards supported
  state, clear, viewport and present calls. Framebuffer command execution,
  game mesh rendering, effects and shaders remain unmapped.
- `gfx_smoke` now uploads a checkerboard texture, draws a VBO quad and an
  immediate-mode triangle.
- This is **not** the full renderer: framebuffers, effects, shaders and the
  complete `GfxInternal` engine-facing API still need to be mapped against the
  validated D3D9 functions in `SOURCE_BINARY_MAP.md`.

## Step 5: SDL2 audio and input (started)

- `audio/Audio_Linux.h/.cpp` opens an SDL2 audio device, generates a tone and
  mixes multiple PCM voices with per-voice volume and pan (`AddVoice`,
  `LoadPCM`); `audio_smoke.cpp` and `pcm_smoke.cpp` verify the device.
- `audio/AudioStream_Linux.h/.cpp` decodes WAV/OGG with FFmpeg and
  `libswresample` into 44.1 kHz stereo PCM voices; `stream_smoke.cpp` plays two
  panned streams at once. It uses `AVChannelLayout`/`swr_alloc_set_opts2` so it
  builds with both FFmpeg 6 and 8. 3D position and pitch are not implemented.
- `input/InputKeyboard_Linux.cpp` and `InputMouse_Linux.cpp` implement the
  original `Input::Keyboard`/`Input::Mouse` APIs using SDL keyboard and mouse
  state; DInput interface pointers are placeholder `void*` values.
- `input/InputGamepad_Linux.cpp` wraps `SDL_GameController`; `gamepad_smoke`
  verifies clean startup with no controllers attached.
- `stdafx_linux.h` supplies placeholder DirectSound types and no-op semaphore
  calls so the game-facing sound classes parse. These are **not functional**:
  `SoundFile`, `SoundAsset`, `SoundEmitter`, `SoundSlot`, `StreamedWAV` and
  `SceneSaveLoad` compile but produce no sound.
- CMake targets `tod_audio`, `tod_input` (OBJECT), `audio_smoke`, `pcm_smoke`,
  `stream_smoke` and `gamepad_smoke`.
- The game-facing `StreamedSoundBuffer` and Diesel Power paths are not ported
  yet; these are only the device/input layers.

## Step 6: FFmpeg video (started)

- `video/Video_Linux.h/.cpp` opens a media file with `avformat_open_input`,
  decodes frames with `avcodec_send_packet`/`avcodec_receive_frame`, and
  converts them to RGBA with `sws_scale` for upload to `Texture_OGL`.
  FFmpeg's `binkvideo` decoder is available in the installed libraries.
- `video/video_smoke.cpp` decodes every frame of a file and reports the count.
- `Texture_OGL::UpdateRGBA` uploads decoded frames; `MoviePlayer_Linux` ties
  `Video_Linux` to the texture, and `movie_smoke` renders the decoded clip on
  an offscreen GL context.
- `tod_native --intro` plays the initial 112-second cutscene and its Ogg
  soundtrack directly from `videos00.naz` and `sounds.naz`; press Escape to
  stop it early. Run from the game directory or pass `--game-dir`.
- CMake targets `tod_video` (OBJECT), `video_smoke` and `movie_smoke`, linked
  against SDL2, GL, `libavcodec`, `libavformat`, `libavutil` and `libswscale`.
- `binkw32.dll` imports in the game's `MoviePlayer` still need replacing;
  the standalone intro path is a Linux adapter and does not fix scene loading.

## Step 8: native entry point

- `platform/linux/main_native.cpp` is the native replacement for
  `TOD1/Platform.cpp::WinMain`. It initialises and calibrates the timer, sets
  the command line, resolves `/proc/self/exe`, and runs an SDL2 event loop
  through `Platform_Linux`.
- At startup, `tod_native` mounts the default archives from the original
  `Script::Filesystem` list: `blocks.naz`, `sounds.naz`, `videos00.naz`, and
  `videos01.naz`. Run it from the game directory, from the parent of the
  disc layout, or with `--game-dir "/path/to/game files"`. With an explicit
  directory, archive lookup uses that directory.
- Run `tod_native --game-dir "/path/to/game files" --intro` to open the
  initial cutscene in a 640x360 SDL/OpenGL window with its soundtrack. This
  standalone playback bypasses the currently failing engine scene loader.
- Add `--check-asset "path/inside/archive"` to run the same mount sequence,
  open the named file through `FileBuffer`, and check that its first byte
  can be read when it has data. It reports the source and size and exits
  before opening a window.
- `platform/linux/Debug_Linux.cpp` implements `debug()` on stderr, while
  `tod_core` supplies the engine's `LogDump` methods. `Globals.h` declares
  `Utils::UniqueId::Instance` as an inline variable to avoid duplicate symbols
  when the allocator support sources are linked into `tod_native`.
- `tod_native` links `tod_engine_init` and `tod_engine_scene` alongside
  `tod_core` and the Linux adapters. It requires 32-bit zlib and
  libvorbisfile in addition to SDL2 and OpenGL. Run `tod_native --engine`
  with an OpenGL-capable SDL driver to exercise `InitialiseGame`.

## Known shim limitations

- DirectSound/DirectInput types are placeholders; no COM sound or DInput
  device is emulated. The working paths are `Audio_Linux`/SDL2.
- `OpenEvent`/`CloseHandle`/`GetCurrentProcessId` are no-op stubs; Windows
  named-event semantics are not reproduced.
- `CRITICAL_SECTION`, `ULARGE_INTEGER`, `MEMORYSTATUSEX` are dummy types.
- `GlobalMemoryStatusEx` reports zero memory; `FormatMessage` returns empty.
- `strcpy_s`/`strcat_s`/`sprintf_s` are thin wrappers.
- Aligned allocation maps to `posix_memalign`.
- D3D handle types (`LPDIRECT3DTEXTURE9`, `D3DFORMAT`, etc.) are placeholders
  so headers can parse; they are not usable renderers.
- `sal.h` provides empty SAL annotations and GCC equivalents for
  `__declspec(align/selectany/deprecated)`.
- `ZeroMemory` and `ARRAYSIZE` are simple macro equivalents.
- `ASSERT_CLASS_SIZE` is disabled; re-enable once layouts are reconciled.

Each of these is a deliberate placeholder to be replaced with real Linux
implementations in steps 3–5.
