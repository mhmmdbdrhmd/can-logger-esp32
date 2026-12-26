#!/usr/bin/env python3
"""
Verify a bundle round-trips: every #FILE count lands exactly on the next header.

    python3 tools/bundle_check.py logger.bundle

Worth having as a test rather than a one-off. The first version of the format
appended the separating newline only when a payload did not already end in one,
so the separator was optional and a reader could not know whether to skip a
byte - a round-trip lost frames2.dbc silently, which on the card would mean a
CAN2 map that simply never appeared. The firmware would have coped, because
bundle.cpp peeks before consuming; nothing else would have.
"""
import re
import sys


def check(path, verbose=True):
    raw = open(path, "rb").read()
    if not raw.startswith(b"#DCLB1"):
        print("  not a bundle: no #DCLB1 header")
        return 1
    i = raw.index(b"\n") + 1
    if verbose:
        print("  header: %s" % raw[:i].decode(errors="replace").strip())
    seen = []
    while i < len(raw):
        j = raw.index(b"\n", i) + 1
        line = raw[i:j].decode(errors="replace").strip()
        if line.startswith("#END"):
            if verbose:
                print("  %d file(s), ends cleanly at #END" % len(seen))
            return 0
        m = re.match(r"#FILE (\S+) (\d+)$", line)
        if not m:
            print("  unexpected line where a header was due: %r" % line[:60])
            return 1
        name, ln = m.group(1), int(m.group(2))
        body = raw[j:j + ln]
        if len(body) != ln:
            print("  %s: declared %d bytes, only %d present" % (name, ln, len(body)))
            return 1
        after = raw[j + ln:j + ln + 1]
        if after != b"\n":
            print("  %s: no separator newline after the payload (found %r)"
                  % (name, after))
            return 1
        seen.append(name)
        if verbose:
            print("  %-14s %6d bytes  ok" % (name, ln))
        i = j + ln + 1
    print("  ran off the end without #END")
    return 1


if __name__ == "__main__":
    sys.exit(check(sys.argv[1] if len(sys.argv) > 1 else "logger.bundle"))
