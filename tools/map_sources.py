#!/usr/bin/env python3
"""Join TOD_tools address annotations with REA's procedure inventory.

Usage: python3 tools/map_sources.py source_annotations.jsonl procedures.jsonl report.jsonl
"""
import json
import sys
from pathlib import Path

ann_path, proc_path, out_path = map(Path, sys.argv[1:4])

annotations = [json.loads(line) for line in ann_path.open(encoding="utf-8") if line.strip()]

procedures = {}
errors = []
for line in proc_path.open(encoding="utf-8"):
    if not line.strip():
        continue
    try:
        obj = json.loads(line)
    except json.JSONDecodeError:
        continue
    if isinstance(obj, dict) and obj.get("type") == "error":
        errors.append(obj.get("result", {}).get("message", "unknown error"))
        continue

    def walk(node):
        if isinstance(node, dict):
            if isinstance(node.get("address"), str) and node["address"].startswith("0x"):
                addr = node["address"].lower()
                name = node.get("value") or node.get("name")
                proc = node.get("procedure")
                is_ext = isinstance(proc, dict) and proc.get("external") is True
                is_thunk = isinstance(proc, dict) and proc.get("thunk") is True
                target = proc.get("thunk_target") if isinstance(proc, dict) else None
                prev = procedures.get(addr)
                if prev is None or (prev[1] is None and name):
                    procedures[addr] = (name, bool(is_ext), bool(is_thunk), target)
            for value in node.values():
                walk(value)
        elif isinstance(node, list):
            for value in node:
                walk(value)

    walk(obj)

rows = []
for a in annotations:
    addr = a["address"].lower()
    name, is_ext, is_thunk, target = procedures.get(addr, (None, False, False, None))
    if name is None:
        status = "missing"
    elif is_ext:
        status = "external"
    elif is_thunk:
        status = "thunk"
    else:
        status = "function"
    rows.append({**a, "status": status, "binary_name": name, "thunk_target": target})

with out_path.open("w", encoding="utf-8") as f:
    for row in rows:
        f.write(json.dumps(row) + "\n")

counts = {}
for row in rows:
    counts[row["status"]] = counts.get(row["status"], 0) + 1
uniq = {}
for row in rows:
    uniq.setdefault(row["address"], row["status"])
uniq_counts = {}
for status in uniq.values():
    uniq_counts[status] = uniq_counts.get(status, 0) + 1

print("errors from REA:", errors[:3])
print("procedures in inventory:", len(procedures))
print("annotation occurrences:", len(rows), counts)
print("unique addresses:", len(uniq), uniq_counts)
print("report:", out_path)
