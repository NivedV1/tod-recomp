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
  pacing based on the stream frame rate. When rendering falls behind, the
  decoder consumes intervening frames without presenting them, so the movie
  timeline catches up to the separately streamed soundtrack.
- **Display backend:** an SDL2 window (`"Total Overdose"`) presents the
  current D3D9 render target through a selectable present backend: the
  original SDL2 renderer/streaming-texture path (`software`), an OpenGL
  presenter (`opengl`) or a Vulkan presenter (`vulkan`). With the OpenGL or
  Vulkan backend, D3D9 draws are also executed on the GPU (see "GPU draw
  path" below). See "Present backends" below.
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
  mouse motion turns the camera, and `[Mouse 1]` delivers
  `Control::GetStateInfo MOUSE_BUTTON[0] pressed=1` and causes the player to
  fire (`Bullet::Shoot_Impl`). The tutorial prompt shown at mission start
  (`Press [Mouse 1] to fire weapon / Use the mouse to look around / Press
  [Space] to skip`) is a collision-triggered hint page. In a visual trace,
  the prompt was drawn while the mission was in its initial paused state and
  was gone as soon as gameplay resumed (before any player shot); its text box
  slots remained 8/68 and firing then worked. A manual playthrough also
  continued to the warehouse after the prompt cleared (reported by the user).
  `Space` (delivered as `DIK_SPACE`) did not change its text box slot in the
  observed run. See "Tutorial prompt investigation" below.
  While the game requests cursor capture (`ClipCursor` with a non-null rect,
  called by `Platform::SetCursorReleased(false)`), the SDL2 window enables
  relative mouse mode: the cursor is hidden and DirectInput `lX`/`lY` deltas
  are unbounded, so mouselook can turn a full 360 degrees instead of stopping
  when the pointer reaches the window or screen edge. Focus loss releases the
  mouse, regaining focus recaptures it, and `ClipCursor(NULL)` releases it.
- **Audio:** DirectSound 8 buffers are mixed by a software mixer
  (`compat/include/audio_mixer.h`, `compat/src/audio_mixer.cpp`) into an SDL2
  audio device (44.1 kHz stereo S16, 1024-sample callback). `Lock`/`Unlock`
  (including `DSBLOCK_ENTIREBUFFER`), `Play` (with looping), `Stop`,
  `SetCurrentPosition`, `GetCurrentPosition`, `GetStatus`, `SetVolume`,
  `SetPan`, `SetFrequency`, `GetFormat` and `SetFormat` are implemented. Both
  the engine's streamed buffers and the buffers created by
  `DieselPowerImplementation.dll` are played through this mixer.
  `GetCurrentPosition` interpolates the play/write cursor smoothly between
  mixer callbacks (using the monotonic clock), so the game's streamed
  music/cutscene buffers advance at 1x playback speed instead of at the
  frame/update rate. The device is
  opened lazily on the first non-primary `Play`; if no audio device is
  available the error is logged once and a silent fallback clock thread mixes
  into a scratch buffer at the same 1024-frame/44.1 kHz cadence, so buffer
  cursors, loop wraps and end-of-stream flags keep advancing while the game
  runs without sound. `SDL_AUDIODRIVER=disk` with
  `SDL_DISKAUDIOFILE=/path/out.raw` captures the mixed PCM for testing.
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
  `FILETIME` values). `SHGetFolderPathA` maps Windows CSIDL folders to real
  host directories (`CSIDL_PERSONAL` -> `$HOME/Documents`), so the game's
  profile and save games are written under `$HOME/Documents/Total Overdose/`
  instead of an unmappable `C:\Documents and Settings\...` path
  (`compat/include/win32_paths.h`).

`./build-option-b/tod_compat --run /path/to/TOD.exe` reports the first
unimplemented import as `unimplemented import: <module>!<symbol> (index N)` and
exits with status 127.

Implemented shim families: version/last-error/module lookup, heap, critical
sections, TLS, standard handles and console I/O, command line and environment,
string conversion/classification, process/time, thread and synchronisation
objects, PSAPI, Windows registry, window classes/windows/message pump,
GDI/USER32 helpers, file I/O and directory enumeration, dynamic PE32 DLL
loading (`LoadLibraryA`/`GetProcAddress`/`GetModuleHandleA`), DirectInput 8,
DirectSound 8 (software mixer to an SDL2 audio device), Direct3D 9 (software
rasterizer plus OpenGL and Vulkan GPU draw paths, with selectable
software/OpenGL/Vulkan presentation), and Bink Video (FFmpeg-backed
decoding). See `compat/src/win32_shims.cpp`, `compat/src/dinput_shims.cpp`,
`compat/src/dsound_shims.cpp`, `compat/src/audio_mixer.cpp`,
`compat/src/sdl_input.cpp`, `compat/src/d3d9_shims.cpp` and
`compat/src/bink_shims.cpp` for the exact list.

## Environment variables

These are all the environment variables read by `tod_compat`. Command-line
options take precedence where noted (`--renderer` overrides
`TOD_COMPAT_RENDERER`; `--show-fps` and `TOD_COMPAT_SHOW_FPS` are ORed).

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
- `TOD_COMPAT_AUDIO_TRACE=1` — log the interval, min, max and average between
  audio mixer callbacks (`audio: callback n=...`), equivalent to
  `--audio-trace`.
- `TOD_COMPAT_AUDIO_DRIVER=<name>` — force an SDL audio backend for the mixer
  (e.g. `dummy`, `aaudio`, `opensles`, or a nonexistent name to exercise the
  silent fallback), equivalent to `--audio-driver NAME`.
- `TOD_COMPAT_INPUT_TRACE=1` — log SDL key, mouse motion, mouse button and
  wheel events (including mapped DirectInput `DIK_*` codes) to stderr, plus
  the events delivered to the game through `IDirectInputDevice8A`:
  `dinput: keyboard GetDeviceData[...]`, `dinput: mouse GetDeviceData[...]`
  and `dinput: mouse GetDeviceState dx=... dy=... buttons=...`. Also logs
  `input: relative mouse capture enabled` when the window enters relative
  mouse mode.
- `TOD_COMPAT_SHOW_FPS=1` — draw a real-time FPS counter (`FPS: 123.4`)
  in the top-left corner of the presented frame and log the averaged frame
  rate to stderr about once per second as
  `compat: [<epoch>] fps: ...`. The overlay uses a built-in 5x7 bitmap
  font, is applied at present time on a scratch copy (so the game's render
  target is left untouched), and also works with `TOD_COMPAT_SKIP_RASTER=1`
  or headless runs (`TOD_COMPAT_DISABLE_DISPLAY=1` still logs to stderr).
  Equivalent to the `--show-fps` command-line flag; either source enables it.
- `TOD_COMPAT_RENDERER=<name>` — select the present backend when no
  `--renderer` option is given: `auto` (default), `software` (aliases `sdl`,
  `sdl2`), `opengl` (alias `gl`) or `vulkan` (alias `vk`), case-insensitive.
  An invalid value is reported and the run falls back to `auto`.
- `TOD_COMPAT_SKIP_RASTER=1` — make `DrawPrimitives` return immediately
  without rasterizing. The game logic, input, script and audio still run, so
  this is useful for fast logic/trace runs; frames are blank. Do not combine
  with presentation checks that need the rendered scene.
