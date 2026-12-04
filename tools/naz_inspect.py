#!/usr/bin/env python3
"""Inspect a Total Overdose .naz container using the format recovered from
naztozip.exe with REA. This is analysis tooling, not a full extractor yet.

Verified facts (see NAZ_FORMAT.md):
  * last 0x16 bytes are a footer whose first dword is 0x16ed5b50
  * the footer holds two equal 16-bit entry counts
  * file payload bytes are obfuscated with a 2-bit byte rotation
"""
import argparse
import struct
from pathlib import Path

MAGIC = 0x16ED5B50
FOOTER_SIZE = 0x16


def rotl2(data):
    return bytes(((b << 2) | (b >> 6)) & 0xFF for b in data)


def rotr2(data):
    return bytes(((b >> 2) | ((b & 3) << 6)) for b in data)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("naz", type=Path)
    parser.add_argument("--decrypt-prefix", type=int, default=0,
                        help="decode the first N bytes of payload and report signatures")
    args = parser.parse_args()

    size = args.naz.stat().st_size
    with args.naz.open("rb") as f:
        f.seek(-FOOTER_SIZE, 2)
        footer = f.read(FOOTER_SIZE)

    magic, first_offset, count_a, count_b, field_12, field_16, tail = struct.unpack(
        "<IIHHIIH", footer)
    print(f"file: {args.naz}")
    print(f"size: {size} bytes")
    print(f"footer magic: 0x{magic:08x} {'OK' if magic == MAGIC else 'MISMATCH'}")
    print(f"first entry offset: {first_offset}")
    print(f"entry counts: {count_a} / {count_b} {'OK' if count_a == count_b else 'MISMATCH'}")
    print(f"field_12: 0x{field_12:08x}  field_16: 0x{field_16:08x}  tail: 0x{tail:04x}")

    if args.decrypt_prefix:
        with args.naz.open("rb") as f:
            prefix = f.read(args.decrypt_prefix)
        for name, decoded in (("rotl2", rotl2(prefix)), ("rotr2", rotr2(prefix))):
            hits = {}
            for signature in (b"PK\x03\x04", b"PK\x01\x02", b"\x70\xf3\x06\x04"):
                hits[signature.hex()] = decoded.find(signature)
            print(f"{name} signatures: {hits}")


if __name__ == "__main__":
    main()
