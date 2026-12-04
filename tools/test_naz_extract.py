#!/usr/bin/env python3
"""Synthetic round-trip test for the .naz extractor (no game assets needed)."""
import struct
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from naz_extract import ENTRY, ENTRY_MAGIC, FOOTER, FOOTER_MAGIC, NazArchive, rotl2


def rotr2(data):
    return bytes(((b >> 2) | ((b & 3) << 6)) for b in data)


def build_archive(path, entries):
    data = bytearray()
    headers = bytearray()
    for name, payload in entries:
        encoded = rotr2(name.encode("ascii"))
        local_offset = len(data)
        data.extend(b"\0" * (30 + len(encoded)))  # local header + name placeholder
        data.extend(payload)
        headers.extend(ENTRY.pack(
            ENTRY_MAGIC, 0, 0, 0, len(payload), len(payload),
            len(encoded), 0, 0, 0, 0, 0, local_offset,
            10, 20, 0, 0,
        ))
        headers.extend(encoded)
    first_header = len(data)
    with path.open("wb") as handle:
        handle.write(data)
        handle.write(headers)
        handle.write(FOOTER.pack(FOOTER_MAGIC, 0, len(entries), len(entries),
                                 0, first_header, 0))


def main():
    entries = [
        ("sound/first.ogg", b"OggS" + b"\x01" * 128),
        ("video/intro.bik", b"BIK" + b"\x02" * 256),
        ("data/level.main", b"MAIN" + b"\x03" * 64),
    ]
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        archive_path = root / "synthetic.naz"
        build_archive(archive_path, entries)

        archive = NazArchive(archive_path)
        listed = list(archive.entries())
        assert archive.count_a == len(entries)
        assert [entry["name"] for entry in listed] == [name for name, _ in entries]

        output = root / "out"
        from naz_extract import extract_entries
        extract_entries(archive, listed, output)
        for name, payload in entries:
            assert (output / name).read_bytes() == payload, name
    print("naz extractor round-trip: pass")


if __name__ == "__main__":
    main()