- `TOD_COMPAT_NO_GPU_DRAW=1` — keep the selected present backend (for
  example `opengl`) but force all D3D9 draws through the CPU software
  rasterizer. Useful for A/B measurements of the GPU draw path.
- `TOD_COMPAT_GAME_TRACE=1` — install optional inline hooks into the loaded
  game image and log:
  - `TextBox::SetText` (`game: [<epoch>] TextBox::SetText 0x... (caller
    0x...): "old" -> "new"`);
  - `TextBox::SetTextSlotIndex` (`game: [<epoch>] TextBox::SetTextSlotIndex
    0x... (caller 0x...): slot=N`);
  - `Control::GetStateInfo` for `MOUSE_BUTTON` controls
    (`game: [<epoch>] Control::GetStateInfo MOUSE_BUTTON[k] node=0x...
    pressure=... pressed=... released=...`);
  - `Node::CallPropertySetter` for properties `0x7C9` and `0x5B3`-`0x5BF`;
  - `Node::TriggerScript` and `Node::TriggerGlobalScript` for script IDs
    `>= 0x100` (with node name and the three words at the params pointer);
  - `Bullet::Shoot_Impl` (`game: [<epoch>] Bullet::Shoot_Impl #n self=0x...
    spread=... speed=... start=(...) dir=(...)`);
  - DirectSound `IDirectSoundBuffer8::Play` (`dsound: [<epoch>] Play
    self=... bytes=... rate=... ch=... bits=...`).
  Hooks are installed by `compat/src/game_trace.cpp` using the trampoline
  helper in `compat/src/inline_hook.cpp` (`push imm32; ret` 6-byte absolute
  jump plus an executable trampoline that executes the stolen prologue
  bytes).

## Stability fixes (2026-12-24)

- Virtual memory reservations remain owned during decommit and recommit,
  matching the audio plugin's small-block allocator requirements.
- `CreateFileA` respects creation dispositions so reopening a save slot to
  write its checksum preserves the previously written payload.
- Regression coverage is included in CTest. Extended gameplay and in-game
  save/load verification remain open (see PORT_NOTES section 303).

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

### Command-line options

`tod_compat` accepts the following options, in any order, followed by exactly
one path to the Windows executable:

| Option | Argument | Description |
| --- | --- | --- |
| `--run` | none | Execute the loaded image. Without `--run` the layer only loads, relocates and prints image/import information, then exits. Required to start the game. |
| `--show-fps` | none | Enable the FPS overlay (`FPS: 123.4`) and the once-per-second `compat: [<epoch>] fps: ...` stderr log. Equivalent to `TOD_COMPAT_SHOW_FPS=1`; either source enables it. |
| `--renderer <name>` or `--renderer=<name>` | `auto` (default), `software` (aliases `sdl`, `sdl2`), `opengl` (alias `gl`), `vulkan` (alias `vk`); case-insensitive | Select the present backend and, for `opengl`/`vulkan`, the GPU draw path. Overrides `TOD_COMPAT_RENDERER`. If omitted, `TOD_COMPAT_RENDERER` is used; otherwise `auto`. Invalid values print an error and exit with status 2. |
| `--resolution=WIDTHxHEIGHT` | see the list below | Override the launch resolution. Must use a lowercase `x` and match one of the supported modes exactly. Rejected values exit with status 2. Omit the option to use the game's normal resolution handling (800x600 default, changeable in SETTINGS). |
| `--fullscreen` | none | Create the SDL window in borderless fullscreen desktop mode (`SDL_WINDOW_FULLSCREEN_DESKTOP`) instead of the default resizable window. The internal render resolution still comes from the game/`--resolution`, scaled to fill the display. Omit for windowed mode. |
| `--mission=NAME\|INDEX` | a mission name (case-insensitive) or a decimal `Start_Mission` index | Load that mission directly when its start script runs instead of following the New Game tutorial/next-mission sequence. Invalid values exit with status 2. Omit the option for normal New Game/load-game behavior. |
| `--audio-trace` | none | Log the interval, min, max and average between audio mixer callbacks (`audio: callback n=...`) to measure device jitter. |
| `--audio-driver NAME` or `--audio-driver=NAME` | SDL audio backend name | Force an SDL audio backend (e.g. `dummy`, `aaudio`, `opensles`, or a nonexistent name to exercise the silent fallback). Overrides any `SDL_AUDIODRIVER` hint for the mixer's SDL_InitSubSystem. |
| `<TOD.exe>` | path (required, exactly one positional argument) | The Windows PE32 image to load and run, for example `/path/to/TOD-GOG.exe` or `../unpacked_no_dvd/TOD_full.exe`. A missing image path or more than one positional argument prints the usage line and exits with status 2; an unreadable image path reports `load failed` and exits with status 1. |

Examples:

```bash
./build-option-b/tod_compat /path/to/TOD.exe          # inspect the image
./build-option-b/tod_compat --run /path/to/TOD.exe    # execute it
./build-option-b/tod_compat --run --show-fps /path/to/TOD.exe  # with FPS overlay
./build-option-b/tod_compat --run --renderer=opengl /path/to/TOD.exe
./build-option-b/tod_compat --run --renderer=vulkan /path/to/TOD.exe
./build-option-b/tod_compat --run --renderer=opengl \
  --resolution=1366x768 --mission=MM020_ContactMarco /path/to/TOD-GOG.exe
./build-option-b/tod_compat --run --renderer=opengl --fullscreen \
  --resolution=1920x1080 /path/to/TOD-GOG.exe
./build-option-b/tod_compat --run --renderer=software \
  --resolution=800x600 --mission=5 /path/to/TOD-GOG.exe
```

Invalid `--resolution` or `--mission` values are reported on stderr and cause
exit status 2; an unknown `--renderer` value is also an error (status 2), while
an invalid `TOD_COMPAT_RENDERER` environment value is reported and falls back
to `auto`.

The FPS overlay can also be enabled with `TOD_COMPAT_SHOW_FPS=1` (equivalent
to `--show-fps`; both are ORed). It is implemented in
`compat/include/fps_overlay.h` / `compat/src/fps_overlay.cpp` and applied in
`DisplayPresent` so it does not depend on the rasterizer being active.

### Debug launcher (GUI)

A small Tkinter GUI for choosing the paths, command-line options and
`TOD_COMPAT_*` environment variables, previewing the exact command, and
launching the game with a live log window:

```bash
python3 compat/tools/debug_launcher.py
```

It exposes every launch option listed above (`--run`, `--show-fps`,
`--fullscreen`, `--renderer`, `--resolution`, `--mission`, extra arguments and
the `TOD_COMPAT_*` / SDL environment variables), removes inherited managed
variables before applying the GUI choices, saves the form to
`~/.config/tod_debug_launcher.json`, and starts the game from the configured
working directory. The launcher also supports:

```bash
python3 compat/tools/debug_launcher.py --print-command
python3 compat/tools/debug_launcher.py --config /path/to/launcher.json
python3 compat/tools/debug_launcher.py --selftest
```

`--print-command` prints the command line that would be executed and exits;
`--selftest` runs the command/environment-building self-tests.

