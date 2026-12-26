#!/usr/bin/env python3
"""
Work out what an UNMAPPED identifier is carrying.

    python3 tools/decode_unknown.py 1.csv 0x101 0x102

A frame no DBC describes is still recorded whole, as raw payload bytes. This
reads those bytes back and tries the layouts that actually occur on a CAN bus,
reporting for each field whether it behaves like a signal at all:

  constant            never changes - a node id, a status, padding
  counter             increments by one and wraps - a sequence number
  slow-varying        small steps, bounded range - a real measurement
  noisy               changes by large amounts every frame - wrong layout

The point is not to guess a name. It is to say which byte offsets and widths
are self-consistent, so the DBC entry can be written with evidence behind it
rather than by eye.
"""

import argparse
import struct
from collections import Counter


def load(path, ident, limit):
    raws = []
    with open(path, "r", errors="replace") as f:
        f.readline()
        for line in f:
            p = line.rstrip("\n").split(";")
            if len(p) < 8 or p[2] != ident:
                continue
            h = p[7].strip()
            if not h:
                continue
            try:
                raws.append(bytes.fromhex(h))
            except ValueError:
                continue
            if len(raws) >= limit:
                break
    return raws


def describe(vals):
    """Classify a decoded field by how it moves."""
    n = len(vals)
    uniq = len(set(vals))
    if uniq == 1:
        return "CONSTANT %d" % vals[0]
    diffs = [vals[i] - vals[i - 1] for i in range(1, n)]
    inc1 = sum(1 for d in diffs if d in (1, -1))
    if inc1 > 0.8 * len(diffs):
        return "COUNTER (steps of 1)"
    small = sum(1 for d in diffs if abs(d) <= max(3, (max(vals) - min(vals)) // 20 or 1))
    rng = max(vals) - min(vals)
    kind = "slow-varying" if small > 0.8 * len(diffs) else "noisy"
    return "%s  range %d..%d (span %d)  median %d" % (
        kind, min(vals), max(vals), rng, sorted(vals)[n // 2])


def analyse(path, ident, limit):
    raws = load(path, ident, limit)
    if not raws:
        print("\n=== %s : no raw payload found ===" % ident)
        return
    lens = Counter(len(r) for r in raws)
    print("\n=== %s ===" % ident)
    print("  %d frames sampled, payload length %s"
          % (len(raws), dict(lens)))
    print("  first 6 payloads: %s"
          % ", ".join(r.hex().upper() for r in raws[:6]))

    L = lens.most_common(1)[0][0]
    raws = [r for r in raws if len(r) == L]

    print("\n  -- as unsigned bytes --")
    for i in range(L):
        print("     byte %d   %s" % (i, describe([r[i] for r in raws])))

    for label, fmt, width in (("int16 LE", "<h", 2), ("uint16 LE", "<H", 2)):
        print("\n  -- as %s --" % label)
        for off in range(0, L - width + 1):
            vals = [struct.unpack_from(fmt, r, off)[0] for r in raws]
            print("     offset %d  %s" % (off, describe(vals)))

    if L >= 4:
        print("\n  -- as int32 LE --")
        for off in range(0, L - 3):
            vals = [struct.unpack_from("<i", r, off)[0] for r in raws]
            print("     offset %d  %s" % (off, describe(vals)))


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("csv")
    ap.add_argument("ids", nargs="+")
    ap.add_argument("--limit", type=int, default=4000)
    a = ap.parse_args()
    for i in a.ids:
        analyse(a.csv, i, a.limit)
