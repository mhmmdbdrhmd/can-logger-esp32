#!/usr/bin/env python3
"""
prune_dbc.py - cut a vendor DBC down to the messages a bus actually carries.

WHY THIS EXISTS
---------------
A vendor DBC is a catalogue of everything a product line can emit. The bus in
front of you carries a fraction of it. The firmware holds the whole map in RAM
to decode live, at roughly

    133 bytes per signal + 48 bytes per message + 24 per value label

so a 1090-message / 8380-signal catalogue asks for about 1.1 MB. An ESP32 has
320 KB of internal RAM in total. Keeping the catalogue is not a tuning problem;
it is a factor of six. Keeping only what the bus sends is usually a factor of
fifty in the other direction, and costs nothing - a message that never appears
decodes nothing whether it is in the map or not.

The identifiers come from your own recording, so this is measured rather than
guessed: whatever the logger saw on that bus is what the pruned map keeps.

USAGE
-----
    # from a recording made by this logger
    python3 tools/prune_dbc.py big.dbc --from-csv 41.csv --bus 2 -o frames2.dbc

    # from an explicit list
    python3 tools/prune_dbc.py big.dbc --ids 0x181,0x281,0x18FEF100 -o out.dbc

    # just tell me what it would cost, change nothing
    python3 tools/prune_dbc.py big.dbc --from-csv 41.csv --bus 2 --report

Identifiers may be written 0x181 or 385. An identifier of more than three hex
digits (or above 0x7FF) is treated as extended, matching how the logger writes
them into the CSV.
"""

import argparse
import re
import sys
from collections import Counter

EXT_FLAG = 0x80000000

BO_RE  = re.compile(r'^BO_\s+(\d+)\s')
SG_RE  = re.compile(r'^\s+SG_\s')
SGN_RE = re.compile(r'^\s+SG_\s+(\S+)\s*(M|m\d+)?\s*:')

# Lines that name a signal as well as a message, so a dropped signal takes its
# comment, its attribute and its value table with it.
VALS_RE = re.compile(r'^VAL_\s+(\d+)\s+(\S+)\s')
VTS_RE  = re.compile(r'^SIG_VALTYPE_\s+(\d+)\s+(\S+)\s')
BAS_RE  = re.compile(r'^BA_\s+"[^"]*"\s+SG_\s+(\d+)\s+(\S+)\s')
CMS_RE  = re.compile(r'^CM_\s+SG_\s+(\d+)\s+(\S+)\s')


def sig_kind(name):
    """What dbcgen says about a signal, read off its name.

    A generated DBC states its own provenance: `Raw_Byte<n>` is the byte passed
    through untouched, `Const_<bit>_<n>` is bits that never moved during the
    one recording it was built from, `Guess_<bit>_<n>` is an inferred boundary
    the file's own header rates at about 69 % correct with scale 1 and no unit.
    Everything else is a real name from the published standard."""
    if name.startswith('Raw_Byte'):
        return 'raw'
    if name.startswith('Const_'):
        return 'const'
    if name.startswith('Guess_'):
        return 'guess'
    return 'std'

VAL_RE = re.compile(r'^VAL_\s+(\d+)\s')
VT_RE  = re.compile(r'^SIG_VALTYPE_\s+(\d+)\s')
BA_RE  = re.compile(r'^BA_\s+"[^"]*"\s+(?:SG_|BO_)\s+(\d+)\s')
CM_RE  = re.compile(r'^CM_\s+(?:SG_|BO_)\s+(\d+)\s')
BU_RE  = re.compile(r'^BU_\s*:')


DASH_SIG_RE = re.compile(r'\bsig=([A-Za-z0-9_]+)\.([A-Za-z0-9_]+)')


def dash_signals(path, bus=None):
    """(message, signal) pairs a dashboard layout draws.

    These are protected from --drop whatever class they fall into. A gauge
    bound to an inferred signal is a deliberate choice somebody made while
    looking at the bus; the generator's opinion of that signal does not
    override it. A cell whose signal is pruned away does not fail loudly - it
    goes blank - so this is the one thing that must not be got wrong."""
    want = set()
    for ln in open(path, errors='replace'):
        m = DASH_SIG_RE.search(ln)
        if not m:
            continue
        if bus is not None:
            # A cell says bus=2 for the second bus and says nothing at all for
            # the first. Without this, pruning bus 2's map warns about every
            # bus 1 cell as a missing signal - which is true of this file and
            # entirely the wrong thing to report.
            b = re.search(r'\bbus=(\d+)', ln)
            if (int(b.group(1)) if b else 1) != bus:
                continue
        want.add((m.group(1), m.group(2)))
    return want