### Supported `--resolution` values

`640x480`, `800x600`, `1024x768`, `1280x1024`, `1600x1200`, `1280x720`,
`1366x768`, `1440x900`, `1600x900`, `1920x1080`, `1920x1200`, `2560x1440`
(defined in `compat/include/resolution.h`).

The SETTINGS menu's SCREEN RESOLUTION row offers five modes: `640x480`,
`800x600` (default), `1024x768`, `1366x768` and `1920x1080`. The compatibility
layer rewrites the game's five display-mode list entries before enumeration
and maps the menu's resolution index to the same list
(`compat/src/resolution_compat.cpp`). Selecting and confirming a mode resizes
the D3D9 back buffer, depth-stencil, SDL window and the OpenGL/Vulkan
presenter/swapchain through `IDirect3DDevice9::Reset`.

Launch with `--resolution=WIDTHxHEIGHT` to override the mode at startup, for
example `--resolution=1366x768` or `--resolution=1920x1080`. The launch flag
takes precedence over in-game resolution changes for the whole session, and the
settings label shows the active launch mode. Omit the flag to change
resolutions normally in the settings menu. OpenGL and Vulkan startup and
in-settings changes were verified up to `1920x1080`. The engine's fixed 4:3
camera/culling aspect constant (`0x009B38EC`), its widescreen camera constant
(`0x009CC950`) and the widescreen projection immediate (`0x0044E632`) are kept
equal to the active back-buffer aspect on device creation and reset
(`CompatResolutionSetAspect` in `compat/src/resolution_compat.cpp`), so objects
and characters near the left/right edges are no longer culled at widescreen
resolutions. For back buffers wider than 3:2 the engine's `WideScreen` layout
flag (`0x00A39F12`) is enabled so the authored HUD layout anchors radar, health
and weapon elements to the screen edges; 4:3 and 5:4 keep the original layout.
A full interactive pass over every HUD element and message at each aspect ratio
is still recommended.

Add `--fullscreen` to create the window as a borderless fullscreen desktop
window (`SDL_WINDOW_FULLSCREEN_DESKTOP`). The backbuffer resolution is still
selected by `--resolution` or the game's settings; it is scaled to the display.
Without `--fullscreen` the window stays resizable and windowed.

### Save location

Save games and the profile are written under `$HOME/Documents/Total Overdose/`
(`savegames/SlotNN` for saves). `SHGetFolderPathA(CSIDL_PERSONAL)` is mapped
to `$HOME/Documents`; other CSIDLs map under `$HOME` as well.

### Direct mission selection (`--mission`)

Use `--mission=NAME` or `--mission=INDEX` to load a specific mission directly
instead of starting the New Game tutorial. For example:

```bash
./build-option-b/tod_compat --run --renderer=opengl \
  --mission=MM020_ContactMarco /path/to/TOD-GOG.exe
```

The value is the mission name from `Missions.fragment` or its numeric
`Start_Mission` index. The compatibility layer writes that index into the
`MissionCtrl` script's `Start_Mission` variable when its mission-start script
(`0x2ED`) runs, so the engine loads the matching map/submap/mission blocks
(`compat/src/mission_compat.cpp`, `compat/include/mission.h`). Full findings
and the observed map/mission sequence are in `PORT_NOTES.md` section 294.

Story missions and intermissions (names from
`/data/Overdose_THE_GAME/Missions/Missions.fragment`):

| Index | Mission name |
| --- | --- |
| 0 | `MM010_ErnestoCruz` |
| 1 | `MM013_TommyCruz` |
| 2 | `InterMission_AFTER_Tommy` |
| 3 | `MM020_ContactMarco` |
| 4 | `InterMission_AFTER_Marco` |
| 5 | `MM030_SmashTheStash` |
| 6 | `MM032_GetTheCar` |
| 7 | `InterMission_AFTER_GetTheCar` |
| 8 | `MM040_GetTheTrucks` |
| 9 | `InterMission_AFTER_GetTheTrucks` |
| 10 | `MM050_EscortTheTrucks` |
| 11 | `MM055_Ambush` |
| 12 | `MM058_Escape` |
| 13 | `InterMission_AFTER_Escape` |
| 14 | `MM061_ElMachoBarMeeting` |
| 16 | `MM066_BrakeIntoSafe` |
| 17 | `InterMission_AFTER_BreakIntoSafe` |
| 18 | `MM070_ElvezCardealer` |
| 19 | `InterMission_AFTER_Elvez` |
| 20 | `MM075_Hacienda` |
| 21 | `MM080_HighwayBridge` |
| 22 | `InterMission_AFTER_Bridge` |
| 23 | `MM090_GetMilitaryInfo` |
| 24 | `MM092_EscapeJungle` |
| 25 | `InterMission_AFTER_Jungle` |
| 26 | `MM100_GetToTheDEAHQ` |
| 27 | `MM110_DEAHQVault` |
| 28 | `MM120_RunawayTrain` |

`ARCADE_CHALLENGE_01` through `ARCADE_CHALLENGE_34` and `Tutorial_01` are
also accepted by name; their (non-contiguous) numeric indices are listed in
`compat/include/mission.h`.

## Present backends

The Direct3D 9 shim keeps its CPU software rasterizer and produces a
CPU-side BGRA (A8R8G8B8 byte order) frame for the `software` backend. With
the `opengl` or `vulkan` backend the D3D9 draws themselves are rendered on the
GPU and presented directly (see "GPU draw path" below). The
`compat/include/render_backend.h` / `compat/src/render_backend.cpp` backend
layer provides:

- `software` — the original SDL2 renderer with a streaming ARGB8888 texture
  (aliases `sdl`, `sdl2`).
- `opengl` (alias `gl`) — an `SDL_WINDOW_OPENGL` window, a GLSL 120
  fullscreen textured quad, and RGBA8 texture uploads
  (`glTexImage2D`/`glTexSubImage2D`). GL entry points are resolved with
  `SDL_GL_GetProcAddress`.
- `vulkan` (alias `vk`) — an SDL Vulkan window; the Vulkan 1.0 API is
  resolved at runtime with `dlopen("libvulkan.so.1")` (no Vulkan headers are
  required at build time). The GPU draw path renders into offscreen
  `VK_FORMAT_R8G8B8A8_UNORM` render targets with `VK_FORMAT_D32_SFLOAT`
  depth using SPIR-V shaders embedded in `compat/src/vulkan_shaders.h`, then
  presents the target with a fullscreen quad render pass into the acquired
  swapchain image. The CPU present path remains as a fallback (a
  host-visible coherent staging buffer copied with `vkCmdCopyBufferToImage`).
  Devices are scored discrete > integrated > other, and
  `VK_FORMAT_B8G8R8A8_UNORM` is preferred, then `VK_FORMAT_R8G8B8A8_UNORM`.
  The swapchain prefers `VK_PRESENT_MODE_MAILBOX_KHR`, then
  `VK_PRESENT_MODE_IMMEDIATE_KHR`, then `VK_PRESENT_MODE_FIFO_KHR`, and logs
  the selected mode as `presentMode=<n>`.

