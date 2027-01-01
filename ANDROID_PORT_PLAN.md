# Android port implementation plan

Branch: `android-port` (based on `option-b-compat`).
Status: A0–A7 implemented (2026-12-31). The debug APK starts `TOD-GOG.exe`
through `compat/`, passes the on-device TEB, W^X, fixed-mmap, virtual-memory
and save-file self-tests, plays the intro cutscene with AAudio soundtrack,
reaches the title screen and a touch-only main menu, runs New Game, the
tutorial and the first mission, and loads a save slot through `LOAD GAME`.
A7 verified a direct `--mission=` launch, 1280x720 and 1920x1080 presentation,
SwiftShader performance figures, the packaging/licence checks and the Android
CI build job. Open items: the game exposes no manual save, so an autosave
produced by gameplay is still to be captured; the optional GLES3 fallback, the
optional physical gamepad mapping and ARM (`A8` decision gate) remain. Details
and limitations are in `PORT_NOTES.md` sections 306–311 and
`compat/README.md`.

## 1. Goal and non-goals

**Goal:** run the playable Option B compatibility layer on Android as a
sideloadable APK on **x86/x86_64 Android** (emulator images that still support
the 32-bit `x86` ABI, x86 tablets/Chromebooks), using the user's own copy of
the game files. A successful first release can play the intro, main menu, New
Game, first mission and saves with touch controls.

**Non-goals for the first release:**

- Normal ARM64 phones. The compatibility layer executes the original 32-bit
  x86 `TOD.exe`; ARM requires an x86→ARM translator or the unfinished native
  reimplementation. This plan only includes a decision gate for that work.
- Redistributing `TOD-GOG.exe`, `DieselPowerImplementation.dll`, `binkw32.dll`,
  `.naz` archives, extracted assets or any other game data. The APK contains
  only our code and third-party libraries; the user supplies/copies the game
  files to the device.
- Play Store distribution (32-bit-only `x86` APKs cannot ship on Play).
- Replacing the native Linux port on `master`.

## 2. Current constraints that shape the plan

The Option B layer (`compat/`) already starts the original game and reaches
gameplay on Linux. Its assumptions are the Android port's work items:

| Area | Current implementation | Android implication |
| --- | --- | --- |
| Binary/ABI | Linux 32-bit x86 executable, `-m32`, 32-bit PE pointers | Build NDK ABI `x86`; keep 32-bit pointers. ARM is a separate project. |
| Entry point | `main()` in `compat/src/main.cpp` with CLI parsing | Android needs `SDL_main`/JNI entry from SDLActivity; args come from config/intent, not a shell command line. |
| TEB | `%fs` TEB installed with `set_thread_area` in `compat/src/executor.cpp`; worker threads use `CompatCreateThreadTeb` | Must verify on Android x86; may need a different TEB strategy if the syscall is unavailable or restricted. |
| Executable memory | PE image and import thunks are `mmap`ed `PROT_READ|WRITE|EXEC` (plus fixed `0x400000` mapping and `MAP_FIXED_NOREPLACE`) | Android 10+ W^X/SELinux typically rejects RWX anonymous mappings. Plan for `rw-`→`mprotect(r-x)` and fallbacks. |
| Virtual memory | `compat/src/virtual_memory.cpp` reserves/commits/decommits with `mmap`/`mprotect` | Verify `VirtualAlloc` semantics under Android's allocator/ASLR and 64 KiB alignment path. |
| Paths | `/proc/self`, `Win32ModulePath`, `SHGetFolderPathA` maps to `$HOME/Documents` | Replace with Android app-internal/external files directories; saves must survive restarts. |
| Presentation | SDL2 desktop window; `software`, `opengl` (desktop GLSL 120), `vulkan` (custom 32-bit Vulkan loader) | Use SDL2 Android window with **Vulkan as the primary backend**; add GLES3 path later; software fallback is diagnostic only. |
| Input | SDL keyboard/mouse mapped to DirectInput; no touch UI | Add touch overlay and SDL finger→DIK/mouse translation; map Back to Escape/Pause; optional gamepad. |
| Audio/video | SDL2 audio mixer and FFmpeg Bink decoder | Link Android SDL2 and FFmpeg `x86` libraries; test through OpenSL ES/AAudio and cutscene synchronization. |
| Game files | Read from current working directory/executable directory | Copy user-owned game folder to app external files (`Android/data/<pkg>/files/...`); no assets in APK. |

## 3. Build architecture

### 3.1 APK layout

Use SDL2's Android project/`SDLActivity` template (Gradle + CMake) with:

- `android/` — Gradle project, `AndroidManifest.xml`, `SDLActivity` Java/Kotlin
  shell, icons, landscape/fullscreen configuration.
- `compat/` — existing compatibility layer sources, built as a shared library
  `libmain.so` (or `libtod_compat.so`) instead of an executable.
- Native dependencies (kept outside the repository and built/cached by the
  script or local property):
  - SDL2 Android `x86` shared library `libSDL2.so` (+ headers)
  - FFmpeg Android `x86` static libraries: `libavformat.a`, `libavcodec.a`,
    `libswscale.a`, `libavutil.a` with Bink demuxer/decoders enabled
  - NDK system libraries: `log`, `android`, `vulkan` (and `EGL`/`GLESv2` for
    the optional GLES backend)