def parse_id(tok):
    """'0x181' / '385' / '0x18FEF100' -> the DBC's numeric id (ext bit set)."""
    tok = tok.strip()
    if not tok:
        return None
    if tok.lower().startswith('0x'):
        body = tok[2:]
        v = int(body, 16)
        ext = len(body.rstrip()) > 3 or v > 0x7FF
    else:
        v = int(tok, 10)
        ext = bool(v & EXT_FLAG)
        v &= ~EXT_FLAG
    return v | EXT_FLAG if ext else v


def ids_from_csv(path, bus):
    """Distinct identifiers seen on one bus, with how often each appeared.

    Counts ROWS, not frames - one frame produces one row per decoded signal -
    so the figure ranks identifiers rather than measuring frame rate. That is
    all it is used for."""
    seen = Counter()
    with open(path, 'r', errors='replace') as f:
        head = f.readline()
        if not head.startswith('t_us;bus;id'):
            sys.exit("%s does not look like a logger CSV (header was %r)"
                     % (path, head[:40]))
        for line in f:
            p = line.split(';', 3)
            if len(p) < 3:
                continue
            if bus is not None and p[1] != str(bus):
                continue
            i = parse_id(p[2])
            if i is not None:
                seen[i] += 1
    return seen


def fmt_id(i):
    return ("0x%08X" % (i & ~EXT_FLAG)) if i & EXT_FLAG else ("0x%03X" % i)


