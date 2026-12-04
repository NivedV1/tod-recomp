#!/usr/bin/env python3
"""Extract original-binary address annotations from TOD_tools C++ sources."""
import json
import re
import sys
from pathlib import Path

ROOT = Path(sys.argv[1] if len(sys.argv) > 1 else "TOD_tools/TOD1")
OUT = Path(sys.argv[2] if len(sys.argv) > 2 else "source_annotations.jsonl")
ADDR = re.compile(r"@([0-9A-Fa-f]{6,8})\b")

rows = []
for path in sorted(ROOT.rglob("*")):
    if path.suffix.lower() not in {".cpp", ".h", ".hpp"}:
        continue
    try:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        continue
    for lineno, line in enumerate(lines, 1):
        for m in ADDR.finditer(line):
            addr = int(m.group(1), 16)
            text = line.strip()
            decl = text.split("//")[0].strip().rstrip("{").strip()
            rows.append({
                "address": f"0x{addr:x}",
                "file": str(path.relative_to(ROOT.parent)),
                "line": lineno,
                "declaration": decl[:220],
            })

# Keep all occurrences (the same address may annotate a decl and a definition).
with OUT.open("w", encoding="utf-8") as f:
    for row in rows:
        f.write(json.dumps(row) + "\n")

unique = len({r["address"] for r in rows})
print(f"annotations={len(rows)} unique_addresses={unique} files={OUT}")
