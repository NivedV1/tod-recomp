# .NAZ container format — reverse-engineering notes

Source: `TOD_tools/naztozip.exe` (6,656-byte PE32, SHA-256
`34c953945fe236f4c4b66a001e1dc66681acafca97fef349597f33f9697e54d0`),
analysed with REA/Ghidra. The main routine is `0x40161c`; its full
pseudocode is
`ev_3a1d40dd71ca1f1aa1c919a10ff141f394642f13e5ef8de2faf2712f620ea058`.
Treat pseudocode as analysis output, not original source. Field offsets below
come from the x86 disassembly, which is more reliable than Ghidra's local
variable names.

## Footer (last 0x16 bytes)

| Offset | Type | Meaning |
| --- | --- | --- |
| `0x00` | u32 | magic `0x16ED5B50` |
| `0x04` | u32 | unused/0 in observed archives |
| `0x08` | u16 | entry count A |
| `0x0a` | u16 | entry count B (must equal A) |
| `0x0c` | u32 | directory size in bytes (from `+0x10` to the end of the entry headers, i.e. file size − 22 − `+0x10`) |
| `0x10` | u32 | offset of the first entry header |
| `0x14` | u16 | trailing field, 0 in observed archives |

The converter checks `magic` and `count_a == count_b`. It seeks to the
footer-offset field at `+0x10` to find the entry headers. Earlier notes
incorrectly identified `+0x04` as this offset; that was a Ghidra naming error.

## Entry header (0x2e = 46 bytes, at the end of the file)

Headers are contiguous. Each is followed by `name_len` filename bytes and
`extra_len` extra bytes; the next header starts at
`previous + 0x2e + name_len + extra_len + comment_len`.

| Offset | Type | Meaning |
| --- | --- | --- |
| `0x00` | u32 | magic `0x0406F370` (converter rewrites it) |
| `0x04` | u16 | DOS modification time |
| `0x06` | u16 | DOS modification date |
| `0x08` | u32 | CRC-32 — `0` in the archives; converter computes it |
| `0x0c` | u32 | compressed size |
| `0x10` | u32 | uncompressed size |
| `0x14` | u16 | filename length |
| `0x16` | u16 | extra-field length |
| `0x18` | u16 | comment length |
| `0x1a` | u16 | disk number start |
| `0x1c` | u16 | internal attributes |
| `0x1e` | u32 | external attributes |
| `0x22` | u32 | local-header offset (cumulative output position) |
| `0x26` | u16 | version made by |
| `0x28` | u16 | version needed |
| `0x2a` | u16 | general-purpose flags |
| `0x2c` | u16 | compression method (0 = stored) |

This is a ZIP central-directory header with a different signature: the
converter writes `0x02014B50` over `0x0406F370`, computes the CRC-32 into
`+0x08`, and emits a 30-byte ZIP local header `0x04034B50` using fields
`+0x04`, `+0x08`, `+0x0c`, `+0x10`, `+0x14` and `+0x16`.

## Data region and filename encoding

- Payload data begins at file offset 0. For entry *i*, the data starts at
  `local_offset + 0x1e + name_len + extra_len`, where `local_offset` comes
  from the header at `+0x22`.
- Payload bytes are **not obfuscated**. The earlier claim that the 2-bit
  rotate applied to payloads was wrong: `FUN_004013f4` is called with the
  *filename length*, and the extracted OGG/BINK files begin with their
  native signatures (`OggS`, `BIK`).
- Filenames **are** 2-bit rotated. Decode with
  `b = ((b << 2) | (b >> 6)) & 0xff`; encode with the inverse
  `b = (b >> 2) | ((b & 3) << 6)`.
- The archive header CRC field is zero; a usable CRC-32 can be computed over
  the extracted payload (`zlib.crc32`).

## Validation

- `uk_sounds.naz`: 642 entries; entry 0 extracts to
  `data/cutsequences/cutsequence_final/end_credits/uk_end_credits.ogg`
  (108,279 bytes), identified by `file` as Ogg Vorbis stereo 44.1 kHz.
- `videos00.naz`: entry 1 extracts to `deadline_vignette_pc_lores.bik`
  (2,817,484 bytes); `ffprobe` reports `binkvideo`, 640×360, 7.03 s.
- `blocks.naz`: 759 entries; first names are localized `.mission` assets.
- The native `stream_smoke` played the extracted OGG and `movie_smoke`
  uploaded 211 frames of the extracted Bink video into `Texture_OGL`.
- `tools/test_naz_extract.py` builds a synthetic archive and verifies
  listing and byte-exact extraction without any game assets.

## Tooling

```bash
python3 tools/naz_extract.py <file.naz> --list
python3 tools/naz_extract.py <file.naz> --extract 0 --output /tmp/out
python3 tools/naz_pack.py <directory> --output <file.naz>
python3 tools/naz_pack.py <changes> --base-archive <file.naz> --output <modded.naz>
python3 tools/test_naz_extract.py
python3 tools/test_naz_pack.py
```

Extracted assets are copyrighted. Never commit them to the repository.
