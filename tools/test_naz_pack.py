#!/usr/bin/env python3
"""Synthetic round-trip tests for tools/naz_pack.py (no game assets needed)."""
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from naz_extract import FOOTER, NazArchive, extract_entries
from naz_pack import build_naz
from test_naz_extract import build_archive


def check_footer(archive_path):
    raw = Path(archive_path).read_bytes()
    footer = FOOTER.unpack(raw[-FOOTER.size:])
    directory_size, directory_offset = footer[4], footer[5]
    assert directory_size == len(raw) - FOOTER.size - directory_offset, footer


def read_entries(archive_path):
    archive = NazArchive(archive_path)
    result = {}
    with archive.path.open("rb") as handle:
        for entry in archive.entries():
            handle.seek(entry["data_offset"])
            result[entry["name"]] = handle.read(entry["compressed"])
    return result


def main():
    entries = [
        ("sound/first.ogg", b"OggS" + b"\x01" * 128),
        ("video/intro.bik", b"BIK" + b"\x02" * 256),
        ("data/level.main", b"MAIN" + b"\x03" * 64),
    ]
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        base_path = root / "base.naz"
        build_archive(base_path, entries)
        assert read_entries(base_path) == dict(entries)

        # 1. Extract, pack fresh, read back.
        extracted = root / "extracted"
        extract_entries(NazArchive(base_path), list(NazArchive(base_path).entries()),
                         extracted)
        fresh_path = root / "fresh.naz"
        assert build_naz(extracted, fresh_path) == len(entries)
        assert read_entries(fresh_path) == dict(entries)
        check_footer(fresh_path)

        # 2. Edit one file and add a new one, then pad from the base archive.
        changed = root / "changes"
        changed.mkdir()
        changed_file = changed / "video" / "intro.bik"
        changed_file.parent.mkdir(parents=True)
        changed_file.write_bytes(b"BIK" + b"\x09" * 300)
        new_file = changed / "added" / "new.txt"
        new_file.parent.mkdir(parents=True)
        new_file.write_bytes(b"new entry")

        modded_path = root / "modded.naz"
        assert build_naz(changed, modded_path, base_path) == len(entries) + 1
        check_footer(modded_path)
        modded = read_entries(modded_path)
        assert modded["sound/first.ogg"] == dict(entries)["sound/first.ogg"]
        assert modded["data/level.main"] == dict(entries)["data/level.main"]
        assert modded["video/intro.bik"] == b"BIK" + b"\x09" * 300
        assert modded["added/new.txt"] == b"new entry"
        assert list(modded.keys()) == [
            "sound/first.ogg",
            "video/intro.bik",
            "data/level.main",
            "added/new.txt",
        ]

        # 3. Replace only one file (no extraction of the rest).
        single = root / "single"
        single.mkdir()
        (single / "data").mkdir()
        (single / "data" / "level.main").write_bytes(b"MAIN" + b"\x07" * 32)
        single_path = root / "single.naz"
        assert build_naz(single, single_path, base_path) == len(entries)
        check_footer(single_path)
        single_entries = read_entries(single_path)
        assert single_entries["data/level.main"] == b"MAIN" + b"\x07" * 32
        assert single_entries["sound/first.ogg"] == dict(entries)["sound/first.ogg"]
        assert single_entries["video/intro.bik"] == dict(entries)["video/intro.bik"]

        # 4. CLI invocation and extraction back through naz_extract.
        cli_path = root / "cli.naz"
        command = [
            sys.executable,
            str(Path(__file__).resolve().parent / "naz_pack.py"),
            str(changed),
            "--base-archive",
            str(base_path),
            "--output",
            str(cli_path),
        ]
        subprocess.run(command, check=True, stdout=subprocess.DEVNULL)
        out = root / "out"
        extract_entries(NazArchive(cli_path), list(NazArchive(cli_path).entries()), out)
        assert (out / "video" / "intro.bik").read_bytes() == b"BIK" + b"\x09" * 300
        assert (out / "sound" / "first.ogg").read_bytes() == dict(entries)["sound/first.ogg"]
        assert (out / "added" / "new.txt").read_bytes() == b"new entry"

    print("naz packer tests: pass")


if __name__ == "__main__":
    main()
