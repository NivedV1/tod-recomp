# Source ↔ Binary Map (TOD_tools vs unpacked TOD.exe)

Generated 2026-12-04 with `tools/map_sources.py`.

## Inputs

- `source_annotations.jsonl` — 4,271 address annotations from `TOD_tools/TOD1`
  (3,881 unique addresses), extracted by `tools/extract_annotations.py`.
- `procedures.jsonl` — 24,499 procedure rows from REA/Ghidra 12.2 on the
  unpacked no-DVD `TOD.exe`
  (SHA-256 `d0335df01150f56d4cc01d390ebc618da2d5a6bb138129f58431fb6f4c3ffab1`).
  24,315 rows have normal `0x…` addresses; the rest are external imports.
- Output: `source_binary_map.jsonl` (one row per annotation occurrence).

## Classification

| Status | Occurrences | Unique addresses | Meaning |
| --- | ---: | ---: | --- |
| `function` | 1,393 | 1,332 | A Ghidra procedure starts exactly at the annotated address. Highest-confidence source↔binary match. |
| `thunk` | 465 | 456 | Address is a thunk, usually to a body relocated by the no-DVD patch. Use the `thunk_target` field. |
| `missing` | 1,958 | 1,672 | Address lies in a code section but Ghidra defined no procedure there. Could be stale annotation, inlined code, or an unanalysed region — **not proof the function never existed**. |
| `data_reference` | 455 | 421 | Address is in a data/`.rdata` section; annotation refers to a variable, not a function. Expected. |

All located annotations fall in the first `.text` (`0x401000–0x9b3000`),
`.data#1` or `.rdata` of the unpacked image.

## Confirmed high-value areas for the port

Counts are annotation occurrences classified as `function` / `thunk` / `missing`.

| Subsystem | function | thunk | missing | Port step |
| --- | ---: | ---: | ---: | --- |
| `GfxInternal_Dx9.h` | 99 | 10 | 21 | Renderer (step 4) |
| `Node.h` | 131 | 19 | 45 | Game logic (step 8) |
| `FrameBuffer.h` | 27 | 41 | 11 | Renderer (step 4) |
| `File.h` | 32 | 27 | 45 | POSIX filesystem (step 3) |
| `Scene.h` | 26 | 15 | 25 | Game logic (step 8) |
| `ScriptDatabase.h` | 24 | 17 | 8 | Assets/scripts (step 7) |
| `Platform.h` | 12 | 5 | 17 | SDL2 platform layer (step 3) |
| `GfxInternal.h` | 16 | 5 | 5 | Renderer (step 4) |
| `InputGameController.h` / `InputKeyboard.h` / `InputMouse.h` | 21 | 9 | 18 | SDL2 input (step 5) |
| `StreamedSoundBuffer*.h` | 32 | 5 | 40 | SDL2 audio (step 5) |
| `MoviePlayer.h` | 12 | 1 | 22 | FFmpeg/Bink video (step 6) |

Already validated manually: `Platform::QuitGame` @`0x43b930` matches the
decompiled source exactly (`m_QuitRequested = true` → write `1` at `ecx+0x2e`).

## How to use the map

```bash
# confirmed functions in a subsystem
python3 - <<'PY'
import json
for line in open('source_binary_map.jsonl'):
    r = json.loads(line)
    if r['status'] == 'function' and r['file'].endswith('File.h'):
        print(r['address'], r['declaration'])
PY

# decompile one confirmed address with REA
# REA: open_binary(unpacked_no_dvd/TOD.exe) -> analyze_function("0x4378d0")
```

For `thunk` rows, follow `thunk_target` to the real body before decompiling.
For `missing` rows, re-check with a different analyser or use the surrounding
source/xrefs rather than assuming the annotation is wrong.

## Caveats

- The reference EXE is a **no-DVD patch**; parts of the original image were
  rewritten into a code cave. Address equality does not prove semantic
  equality — always compare pseudocode against source.
- Ghidra procedure discovery is incomplete by definition; an empty result is
  an observation, not absence.
- No game logic was executed; all findings are static observations/derivations.

## Next action

Add `source_binary_map.jsonl` to the port workflow, then start the
`CMakeLists.txt` scaffold described in `LINUX_PORT_STEPS.md` step 2.
