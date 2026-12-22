# Option B: Linux compatibility layer

This tree is the start of a standalone 32-bit Linux compatibility layer for the
original `TOD.exe`: load the Windows PE image, provide the Win32/Direct3D 9
surface it expects, and execute the original x86 game code natively.

It is deliberately separate from the reimplementation work at the repository
root. On x86-64 Linux no CPU recompiler is needed for the original 32-bit x86
code; the missing piece is a PE loader and the Windows API surface.

## Current milestone (M2)

`tod_compat` currently:

- reads a PE32 image, validates headers and maps sections;
- enumerates imports and base relocations;
- maps the image at its preferred base (`0x400000`) and patches the IAT: every
  import resolves to an implemented Win32 shim or to a logging trap stub;
- installs a Windows TEB/PEB on `%fs` (SEH chain at `fs:0`, self at `fs:0x18`,
  PEB at `fs:0x30`);
- jumps to the PE entry point (`0x005536C0` in `TOD-GOG.exe`) and runs the
  original MSVC CRT startup and the engine's early initialisation.

With the current shims the original code runs the CRT startup, initialises
DirectInput, DirectSound, the D3D9 device and the DieselPower audio plugin
(`DieselPowerImplementation.dll`), loads the `OverdoseIntro` scene from the
`.naz` archives, compiles the script database, and enters the engine's main
loop (each frame increments `Scene::NewFrameNumber` and calls
`IDirect3DDevice9::Present`).  Rendering is a no-op software D3D9 stub, so no
window content is produced yet.

`./build-option-b/tod_compat --run /path/to/TOD.exe` reports the first
unimplemented import as `unimplemented import: <module>!<symbol> (index N)` and
exits with status 127.

Implemented shim families so far: version/last-error/module lookup, heap,
critical sections, TLS, standard handles and console I/O, command line and
environment, string conversion/classification, process/time, PSAPI, Windows
registry, window classes/windows/message pump, GDI/USER32 helpers, dynamic
PE32 DLL loading (`LoadLibraryA`/`GetProcAddress`/`GetModuleHandleA`),
DirectInput 8, DirectSound 8, Direct3D 9 (no-op device and resources), and
Bink Video (synthetic single-frame 640x360 movie).  See
`compat/src/win32_shims.cpp`, `compat/src/dinput_shims.cpp`,
`compat/src/dsound_shims.cpp`, `compat/src/d3d9_shims.cpp` and
`compat/src/bink_shims.cpp` for the exact list.

## Build

The layer is 32-bit because the original image and its pointers are 32-bit.

```bash
cmake -S compat -B build-option-b -G Ninja
cmake --build build-option-b
```

Prerequisites: `cmake`, `ninja-build`, `g++-multilib`.

## Run

```bash
./build-option-b/tod_compat /path/to/TOD.exe          # inspect the image
./build-option-b/tod_compat --run /path/to/TOD.exe    # execute it
```

Use a copy of the game that you own. Game binaries and data are never committed
to this repository.

## Design notes

- The PE image is kept in an image-shaped buffer indexed by RVA.
- Relocations are applied through an explicit load base; the current tool uses
  the preferred base, so the pass validates and counts them without changing
  bytes.
- Imports are recorded as `{module, symbol or ordinal}` for the shim registry
  added in M2.
- The existing reimplementation research in this repository is preserved; this
  is an additional compatibility-layer target, not a replacement commit.