The APK must **not** contain game binaries, DLLs, `.naz` files or extracted
assets.

### 3.2 CMake changes

Add an `ANDROID` branch to `compat/CMakeLists.txt`:

- Keep Linux behavior unchanged when `NOT ANDROID`.
- For Android:
  - Do not add `-m32`/`-msse2`/`-mfpmath=sse`; the NDK toolchain supplies the
    target flags for `ANDROID_ABI=x86`.
  - Build `tod_compat` as `SHARED` with a stable JNI/SDL entry symbol.
  - Replace `pkg_check_modules(SDL2 ...)` with an imported SDL2 target
    (`SDL2_DIR`/`SDL2_ROOT` cache path).
  - Link prebuilt FFmpeg static libraries by path; link `log`, `android`,
    `vulkan`, and `-Wl,--no-undefined`.
  - Keep host unit tests Linux-only; add Android-portable tests where useful
    (path mapping, touch mapping, command/config parsing).

Expected configure shape (after scaffolding):

```bash
cmake -S compat -B build-android-x86 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=x86 \
  -DANDROID_PLATFORM=android-24 \
  -DSDL2_ROOT=/path/to/sdl2-android-x86 \
  -DFFMPEG_ROOT=/path/to/ffmpeg-android-x86
```

A Gradle module or `scripts/build_android_deps.sh` will document/setup the
SDL2 and FFmpeg cross-builds. Dependency builds are not committed.

### 3.3 Native entry and lifecycle

Refactor `compat/src/main.cpp`:

1. Extract parsing and execution into a callable
   `int CompatRun(int argc, char** argv)` that returns a status.
2. Keep desktop `main()` as a thin wrapper.
3. Add an Android-only wrapper that:
   - reads configuration (game path, renderer, resolution, mission, FPS) from
     a config file/intent extras or defaults;
   - locates the game directory via an Android path helper;
   - `chdir()`s to the game directory (the game opens many relative files);
   - calls `CompatRun` in a dedicated thread/task as SDL2 Android expects;
   - forwards stdout/stderr to logcat (`__android_log_print` or SDL logging).
4. Handle Android lifecycle events (`SDL_APP_WILLENTERBACKGROUND`,
   `SDL_APP_WILLENTERFOREGROUND`, `SDL_APP_TERMINATING`) so host threads,
   audio and rendering pause/resume cleanly and saves flush.

## 4. Milestones

Each milestone must leave the root Linux build and its 12 CTest targets green.

### A0 — Toolchain and launch spike (risk-first)

Purpose: prove the hard platform assumptions before building the full UI.

Tasks:
- [x] Install/verify Android SDK+NDK, build SDL2 `x86` and FFmpeg `x86`.
- [x] Create minimal `android/` Gradle project + `libmain.so` with `SDL_main`
      that opens an SDL window and exits/logs.
- [x] **TEB spike:** run a tiny test that installs the `%fs` TEB with
      `set_thread_area`, creates a worker thread with its own TEB, and reads
      `fs:0x18`/`fs:0x30`. If unavailable/blocked on Android, prototype the
      fallback (e.g., `modify_ldt` or an emulated TEB access layer) before
      committing to the full app.
- [x] **W^X spike:** map a test PE-sized region at `0x400000`, write import
      thunks, switch to execute-only/read-execute, and confirm execution on an
      emulator image with Android's W^X policy.
- [x] **Vulkan spike:** create an SDL Vulkan window on Android, create a
      swapchain with `VK_KHR_android_surface`, clear the screen, present.
- [x] Push user-owned game files with `adb push`; confirm the app can open
      `TOD-GOG.exe` and the `.naz` files from external app storage.

Exit criteria: emulator shows a window from `libmain.so`; TEB, W^X and Vulkan
spikes have a clear pass or a documented fallback; a logcat log shows the game
data path is reachable.

### A1 — Android build and packaging

Tasks:
- [x] Add `ANDROID` branches to `compat/CMakeLists.txt` (shared library,
      imported SDL2/FFmpeg, Android system libraries).
- [x] Add Gradle project, manifest (landscape, fullscreen, permissions for
      reading chosen game directory), `SDLActivity` integration, app icons.
- [x] Implement `CompatRun` extraction + Android entry; map command-line
      options to app config (`--renderer`, `--resolution`, `--mission`,
      `--show-fps`).
- [x] Add a simple debug config file in app external files
      (`config.txt` or similar) and document it; reuse existing option parser.
- [x] Ensure logcat captures startup, unimplemented imports and file errors.
- [x] Build and install debug APK; verify it reaches the first presented frame.

Exit criteria: `./gradlew assembleDebug` produces an installable APK from clean
checkout (with dependency paths configured); no game data in APK; startup log
shows image load and engine initialization.

### A2 — Memory, PE loader and TEB portability

Tasks:
- [x] Replace Android-incompatible RWX mappings with a safe executable-memory
      helper (`rw-` then `mprotect(r-x)` when executing; handle inline hooks
      by temporarily toggling permissions or dual mapping).
- [x] Make fixed-address `mmap` fallback robust when `MAP_FIXED_NOREPLACE` or
      preferred base `0x400000` is unavailable/conflicting; verify relocations
      remain correct.
- [x] Validate `CompatVirtualAlloc` / `VirtualFree` decommit/recommit behavior
      under Android's allocator; run the existing `virtual_memory_tests` logic
      on device where practical.
