# Option B: Linux compatibility layer

This tree is a standalone 32-bit Linux compatibility layer for the original
`TOD.exe`: load the Windows PE image, provide the Win32/Direct3D 9 surface it
expects, and execute the original x86 game code natively.

It is deliberately separate from the reimplementation work at the repository
root. On x86-64 Linux no CPU recompiler is needed for the original 32-bit x86
code; the missing piece is a PE loader and the Windows API surface.

## Current state

`tod_compat` currently:

- reads a PE32 image, validates headers and maps sections;
- enumerates imports and base relocations;
- maps the image at its preferred base (`0x400000`) and patches the IAT: every
  import resolves to an implemented Win32 shim or to a logging trap stub;
- installs a Windows TEB/PEB on `%fs` (SEH chain at `fs:0`, self at `fs:0x18`,
  PEB at `fs:0x30`), and gives every thread created through `CreateThread` its
  own TEB/selector (the Linux TLS remains on `%gs`);
- jumps to the PE entry point (`0x005536C0` in `TOD-GOG.exe`) and runs the
  original MSVC CRT startup and the engine's early initialisation.

The original code runs the CRT startup, initialises DirectInput, DirectSound,
the D3D9 device and the DieselPower audio plugin
(`DieselPowerImplementation.dll`), spins up the engine's worker threads, loads
the `OverdoseIntro` scene from the `.naz` archives, compiles the script
database, and enters the engine's main loop (each frame increments
`Scene::NewFrameNumber` and calls `IDirect3DDevice9::Present`).

The compatibility layer now includes:

- **Threads and synchronisation:** `CreateThread`, `GetExitCodeThread`,
  `GetCurrentThreadId`, `SuspendThread`/`ResumeThread`, events
  (`CreateEventA`, `OpenEventA`, `SetEvent`, `ResetEvent`), semaphores
  (`CreateSemaphoreA`, `ReleaseSemaphore`) and `WaitForSingleObject`/
  `WaitForMultipleObjects`, backed by pthreads/pthread condition variables with
  a per-thread Windows TEB.
- **Bink Video:** real decoding through FFmpeg's Bink demuxer/decoder
  (`binkvideo`, `binkaudio_dct`/`binkaudio_rdft`). A custom `AVIOContext` reads
  from the Win32 file handle (including streams positioned inside a `.naz`
  archive), bounding the stream with the Bink header's file-size field. Called
  functions (`BinkOpen`, `BinkClose`, `BinkDoFrame`, `BinkNextFrame`,
  `BinkWait`, `BinkCopyToBuffer`, `BinkGetError`) implement real-time frame
  pacing based on the stream frame rate, so cutscenes advance naturally.
- **Display backend:** an SDL2 window/renderer/texture (`"Total Overdose"`,
  streaming ARGB8888 texture) presents the current D3D9 render target.
- **Input:** SDL2 keyboard and mouse events are pumped during presentation and
  exposed through the DirectInput 8 shims. Keyboard state follows DirectInput
  semantics (256-byte `DIK_*` state with `0x80` for held keys; buffered
  events carry bit 0 for press and bit 1 for release), mouse state provides
  `lX`/`lY`/`lZ` deltas and four buttons, and `GetDeviceState`/`GetDeviceData`
  match the devices the game creates (`GUID_SysKeyboard` =
  256 bytes/1 object, `GUID_SysMouse` = 20 bytes/7 objects). With this input
  path the title screen's "PRESS ENTER TO START" advances to the main menu, the
  first mission (`MM010_ErnestoCruz`, map `MAINMAP_Map09_Jungle`) loads and
  renders, and in-mission input is consumed: `W` is delivered as `DIK_W`,
  mouse motion turns the camera, `[Mouse 1]` fires (and completes the fire
  tutorial prompt), and `Space` skips the tutorial (see the observed flow in
  the `TOD_COMPAT_INPUT_TRACE` output below).
- **Software Direct3D 9 rendering:** the device records render state, texture
  stages, sampler state, transforms, vertex/index streams, render targets,
  viewports and scissor rectangles, and rasterizes triangles and lines into
  CPU-side surfaces. It supports the common fixed-function pipeline
  (textured/untextured draws, diffuse modulation, alpha test, alpha blending,
  depth buffers, render targets) across A8R8G8B8, X8R8G8B8, R8G8B8, 16-bit
  formats, A8/P8 and DXT1-DXT5 textures, plus texture/surface lock, update,
  copy and fill operations. A specialized inner loop handles the common 2D
  movie/UI cases.
- **File system:** `CreateFileA/W`, `ReadFile`, `WriteFile`, `SetFilePointer`,
  `GetFileSize`, `CloseHandle`, and real `FindFirstFileA`/`FindNextFileA`/
  `FindClose` over POSIX directories/`stat` (timestamps are returned as real
  `FILETIME` values).