Selection order is `--renderer`/`--renderer=<name>`, then
`TOD_COMPAT_RENDERER`, then `auto`. `auto` tries OpenGL, then Vulkan, then
software. The chosen backend is logged as `render: backend=... (requested=...)`;
if hardware presentation cannot be initialized or fails, the shim logs the
error and falls back to the SDL2 software renderer. Unknown `--renderer`
values are rejected with exit status 2.

## GPU draw path

When the active backend is OpenGL or Vulkan, the D3D9 shim executes
fixed-function draws on the GPU instead of the CPU software rasterizer
(`CompatGpu*` in `compat/include/render_backend.h` /
`compat/src/render_backend.cpp`, wired into `DrawPrimitives`, `Dev_Clear`,
`Dev_Present` and the resource lock/readback paths in
`compat/src/d3d9_shims.cpp`):

- **Render targets:** each D3D9 surface used as a render target (including
  the 800x600 back buffer) gets a lazily created RGBA8 GPU color image with an
  attached depth attachment (`CompatGpuTargetEnsure`): an FBO + 24-bit depth
  renderbuffer on OpenGL, or `VK_FORMAT_R8G8B8A8_UNORM` +
  `VK_FORMAT_D32_SFLOAT` framebuffers on Vulkan. D3D9 `Clear` clears the GPU
  target (`CompatGpuTargetClear`), and `SetRenderTarget` switches which target
  draws and presents use.
- **Textures:** textures are lazily uploaded as RGBA8 GPU textures on first
  use and re-uploaded after `LockRect`/`UnlockRect`, `UpdateTexture` or
  `UpdateSurface` invalidate them (`CompatGpuTextureUpload`). Textures also
  used as render targets are sampled directly from their GPU target texture
  (`CompatGpuTargetTexture`), so the game's 800x600/400x300 post-process
  render targets stay on the GPU.
- **Draws:** `DrawPrimitives` expands the vertex/index stream into
  `CompatGpuVertex` records (position, diffuse, specular, two texture
  coordinate sets), builds a `CompatGpuDrawState` from the recorded D3D9
  device state (world/view/projection matrices, viewport, scissor, texture
  stage states for two stages, texture factor, alpha test, alpha blend, Z
  test/write, cull mode, colour write) and calls `CompatGpuDraw`. The OpenGL
  backend uses GLSL 120 shaders and caches render state, shader uniforms,
  sampler parameters, bound textures/framebuffers and vertex-attribute setup
  across draws, so unchanged state is not re-submitted for every draw call. The
  Vulkan backend uses the equivalent GLSL
  450/SPIR-V shaders from `compat/shaders/` embedded by
  `compat/tools/embed_vulkan_shaders.py` into
  `compat/src/vulkan_shaders.h`. Both transform by the same row-vector
  world*view*projection matrix as the software rasterizer and evaluate the
  two fixed-function texture stages (arguments `COLORARG0/1/2` and
  `ALPHAARG0/1/2`, complement, alpha-replicate, colour/alpha ops including
  `MULTIPLYADD` and `LERP`, diffuse/specular modulation, texture factor,
  alpha test and texture wrapping/filtering). A stage whose `COLORARG1` is
  `D3DTA_TEXTURE` with no texture bound terminates the cascade, matching D3D9.
  The CPU combiner shared by the software rasterizer lives in
  `compat/include/texture_combiner.h`.
- **Presentation:** `Dev_Present` presents the GPU target directly on a
  fullscreen quad (`CompatGpuPresent`), compositing the FPS overlay from an
  RGBA8 texture when enabled, without reading the frame back to the CPU.
  The Vulkan backend records the frame's draw batch, overlay upload and
  presentation into one command buffer submission and keeps a render pass
  open per target across consecutive draws. Batch resources (command buffer,
  descriptor pool, vertex/uniform buffers, acquire semaphore, frame-done
  semaphore and fence) are double-buffered (`VulkanPresenter::batchSlots`), so
  the CPU can record the next frame while the GPU executes the previous one;
  slot reuse waits on that slot's fence, and adjacent submits are ordered with
  the frame-done semaphore so the shared render target is not overwritten while
  still being presented.
- **Readback and CPU interop:** `SaveScreenshot`, `Surface_LockRect`,
  `Texture_LockRect`, `GetRenderTargetData`, `StretchRect`/source blits,
  `UpdateTexture` and `UpdateSurface` read GPU-rendered content back into the
  CPU surface (`CompatGpuTargetReadBgra`) when needed; CPU-side writes mark
  the GPU target/texture dirty so the next GPU use re-uploads it.
- **Fallback:** `software` and any case where the GPU path cannot initialize
  keep using the CPU software rasterizer and CPU presentation upload.
  `TOD_COMPAT_NO_GPU_DRAW=1` forces the CPU rasterizer even with OpenGL or
  Vulkan. If a GPU draw fails mid-run, the layer logs it, synchronizes the CPU
  surface from the GPU target and permanently falls back to the software
  path.

### Measured performance

Controlled comparison on this machine (Intel HD Graphics P4600/P4700 on
`DISPLAY=:0`), using the same scripted launch: `Return` presses to reach the
mission, wait for `TextBox::SetTextSlotIndex ... slot=8`, then sample the
`compat: [<epoch>] fps:` log lines for the following N seconds. Both runs use
the same `compat/src/d3d9_shims.cpp` binary and differ only in
`--renderer`:

```bash
# helper: launch with TOD_COMPAT_BINK_FAST=1 TOD_COMPAT_DEBUG_OUTPUT=1
# TOD_COMPAT_GAME_TRACE=1 TOD_COMPAT_SHOW_FPS=1, send the scripted Return
# presses, wait for slot=8, then sample fps for N seconds.
bash /tmp/opencode/bench_mission.sh final_hw_software software :0 20
bash /tmp/opencode/bench_mission.sh final_hw_opengl   opengl   :0 20
bash /tmp/opencode/bench_mission.sh final_hw_vulkan   vulkan   :0 10
```

Raw output (hardware OpenGL):

```
tag=final_hw_opengl renderer=opengl display=:0 sample=20
render: backend=opengl (OpenGL 4.6 (Compatibility Profile) Mesa 25.2.8-0ubuntu0.24.04.5 | Mesa Intel(R) HD Graphics P4600/P4700 (HSW GT2) | Intel) (requested=opengl)
fps: 71.0 73.0 72.4 63.4 60.9 62.7 154.6 206.7 88.5 81.0 81.6 67.0 61.3 76.9 83.5 85.3 84.6 81.7 83.2
samples=19 mean=86.28
```

Raw output (software rasterizer):

```
tag=final_hw_software renderer=software display=:0 sample=20
fps: 2.2 2.2 2.3 2.3 2.3 2.3 2.3 2.2 2.2 2.3 2.3 2.2 2.2 2.2 2.2
samples=15 mean=2.25
```

Raw output (Vulkan backend at the time of this earlier measurement, when it
was present-only with CPU rasterization; the current Vulkan backend also has
the GPU draw path):

```
tag=final_hw_vulkan renderer=vulkan display=:0 sample=10
render: backend=vulkan (Vulkan Intel(R) HD Graphics P4600/P4700 (HSW GT2) (integrated GPU)) (requested=vulkan)
fps: 2.2 2.3 2.3 2.3 2.3 2.3 2.2 2.3
samples=8 mean=2.27
```