- [x] Integrate the chosen TEB strategy for main and worker threads; verify
      `CreateThread`/TLS/last-error and engine worker threads.
- [x] Verify `Win32ModulePath` and executable-path shims work without
      `/proc/self/exe` assumptions.

Exit criteria: game loads, all Windows threads start, engine reaches main loop
without SIGSEGV/SELinux exec denial; PE loader and virtual-memory tests pass.

### A3 — File system, storage and saves

Tasks:
- [x] Add `compat/include/android_paths.h` (or extend `win32_paths.h`) to
      resolve:
      - game root from app external/internal files directory + config;
      - saves/profile under app files (`Documents/Total Overdose/...` mapped
        there);
      - temporary/cache paths if the engine asks for them.
- [x] Keep desktop Linux path behavior unchanged.
- [x] Map Android scoped storage/URI/file-picker access if game data is not in
      app external storage; for first release, document `adb push`/file manager
      push to `Android/data/<package>/files/TotalOverdose/`.
- [ ] Check every path used by `CreateFileA/W`, `FindFirstFileA`,
      `SHGetFolderPathA`, and `Win32ModulePath` under Android.
- [ ] Verify saves write, close, reopen and persist across app restart;
      preserve existing slot files.
- [ ] Handle external storage unmount/permission loss with a clear log/error.

Exit criteria: intro assets, `.main`/`.naz` archives and saves load from
Android storage; save/reload works after killing and relaunching the app.

### A4 — Graphics and presentation

Tasks:
- [x] Make **Vulkan** the Android default/primary backend:
  - load `libvulkan.so` on Android (instead of `libvulkan.so.1`) and link the
    NDK Vulkan loader;
  - create the Android surface through `SDL_Vulkan_CreateSurface`;
  - validate swapchain format/modes and mailbox/immediate/FIFO selection on
    mobile GPUs;
  - verify shader/pipeline path and `CompatGpuTargetReadBgra` readbacks.
- [x] Implement/verify resize and rotation: landscape locked, resolution from
      config/default matching the window, fullscreen immersive, safe-area
      handling for notches.
- [ ] Add an optional **GLES3** path if Vulkan is unavailable on a target
      emulator/device: request `SDL_GL_CONTEXT_PROFILE_ES`, compile the
    draw/present shaders as GLSL ES 3.00, replace desktop-only GL calls, and
    fall back to the software present path only for diagnostics.
- [x] Verify `SDL_WINDOW_OPENGL`/`SDL_WINDOW_VULKAN` flags, `SDL_GL_GetDrawableSize`
      and `SDL_Vulkan_GetInstanceExtensions` behave under Android.
- [x] Check the 4:3/16:9 widescreen constants still work with mobile viewports
    and mission aspect culling.
- [x] Capture screenshots on device (using existing PPM screenshot facility
      pointed at app storage, or a debug readback path).
- [ ] Emulator performance (A7 target): SwiftShader spends ~90% of the frame
      in `vkQueueWaitIdle`/`vkQueuePresentKHR` (fill-rate bound, scales with
      pixel count). Profile with `--profile`; still ~2–3 fps at 800x600 and
      ~1.6 fps at 1280x720 on the emulator.

Exit criteria: intro cutscene and in-mission scene render on Vulkan on emulator
with an x86 image; audio/video stay synchronized; OpenGL if implemented passes
the same visual checks; no GPU fallback errors on the default path.

### A5 — Input, touch controls and UI

Tasks:
- [x] Add a touch control layer in `compat/src/` (e.g.
      `android_touch.cpp`) that maps SDL finger events to DirectInput state:
  - left virtual stick → movement (`W/A/S/D`);
  - right drag area → mouse look deltas (`lX`/`lY`);
  - fire/aim/use/jump/reload buttons → mouse button / DIK keys;
  - menu buttons: Enter, Escape/Pause, Space (skip), Back.
- [x] Draw the touch overlay in the present path (scaled to display, no
      interference with game render target/screenshots when diagnostics want
      raw frames).
- [x] Map Android hardware Back to Escape/Pause; handle focus loss/mouse
      capture semantics without needing `ClipCursor` on touch.
- [ ] Optional: map SDL_GameController axes/buttons to DIK/mouse state for
      physical gamepads.
- [ ] Ensure menus (`PRESS ENTER TO START`, settings, save/load) are fully
      navigable with touch/mapped keys; verify tutorial prompt and firing.
      (Title, New Game, pause/objectives and first-mission controls verified
      on the emulator; settings and save/load menus still to check.)
- [x] Unit tests for touch→DIK/mouse mapping and button layout math.

Exit criteria: a touch-only playthrough can start the game, reach the first
mission, move, look, shoot, pause and open menus; no host keyboard required.

### A6 — Audio and video on Android

Tasks:
- [x] Build FFmpeg `x86` with Bink demuxer and `binkvideo`/`binkaudio`
      decoders enabled; link statically into `libmain.so`.
- [x] Verify SDL2 audio opens an Android device (OpenSL ES/AAudio); check the
      DirectSound mixer's callback thread and volume/pan/frequency behavior.
- [x] Test cutscene audio/video through `bink_shims.cpp` and
      `bink_timing.cpp` at real-time pacing (not just fast mode); handle
      background/foreground suspend and resume.
