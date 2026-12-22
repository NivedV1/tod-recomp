# Option B: Linux compatibility layer

This tree is the start of a standalone 32-bit Linux compatibility layer for the
original `TOD.exe`: load the Windows PE image, provide the Win32/Direct3D 9
surface it expects, and execute the original x86 game code natively.

It is deliberately separate from the reimplementation work at the repository
root. On x86-64 Linux no CPU recompiler is needed for the original 32-bit x86
code; the missing piece is a PE loader and the Windows API surface.

## Current milestone (M1)

`tod_compat` currently:

- reads a PE32 image;
- validates the DOS/NT headers and optional header;
- maps the section headers into an image-shaped buffer;
- enumerates imports and base relocations;
- reports the entry point, image size and sections.

It does **not** execute the image yet. M2 adds the Win32 runtime and the first
entry-point run.

## Build

The layer is 32-bit because the original image and its pointers are 32-bit.

```bash
cmake -S compat -B build-option-b -G Ninja
cmake --build build-option-b
```

Prerequisites: `cmake`, `ninja-build`, `g++-multilib`.

## Run

```bash
./build-option-b/tod_compat /path/to/TOD.exe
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