OpenGL with `TOD_COMPAT_NO_GPU_DRAW=1` (OpenGL present, CPU rasterization):
`samples=6 mean=2.30` (`fps: 2.3 2.3 2.3 2.3 2.3 2.3`). On Xvfb with Mesa
llvmpipe (software OpenGL), the same harness gave software
`samples=9 mean=2.29` and OpenGL `samples=11 mean=40.46` (individual samples
`18.0 17.2 17.1 16.9 15.0 15.2 35.7 84.8 86.0 86.5 52.7`), confirming the
gain comes from the GPU draw path rather than the presenter. The per-sample
FPS varies with the scene being drawn (for example the interior warehouse is
much lighter than the initial jungle view), which is why the sample series is
included alongside the mean. On the same hardware, the intro cutscene with
`--renderer=opengl` logged `compat: [1797955359.079] fps: 23.6`,
`compat: [1797955360.086] fps: 44.7`, `compat: [1797955361.093] fps: 42.7`,
`compat: [1797955362.108] fps: 44.4`, `compat: [1797955363.117] fps: 38.6`,
`compat: [1797955364.120] fps: 43.9`, `compat: [1797955365.133] fps: 44.4`
(Xvfb llvmpipe).

Derived summary: on this test scenario the OpenGL GPU draw path improved the
mean in-mission frame rate from **2.25 FPS** (software) / **2.27 FPS**
(Vulkan present-only at that time) / **2.30 FPS** (OpenGL present + CPU
draws) to **86.28 FPS** — about a **38x** increase over software rendering.
This is a measured result for the 800x600 mission run on the integrated Intel
GPU, not a general guarantee.

Vulkan GPU draw path smoke measurement on the current machine (AMD Radeon
Vega 8 Graphics, RADV RAVEN, Vulkan 1.0; 20-second intro/title run from
`Program Files/Eidos/Total Overdose` with
`SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy DISPLAY=:0 TOD_COMPAT_BINK_FAST=1
TOD_COMPAT_SHOW_FPS=1 timeout -s KILL 20 ../build-option-b/tod_compat --run
--renderer=<backend> /home/Development/TOD/Tod_recomp/unpacked_no_dvd/TOD_full.exe`,
no screenshots): `--renderer=vulkan` gave `samples=19 mean=58.84 min=52.1
max=63.4`; `--renderer=opengl` gave `samples=18 mean=154.49 min=45.2
max=225.9`; `--renderer=vulkan` with `TOD_COMPAT_NO_GPU_DRAW=1` gave
`samples=9 mean=10.58 min=4.6 max=13.7`; `--renderer=opengl` with
`TOD_COMPAT_NO_GPU_DRAW=1` gave `samples=8 mean=10.31 min=5.2 max=13.3`;
`--renderer=vulkan` with `TOD_COMPAT_SKIP_RASTER=1` gave `samples=9
mean=58.44 min=50.8 max=61.9`. The Vulkan run presented frames through the
GPU path with no fallback messages, and saved frames matched the OpenGL
frames pixel-for-pixel on identical intro frames (`mad=0.000`). These are
intro/title numbers on this machine, not the scripted mission benchmark.

## Tutorial prompt investigation

The first mission's on-screen prompt (`Press [Mouse 1] to fire weapon`,
`Use the mouse to look around`, `Press [Space] to skip`) was traced with
`TOD_COMPAT_GAME_TRACE=1` and `TOD_COMPAT_INPUT_TRACE=1`:

- The mission loaded is `MM010_ErnestoCruz` (map
  `MAINMAP_Map09_Jungle`, submap `SUBMAP01_Map09_Jungle`); the tutorial
  mission `tutorial_01.mission` is not loaded.
- In `MM010_ErnestoCruz.fragment` (`mm010_ernestocruz.mission` asset 4), the
  node `MM010_Tut06_Shoot_SlideWire` (`Trigger_Root(CollisionBox)`, child
  `Condition_PlayerEnter` and `Activate_Pause_Text` [class
  `Trigger_Activate_Tutorial`, property `0x5B7=0x5B` (91), caption index
  `0x87E=8`, mode `0x87F=1`, `0x880=0`, `0x881=1`, `0x882=3.0`]) is the
  source. Its `Tutorial_pc_index` child `SHOOT` has properties `0x886=41`,
  `0x887=0`.
- When the player enters the box, `Condition_PlayerEnter` calls
  `MM010_Tut06_Shoot_SlideWire` script `0x204`, `0x219`, `0x217`,
  `Activate_Pause_Text` script `0x1FB`, then `Tutorial_HUD` (node
  `0xDAA49C80` in the observed run) method `0x231` with params
  `(slot 8, mode 1, 3.0f)`. `HUD_tutorial`'s dispatcher `0x70e510` →
  `Local_70CF30` (`0x70cf30`) calls `TextBox::SetTextSlotIndex` for the main
  prompt box (`0x0070CFC1`) with slot 8 and for the skip box (`0x0070D6B8`)
  with slot 68.
- Decoding the TextAssets in `overdose_uk.main` (type 2, dictionary-encoded
  bitstream; see `compat/tools/decode_text_assets.py`) gives:
  - `uk_Tutorial_PC.txt` entry 8 `TUTORIAL_08` =
    `Press [%0] to fire weapon\n\nUse the mouse to look around`;
  - `uk_Keyboard.txt` entry 118 `KEY_LMB` = `Mouse 1`;
  - `uk_Misc_PC.txt` entry 68 `Misc_Skip_Text` = `Press [Space] to skip`.
  - (`uk_Tutorial_PC.txt` entry 4 `TUTORIAL_04` is
    `Press [%0] to FIRE weapon\n\nTo SHOOT DODGE press [%1]`; it is a
    different page and was not the one displayed.)
- Clicking delivers `input: mouse button 0 down`, `dinput: mouse
  GetDeviceData[0] ofs=12 data=0x00000080`, then
  `Control::GetStateInfo MOUSE_BUTTON[0] node=0xDAA913B0 pressure=1.0
  pressed=1 released=0` and player `Bullet::Shoot_Impl` calls (for example
  `#53 self=0xDAC6DA48 ... start=(-516.19,-138.27,-2215.89)` in the
  observed run). The prompt's text box slots stayed 8/68 for the rest of the
  traced runs; no `TextBox::SetTextSlotIndex` to a different slot and no
  `Node::CallPropertySetter ... prop=0x7C9` write followed the shots.
- Static inspection of the hooked/called functions in `TOD-GOG.exe`
  (`HUD_tutorial` methods/dispatcher/callbacks at `0x70a920`, `0x70aac0`,
  `0x70b1a0`, `0x70bc00`, `0x70be00`, `0x70bf80`, `0x70c1f0`, `0x70cea0`,
  `0x70cf30`, `0x70e070`, `0x70e510`, `0x70e8f0`; `Trigger_Activate_Tutorial`
  handlers `0x7f1580`, `0x7f16b0`, `0x7f1ab0`, callbacks
  `0x7f1b30`-`0x7f1cc0`) found no check for firing or for `MOUSE_BUTTON[0]`.
  The page is a hint display whose typewriter state machines are driven by
  script timers and properties; `HUD_tutorial` methods `0x1ee`/`0x443` use
  the line-display state machines `0x70b1a0`/`0x70c1f0` with callbacks
  `0x70bc00`/`0x70be00` (and `0x70cde0`/`0x70bf60`), method `0x3d2` refreshes
  the text slot (`0x70cea0`) and method `0x442` (`0x70b180`) resets the script
  params. The `tutorial_root` completion property `0x7C9` belongs to the
  separate `tutorial_01.mission` script tree, which is not loaded here.