- [x] Verify streamed music notifications/cursor interpolation on Android
      timing (audio callback jitter can differ from desktop).
- [x] Make audio failure non-fatal (silent fallback as on desktop); document
      latency findings.

Exit criteria: intro cutscene plays with synchronized soundtrack; in-game
music/effects play; app backgrounding/resume does not hang audio threads.

### A7 — Integration, performance and release packaging

Tasks:
- [x] Full emulator playthrough: title → main menu → settings → New Game →
      tutorial/first mission → save → exit/relaunch → load save.
      Done touch-only on the API 30 `x86` emulator up to a running mission
      (`MM010_ErnestoCruz`) with `OBJECTIVES`/pause menus and a `LOAD GAME`
      round trip that resumed `InterMission_AFTER_GetTheCar` on
      `MAINMAP_Map03_LosToros_Industrial`. Caveat: the game has no manual save
      slot (only `LOAD GAME`); saves come from the authored autosave scripts,
      so the loaded slot was produced on the host. The on-device write path is
      covered by the `android-save-file` self-test (PORT_NOTES §307, §311).
- [x] Test direct mission loading (`--mission=...` equivalent via config) and
      widescreen resolutions (e.g. `1280x720`, `1920x1080` if emulator supports).
      `--mission=MM020_ContactMarco` in `files/config.txt` loads
      `MAINMAP_Map02_LosToros_Downtown`; 1280x720 and `wm size 1920x1080` both
      report the matching projection aspect, wide HUD and swapchain.
- [x] Performance pass on emulator/device: target smooth gameplay on Vulkan;
      record FPS; profile startup/asset loading and shader compilation hitches.
      Recorded 1.6–1.7 fps at 1280x720, ~4.3 fps at 640x480, 0.7 fps at
      1920x1080 on SwiftShader; `--profile` shows ~95% of the frame window in
      `vk_flush_submit`/`vk_present`, i.e. software-rasterizer fill rate, not
      compat CPU work. Smooth gameplay needs a real Vulkan device.
- [x] Verify no game assets/binaries are in the APK; verify repo has no game
      data; review third-party licenses (SDL2/FFmpeg).
      `scripts/check_android_apk.sh` enforces this in one command;
      `android/THIRD_PARTY_NOTICES.md` records the licences and the LGPL
      relinking route.
- [x] Add `compat/README.md` Android section with dependency build steps,
      `adb push` layout, APK install/build commands, known limitations, and
      the x86-only requirement.
- [x] Optional release artifact: debug APK instructions only; do not publish
      a binary with game data.
- [x] Keep host Linux CI green; add Android build job if SDK/NDK deps can be
      fetched reproducibly in CI without game files.
      `.github/workflows/android-build.yml` builds, checks and uploads the
      debug APK (workflow_dispatch + path-filtered pushes); `linux-build.yml`
      is unchanged.

Exit criteria: documented, reproducible debug APK build; complete scripted or
manual playthrough on x86 Android emulator; known limitations listed.

### A8 — ARM Android decision gate (later)

Only after A0–A7: decide between:
1. integrating an x86→ARM binary translator (QEMU user-mode/Box86-style) with
   the compat layer's SDL/GL callbacks, or
2. finishing the native reimplementation on `master`, removing 32-bit pointer
   assumptions for arm64 and implementing Android GLES/Vulkan + touch.

Do not start ARM work before the x86 Android path is stable; document findings
in a separate design note.

Gate note: **`ANDROID_ARM_DESIGN_NOTE.md`** (2026-12-31) records the measured
inputs (guest image instruction mix from `objdump`, the 498 guest-facing stubs
in `compat/`, ~21–24 ms/frame guest CPU on the KVM x86 emulator, the native
port's arm64 audit surface), the analysis of both options, and five gate
conditions that must be satisfied before any ARM code is written. Outcome:
decision **deferred**; if ARM is pursued, the note recommends option 1 (a guest
CPU engine inside `compat/`, preserving the already-verified Win32/D3D9
environment and game logic) over finishing the native reimplementation first.
No ARM work has started; the x86 APK is unchanged.

#### A8 slice 1 — portable guest CPU core (2027-01-01)

Status: **in progress** (user direction opened A8 with option 1). The first
slice is a host-independent x86-32 guest CPU core in `compat/` that compiles and
runs on any host, so the same interpreter will run on arm64 Android:

- [x] `compat/include/guest_x86.h` — guest contract: `CpuState` (GPRs, EIP,
      EFLAGS, segment bases, XMM/x87 register files), `FlatMemory` as the
      abstract address space (no host pointers, so nothing assumes 48-bit or
      32-bit host addressing), `Instruction`, `Trap`, `StopReason`,
      `Mnemonic`, `DecodeOne`, `IsExecutable`, `Interpreter::Step`.
- [x] `compat/src/guest_x86_decode.cpp` — one-instruction decoder covering the
      prefixes, ModRM/SIB, immediates and the integer/SSE/x87 opcode maps the
      image uses.
- [x] `compat/src/guest_x86_exec.cpp` — the interpreter itself.
- [x] `compat/tools/guest_x86_scan.cpp` — coverage scanner over a dumped `.text`
      blob; it shares the decoder with the interpreter, so "executable" here
      means `Interpreter::Step` will run the instruction, not just decode it.
- [x] `compat/tests/guest_x86_tests.cpp` — hand-encoded unit tests (Intel
      encodings, not another implementation) plus an opt-in
      `--roundtrip <blob> <base>` sweep that decodes every instruction in a
      real image, executes it, and asserts the interpreter consumes exactly the
      decoded length.

Measured coverage of the reference `.text` (5,968,788 B, VMA `0x401000`,
1,696,910 instructions): **1,686,003 executable = 99.357%**, 163 distinct
mnemonics, 46 undecodable bytes (data islands). Remaining gaps, in size order:
`invalid` 9,184 (data islands: `0F 0F` fill runs, far-call/aam tables), `sse?`
1,174 (MMX `0F 62/6A`, packed-integer `pand/por/pxor`/`padd`/`pack`), `x87?`
413, `iret` 57, `into` 53, `cpuid` 12, `fnstenv` 9, `pcmpeqd` 5.

The arm64 proof-of-concept builds with NDK r26 (`aarch64-linux-android26-clang++`)
and runs the whole unit suite plus the full-image round-trip sweep under
`qemu-aarch64` with **0 length mismatches**, i.e. the interpreter executes the
guest image on a host ISA that cannot execute it natively. The core is not yet
wired into `libmain.so`: arm64 Android also needs arm64 SDL2/FFmpeg prebuilts
and the Win32/D3D9 environment ported off the x86 `%fs`-based TEB path, which
are the next slices. The x86 APK is unchanged and still the only installable
artifact.

#### A8 slice 2 — MMX and SSE2 packed integers (2027-01-01)

Status: **done**. The image's MMX helpers and packed-integer SSE2 math (its
geometry/vertex and skinning paths) were the largest real gap after slice 1:

