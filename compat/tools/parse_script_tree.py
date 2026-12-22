#!/usr/bin/env python3
"""Parse script-tree property streams inside Total Overdose .mission/.main assets.

Record layout: [uint32 nodeTag][uint32 propId][value]
  nodeTag bytes: [nodeIndex][context (0x00 mission / 0x02 fragment)][0x40][0x00]
Value sizes: default 4 bytes; prop 0x0C = 12 bytes; prop 0x0D = 16 bytes;
string props = uint32 wordCount followed by wordCount*4 bytes.
A 12-byte descriptor [xx 28 00 00 yy 27 00 00 04 00 00 00] can follow.

Usage:
  parse_script_tree.py <mission-or-main> <asset-index> <stream-start>
      [end|-] [min-node] [max-node] [node-name-substring]

Example (MM010_ErnestoCruz.fragment, asset 4, stream at 0x83f4):
  parse_script_tree.py mm010_ernestocruz.mission 4 0x83f4
"""
import os
import struct
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools"))
import main_model as mm  # noqa: E402

STRING_PROPS = {0x09, 0x0F, 0x26, 0x8B, 0x5B6, 0x84F}
FIXED = {0x0C: 12, 0x0D: 16}


def is_header(d, i, end=None):
    end = len(d) if end is None else end
    if i + 8 > end:
        return False
    if d[i + 3] != 0:
        return False
    if d[i + 2] not in (0x10, 0x40):
        return False
    prop = struct.unpack_from("<I", d, i + 4)[0]
    return prop <= 0x3000


def is_blob(d, i, end=None):
    end = len(d) if end is None else end
    if i + 12 > end:
        return False
    return (d[i + 2] == 0x28 and d[i + 3] == 0 and
            d[i + 6] == 0x27 and d[i + 7] == 0 and
            struct.unpack_from("<I", d, i + 8)[0] == 4)


def decode_val(d, i, prop, size):
    if prop in STRING_PROPS:
        raw = d[i + 12:i + 8 + size]
        return raw.split(b"\0")[0].decode("latin-1")
    if size == 4:
        return struct.unpack_from("<I", d, i + 8)[0]
    return d[i + 8:i + 8 + size]


def parse_stream(d, start, end=None, verbose=False):
    end = end if end is not None else len(d)
    recs = []
    i = start
    while i + 8 <= end:
        if is_blob(d, i, end):
            if verbose:
                print("blob at %x: %s" % (i, d[i:i + 12].hex(" ")))
            i += 12
            continue
        if not is_header(d, i, end):
            if verbose:
                print("desync at", hex(i), d[i:i + 16].hex(" "))
            break
        node = struct.unpack_from("<I", d, i)[0]
        prop = struct.unpack_from("<I", d, i + 4)[0]
        if prop in STRING_PROPS:
            n = struct.unpack_from("<I", d, i + 8)[0]
            size = 4 + 4 * n
        elif prop in FIXED:
            size = FIXED[prop]
        else:
            size = 4
        ni = i + 8 + size
        if ni < end and not (is_header(d, ni, end) or is_blob(d, ni, end)):
            # Resync: find shortest plausible size that lands on a header/blob.
            found = None
            for s in range(4, 0x400, 4):
                k = i + 8 + s
                if k > end:
                    break
                if is_header(d, k, end) or is_blob(d, k, end):
                    if (prop in STRING_PROPS and
                            s == 4 + 4 * struct.unpack_from("<I", d, i + 8)[0]):
                        found = s
                        break
                    found = s
                    break
            if verbose:
                print("resync node 0x%08X prop 0x%X at %x default size %d -> "
                      "%s bytes %s" % (node, prop, i, size, found,
                                        d[i:i + 48].hex(" ")))
            if found is None:
                break
            size = found
        val = decode_val(d, i, prop, size)
        recs.append((i, node, prop, val))
        i = i + 8 + size
    return recs, i


def fmt_val(val):
    if isinstance(val, str):
        return repr(val)
    if isinstance(val, int):
        f = struct.unpack("<f", struct.pack("<I", val))[0]
        return "0x%08X (%d, %.3f)" % (val, val, f)
    return val.hex(" ")


def load(path, asset, start, end=None, verbose=False):
    b = mm.MainBlock(path)
    d = b.asset_data(asset)
    recs, stop = parse_stream(d, start, end, verbose)
    names = {}
    for _off, node, prop, val in recs:
        if prop == 0x0F and isinstance(val, str):
            names[node] = val
    return recs, stop, names, d


def main():
    if len(sys.argv) < 4:
        sys.stderr.write(__doc__)
        return 2
    path = sys.argv[1]
    asset = int(sys.argv[2], 0)
    start = int(sys.argv[3], 0)
    end = int(sys.argv[4], 0) if len(sys.argv) > 4 and sys.argv[4] != "-" else None
    minnode = int(sys.argv[5], 0) if len(sys.argv) > 5 else -1
    maxnode = int(sys.argv[6], 0) if len(sys.argv) > 6 else 0xFFFFFFFF
    pat = sys.argv[7] if len(sys.argv) > 7 else None
    recs, stop, names, d = load(path, asset, start, end, verbose=False)
    try:
        for _off, node, prop, val in recs:
            if minnode <= node <= maxnode:
                nm = names.get(node, "?")
                if pat and pat.lower() not in nm.lower():
                    continue
                print("0x%08X %-40s prop 0x%04X = %s" %
                      (node, nm, prop, fmt_val(val)))
        print("records", len(recs), "stop", hex(stop), "asset len", hex(len(d)))
    except BrokenPipeError:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