- Clearing during progression: a manual playthrough continued past the
  prompt, saw it clear and reached the warehouse (reported by the user).
  Visual trace runs confirm that the prompt is not permanently stuck:
  - In the run where `Return` was pressed after the prompt appeared, the game
    resumed (`-- NEW FRAME 80 (real time is 7273, game time is 3832)--`) and
    a capture taken 3 s later, **before any player mouse-down**, no longer
    showed the prompt; it showed the normal objective banner
    `Get to the plane on the airstrip`. Subsequent mouse clicks produced
    `Control::GetStateInfo MOUSE_BUTTON[0] ... pressure=1.0 pressed=1` and
    player `Bullet::Shoot_Impl` calls. The text box slots remained 8/68, so
    the prompt is hidden by HUD visibility/state rather than by resetting its
    text slot.
  - In control runs that did not resume the mission, the game clock stayed
    frozen (for example at game time 182), the prompt remained visible, and
    mouse clicks reached DirectInput without producing `MOUSE_BUTTON`
    control state or player bullets.
  - The exact function that hides the prompt was not isolated; the earlier
    conclusion that the prompt never cleared was an artifact of monitoring
    only `TextBox::SetTextSlotIndex` (the slot binding is retained while the
    HUD element is hidden).
- Sending `Space` produced `dinput: keyboard GetDeviceData[0] ofs=57
  data=0x00000080` (`DIK_SPACE`) but no change to the prompt slots within
  the following 6 seconds in the observed run.

Tooling added for this investigation (used on locally supplied files only;
they do not write anything): `compat/tools/decode_text_assets.py` decodes
TextAsset entries from a `.main` block, and `compat/tools/parse_script_tree.py`
parses script-tree property streams from `.mission`/`.main` assets.

For headless/automated runs:

```bash
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  TOD_COMPAT_SCREENSHOT_DIR=/tmp/shots TOD_COMPAT_SCREENSHOT_EVERY=150 \
  ./build-option-b/tod_compat --run /path/to/TOD-GOG.exe
```

Use a copy of the game that you own. Game binaries and data are never
committed to this repository.

## Android (x86 emulator / x86 devices)

A debug APK runs this compatibility layer as a shared library (`libmain.so`)
inside SDL2's `SDLActivity` shell. The APK targets the 32-bit `x86` ABI only
(Android 24+, `compileSdk 34`); normal ARM phones are not supported in this
phase. No game data is packaged in the APK.

### Dependencies (outside the repository)

Set `ANDROID_NDK_HOME` (NDK r26+) and run:

```bash
ANDROID_NDK_HOME=/path/to/android-ndk scripts/build_android_deps.sh
```

The script downloads/builds SDL2 2.30.9 (`libSDL2.so` + headers) and FFmpeg
6.1.1 static libraries (`libavformat.a`, `libavcodec.a`, `libswscale.a`,
`libavutil.a`, Bink demuxer/`binkvideo`/`binkaudio` decoders only) for
`ANDROID_ABI=x86`, `ANDROID_PLATFORM=android-24` into
`../android-deps/sdl2-android-x86` and `../android-deps/ffmpeg-android-x86`.
Override with `TOD_SDL2_ROOT` / `TOD_FFMPEG_ROOT` or
`TOD_ANDROID_DEPS`.

### Build and install the debug APK

```bash
cd android
ANDROID_HOME=/path/to/android-sdk ANDROID_SDK_ROOT=/path/to/android-sdk \
JAVA_HOME=/path/to/jdk17 GRADLE_USER_HOME=/path/to/gradle-home \
TOD_SDL2_ROOT=/path/to/android-deps/sdl2-android-x86 \
TOD_FFMPEG_ROOT=/path/to/android-deps/ffmpeg-android-x86 \
./gradlew assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

For a device reached over wireless debugging:

```bash
adb pair <phone-ip>:<pairing-port> <six-digit-code>   # once per host/network
adb connect <phone-ip>:<port>
adb -s <phone-ip>:<port> install -r app/build/outputs/apk/debug/app-debug.apk
```

The debug APK is `x86`-only, so an arm64 phone rejects it with
`INSTALL_FAILED_NO_MATCHING_ABIS` (see Known limitations); wireless adb is
nevertheless useful for collecting device facts (`getprop
ro.product.cpu.abilist`, GPU/Vulkan features) and for the A8 gate.

Check the package before installing or sharing it (no game data, x86 only,
expected libraries, package/activity ids, and no tracked build outputs in the
repository):

```bash
scripts/check_android_apk.sh android/app/build/outputs/apk/debug/app-debug.apk
```

`android/THIRD_PARTY_NOTICES.md` lists the licences of everything in the APK
(SDL2 zlib, FFmpeg LGPL-2.1-or-later built without GPL parts, libc++, Gradle
wrapper) and how the static FFmpeg relinking obligation is met.

The host Linux build and its CTest suite are unaffected by the Android branch
in `compat/CMakeLists.txt`. `.github/workflows/android-build.yml` runs the same
steps in CI (NDK `26.3.11579264`, dependency build cached by script hash, APK
assembled with the Gradle wrapper, packaging checks, 7-day debug APK artifact);
it needs no game files and is triggered by `workflow_dispatch` or changes to
`android/`, `compat/` or the two Android scripts.

### Game files and configuration

Package `com.todrecomp.compat`. Push a game copy you own to the app's
external files directory (the app reads it through `SDL_AndroidGetExternalStoragePath`):

```bash
adb push /path/to/TotalOverdose /sdcard/Android/data/com.todrecomp.compat/files/
# expected: .../files/TotalOverdose/TOD-GOG.exe plus the .naz archives and
#           DieselPowerImplementation.dll / binkw32.dll next to it
```

If the files were pushed after `adb uninstall` (or before the package first
ran), they can land with the SELinux label `u:object_r:storage_file:s0` while
the app needs `u:object_r:media_rw_data_file:s0`. The app then reports
`game image missing at ...` and runs only the render probe even though the
file is present and readable. Check and fix with:

```bash
adb shell ls -Z /storage/emulated/0/Android/data/com.todrecomp.compat/files/TotalOverdose/TOD-GOG.exe
adb root
adb shell chcon -R u:object_r:media_rw_data_file:s0 \
  /storage/emulated/0/Android/data/com.todrecomp.compat/files