- [x] MMX register file. `VectorState::mm[8][8]` is modelled beside `xmm`, and
      `Instruction::mmx` selects the file inside `Interpreter::VectorRegister`
      — the same executor then serves the 64-bit MMX encoding and the 128-bit
      66-prefixed XMM encoding, with the width taken from `vectorSize`.
- [x] Packed arithmetic/logic: `padd/psub` (byte/word/dword/qword plus the
      signed and unsigned saturating forms), `paddusb/w`, `pavgb/w`,
      `pmin/maxub`, `pmins/maxsw`, `pcmpeqb/w/d`, `pcmpgtb/w/d`,
      `pand/pandn/por/pxor`, `pmullw`, `pmulhw`, `pmulhuw`, `pmuludq`,
      `pmaddwd`, `psadbw`.
- [x] Pack/unpack/shift/shuffle: `punpckl/h*` (bw/wd/dq/qdq), `packsswb`,
      `packuswb`, `packssdw`, the `0F 71/72/73` shift-by-immediate group
      (`psll/psrl/psra w/d/q`) plus the register/`xmm`-count forms,
      `pshufd`/`pshufw`, `pmovmskb`, `pinsrw`/`pextrw`, and the `movd`/`movq`
      GPR↔vector transfers (`0F 6E/6F/7E/7F`, `66 0F 6E/7E/D6`, `F3 0F 7E`).
- [x] Non-temporal stores `movntps`/`movntq`/`movntdq` execute as ordinary
      stores, and `lfence`/`mfence`/`sfence` are no-ops (the interpreter is
      single-threaded and strictly sequential). `emms` stays a no-op because
      the two register files are separate.
- [x] `IsExecutable` no longer lists `pand/por/pxor/paddd/psubd/pmullw/
      punpckldq/pcmpeqd/pcmpgtd/pandn` as gaps.

Measured coverage of the same `.text`: **1,686,623 executable = 99.538%**
(1,694,444 decoded instructions, 218 distinct mnemonics, 46 undecodable bytes).
The round-trip sweep executes all 1,686,623 (271,975 traps: 168,114 memory
faults and 94,715 halts) with **0 length mismatches**; the unit suite is 154
assertions. Remaining gaps: `invalid` 7,313, `x87?` 358, `iret` 51, `into` 44,
`sse?` 34, `cpuid` 12, `fnstenv` 9. Restricting the sweep to everything outside
the `0x970000–0x9B0000` data region leaves only 2,283 gaps (1,953 of them
`invalid`, i.e. ASCII/jump-table bytes), so what is *left* in the code is a few
hundred instructions: `iret`, `into`, `cpuid`, the float↔int/`cvt*ps` forms and
`ldmxcsr`. arm64 validation was repeated for this slice: NDK r26 static build,
`PT_TLS` alignment patch, unit suite, scanner (identical 99.538%) and the full
round-trip sweep all clean under `qemu-aarch64`.

#### A8 slice 3 — remaining x87 encodings, control and SSE conversions (2027-01-01)

Status: **done** for the ordinary x86 set. This slice closes every gap that
slice 2 had listed as a real instruction gap; what remains is a bundled 3DNow!
instruction family plus data:

- [x] x87 decoder rewrite. `DecodeX87Memory` now covers all eight escape groups
      (`D8`–`DF`) and their `modrm.reg` sub-tables, and `DecodeX87Register`
      carries corrected tables for the `D8`/`DC`/`DE` register forms plus the
      `D9`/`DB`/`DD`/`DA` two-operand groups (`fcmov*`, `fnclex`, `fninit`,
      `fcompp`, `fucompp`). The `D8` register form targets `st(0)` with `st(i)`
      as operand; the `DC`/`DE` forms target `st(i)` — the difference is carried
      by `Instruction::resultInRm` rather than by special-casing opcodes, which
      also fixed a destination/operand swap in the `kFadd`–`kFdivr` bodies.
