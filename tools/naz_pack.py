#!/usr/bin/env python3
"""Pack a directory tree into a Total Overdose .naz archive.

The .naz layout is documented in NAZ_FORMAT.md: each entry has a 30-byte
local area followed by the 2-bit-rotated filename and the stored payload,
and the central entry headers plus the 16-byte footer are appended at the end.

Examples:
    # Build a fresh archive from an extracted directory.
    python3 tools/naz_pack.py extracted/ --output new.naz

    # Build a modded archive from an original one plus only overridden files.
    python3 tools/naz_pack.py modified/ --base-archive sounds.naz \
        --output mods/my-mod/sounds.naz

Extracted assets are copyrighted and must stay outside the repository.
"""
import argparse
import os
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from naz_extract import (  # noqa: E402
    ENTRY,
    ENTRY_MAGIC,
    FOOTER,
    FOOTER_MAGIC,
    LOCAL_HEADER_SIZE,
    NazArchive,
)


def rotr2(data):
    return bytes(((b >> 2) | ((b & 3) << 6)) & 0xFF for b in data)


def _write_stream(source, output, length, chunk_size=1 << 20):
    remaining = length
    while remaining > 0:
        chunk = source.read(min(chunk_size, remaining))
        if not chunk:
            raise ValueError("unexpected end of source data")
        output.write(chunk)
        remaining -= len(chunk)


def _write_payload(output, payload):
    """Writes a payload and returns (size, crc32)."""
    size = 0
    crc = 0
    if isinstance(payload, Path):
        with payload.open("rb") as handle:
            while True:
                chunk = handle.read(1 << 20)
                if not chunk:
                    break
                output.write(chunk)
                size += len(chunk)
                crc = zlib.crc32(chunk, crc) & 0xFFFFFFFF
        return size, crc
    data = bytes(payload)
    output.write(data)
    return len(data), (zlib.crc32(data) & 0xFFFFFFFF)


def build_naz(input_dir, output_path, base_archive=None):
    """Packs `input_dir` into `output_path` and returns the entry count.

    With `base_archive`, original entries keep their order/metadata and use
    the supplied directory file when present, otherwise the original payload.
    Files present only in `input_dir` are appended in sorted order.
    """
    input_dir = Path(input_dir)
    if not input_dir.is_dir():
        raise ValueError(f"input directory not found: {input_dir}")

    input_files = {}
    for path in sorted(input_dir.rglob("*")):
        if path.is_file():
            input_files[path.relative_to(input_dir).as_posix()] = path

    specs = []
    base = NazArchive(base_archive) if base_archive else None
    if base is not None:
        remaining = dict(input_files)
        for entry in base.entries():
            name = entry["name"].lstrip("/")
            override = remaining.pop(name, None)
            specs.append({
                "name": name,
                "override": override,
                "base_entry": entry,
            })
        for name in sorted(remaining):
            specs.append({
                "name": name,
                "override": remaining[name],
                "base_entry": None,
            })
    else:
        for name in sorted(input_files):
            specs.append({
                "name": name,
                "override": input_files[name],
                "base_entry": None,
            })

    output_path = Path(output_path)
    output_path.parent.mkdir(parents=True, exist_ok=True)
    temporary = output_path.with_name(output_path.name + ".tmp")

    written = []
    with temporary.open("wb") as output:
        base_handle = base.path.open("rb") if base is not None else None
        try:
            for spec in specs:
                name = spec["name"]
                encoded = rotr2(name.encode("utf-8"))
                local_offset = output.tell()

                # Local area: 30-byte placeholder, rotated name, no extra field.
                output.write(b"\0" * LOCAL_HEADER_SIZE)
                output.write(encoded)

                if spec["override"] is not None:
                    size, crc = _write_payload(output, spec["override"])
                else:
                    entry = spec["base_entry"]
                    base_handle.seek(entry["data_offset"])
                    _write_stream(base_handle, output, entry["compressed"])
                    size = entry["compressed"]
                    crc = entry["crc"]

                if spec["base_entry"] is not None:
                    mod_time = spec["base_entry"]["mod_time"]
                    mod_date = spec["base_entry"]["mod_date"]
                else:
                    mod_time = 0
                    mod_date = 0
                written.append({
                    "name": name,
                    "encoded": encoded,
                    "local_offset": local_offset,
                    "size": size,
                    "crc": crc,
                    "mod_time": mod_time,
                    "mod_date": mod_date,
                })
        finally:
            if base_handle is not None:
                base_handle.close()

        first_header = output.tell()
        for item in written:
            output.write(ENTRY.pack(
                ENTRY_MAGIC,
                item["mod_time"],
                item["mod_date"],
                item["crc"],
                item["size"],
                item["size"],
                len(item["encoded"]),
                0,  # extra_len
                0,  # comment_len
                0,  # disk
                0,  # internal attributes
                0,  # external attributes
                item["local_offset"],
                10,  # version made by
                20,  # version needed
                8,   # general-purpose flags (same as shipped archives)
                0,   # compression method: stored
            ))
            output.write(item["encoded"])
        output.write(FOOTER.pack(
            FOOTER_MAGIC,
            0,
            len(written),
            len(written),
            output.tell() - first_header,  # directory size
            first_header,
            0,
        ))

    os.replace(temporary, output_path)
    return len(written)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("input", type=Path,
                        help="directory whose files become .naz entries")
    parser.add_argument("--output", "-o", required=True, type=Path,
                        help="output .naz path")
    parser.add_argument("--base-archive", type=Path,
                        help="original .naz: keep its entries/order and replace only the files present in INPUT")
    args = parser.parse_args()

    try:
        count = build_naz(args.input, args.output, args.base_archive)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(f"wrote {args.output}: {count} entries, {args.output.stat().st_size} bytes")


if __name__ == "__main__":
    main()