```

`restorecon` alone does not change these files; `chcon` as root does. Ownership
must be the app uid too (`chown -R u0_a167:ext_data_rw ...` on an
emulator/rooted device; observed uid `u0_a167` for this package).

The default image is
`/storage/emulated/0/Android/data/com.todrecomp.compat/files/TotalOverdose/TOD-GOG.exe`
(or the same path under internal files as a fallback). Launching the APK
always runs the game.

Optional options are read from `files/config.txt` (external first, then
internal), one or more whitespace-separated tokens per line, `#`/`;` comments,
double quotes for tokens with spaces. The tokens are appended to the normal
`tod_compat` command line (`--renderer vulkan` is the default via
`TOD_COMPAT_RENDERER`; other examples: `--show-fps`, `--resolution=1280x720`,
`--mission=5`). `--run` is always implied. Android defaults to immersive
landscape fullscreen (`--windowed` opts out) and, when `--resolution` is not
given, chooses the supported mode closest to the display aspect ratio (e.g.
1280x720 on a 16:9 emulator, enabling the wide HUD). Android-diagnostics
options: `--profile` (log per-window Vulkan stage timings),
`--screenshot-every N` / `--screenshot-first` (PPM frames under the internal
`files/screenshots/` directory), `--input-trace` (log DirectInput events and
touch gestures to logcat), `--audio-trace` (log audio mixer callback
intervals to measure AAudio jitter), `--audio-driver NAME` (force an SDL
audio backend, e.g. `dummy` or a nonexistent name to exercise the silent
fallback), `--no-touch` (disable the touch overlay and gesture translation).

`HOME` is mapped to the app-internal `<files>/home` directory, with
`Documents/Total Overdose`, `.config` and `.local/share` created at startup;
`SHGetFolderPathA` saves therefore live under app storage. `TMPDIR` points at
internal files. `TOD_COMPAT_DEBUG_OUTPUT=1` is set unless overridden.

### Diagnostics

All stdout/stderr (shim diagnostics, engine logs, resolution/FPS lines) is
forwarded through a pipe to logcat:

```bash
adb logcat -s TODCompat:V
```

At startup the app runs platform self-tests (`teb-fs`,
`exec-memory-rw-to-rx`, `exec-memory-rwx`, `fixed-mmap-0x400000`,
`virtual-memory`, `android-save-file`) and logs PASS/FAIL. If no game image is
found it runs the built-in Vulkan render probe: device creation, 640x360
target clear, `CompatGpuTargetReadBgra` readback (BGRA order check) and
clear+present.

### Android-specific behaviour

- TEB/ART coexistence: game code runs with the Windows TEB on `%fs`
  (GDT entry 12); SDL/JNI/FFmpeg/Vulkan calls are wrapped in
  `CompatHostFsScope` to restore ART's `%fs` selector and switch back.
- Executable images/thunks/trampolines are mapped `rw-` and switched to `r-x`
  with `mprotect`. Fixed-base `mmap` at `0x400000` falls back to relocation
  (`TOD_COMPAT_FORCE_RELOCATE=1` forces the fallback).
- `TOD_COMPAT_GAME_ENTRY_SOURCES` are compiled with `-mno-sse` on 32-bit to
  avoid clang emitting aligned SSE moves for 4-byte-aligned Windows call
  stacks.
- `HeapReAlloc` shrinks/grows in place within rounded capacity; the game
  expects the old pointer to stay valid.
- Vulkan is the default/primary backend; the desktop OpenGL path (GLSL 120)
  is not used on Android.
- Audio uses SDL2's AAudio backend (44100 Hz stereo S16, 1024 frames). On
  background the system pauses the AAudio stream and on resume restarts it
  (`AAudioStream_requestPause/Start`). If no audio device can be opened (or
  `--audio-driver` names an unavailable one), the mixer logs the failure once
  and runs a silent fallback clock thread at the same 1024-frame/44.1 kHz
  cadence so buffer positions and streamed notifications keep advancing; the
  game keeps running silently.
- Background/resume on Android: `surfaceDestroyed()` invalidates the
  `VkSurfaceKHR`. The Vulkan presenter keeps the `VkDevice` and all GPU
  textures alive and, on `SDL_WINDOWEVENT_RESTORED` /
  `SDL_APP_DIDENTERFOREGROUND` (`VK_ERROR_SURFACE_LOST_KHR` as well),
  recreates only the surface from the new `ANativeWindow` and rebuilds the
  swapchain (`render: vulkan surface recreated for new Android window ...`).
  Frames presented before the new window exists are skipped instead of
  tearing the device down.

### Guest CPU core (A8)

`compat/include/guest_x86.h` plus `compat/src/guest_x86_decode.cpp` and
`compat/src/guest_x86_exec.cpp` implement an x86-32 decoder and interpreter that
model guest state in plain arrays and only touch memory through the
`FlatMemory` abstraction, so they build for any host (verified on x86_64 with
`-m64` and on `arm64-v8a` with the NDK, where the guest code cannot run
natively).

Host checks (no game files needed):

```bash
cmake -S compat -B ../build-option-b -G Ninja
cmake --build ../build-option-b
ctest --test-dir ../build-option-b          # includes guest_x86_tests

# Coverage over a .text blob dumped outside this repo:
objcopy -O binary --only-section=.text <local game exe> /tmp/opencode/gx/text.bin
../build-option-b/guest_x86_scan /tmp/opencode/gx/text.bin 401000

# Execute every instruction the scanner counts, checking decode length:
../build-option-b/guest_x86_tests --roundtrip /tmp/opencode/gx/text.bin 0x401000
```

The scanner and the interpreter share one decoder, so the reported coverage is
what the interpreter can execute, not merely decode. Against the reference
image's `.text` (5,968,788 bytes at VMA `0x401000`) the current core decodes
1,692,655 instructions and executes **1,687,323 of them (99.685%)** across 250
mnemonics, including the MMX and SSE2 packed-integer set (`padd*`/`psub*`,
`pmul*`, `pmaddwd`, `pack*`/`punpck*`, `psll`/`psrl`/`psra`, `pshufd`/`pshufw`,
`pinsrw`/`pextrw`, `pand`/`por`/`pxor`) with the 64-bit MMX and 128-bit XMM
forms sharing one implementation, the full x87 escape set (`D8`–`DF`, both the
`st(0)`-destination and `st(i)`-destination register forms, the environment
`fnstenv`/`fldenv`/`fnsave`/`frstor`, transcendental/constant group, BCD,
`fisttp`), the 3DNow! family (`0F 0F /r ib`, the 24 selectors the image uses:
`pfadd`/`pfsub`/`pfsubr`/`pfmul`/`pfacc`/`pfnacc`/`pfpnacc`, `pfmin`/`pfmax`,
`pfcmpge`/`pfcmpgt`/`pfcmpeq`, `pfrcp`/`pfrsqrt` plus the refinement steps,
`pi2fw`/`pi2fd`/`pf2iw`/`pf2id`, `pmulhrw`, `pavgusb`, `pswapd`, `femms`), the
SSE conversions (`cvt*tps2pi`, `cvtps2pd`, `cvtpd2ps`, `cvtdq2ps`, `cvtps2dq`,
`cvttps2dq`, `ldmxcsr`/`stmxcsr`) and `cpuid`/`into`/`iret`.

`pfrcp`/`pfrsqrt` compute the full IEEE reciprocal/root instead of the
hardware's 14-15-bit table estimate, as QEMU and 86Box do, so the refinement
instructions collapse to the identity form; the documented AMD division and
square-root sequences still produce exact results (a unit test checks the
`PFRCP`/`PFRCPIT1`/`PFRCPIT2`/`PFMUL` sequence yields `a/b`).