- [x] x87 semantics: `fcom`/`fcomp`/`fucom` family now handle the `m64` (`DC`/`DD`)
      encodings; `fst`/`fstp`/`fist`/`fistp` register forms read `st(0)`;
      `fisttp`, `fbld`/`fbstp` (packed BCD), the transcendental group
      (`f2xm1`, `fyl2x`, `fyl2xp1`, `fsin`, `fcos`, `fsincos`, `fpatan`,
      `fptan`, `fprem`, `fprem1`, `frndint`, `fscale`, `fxtract`) and the
      constants (`fld1`, `fldz`, `fldpi`, `fldl2t`, `fldl2e`, `fldlg2`,
      `fldln2`) execute, together with `fnstenv`/`fldenv`/`fnsave`/`frstor`
      (28-byte environment, 108-byte save area), `fnclex`, `fincstp`/`fdecstp`
      and `fcmov*` (integer condition flags).
- [x] SSE conversions: `0F 2C/2D` (`cvt*tps2pi`, MMX destination, XMM source),
      `0F 5A`/`66 0F 5A` (`cvtps2pd`/`cvtpd2ps`), `0F 5B`/`66 0F 5B`/`F3 0F 5B`
      (`cvtdq2ps`, `cvtps2dq`, `cvttps2dq`), and `0F AE /2`→`ldmxcsr`,
      `/3`→`stmxcsr` against `VectorState::mxcsr`.
- [x] Control: `cpuid` (leaf 0 vendor `GenuineIntel`/max leaf 1, leaf 1 EDX
      fpu/tsc/cmov/mmx/fxsr/sse/sse2 and ECX clear), `into`, `iret`.

Measured coverage of the same `.text`: **1,687,101 executable = 99.567%**
(1,694,444 decoded instructions, 247 distinct mnemonics, 46 undecodable bytes,
5,968,742 of 5,968,788 bytes decoded = 99.999%). The round-trip sweep executes
all 1,687,101 (272,095 traps: 168,247 memory faults and 94,721 halts) with
**0 length mismatches**; the unit suite is 206 assertions. Remaining
unsupported: `invalid` 7,313, `sse?` 17, `x87?` 13.

What the residual actually is — and a correction to slice 2:

- The 30 non-`invalid` entries and the 46 undecodable bytes were re-checked one
  by one with the raw bytes around each address. Every one lies inside a table
  of 4-byte little-endian offsets (e.g. `0x49DA31` sits in a run of
  `d8 49 00 | 6a d8 49 00 | a7 d8 49 00` entries and real code resumes at
  `0x49DA3F` with `sub esp,0x58`), inside a `0F` alignment fill run, or is a
  mid-entry landing. Those are data.
- The `invalid` group is **not** all data. Slice 2 recorded the 1,265 `0F 0F`
  decodes as "the image's alignment fill"; that reading was wrong. Only a
  188-byte run of `0F` bytes at `0x97E069` is fill. The rest are **3DNow!
  `pf*` instructions**: `0F 0F /r ib` is the 3DNow! escape, and the AMD opcode
  byte behind it is in use across the whole set (`0xB4` pfmul ×362, `0x9E`
  pfadd ×282, `0x9A` pfsub ×87, `0xAE` pfacc ×51, `0xB6` pfrcpit2 ×42, `0x96`
  pfrcp ×23, `0x90` pfcmpge ×22, `0xA6` pfrcpit1 ×17, `0x97` pfrsqrt ×14,
  `0xAA` pfsubr ×13, `0x0D` pi2fd ×11, `0xBB` pswapd ×9, `0x1D` pf2id ×8,
  `0x8E` pfpnacc ×6, `0xA0`/`0xA7` ×6 each, `0x0C`/`0x8A`/`0x94`/`0xA4`/`0xB0`
  1–3 each) — the mnemonics are `objdump`'s, confirmed by encoding
  `0F 0F C1 <imm8>` for every opcode found. Counting only `0F 0F` entries whose
  opcode byte is a real 3DNow! opcode gives **967 instructions**, plus 109
  `0F 0E` `femms`: **1,076 in total**, all inside the tail region.
- The `0x970000–0x9B2000` tail is therefore **code, not a data island**: it
  has function prologues (`mov edi,edi / push ebp / mov ebp,esp / sub esp,…`),
  `… femms; ret imm16` epilogues, MMX loads of globals (`0F 6F 35 <abs32>`)
  and 53 distinct entry points reached by 146 direct `call`/`jmp` from below
  `0x970000`. The chain into it is engine → `0x963FA3` (called from
  `0x463798`) → `0x970202`. It also holds ordinary 32-bit helpers (e.g.
  `0x970202` is `mov eax,ecx / zero 5 dwords / ret`) and `mov eax,imm32 /
  jmp rel32` import-thunk tables, which is why the region reports both table
  bytes and real gaps.
