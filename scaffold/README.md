# Linux build scaffold (step 2 of `LINUX_PORT_STEPS.md`)

This directory contains the files needed to start compiling `TOD_tools`
natively. They are kept here as research artifacts; the live copies are applied
to `../TOD_tools/` locally (that public source tree is not committed to this
repo).

## Files

- `CMakeLists.txt` → copy to `TOD_tools/CMakeLists.txt`
- `cmake/linux_core_sources.cmake` → copy to `TOD_tools/cmake/linux_core_sources.cmake`
- `stdafx_linux.h` → copy to `TOD_tools/TOD1/stdafx_linux.h`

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

`tod_core` is an OBJECT library of 10 sources with the shallowest header graph:
the allocators and `StringsPool.cpp`. It does **not** include `Platform.cpp`,
`File.cpp`, `GfxInternal*.cpp` or any DirectX/DirectSound/DirectInput code.

Result: 10 object files compile cleanly on Linux with no Windows headers and no
DirectX SDK. This is milestone M1 (partial) — a configureable native build
target, not yet a running game.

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

## Known shim limitations

- `CRITICAL_SECTION`, `ULARGE_INTEGER`, `MEMORYSTATUSEX` are dummy types.
- `GlobalMemoryStatusEx` reports zero memory.
- `strcpy_s`/`strcat_s` are thin wrappers.
- Aligned allocation maps to `posix_memalign`.
- `ASSERT_CLASS_SIZE` is disabled; re-enable once layouts are reconciled.

Each of these is a deliberate placeholder to be replaced with real Linux
implementations in steps 3–5.
