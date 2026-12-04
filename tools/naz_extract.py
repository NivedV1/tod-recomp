#!/usr/bin/env python3
"""List and extract entries from a Total Overdose .naz container.

Format recovered from naztozip.exe with REA; see NAZ_FORMAT.md. The entry
headers live at the end of the file, filenames are 2-bit-rotated, and payload
data is stored unmodified at the start of the archive.

This is analysis tooling. Extracted game assets are copyrighted and must stay
outside the repository.
"""
import argparse
import struct
import zlib
from pathlib import Path

FOOTER_MAGIC = 0x16ED5B50
ENTRY_MAGIC = 0x0406F370
FOOTER = struct.Struct("<IIHHIIH")
ENTRY = struct.Struct("<IHHIIIHHHHHIIHHHH")  # 46 bytes
LOCAL_HEADER_SIZE = 30


def rotl2(data):
    return bytes(((b << 2) | (b >> 6)) & 0xFF for b in data)


class NazArchive:
    def __init__(self, path):
        self.path = Path(path)
        self.size = self.path.stat().st_size
        with self.path.open("rb") as handle:
            handle.seek(-FOOTER.size, 2)
            (self.magic, self.unknown4, self.count_a, self.count_b,
             self.unknown12, self.first_header, self.tail) = FOOTER.unpack(handle.read(FOOTER.size))
        if self.magic != FOOTER_MAGIC or self.count_a != self.count_b:
            raise ValueError("not a recognised .naz archive")
        if not 0 <= self.first_header < self.size - FOOTER.size:
            raise ValueError("bad first-entry offset")

    def entries(self):
        offset = self.first_header
        with self.path.open("rb") as handle:
            for index in range(self.count_a):
                handle.seek(offset)
                raw = handle.read(ENTRY.size)
                if len(raw) != ENTRY.size:
                    raise ValueError(f"truncated header at {offset:#x}")
                (magic, mod_time, mod_date, crc, compressed, uncompressed,
                 name_len, extra_len, comment_len, disk, internal, external,
                 local_offset, version_made, version_needed, flags,
                 compression) = ENTRY.unpack(raw)
                if magic != ENTRY_MAGIC:
                    raise ValueError(f"bad entry magic at {offset:#x}: {magic:#x}")
                encoded_name = handle.read(name_len)
                if len(encoded_name) != name_len:
                    raise ValueError("truncated filename")
                name = rotl2(encoded_name).rstrip(b"\0").decode("utf-8", "replace")
                data_offset = local_offset + LOCAL_HEADER_SIZE + name_len + extra_len
                yield {
                    "index": index,
                    "name": name,
                    "crc": crc,
                    "compressed": compressed,
                    "uncompressed": uncompressed,
                    "data_offset": data_offset,
                    "local_offset": local_offset,
                    "compression": compression,
                    "mod_time": mod_time,
                    "mod_date": mod_date,
                }
                offset += ENTRY.size + name_len + extra_len + comment_len


def extract_entries(archive, entries, output):
    output.mkdir(parents=True, exist_ok=True)
    with archive.path.open("rb") as handle:
        for entry in entries:
            handle.seek(entry["data_offset"])
            payload = handle.read(entry["compressed"])
            if len(payload) != entry["compressed"]:
                raise ValueError(f"truncated payload for {entry['name']}")
            crc = zlib.crc32(payload) & 0xFFFFFFFF
            relative = Path(entry["name"].lstrip("/"))
            destination = output / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(payload)
            print(f"extracted {entry['index']}: {destination} "
                  f"({len(payload)} bytes, crc32={crc:08x})")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("naz", type=Path)
    parser.add_argument("--list", action="store_true", help="list entries and stop")
    parser.add_argument("--extract", type=int, default=-1,
                        help="extract a single entry index")
    parser.add_argument("--all", action="store_true", help="extract every entry")
    parser.add_argument("--output", type=Path, default=Path("."),
                        help="output directory (never commit extracted assets)")
    args = parser.parse_args()

    archive = NazArchive(args.naz)
    print(f"{args.naz}: {archive.count_a} entries, headers at {archive.first_header:#x}")

    if args.list and not (args.extract >= 0 or args.all):
        for entry in archive.entries():
            print(f"{entry['index']:4} {entry['compressed']:10} {entry['name']}")
        return

    selected = [entry for entry in archive.entries()
                if args.all or entry["index"] == args.extract]
    extract_entries(archive, selected, args.output)


if __name__ == "__main__":
    main()