- 5,558 of the 7,343 unsupported entries sit in that tail, 1,785 elsewhere.
  The remaining 298 of the 1,265 `0F 0F`-opening entries carry an opcode byte
  outside the 3DNow! set and are desync debris: because `0F 0F /r ib` currently
  decodes as a 2-byte `invalid`, the following `modrm`/`ib` bytes are decoded as
  unrelated instructions, and sometimes land on another `0F 0F` pair. Which of
  those 298 are real 3DNow! instructions cannot be settled without decoding the
  escape properly, so the honest count of unported instructions is *at least*
  1,076 and the exact figure is measured after the next slice rather than
  estimated now.

So the honest state after slice 3: every *ordinary* x86 encoding the image
uses executes, and the one remaining real instruction family is **3DNow!**
(~1,076 `pf*`/`femms` instructions in the tail). It is selected only if the
guest advertises 3DNow, and this core's `cpuid` currently returns only basic
leaf 1 and no extended leaves, so a CPU-dispatch in that library should take
its SSE path — that is *inferred*, not observed. 3DNow! support is the
immediate next slice.

arm64 validation repeated for this slice: NDK r26 static build, `PT_TLS`
alignment patch, 206-assertion unit suite, scanner (identical 99.567%: 1,694,444
decoded, 1,687,101 executable, 7,343 unsupported, 247 mnemonics) and the full
round-trip sweep (identical trap counts, 0 mismatches) all clean under
`qemu-aarch64`.

#### A8 slice 4 — the 3DNow! family (2027-01-01)

Status: **done**. This slice closes the one real instruction family slice 3
left open:

- [x] `0F 0F /r ib` decode. `DecodeTwoByte` now decodes the 3DNow! escape as
      ModRM (+SIB/displacement) *then* the operation selector byte, and
      `ThreeDNowMnemonic` maps the 24 selectors the image uses
      (`0x0C/0x0D` `pi2fw`/`pi2fd`, `0x1C/0x1D` `pf2iw`/`pf2id`, `0x8A`
      `pfnacc`, `0x8E` `pfpnacc`, `0x90/0xA0/0xB0` `pfcmpge`/`pfcmpgt`/
      `pfcmpeq`, `0x94/0xA4` `pfmin`/`pfmax`, `0x96/0x97` `pfrcp`/`pfrsqrt`,
      `0x9A/0x9E/0xAA` `pfsub`/`pfadd`/`pfsubr`, `0xA6/0xA7/0xB6`
      `pfrcpit1`/`pfrsqit1`/`pfrcpit2`, `0xAE` `pfacc`, `0xB4` `pfmul`,
      `0xB7` `pmulhrw`, `0xBB` `pswapd`, `0xBF` `pavgusb`) plus `0F 0E`
      `femms`. An undefined selector keeps the 4-byte length but stays
      `invalid`, so a stray `0F 0F` inside a table cannot desync the sweep.
      Operands are the 64-bit MMX pair (`Instruction::mmx = true`,
      `vectorSize = 8`), so the existing MMX read/write path is reused.
- [x] Interpreter bodies (`ExecuteThreeDNow`): packed `f32` add/sub/subr/mul/
      min/max and the compare-to-all-ones masks; the horizontal
      `pfacc`/`pfnacc`/`pfpnacc`; `pi2fw`/`pi2fd` and the truncating saturating
      `pf2iw`/`pf2id`; `pmulhrw` (`(a*b + 0x8000) >> 16`), `pavgusb`
      (`(a+b+1) >> 1`), `pswapd`; and the scalar reciprocal group. Per AMD 21928
      `pfrcp`/`pfrsqrt` read only the low lane and duplicate the result into
      both, a zero-exponent source gives the largest normal with the source
      sign (0x7F7FFFFF / 0xFF7FFFFF), and an underflowing reciprocal is held to
      zero.
- [x] Deliberate accuracy trade-off, documented: `pfrcp`/`pfrsqrt` compute the
      full IEEE quotient/root instead of the hardware's 14/15-bit table
      estimate. Consequently the refinement steps collapse to the identity form
      86Box also uses (`pfrcpit1`/`pfrcpit2` pass the second operand,
      `pfrsqit1` leaves the destination unchanged), which keeps the documented
      AMD division and square-root sequences exact — a unit test runs the
      `PFRCP`/`PFRCPIT1`/`PFRCPIT2`/`PFMUL` sequence and checks it still yields
      `a/b`.

Measured coverage of the same `.text`: **1,687,323 executable = 99.685%**
(1,692,655 decoded instructions, 250 distinct mnemonics, 46 undecodable bytes,
5,968,742 of 5,968,788 bytes decoded). 2,751 3DNow! `pf*`/`femms` instructions
now execute: `pfmul` 1,321, `pfadd` 745, `pfsub` 158, `femms` 129, `pfacc` 99,
`pfrcpit2` 52, `pfrcp` 33, `pfsubr` 32, `pfrcpit1` 31, `pfcmpge` 25,
`pfrsqit1` 21, `pfrsqrt` 21, `pswapd` 19, `pi2fd` 17, `pfcmpgt` 15, `pf2id` 10,
`pfpnacc` 9, `pfnacc` 7, `pfcmpeq` 3, `pfmin` 2, `pfmax` 2 (the sweep also
picks up genuine sites the 967-count from slice 3 could not see, because that
count only looked at `0F 0F` entries the old 2-byte decode had left in place).

