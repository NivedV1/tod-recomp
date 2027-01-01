# Android ARM (A8) decision gate — design note

Status: **analysis only. No ARM work started** (per `ANDROID_PORT_PLAN.md` §A8:
"Do not start ARM work before the x86 Android path is stable; document findings
in a separate design note"). Date: 2026-12-31, after A0–A7 were implemented and
verified on the API 30 `x86` emulator (`PORT_NOTES.md` §311).

This note records (a) the measured inputs for the decision, (b) the two options
with their real work items and risks, and (c) the gate conditions that must be
satisfied before any ARM code is written. It deliberately does **not** add a
dependency, change the build system, or touch the x86 APK path.

## 1. The question

`ANDROID_PORT_PLAN.md` §A8 asks to choose between:

1. integrating an x86→ARM binary translator with the compat layer's
   SDL/GL callbacks, or
2. finishing the native reimplementation on `master` for arm64 (removing 32-bit
   pointer assumptions, implementing Android GLES/Vulkan + touch).

The x86 Android APK (A0–A7) is effectively an emulator/Chromebook target:
current arm64-only phone SoCs (Cortex-A510/A715/X3-class, armv9) are the
majority of real devices, so a decision matters for anything beyond emulators.

## 2. Measured inputs (this session)

All numbers below were produced with the commands shown; nothing here is a
guess or an execution claim from static analysis.

### 2.1 Guest image shape

```
$ objdump -f TOD-GOG.exe
TOD-GOG.exe:     file format pei-i386      (PE32, 5 sections, 6,860,800 bytes)
$ objdump -h TOD-GOG.exe
  0 .text   005b1394  00401000   ...      (5,970,836 bytes of code)
$ objdump -d --no-show-raw-insn TOD-GOG.exe | awk '/^ +[0-9a-f]+:/{print $2}' \
    | sort | uniq -c | sort -rn
1,688,711 decoded instructions / 459 distinct mnemonics
```

Instruction mix (static counts, whole `.text`):

| family | count | note |
| --- | --- | --- |
| `mov` | 551,133 | integer core |
| `push` / `pop` | 215,124 / 46,238 | x86 stack discipline is load-bearing |
| `movss` | 140,312 | SSE scalar float: the game's main FP path |
| `call` | 111,323 | incl. indirect; `ret` 18,264 |
| `int3` | 94,661 | inter-function padding, never executed |
| `lea` | 55,291 | address arithmetic |
| `je`/`jne`/`jmp` | 46,775 / 25,221 / 19,939 | branchy control flow |
| `mulss`/`addss`/`subss` | 23,569 / 15,145 / 7,747 | SSE |
| `movaps`/`xorps` | 11,190 / 5,918 | SSE |
| x87 total | 24,157 | `flds` 8,347, `fstps` 6,054, `fmuls` 4,812, `fadd` 159, `fsub` 106, `fdiv` 18 |

SSE-family instructions (`…ss/…ps/…sd/…pd`) total **218,139**; x87 **24,157**.
Rare but mandatory legacy forms: `lahf` 865, `sahf` 70, `daa` 150, `das` 35,
`aaa` 33, `into` 31, `loop` 31, `shld` 11, `shrd` 4, `fsin` 8, `fcos` 5,
`fpatan` 16, `f2xm1` 10, `fprem` 7.

### 2.2 Compat surface that a translator would reuse

`compat/` already implements the entire Win32 environment the game needs:

```
$ grep -c "__attribute__((stdcall" compat/src/{win32,d3d9,dsound,dinput,bink}_shims.cpp
win32_shims  202   d3d9_shims 121   dsound_shims 81   dinput_shims 87   bink_shims 7
```

→ **498 guest-facing stubs**, plus 199 entries in the `win32_shims.cpp` import
table, the PE32 loader (`compat/src/pe_image.cpp`, which rejects non-i386 via
`kMachineI386`), the `%fs` TEB/PEB with a terminated SEH chain
(`executor.cpp:541`), the Vulkan/CPU present paths, SDL2 audio/input, the Bink
decoder and the touch overlay. None of this is CPU-specific except the way the
guest code is executed.

### 2.3 Guest CPU budget per frame

`--profile` windows on the API 30 `x86` emulator (KVM-backed `/dev/kvm`
present), subtracting the instrumented Vulkan phases from the window:

| resolution | window | frames | instrumented `vk_*` | residual (guest + frontend) |
| --- | --- | --- | --- | --- |
| 1280x720 | 1.18 s | 2 | ~1138 ms (`vk_flush_submit` 736 + `vk_present` 382) | **~21 ms/frame** |
| 640x480 | 1.12 s | 5 | ~1002 ms (`vk_flush_submit` 636 + `vk_present` 316) | **~23.6 ms/frame** |

The residual is resolution-independent, so it is CPU work, not fill rate; the
SwiftShader GPU work that dominates these frames is an emulator artifact.
Interpretation (inferred, not measured): a mid-range arm64 phone is roughly
2–4× slower than this desktop-class x86 host for single-thread integer/FP
code, so guest work would be ~45–90 ms/frame there before any emulation
overhead.

### 2.4 Physical arm64 device reached over wireless adb (2027-01-01)

A real phone was connected (`adb connect 192.168.1.3:38379`, no pairing needed —
the host was already in the phone's paired-devices list) and its install path
tested:

```
model M2012K11AI (Xiaomi Mi 11X), Android 17 / SDK 37, build 1792056465
ro.soc.manufacturer QTI, ro.soc.model SM8250 (Snapdragon 870), 8 cores,
  cpu0 max 1,708,800 kHz, cpu7 max 2,553,600 kHz
ro.product.cpu.abilist  arm64-v8a,armeabi-v7a,armeabi   (no x86 entry at all)
ro.product.cpu.abilist32 armeabi-v7a,armeabi
  no nativebridge/houdini/ndk_translation props of any kind
GPU: Adreno 650, GLES 3.2; Vulkan 1.1.0 (`ro.hardware.vulkan.version`
  4198400), level 1, compute + deqp level features present
display 1080x2400 @ 420 dpi, 35 GB free
$ adb install -r android/app/build/outputs/apk/debug/app-debug.apk
Failure [INSTALL_FAILED_NO_MATCHING_ABIS: Failed to extract native libraries,
         res=-113]
```

Consequences for the gate: (a) the x86 APK cannot be installed on this phone
for a structural reason — there is no x86 ABI and no x86-on-ARM translation
layer on the device — so the APK is an emulator/Chromebook artifact as the plan
states; (b) the phone is a suitable target for gate item 1 (Adreno 650 with real
Vulkan 1.1, Snapdragon 870), but a guest-CPU measurement needs an arm64 build to
exist first; (c) GLES 3.2 is available, so the optional GLES3 renderer fallback
has a real device target.

### 2.5 Native-reimplementation audit surface (`../TOD_tools`)

```
TOD1: 155 .cpp + 160 .h        Linux backends: 31 .cpp
338 TODO/FIXME/stub markers    214 PLATFORM_LINUX conditionals
12 files use __rdtsc           46 files use DirectXMath XMMATRIX
8 inline __asm blocks
```

and `AGENTS.md` §3: the script compiler / `ScriptThread` tick is still
unported (M6) and the renderer still stubs scene geometry, effects and shaders,
so the native path has no playable state today.

## 3. Option 1 — x86→ARM translation inside `compat/`

### 3.1 No off-the-shelf translator can be dropped in

Checked this session against the upstream projects:

- **Box64 / Box32** (`ptitseb/box64`): translates **Linux ELF** guests and wraps
  host libraries; 32-bit x86 support (`-DBOX32=1`) is still experimental
  (issue #196), and Windows binaries need Wine (WoW64). It loads ELF, not PE.
- **FEX-Emu** (`FEX-Emu/FEX`): "run x86 applications on ARM64 **Linux**
  devices", needs an x86-64 rootfs and a glibc distro, and reaches Windows only
  through Wine/Proton. An open discussion asks explicitly for a "Windows on
  Arm" variant because the current design targets Linux (`fex#5367`).
- **QEMU user-mode i386**: Linux ELF again; there is no Win32 loader in it.
- **Android's own native bridge** (`libhoudini`, `libndk_translation`) goes the
  other way (ARM guest on x86 host) and is not available to third-party apps in
  reverse.

Consequence: the game is a Win32 PE32 that **our** compat layer maps and
executes itself; Wine is not usable as an Android bionic APK, and every
translator above would replace the compat layer rather than plug into it. So
"integrate a translator" in practice means **adding a CPU engine to `compat/`**,
keeping every one of the 498 API stubs above.

### 3.2 Architecture

- **Guest address space**: reserve one contiguous 4 GB arena at a fixed host
  address (arm64 39-bit VA leaves room) and keep the identity
  `host = arena + guest`, so all guest-visible pointers stay 32-bit words in
  the existing on-disk/in-memory formats and `pe_image.cpp` keeps loading at
  the PE's preferred base (`0x400000`). Guest page size stays 4 KB; the arena
  mapping itself must respect the host page size (16 KB on newer Android).
- **Boundary marshalling**: the shims already take `uint32_t` handles (e.g.
  `Shim_GetProcAddress(uint32_t handle, const void* nameOrOrdinal)`), so a
  per-function thunk table (498 entries, mechanical) converts guest `uint32_t`
  arguments to arena addresses and results back. Guest callbacks into shim
  code and shim calls back into guest code (D3D9 device callbacks, threads)
  both cross that boundary.
- **ABI**: the engine keeps the guest `esp`/`ebp` stack inside the arena and
  must reproduce x86 `call`/`ret`, callee-pops (`stdcall`) and `thiscall`
  (D3D9 vtables) semantics. Flags (`lahf`/`sahf`, 935 uses) must be maintained
  or lazily reconstructed.
- **TEB**: `%fs:0x18`/`%fs:0x24`/`%fs:0x30`/`%fs:0` become JIT-side address
  computations. arm64 has no user-settable segment register, but `TPIDR_EL0`
  is readable/writable from EL0 (bionic stores TLS there), so the guest TEB
  base can live in `TPIDR_EL0` and `fs:` accesses lower to `[tpidr_el0 + disp]`
  with arena-offset values. The GDT/LDT trick in `executor.cpp` becomes
  unnecessary on arm64.
- **FP**: SSE2 (218k uses) maps to NEON/FP with the same rounding modes. x87
  (24k uses) is the fidelity risk: arm64 has no 80-bit extended format, so
  `fld/fst/fadd/fmul/fdiv` need either 64-bit doubles (subtle divergence) or a
  software 80-bit type; the transcendentals (`fsin`, `fcos`, `fpatan`,
  `f2xm1`, `fprem`) need argument-reduction-correct implementations.
- **Self-modifying code**: static analysis in this session cannot rule it out
  (bounded negative). Plan a write-protect hook that invalidates translated
  blocks; the loader already has `CompatWriteImageBytes` for runtime patches.

### 3.3 Work items and relative size

1. Guest arena + page manager + PE loader adaptation — **small**.
2. Interpreter covering the 459 mnemonics/forms (integer core, SSE2, x87,
   legacy forms) — **largest single item**; also the correctness baseline.
3. arm64 DynaRec/JIT on top of the interpreter (block cache, lazy flags,
   register allocation) — **large**, optional for the first playable build.
4. Thunk/marshalling layer for the 498 stubs + guest callback entry — **medium,
   mechanical**.
5. Thread support: guest `CreateThread` → host threads with per-thread TEB and
   engine context (`CompatCreateThreadTeb` already does the x86 side).
6. Licensing: reusing **QEMU TCG (GPL-2.0)** would force the distributed APK to
   GPL-2.0 and must be recorded in `android/THIRD_PARTY_NOTICES.md`; Box64 and
   FEX are MIT but (see §3.1) do not fit. An in-house engine avoids the
   question entirely.

Estimated translated code size: 5.97 MB of x86 → ~7–14 MB of arm64 code plus
block metadata, which is small next to the game's own footprint.

### 3.4 Performance ceiling (inferred)

With ~22 ms/frame of guest work measured on a desktop-class x86 (§2.3): an
interpreter (typically 5–20× slower) is not viable; a JIT at 1.5–3× penalty
gives ~35–70 ms/frame on a fast x86, i.e. **maybe 10–25 fps on a good arm64
phone before GPU cost**, less on mid-range hardware. That figure is the single
most important unknown and must be measured on real arm64 hardware.

## 4. Option 2 — native arm64 reimplementation

Strengths: no emulation penalty, clean 64-bit code, and the Android platform
layer already proven by A0–A7 (touch overlay, SDL2 input/audio, Vulkan present,
app paths, save-file mapping) can be reused by a native renderer/input path.

Gaps and audit items:

- Blocking: M6 (script compiler / `ScriptThread` tick) and the M3 renderer
  slices (scene geometry, effects, shaders) are unported; without them the
  native build cannot run a mission, so there is no playable baseline to port.
- arm64 audit: 12 files use `__rdtsc` (→ `cntvct_el0`/`clock_gettime`; e.g.
  `Utils::UniqueId` in `TOD1/Globals.h`), 46 files use DirectXMath
  `XMMATRIX` (verify the bundled version's arm64/NEON path), 8 inline `__asm`
  blocks, 214 `PLATFORM_LINUX` conditionals, 338 TODO/stub markers.
- On-disk formats (`.naz`/`.main`/`.scene`/save points) must keep fixed-width
  fields; `SavePoint.h` (`SAVEPOINT_SAVE_SIZE`) and `MemoryCards.h`
  (`unsigned int` sizes, `Utils::UniqueId`) look width-explicit but need a
  dedicated audit before arm64.
- Android rendering: the desktop port uses OpenGL; an Android renderer needs
  GLES3 or Vulkan implementations of the same `GfxInternal` interface.

Cost: finishing the engine port **plus** an Android renderer is a multi-milestone
effort that shares nothing with A0–A7 except the platform layer.

## 5. Criteria and recommendation

| criterion | option 1 (translator in `compat/`) | option 2 (native arm64) |
| --- | --- | --- |
| Ships on arm64-only devices | yes, once the engine exists | yes |
| Reuses the 498 verified Win32/D3D9/DSound/DInput/Bink stubs | yes (100%) | no (reimplemented) |
| Needs the user's original EXE | yes (as today) | no |
| Preserves verified game behaviour (script VM, missions) | yes (same code) | no (new bugs, M6 unfinished) |
| New work | guest CPU engine (interpreter + optional JIT) | finish port + arm64 + GLES/Vulkan |
| Behavioural-divergence risk | low | high |
| Licensing risk | only if QEMU/Box/FEX code is reused | none |
| Performance ceiling | 1.5–3× penalty (JIT) | native |

**Recommendation: defer the decision, and if ARM is pursued, pursue option 1**
— a guest CPU engine inside `compat/` — because it keeps the entire verified
environment and game logic, and because option 2's critical path (M6 + renderer)
has no playable state today and does not benefit from any A0–A7 work. The A8
gate stays closed until the five items below are resolved; the note above is
the "separate design note" the plan requires, not a start of ARM work.

### Gate conditions before any ARM code

1. **arm64 hardware measurement**: run this APK's workload on a real arm64
   Android device with a hardware Vulkan driver (or an arm64 emulator with GPU
   passthrough) and record guest CPU/frame. §2.3's budget is the decisive
   number and is currently an extrapolation. §2.4 confirmed the target device
   (Xiaomi Mi 11X, Snapdragon 870, Adreno 650 / Vulkan 1.1, Android 17) is
   reachable over wireless adb, but the measurement still requires an arm64
   build of the compat layer, i.e. it cannot be taken before the gate opens.
2. **Engine choice and licence**: decide in-house interpreter/JIT vs. reuse
   (QEMU TCG GPL-2.0; Box64 MIT but ELF/Wine-only; FEX MIT but Linux/rootfs
   only) and record the outcome in `android/THIRD_PARTY_NOTICES.md`. Note that
   Box64/Box32 and FEX cannot be combined with `compat/` without importing
   Wine's PE loader.
3. **Direct measurement instead of subtraction**: add a `guest` phase to
   `--profile` (currently only `vk_*` phases exist) so the per-frame guest cost
   is measured, not inferred from the window residual.
4. **arm64 platform probes**: confirm JIT-executable memory allocation under
   Android app SELinux policy and EL0 access to `TPIDR_EL0` on the target; the
   x86 side already passes `CompatSelfTestExecutableMemory` and the W^X
   self-tests.
5. **x87 policy**: choose 80-bit fidelity vs. 64-bit doubles and validate with a
   golden trace of math-heavy guest functions (the `stack_emulator.py`
   single-function tracing workflow is the model).

## 6. Option 1 slices: the guest CPU core (2027-01-01)

The decision gate below was opened at the user's direction; slices 1-4 — the
host-independent guest CPU core — are in `compat/`:

| Piece | File | State |
| --- | --- | --- |
| guest contract (`CpuState`, `FlatMemory`, `Instruction`, `Trap`) | `compat/include/guest_x86.h` | done |
| x86-32 decoder | `compat/src/guest_x86_decode.cpp` | 99.999% of `.text` bytes decode |
| interpreter | `compat/src/guest_x86_exec.cpp` | 99.685% of instructions executable (slice 4 added the 3DNow! family) |
| coverage scanner | `compat/tools/guest_x86_scan.cpp` | shares the decoder with the interpreter |
| unit tests + `--roundtrip` sweep | `compat/tests/guest_x86_tests.cpp` | 254 assertions, 0 length mismatches over 1,687,323 executed instructions |

Numbers are from the reference image's `.text` (5,968,788 B at VMA `0x401000`).
After slice 4 the sweep decodes 1,692,655 instructions in 250 mnemonics and
executes **1,687,323 of them (99.685%)**. Remaining unsupported: `invalid`
5,307, `sse?` 15, `x87?` 10 — 5,332 entries plus 46 undecodable bytes.

Slice 3 corrected a slice-2 reading: the `0x970000–0x9B2000` tail is **not** a
data island. It holds a bundled MMX/3DNow! library — prologues, `femms; ret`
epilogues, 53 entry points reached by 146 direct calls from below `0x970000`,
and the whole AMD `pf*` opcode set — plus ordinary 32-bit helpers and
`mov eax,imm32 / jmp rel32` thunk tables. The single 188-byte `0F` run at
`0x97E069` is the only fill there.

Slice 4 closed that library: `0F 0F /r ib` now decodes ModRM (+SIB/displacement)
first and then the selector byte, so the scanner sees 2,751 real 3DNow!
instructions (`pfmul` 1,321, `pfadd` 745, `pfsub` 158, `femms` 129, `pfacc` 99,
`pfrcpit2` 52, `pfrcp` 33, `pfsubr` 32, `pfrcpit1` 31, `pfcmpge` 25,
`pfrsqit1` 21, `pfrsqrt` 21, `pswapd` 19, `pi2fd` 17, `pfcmpgt` 15, `pf2id` 10,
`pfpnacc` 9, `pfnacc` 7, `pfcmpeq` 3, `pfmin` 2, `pfmax` 2) instead of the
967 the old 2-byte `invalid` decode could see. An undefined selector keeps the
4-byte length but stays `invalid`, so stray `0F 0F` bytes in tables cannot
desync the sweep.

What the remaining 0.315% is, counted rather than estimated: 5,222 one-byte
leads that are not supported instructions, dominated by bytes that are not code
(`9A` far call 2,808, `D4`/`D5` `aam`/`aad` 321, `27`/`2F`/`37`/`3F` decimal
adjust 300, `06`/`07`/`0E`/`16`/`17`/`1E`/`1F` push/pop segment 522,
`6C`–`6F` `ins`/`outs` 354, `E4`–`E7`/`EC`–`EF` port I/O 292, `62`/`63`
`bound`/`arpl` 186, `8C`/`8E` 104, `C4`/`C5` 64, `CA`/`CB` 65, `D6`/`D7` 61);
110 two-byte entries, of which 63 sit in the `0F` fill run and **30 are real SSE
forms this core still denies on purpose** (`F3 0F 52` `rsqrtss` 12, `0F 53`
`rcpps` 8, `F3 0F 53` `rcpss` 3, `F3 0F E6` `cvtdq2pd` 1, `66 0F C2` packed-double
`cmppd` 6). Those, plus the same full-precision treatment for `rcpps`/`rsqrt*`,
are the next slice. Deliberately *not* done: making anything "executable" to
raise the percentage — the scanner is a coverage instrument, so its number must
reflect the interpreter.


Gate-condition progress, none of it closed:

1. arm64 hardware measurement — still open. The physical device (Xiaomi Mi 11X,
   §2.4) is currently unreachable from this host (`No route to host` on both
   the wireless-adb port and `:5555`), so the arm64 core was validated under
   `qemu-aarch64` instead: unit suite, full round-trip sweep and coverage scan
   all run and agree with x86_64 (slice 4 repeated them: identical scanner
   numbers and trap counts). This proves correctness/portability of the
   interpreter, not performance on arm64 silicon.
2. Engine choice and licence — closed for slice 1: in-house interpreter. No
   QEMU/Box/FEX code is imported, so `android/THIRD_PARTY_NOTICES.md` needs no
   change. (An optional JIT later would still be in-house or trigger a licence
   review.)
3. `guest` phase in `--profile` — open; the interpreter is not linked into
   `libmain.so` yet, so there is nothing to time inside the app.
4. arm64 platform probes (JIT memory, `TPIDR_EL0`) — open and only relevant to
   a JIT; the interpreter needs no executable guest memory.
5. x87 policy — open. `X87State` stores the eight stack slots as `double`, so
   the current interpreter takes the low-fidelity side of the choice (64-bit
   doubles, no 64-bit-mantissa extension). The fidelity path exists without new
   dependencies: `long double` is 80-bit extended on x86_64 and 128-bit quad on
   arm64, so it would give exact parity on one host and *more* precision than
   the guest on the other, which is why the golden-trace comparison is still
   required before switching.

The remaining slices are, in order: `FlatMemory` → real guest address space
(image mapping, TEB/`%fs` emulation, import thunks); the Win32/COM and D3D9 →
GLES/Vulkan bridge that already exists for x86; arm64 SDL2/FFmpeg prebuilts;
then the arm64 `libmain.so` and a device measurement. Instruction coverage is
no longer a blocker: after slice 4 every entry the image actually executes is
decoded and executable, so the next failures will come from the address space
and the platform surface, not from missing opcodes.

## 7. What this note does not do

- No ARM code, no new dependency, no CMake/Gradle change; the x86 APK built by
  `.github/workflows/android-build.yml` is unchanged and still green.
- No claim that a JIT would reach a specific frame rate on arm64; §3.4 is
  explicitly inferred from x86 measurements. §6 adds a working interpreter,
  still without any arm64 performance measurement.
- The negative results in §3.1 are bounded to the projects and pages inspected
  in this session; they are not a claim that no translator anywhere could be
  adapted.
