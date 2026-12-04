#!/usr/bin/env python3
"""Inspect a Total Overdose .naz archive footer and first entry.

Uses the format recovered from naztozip.exe with REA; see NAZ_FORMAT.md.
"""
import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from naz_extract import FOOTER_MAGIC, ENTRY_MAGIC, NazArchive


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("naz", type=Path)
    parser.add_argument("--entries", type=int, default=3,
                        help="number of entries to print")
    args = parser.parse_args()

    archive = NazArchive(args.naz)
    print(f"file: {args.naz}")
    print(f"size: {archive.size} bytes")
    print(f"footer magic: 0x{archive.magic:08x} "
          f"{'OK' if archive.magic == FOOTER_MAGIC else 'MISMATCH'}")
    print(f"entry counts: {archive.count_a} / {archive.count_b}")
    print(f"first header offset: {archive.first_header:#x}")
    print(f"unknown fields: +0x04={archive.unknown4:#x} "
          f"+0x0c={archive.unknown12:#x} tail={archive.tail:#x}")

    for index, entry in enumerate(archive.entries()):
        if index >= args.entries:
            break
        print(f"  {entry['index']:4} {entry['compressed']:10} "
              f"{entry['local_offset']:#10x} {entry['name']}")
        assert ENTRY_MAGIC == 0x0406F370


if __name__ == "__main__":
    main()