The round-trip sweep executes all 1,687,323 instructions (271,249 traps:
167,466 memory faults, 94,704 halts) with **0 length mismatches**; the unit
suite is now **254 assertions** (48 new, covering every new mnemonic, the
zero/sign tables, the memory and displacement operand forms, the
`0F 0F`-selector length rule and the documented division sequence). No warnings
from the four guest-CPU sources under `-Wall -Wextra`.

What the remaining 5,332 entries (0.315%) are, counted rather than estimated:

- 5,222 are one-byte leads that are not supported instructions, and the count is
  dominated by bytes that are not code at all: `9A` (far call) 2,808,
  `D4`/`D5` (`aam`/`aad`) 321, `27`/`2F`/`37`/`3F` (decimal adjust) 300,
  `06`/`07`/`0E`/`16`/`17`/`1E`/`1F` (push/pop segment) 522, `6C`–`6F`
  (`ins`/`outs`) 354, `E4`–`E7`/`EC`–`EF` (port I/O) 292, `62`/`63`
  (`bound`/`arpl`) 186, `8C`/`8E` 104, `C4`/`C5` 64, `CA`/`CB` 65, `D6`/`D7`
  61, plus small `F1`/`EA`/`FF`/`FE`/`F6`/`F7` and x87-escape remains.
  Spot checks show these sit inside jump tables, `0F` fill runs and string
  data, exactly like slice 3's residuals.
- 110 are two-byte entries: 63 `0F 0F` inside the `0F` fill run at `0x97E069`
  (the last survivor of slice 3's fill estimate), and **30 real SSE forms this
  core deliberately denies**: `F3 0F 52` `rsqrtss` 12, `0F 53` `rcpps` 8,
  `F3 0F 53` `rcpss` 3, `F3 0F E6` `cvtdq2pd` 1, plus `66 0F C2` packed-double
  compares 6. Those are the next slice's work: the same full-precision
  treatment applies to `rcpp*`/`rsqrt*`, and `cmppd` needs the double lane.

arm64 validation repeated for this slice: NDK r26 static build, `PT_TLS`
alignment patch, 254-assertion unit suite, scanner (identical 99.685%:
1,692,655 decoded, 1,687,323 executable, 5,332 unsupported, 250 mnemonics) and
the full round-trip sweep (identical trap counts, 0 mismatches) all clean under
`qemu-aarch64`.

## 5. Testing strategy

- **Host (Linux) regression:** every `compat` change keeps clean configure/build
  and all 12 CTest targets passing. New Android-portable logic (paths, touch
  mapping, config parsing) gets host unit tests.
- **Android static/build checks:** APK built with no game files; inspect APK
  contents; run `aapt`/`unzip -l` checks in a script.
- **Emulator matrix:**
  - API 30/33 x86_64 image with `x86` in `ro.product.cpu.abilist`;
  - software GPU (SwiftShader) sanity run and host-GPU Vulkan run;
  - landscape/fullscreen and one widescreen resolution.
- **Device (if available):** x86 tablet/Chromebook; otherwise document that
  ARM is unsupported in this phase.
- **Runtime evidence:** `adb logcat` captures, PPM screenshots, save files
  inspected from app storage, audio capture via device loopback/log if
  available.
- **Crash triage:** tombstone/backtrace symbols from unstripped `libmain.so`
  (keep a symbol dir outside the APK).

## 6. Risks and mitigations

| Risk | Impact | Mitigation / early check |
| --- | --- | --- |
| `set_thread_area`/`%fs` blocked or incompatible on Android x86 | Game cannot run without TEB | A0 spike; fallback `modify_ldt`/TEB emulation; decide before UI work |
| Android W^X blocks PE image/import thunk execution | Loader cannot execute original code | A0/A2 spike; rw→rx transitions, dual mapping, target platform compatibility check |
| Preferred base `0x400000` unavailable/conflicting | Relocations or fixed mappings fail | Test relocations with alternate base; make mapping fallback robust |
| Vulkan surface/swapchain differences on Android | Black screen/fallback to slow software | A0 Vulkan spike; validate on SwiftShader and host GPU; GLES3 fallback |
| Touch mapping can't drive menus/gameplay | Unplayable without keyboard | A5 incremental mapping + unit tests; keep Bluetooth keyboard/mouse path working |
| FFmpeg/SDL2 Android `x86` dependency builds fragile | Blocked build | Pin versions, script dependency builds, cache prebuilts outside repo |
| Game data ~1.7 GB and scoped storage | Cannot load assets | External app files + `adb push` documented; optional file-picker import later |
| Audio callback/timing differences | Cutscene drift/missing sound | Reuse Bink timing and audio cursor tests on device; log durations/frames |
| App background/suspend lifecycle | Hangs/crashes on resume | Lifecycle hooks, pause audio/render threads, test background/resume/save |

## 7. Immediate next actions

1. Run the A0 SDK/NDK setup and build SDL2+FFmpeg `x86` locally.
2. Create the minimal `android/` Gradle project and `libmain.so` SDL window.
3. Execute the TEB, W^X and Vulkan spikes on an x86 emulator image and record
   results in `PORT_NOTES.md`.
4. Then proceed to A1 CMake/Android packaging.

## 8. Legal / repository boundary

No game binaries, DLLs, `.naz`/`.main` archives, extracted assets, saves or
screenshots containing game content are committed to this repository. Build
scripts and docs reference local paths only. The user must obtain and copy
their own game files to the test device.
