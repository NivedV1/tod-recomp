# .NAZ container format — reverse-engineering notes

Source: `TOD_tools/naztozip.exe` (6,656-byte PE32, SHA-256
`34c953945fe236f4c4b66a001e1dc66681acafca97fef349597f33f9697e54d0`),
analysed with REA/Ghidra. Treat all pseudocode below as analysis output, not
original source.

## Verified from the converter

- `main` is at `0x40161c` (REA reached it via the xref to
  `"2/2 Decrypting file"` @`0x402161`).
- A `.naz` archive must be at least `0x17` bytes.
- The last `0x16` bytes are read into a footer structure.
  - Dword @footer+0 must equal `0x16ED5B50`. This is the same constant as
    `FILE_ZIP_MAGIC_HEADER` in `TOD_tools/TOD1/File.h`.
  - Two 16-bit fields @footer+8 and @footer+10 must be equal. They look like
    the number of entries (e.g. `uk_sounds.naz`: 642/642,
    `videos00.naz`: 40/40).
  - Dword @footer+4 looks like the first-entry offset (0 in both samples).
  - Dword @footer+16 looks like the ZIP central-directory offset
    (`videos00.naz` ≈ file size − 1024).
- `FUN_004013f4` is the payload de-obfuscator. For each byte it computes
  `b = (b >> 6) | (b << 2)` — a **2-bit rotate left**. It processes data in
  2,048-byte chunks at the current file pointer for `param_2` bytes.
  Inverse (for writing): `b = (b >> 2) | ((b & 3) << 6)`.
- `FUN_00401370` is a standard CRC-32 over the file data (table initialised by
  `FUN_00401334`, final XOR `~crc`), matching `zlib.crc32`.
- Each entry has a 46-byte (`0x2e`) header. Its first dword is checked against
  `0x0406F370`. The converter overwrites fields in place to turn it into a
  standard 30-byte ZIP local file header (`0x04034B50`), writes the computed
  CRC-32 into the header, decrypts the payload, then writes ZIP central
  directory entries via `FUN_004014F8`.
- Filename extension rewriting is done by `FUN_004015A0` / `FUN_004015CC`.

## Observed but not yet explained

- The first dword of `uk_sounds.naz` is `0x60F49125`, not `0x0406F370`.
  Searching the first 1 MiB (also after 2-bit rotations) did not find either
  magic or `PK\x03\x04`. Possible explanations, all unproven:
  - entry headers use a different per-file transform or key;
  - the first-entry offset is not dword @footer+4;
  - these archives use a variant of the format the converter expects.
- The exact field mapping from the 46-byte entry header into the ZIP local
  header is still being reconstructed (Ghidra local variable names do not
  preserve stack layout reliably).

## Next steps

1. Disassemble `FUN_0040161c` around the header read and map the 46-byte
   struct offsets onto ZIP local/central header fields.
2. Compare a converted archive from a known-good `.naz` to locate the header
   transform.
3. Extend `tools/naz_inspect.py` into a full extractor once the mapping is
   confirmed. Do not commit extracted assets.

## Tooling

`python3 tools/naz_inspect.py <file.naz> --decrypt-prefix 4096` prints the
footer fields and searches rotated prefixes for known signatures.