The 5,332 unsupported entries (0.315%) and 46 undecodable bytes are almost all
data: jump-table and offset bytes (`9A` 2,808, `D4`/`D5` 321, the decimal-adjust
leads 300, `6C`-`6F` 354, `E4`-`EF` port I/O 292, `62`/`63` 186, `8C`/`8E` 104,
`C4`/`C5` 64), the 188-byte `0F` fill run at `0x97E069` (63 entries), plus a
handful of real forms still denied on purpose: `rsqrtss` 12, `rcpps` 8, `rcpss`
3, `cvtdq2pd` 1 and packed-double `cmppd` 6. Never commit the blob or the
scanner output: both are derived from the game image.

arm64 sanity check without a device (NDK r26, then `qemu-aarch64`):

```bash
NDKBIN=$ANDROID_HOME/ndk/26.3.11579264/toolchains/llvm/prebuilt/linux-x86_64/bin
$NDKBIN/aarch64-linux-android26-clang++ -std=c++17 -O2 -static -Icompat/include \
    compat/tests/guest_x86_tests.cpp compat/src/guest_x86_decode.cpp \
    compat/src/guest_x86_exec.cpp -o /tmp/opencode/gx/rt_arm64
qemu-aarch64 /tmp/opencode/gx/rt_arm64 --roundtrip /tmp/opencode/gx/text.bin 0x401000
```

Bionic static binaries are built with an 8-byte-aligned `PT_TLS` segment that
`qemu-aarch64` rejects ("TLS segment is underaligned"). Patching that header
field to 64 before running is a host-side harness fix only; it does not affect
the Android build.

### Known limitations

- `x86` only; ARM64 is deferred to the A8 decision gate, whose inputs,
  options and gate conditions are written up in
  [`../ANDROID_ARM_DESIGN_NOTE.md`](../ANDROID_ARM_DESIGN_NOTE.md) (2026-12-31).
  Short version: no off-the-shelf x86→ARM translator can be combined with this
  layer (Box64/Box32 and FEX target Linux ELF and reach Windows through Wine),
  so ARM means writing a guest CPU engine inside `compat/`; the decision is
  deferred until guest CPU/frame is measured on real arm64 hardware.
  Slices 1–2 of that engine now exist as a host-independent port of the guest
  CPU (see "Guest CPU core (A8)" above); it is not yet wired into
  `libmain.so`, so the APK is still `x86`-only.
  Installing the debug APK on a normal arm64 phone fails structurally with
  `INSTALL_FAILED_NO_MATCHING_ABIS` (verified on a Xiaomi Mi 11X, Android 17,
  Snapdragon 870: `abilist` has no x86 entry and the device has no x86
  translation layer) — it is not a packaging defect and cannot be worked
  around on the device side.
- Touch controls are enabled by default on Android: a left virtual stick maps
  to W/A/S/D, right-half drag maps to mouse look deltas, and on-screen buttons
  emit FIRE/AIM/USE/RLD/JMP/DGE/ESC/GO/arrow keys; the hardware Back button maps
  to Escape. Left-half taps click the game at the touch point. The overlay is
  composed into the GPU present image (one RGBA quad) and into CPU present
  paths; `--no-touch` disables it for physical keyboard/mouse or gamepad use.
  Title/main menu, Options/Settings, Load Game, New Game confirmation,
  Objectives/HUD and mission pause menus were all driven with the overlay, and
  the virtual stick walks the player on foot; physical gamepad mapping (A5
  optional) is not done.
- Vulkan on the SwiftShader emulator is software-rasterized: `--profile`
  shows ~90% of frame time in `vkQueueWaitIdle`/`vkQueuePresentKHR`, scaling
  with pixel count. Measured on an API 30 x86 emulator at 1280x720: 1.6–1.7
  fps during the intro/title, with a 1.18 s frame window dominated by
  `vk_flush_submit` 736 ms (2 waits) and `vk_present` 382 ms; the same scene at
  640x480 runs at ~4.3 fps. This is the emulator's software GPU, not a
  game-logic limit; use a host-GPU emulator (`-gpu host`) or an x86 device with
  real Vulkan for playable speed.
- The game exposes no manual save slot in its menus (only `LOAD GAME`); saves
  are written by the authored autosave/`SAVEPOINT` scripts at mission
  checkpoints. Loading a host-produced `Slot00` through `LOAD GAME` works on
  Android (`InterMission_AFTER_GetTheCar` resumed on
  `MAINMAP_Map03_LosToros_Industrial`), and the platform `android-save-file`
  self-test verifies that the mapped `$HOME/Documents/Total Overdose/savegames`
  directory is writable, but a save produced by playing a mission to its
  checkpoint has not been captured yet.
- Screenshots (`--screenshot-every`) and the GPU readback probe are verified
  on device.
- `MapResolution` hook probes RVAs `0xAB940` (`TOD-GOG.exe`) and `0x546920`
  (`unpacked_no_dvd/TOD.exe`); other binaries may need another candidate.

## Design notes

- The PE image is kept in an image-shaped buffer indexed by RVA.
- Relocations are applied through an explicit load base; the current tool uses
  the preferred base, so the pass validates and counts them without changing
  bytes.
- Imports are recorded as `{module, symbol or ordinal}` for the shim registry.
- The Windows TEB is addressed through `%fs` via `set_thread_area`; each
  `CreateThread` worker allocates its own TEB page and selector so `fs:0x18`,
  `fs:0x24` and `fs:0x30` are valid for the game's own thread code.
- The `Node` layout in the binary used by the trace hooks (from
  `TOD-GOG.exe` disassembly) is: `Entity` base is `0x24` bytes (`vtable` 0,
  `m_ScriptEntity` 4), then `m_NodePosition` `0x24`, `m_Flags` `0x28`,
  `m_GlobalIdInBlockigList` `0x2c`, `m_GlobalIdInSceneList` `0x2e`,
  `m_QuadTree` `0x30`, `m_NextSibling` `0x34`, `m_Collision` `0x38`,
  `m_Position` `0x3c`, `m_Parent` `0x40`, `m_FirstChild` `0x44`,
  `m_Fragment` `0x48`, `m_Name` `0x4c`. Node/tutorial script details were
  derived from the binary; no REA evidence bundle was reused in this change.
- The script-tree property stream format parsed by
  `compat/tools/parse_script_tree.py` is `[uint32 tag][uint32 propId][value]`
  with tag bytes `[nodeIndex][context: 0x00 mission / 0x02 fragment][0x40
  (or 0x10)][0x00]`; default values are 4 bytes, prop `0x0C` is 12 bytes,
  prop `0x0D` is 16 bytes, string props `{0x09, 0x0F, 0x26, 0x8B, 0x5B6,
  0x84F}` are a uint32 word count plus `n*4` bytes, and a 12-byte descriptor
  blob (`[xx 28 00 00 yy 27 00 00 04 00 00 00]`) can appear between records.
- The existing reimplementation research in this repository is preserved; this
  is an additional compatibility-layer target, not a replacement commit.
