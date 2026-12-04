#!/usr/bin/env python3
"""Classify TOD_tools sources into Linux-porting buckets by API usage."""
import json
import re
import sys
from pathlib import Path

ROOT = Path(sys.argv[1] if len(sys.argv) > 1 else "../TOD_tools/TOD1")
OUT = Path(sys.argv[2] if len(sys.argv) > 2 else "source_groups.json")

PATTERNS = {
    "win32": [
        r"\bHWND\b", r"\bHINSTANCE\b", r"\bWPARAM\b", r"\bLPARAM\b",
        r"\bMessageBoxA?\b", r"\bReg(Open|Query|Set|Close)", r"\bPeekMessage\b",
        r"\bGetModuleHandle\b", r"\btimeGetTime\b", r"\bGetTickCount\b",
        r"\bCreateFileA?\b", r"\bWinMain\b", r"\bPeekMessage\b",
        r"\bSetCursor\b", r"\bGetDesktopWindow\b", r"\bSTICKYKEYS\b",
    ],
    "d3d9": [
        r"\bIDirect3D", r"\bLPDIRECT3D", r"\bD3D[A-Z_]", r"\bd3d9\b",
        r"\bD3DX", r"\bDirectX::",
    ],
    "dinput_dsound": [
        r"\bLPDIRECTSOUND", r"\bLPDIRECTINPUT", r"\bDirectInput8\b",
        r"\bDSound\b", r"\bDINPUT\b", r"\bIDirectSound", r"\bIDirectInput",
    ],
    "opengl": [r"\bGLFWwindow\b", r"\bglfw[A-Z]", r"\bgl[A-Z][A-Za-z]+\("],
}

compiled = []
for path in sorted(ROOT.glob("*.cpp")):
    text = path.read_text(encoding="utf-8", errors="replace")
    hits = {
        name: sum(len(re.findall(p, text)) for p in pats)
        for name, pats in PATTERNS.items()
    }
    # stdafx.h is included by nearly everything and pulls in all Windows APIs,
    # so it must not by itself decide a file's group.
    groups = [name for name, count in hits.items() if count > 0]
    if "d3d9" in groups:
        group = "d3d9"
    elif "dinput_dsound" in groups:
        group = "dinput_dsound"
    elif "win32" in groups:
        group = "win32"
    elif "opengl" in groups:
        group = "opengl"
    else:
        group = "neutral_candidate"
    compiled.append({
        "file": path.name,
        "group": group,
        "hits": hits,
        "lines": len(text.splitlines()),
    })

headers = []
for path in sorted(ROOT.glob("*.h")):
    text = path.read_text(encoding="utf-8", errors="replace")
    hits = {
        name: sum(len(re.findall(p, text)) for p in pats)
        for name, pats in PATTERNS.items()
    }
    headers.append({"file": path.name, "hits": hits, "lines": len(text.splitlines())})

payload = {
    "root": str(ROOT),
    "cpp_files": len(compiled),
    "groups": {},
    "sources": compiled,
    "headers": headers,
}
for item in compiled:
    payload["groups"][item["group"]] = payload["groups"].get(item["group"], 0) + 1

OUT.write_text(json.dumps(payload, indent=2), encoding="utf-8")
print("cpp files:", len(compiled), payload["groups"])
print("report:", OUT)