`./build-option-b/tod_compat --run /path/to/TOD.exe` reports the first
unimplemented import as `unimplemented import: <module>!<symbol> (index N)` and
exits with status 127.

Implemented shim families: version/last-error/module lookup, heap, critical
sections, TLS, standard handles and console I/O, command line and environment,
string conversion/classification, process/time, thread and synchronisation
objects, PSAPI, Windows registry, window classes/windows/message pump,
GDI/USER32 helpers, file I/O and directory enumeration, dynamic PE32 DLL
loading (`LoadLibraryA`/`GetProcAddress`/`GetModuleHandleA`), DirectInput 8,
DirectSound 8, Direct3D 9 (software rasterizer with SDL2 presentation), and
Bink Video (FFmpeg-backed decoding). See `compat/src/win32_shims.cpp`,
`compat/src/dinput_shims.cpp`, `compat/src/dsound_shims.cpp`,
`compat/src/d3d9_shims.cpp` and `compat/src/bink_shims.cpp` for the exact list.

## Environment variables

- `TOD_COMPAT_DEBUG_OUTPUT=1` — write `OutputDebugStringA` messages to stderr.
  By default they are only written when a debugger is attached (matching
  Windows); set to `0` to force them off.
- `TOD_COMPAT_D3D9_TRACE=1` — log D3D9 device/state/draw calls to stderr.
- `TOD_COMPAT_SCREENSHOT_DIR=<dir>` — save each presented frame as a PPM
  (`frame-NNNN.ppm`) in this directory.
- `TOD_COMPAT_SCREENSHOT_EVERY=<n>` — screenshot every `n` presents
  (present numbers are 0-based; present 0 is the first).
- `TOD_COMPAT_SCREENSHOT_FIRST=1` — also save a screenshot on the first present.
- `TOD_COMPAT_BINK_FAST=1` — disable Bink real-time frame pacing (useful for
  fast-forwarding cutscenes in automated runs; unset/`0` keeps natural pacing).
- `TOD_COMPAT_DISABLE_DISPLAY=1` — skip SDL window creation and presentation.
- `TOD_COMPAT_INPUT_TRACE=1` — log SDL key, mouse motion, mouse button and
  wheel events (including mapped DirectInput `DIK_*` codes) to stderr, plus
  the events delivered to the game through `IDirectInputDevice8A`:
  `dinput: keyboard GetDeviceData[...]`, `dinput: mouse GetDeviceData[...]`
  and `dinput: mouse GetDeviceState dx=... dy=... buttons=...`.

## Build

The layer is 32-bit because the original image and its pointers are 32-bit.

```bash
cmake -S compat -B build-option-b -G Ninja
cmake --build build-option-b
```

Prerequisites: `cmake`, `ninja-build`, `pkg-config`, `g++-multilib`,
32-bit SDL2 development files (`libsdl2-dev:i386`) and 32-bit FFmpeg
development files (`libavformat-dev:i386`, `libavcodec-dev:i386`,
`libswscale-dev:i386`, `libavutil-dev:i386`).

The compiler options are `-m32 -msse2 -mfpmath=sse -O3 -Wall -Wextra
-Wpedantic`. Windows code only guarantees 4-byte stack alignment, so every
stdcall/cdecl shim uses `COMPAT_ALIGNED_STACK` (`force_align_arg_pointer`, see
`compat/include/stack_align.h`) before calling into SSE-using Linux libraries.

## Run

```bash
./build-option-b/tod_compat /path/to/TOD.exe          # inspect the image
./build-option-b/tod_compat --run /path/to/TOD.exe    # execute it
```

For headless/automated runs:

```bash
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  TOD_COMPAT_SCREENSHOT_DIR=/tmp/shots TOD_COMPAT_SCREENSHOT_EVERY=150 \
  ./build-option-b/tod_compat --run /path/to/TOD-GOG.exe
```

Use a copy of the game that you own. Game binaries and data are never
committed to this repository.

## Design notes

- The PE image is kept in an image-shaped buffer indexed by RVA.
- Relocations are applied through an explicit load base; the current tool uses
  the preferred base, so the pass validates and counts them without changing
  bytes.
- Imports are recorded as `{module, symbol or ordinal}` for the shim registry.
- The Windows TEB is addressed through `%fs` via `set_thread_area`; each
  `CreateThread` worker allocates its own TEB page and selector so `fs:0x18`,
  `fs:0x24` and `fs:0x30` are valid for the game's own thread code.
- The existing reimplementation research in this repository is preserved; this
  is an additional compatibility-layer target, not a replacement commit.
