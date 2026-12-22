#!/usr/bin/env python3
"""Decode TEXT assets (type 2) from a Total Overdose .main file.

The game stores localized strings in TextAssets as a bit-packed,
dictionary-encoded stream.  Each entry is a uint16 byte offset into the
stream; reading an entry yields an identifier string followed by the display
text (both NUL-terminated).  This mirrors TextAsset::ApplyAssetData /
GetGameString / GetCharacterInfo.

Usage:
  decode_text_assets.py <block.main> [--filter <substring>]
      [--asset <name-substring>] [--index <n>]

Only the locally supplied .main file is read; nothing is written.
"""
import argparse
import os
import struct
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools"))
import main_model as mm  # noqa: E402

TEXT_ASSET_TYPE = 2
INTERNAL_NODE = 0x0A74


def decode_text_asset(data, base):
    """Decode every entry of the TextAsset record at absolute offset base."""
    def rel(off):
        return base + off + struct.unpack_from("<i", data, base + off)[0]

    def cnt(off):
        return struct.unpack_from("<I", data, base + off)[0]

    list2 = rel(0x30)
    c2 = cnt(0x34)
    list3 = rel(0x40)
    c3 = cnt(0x44)
    dict0 = rel(0x50)

    if c2 == 0:
        return []
    indices = struct.unpack_from("<%dH" % c2, data, list2)
    stream = data[list3:list3 + c3]
    nodes = {}

    def node(addr):
        v = nodes.get(addr)
        if v is None:
            next_rel, prev_rel, contents = struct.unpack_from("<iiH", data, addr)
            v = (addr + next_rel, addr + 4 + prev_rel, contents)
            nodes[addr] = v
        return v

    def read_string(start, contents):
        state = [start * 8]

        def next_char():
            cur = dict0
            guard = 0
            while True:
                nxt, prv, ch = node(cur)
                if ch != INTERNAL_NODE:
                    return ch
                bitpos = state[0]
                if (bitpos >> 3) >= len(stream):
                    raise RuntimeError("bitstream EOF at bit %d" % bitpos)
                bit = (stream[bitpos >> 3] >> (bitpos & 7)) & 1
                state[0] = bitpos + 1
                cur = prv if bit else nxt
                guard += 1
                if guard > 10000:
                    raise RuntimeError("dictionary loop")
        if contents:
            while next_char() != 0:
                pass
        out = []
        while True:
            ch = next_char()
            if ch == 0:
                break
            out.append(ch)
        return "".join(chr(c) for c in out)

    result = []
    for value in indices:
        try:
            ident = read_string(value, False)
            text = read_string(value, True)
        except Exception as exc:  # keep going; report per-entry failures
            ident, text = "ERR", str(exc)
        result.append((ident, text))
    return result


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("main_file")
    ap.add_argument("--filter", default=None,
                    help="only print entries whose ident/text contains this "
                         "(case-insensitive)")
    ap.add_argument("--asset", default=None,
                    help="only decode TEXT assets whose path contains this "
                         "(case-insensitive)")
    ap.add_argument("--index", type=int, default=None,
                    help="only decode the entry at this index")
    args = ap.parse_args()

    block = mm.MainBlock(args.main_file)
    data = block.data
    for header, atype, name, _name_addr in block.assets:
        if atype != TEXT_ASSET_TYPE:
            continue
        if args.asset and args.asset.lower() not in name.lower():
            continue
        entries = decode_text_asset(data, header)
        print("===== %s (asset at 0x%X, %d entries)" %
              (name, header, len(entries)))
        for i, (ident, text) in enumerate(entries):
            if args.index is not None and i != args.index:
                continue
            if args.filter and args.filter.lower() not in (
                    ident + " " + text).lower():
                continue
            print("%d %s => %s" % (i, repr(ident), repr(text)))


if __name__ == "__main__":
    main()