def cost(msgs, sigs, vals):
    return msgs * 48 + sigs * 133 + vals * 24


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('dbc')
    ap.add_argument('-o', '--out', help='where to write the pruned DBC')
    ap.add_argument('--from-csv', help='a recording to take the identifiers from')
    ap.add_argument('--bus', type=int, choices=(1, 2),
                    help='which bus in that recording (default: both)')
    ap.add_argument('--ids', help='comma-separated identifiers instead of a CSV')
    ap.add_argument('--report', action='store_true',
                    help='print what it would cost and write nothing')
    ap.add_argument('--keep-dash', metavar='DASH.CFG',
                    help='never drop a signal this dashboard layout uses, '
                         'whatever class it is in')
    ap.add_argument('--dash-bus', type=int, choices=(1, 2),
                    help='only consider --keep-dash cells for this bus '
                         '(a cell with no bus= is bus 1)')
    ap.add_argument('--budget-kb', type=float, metavar='KB',
                    help='trim until the tables fit in this many KB of heap. '
                         'Dashboard signals are kept first, then the rest of '
                         'their messages, then everything else in file order. '
                         'A message left with no signals is dropped entirely.')
    ap.add_argument('--drop', default='',
                    help='signal classes to discard, comma-separated: '
                         'raw (Raw_Byte*, already in the CSV raw column), '
                         'const (Const_*, never moved), '
                         'guess (Guess_*, inferred boundaries). '
                         '"inferred" is shorthand for all three.')
    args = ap.parse_args()

    drop = set()
    for t in args.drop.split(','):
        t = t.strip()
        if not t:
            continue
        if t == 'inferred':
            drop |= {'raw', 'const', 'guess'}
        elif t in ('raw', 'const', 'guess'):
            drop.add(t)
        else:
            sys.exit("unknown --drop class %r" % t)

    if not args.from_csv and not args.ids and not drop:
        sys.exit("give --from-csv, --ids, or --drop")
    if not args.report and not args.out:
        sys.exit("give -o OUT, or --report to only look")

    if args.ids:
        wanted = {parse_id(t) for t in args.ids.split(',') if t.strip()}
        counts = None
    elif args.from_csv:
        counts = ids_from_csv(args.from_csv, args.bus)
        wanted = set(counts)
    else:
        wanted = None            # every message, filtered only by --drop
        counts = None

    lines = open(args.dbc, 'r', errors='replace').read().splitlines()

    # ---- pass 1: which messages are in the file, and how big is it ------
    have = {}
    cur = None
    n_msg = n_sig = n_val = 0
    for ln in lines:
        m = BO_RE.match(ln)
        if m:
            cur = int(m.group(1))
            have[cur] = 0
            n_msg += 1
            continue
        if SG_RE.match(ln):
            n_sig += 1
            if cur is not None:
                have[cur] += 1
            continue
        if VAL_RE.match(ln):
            n_val += ln.count('"') // 2
        if ln.strip() and not ln.startswith(' '):
            cur = None

    lbl_of_sig = {}
    for ln in lines:
        mm = re.match(r'^VAL_\s+(\d+)\s+(\S+)\s', ln)
        if mm:
            k = (int(mm.group(1)), mm.group(2))
            lbl_of_sig[k] = lbl_of_sig.get(k, 0) + ln.count('"') // 2

    if wanted is None:
        keep, missing = set(have), set()
    else:
        keep, missing = wanted & set(have), wanted - set(have)

    # Which signals survive --drop. A MULTIPLEXOR is never dropped whatever it
    # is called: every m<n> signal in that message is decoded through it, so
    # discarding it would silently take the ones we are keeping with it.
    protect = (dash_signals(args.keep_dash, args.dash_bus)
               if args.keep_dash else set())
    protected_hit, protected_missing = set(), set(protect)

    dropped_sig = set()
    cur = None
    curname = None
    for ln in lines:
        m = BO_RE.match(ln)
        if m:
            cur = int(m.group(1))
            mm = re.match(r'^BO_\s+\d+\s+([A-Za-z0-9_]+)\s*:', ln)
            curname = mm.group(1) if mm else None
            continue
        sg = SGN_RE.match(ln)
        if sg and cur is not None:
            name, mux = sg.group(1), sg.group(2)
            if (curname, name) in protect:
                protected_hit.add((curname, name))
                protected_missing.discard((curname, name))
                continue
            if drop and mux != 'M' and sig_kind(name) in drop:
                dropped_sig.add((cur, name))
            continue
        if ln.strip() and not ln.startswith(' '):
            cur = None
            curname = None

    # ---- the budget: keep what matters until the heap runs out ----------
    #
    # The firmware fits an oversized map by scaling every table down
    # proportionally, which is fair and blind - it has no way to know that the
    # ten signals your dashboard draws matter more than the eight thousand it
    # has never displayed. Here we do know, so the order is explicit:
    #
    #   1. signals the dashboard binds to        (never dropped)
    #   2. the rest of THEIR messages            (context around the gauges)
    #   3. everything else, in file order        (arbitrary, and it says so)
    #
    # A multiplexor rides along with any message that keeps a signal, because
    # every m<n> in that message decodes through it. A message that ends up
    # with nothing is dropped whole - its 48 bytes buy nothing.
    if args.budget_kb is not None:
        budget = int(args.budget_kb * 1024)

        order = []                     # (priority, msg_id, signal_name)
        cur, curname = None, None
        muxof = {}
        for ln in lines:
            m = BO_RE.match(ln)
            if m:
                cur = int(m.group(1))
                mm = re.match(r'^BO_\s+\d+\s+([A-Za-z0-9_]+)\s*:', ln)
                curname = mm.group(1) if mm else None
                continue
            sg = SGN_RE.match(ln)
            if sg and cur is not None and cur in keep:
                name, mux = sg.group(1), sg.group(2)
                if (cur, name) in dropped_sig:
                    continue
                if mux == 'M':
                    muxof.setdefault(cur, []).append(name)
                    continue                    # added with its message
                if (curname, name) in protect:
                    order.append((0, cur, name))
                elif curname in {m for m, _ in protect}:
                    order.append((1, cur, name))
                else:
                    order.append((2, cur, name))
                continue
            if ln.strip() and not ln.startswith(' '):
                cur, curname = None, None

        order.sort(key=lambda t: t[0])

        kept_msgs, kept_sigs, used = set(), set(), 0
        for _, mid, name in order:
            add = 133
            if mid not in kept_msgs:
                add += 48 + 133 * len(muxof.get(mid, []))
            add += 24 * lbl_of_sig.get((mid, name), 0)
            if used + add > budget:
                continue                        # try the next, smaller one
            used += add
            kept_msgs.add(mid)
            kept_sigs.add((mid, name))
            for mx in muxof.get(mid, []):
                kept_sigs.add((mid, mx))

        # Everything not chosen is dropped, messages included.
        for _, mid, name in order:
            if (mid, name) not in kept_sigs:
                dropped_sig.add((mid, name))
        keep = kept_msgs

    # ---- pass 2: emit, keeping every line that survives ------------------
    out = []
    cur = None
    k_msg = k_sig = k_val = 0
    for ln in lines:
        m = BO_RE.match(ln)
        if m:
            cur = int(m.group(1))
            if cur in keep:
                out.append(ln)
                k_msg += 1
            continue
        sg = SGN_RE.match(ln)
        if sg:
            if cur in keep and (cur, sg.group(1)) not in dropped_sig:
                out.append(ln)
                k_sig += 1
            continue
        if SG_RE.match(ln):
            continue
        if ln.strip() and not ln.startswith(' '):
            cur = None

        for rx in (VALS_RE, VTS_RE, BAS_RE, CMS_RE):
            mm = rx.match(ln)
            if mm:
                mid, sname = int(mm.group(1)), mm.group(2)
                if mid in keep and (mid, sname) not in dropped_sig:
                    out.append(ln)
                    if rx is VALS_RE:
                        k_val += ln.count('"') // 2
                break
        else:
          for rx in (VAL_RE, VT_RE, BA_RE, CM_RE):
            mm = rx.match(ln)
            if mm:
                if int(mm.group(1)) in keep:
                    out.append(ln)
                    if rx is VAL_RE:
                        k_val += ln.count('"') // 2
                break
          else:
            # Header boilerplate, BU_, blank lines: keep verbatim. A DBC
            # without its NS_/BS_ preamble is rejected by most desk tools even
            # though this firmware would read it fine.
            out.append(ln)

    before, after = cost(n_msg, n_sig, n_val), cost(k_msg, k_sig, k_val)
    print("%-24s %6d messages %7d signals %6d labels %8.0f KB"
          % ("before:", n_msg, n_sig, n_val, before / 1024))
    print("%-24s %6d messages %7d signals %6d labels %8.0f KB"
          % ("after:", k_msg, k_sig, k_val, after / 1024))
    if wanted is not None:
        print("identifiers wanted: %d, matched in the DBC: %d"
              % (len(wanted), len(keep)))
    if drop:
        print("dropped %d signal(s) of class %s"
              % (len(dropped_sig), "/".join(sorted(drop))))
    if args.keep_dash:
        print("dashboard signals protected: %d of %d referenced by %s"
              % (len(protected_hit), len(protect), args.keep_dash))
        if protected_missing:
            print("\n  WARNING: %d dashboard cell(s) name a signal this DBC "
                  "does not have.\n  Those cells will be blank whatever is "
                  "pruned:" % len(protected_missing))
            for msg, sig in sorted(protected_missing):
                print("     %s.%s" % (msg, sig))

    if missing:
        print("\n%d identifier(s) are on the bus but NOT in this DBC - they stay"
              % len(missing))
        print("raw in the CSV, which is lossless but undecoded:")
        show = sorted(missing, key=lambda i: -counts[i]) if counts else sorted(missing)
        for i in show[:20]:
            print("   %s%s" % (fmt_id(i),
                               ("  %d rows" % counts[i]) if counts else ""))
        if len(show) > 20:
            print("   ... and %d more" % (len(show) - 20))

    if after > 150 * 1024:
        print("\nWARNING: %.0f KB is still too much for an ESP32 without PSRAM."
              % (after / 1024))
        print("Internal RAM is 320 KB in total and Wi-Fi wants a large share.")

    if args.report:
        return

    with open(args.out, 'w') as f:
        f.write("\n".join(out).rstrip() + "\n")
    print("\nwrote %s - copy it to the card as /frames.dbc or /frames2.dbc"
          % args.out)


if __name__ == '__main__':
    main()
