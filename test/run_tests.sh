#!/usr/bin/env bash
# ============================================================================
#  Host-side tests for the portable logic.
#
#  These compile the REAL sources from src/ against the small shims in shim/,
#  so they exercise the same code the firmware runs - no ESP32, no CAN hardware
#  and no SD card. They cover the parts where a silent bug would corrupt a
#  recording without anyone noticing: the DBC parser, bit extraction, scaling,
#  CSV row construction, the CANopen framing layer and the logger.
#
#      ./test/run_tests.sh
#
#  Also type-checks every module under -Wall -Wextra. Note the shims are not the
#  real ESP-IDF/Arduino APIs, so this cannot catch an SDK signature mismatch -
#  only a real `pio run` does that.
# ============================================================================
set -uo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
src="$here/../src"
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT

# Run from the repository root, whatever directory the caller was in: several
# tests open fixtures by repo-relative path, and a suite whose result depends
# on the caller's working directory fails for reasons unrelated to the code.
cd "$here/.." || exit 1

CXX="${CXX:-g++}"
FLAGS=(-std=c++17 -Wall -Wextra -Wno-unused-parameter -I "$here/shim" -I "$src")

fail=0

echo "=== type-checking every module ==="
for f in dbc canopen decode logger mcp2515 recorder netcfg dash dashstore cantx webui webpage mem bundle; do
    if "$CXX" "${FLAGS[@]}" -c "$src/$f.cpp" -o "$out/$f.o" 2>"$out/$f.err"; then
        echo "  ok   $f.cpp"
    else
        echo "  FAIL $f.cpp"; sed 's/^/       /' "$out/$f.err" | head -20; fail=1
    fi
done

run_test() {                      # name, source, extra sources...
    local name="$1"; shift
    local main="$1"; shift
    echo
    echo "=== $name ==="
    if "$CXX" "${FLAGS[@]}" "$main" "$@" -o "$out/t"; then
        "$out/t" || fail=1
    else
        echo "  FAIL could not build $name"; fail=1
    fi
}

run_test "DBC parser and signal decoding" "$here/test_dbc.cpp"     "$src/dbc.cpp"
run_test "CANopen framing"                "$here/test_canopen.cpp" "$src/canopen.cpp"
run_test "the CANopen bring-up sequence"  "$here/test_canopen_boot.cpp" "$src/canopen_boot.cpp" "$src/logger.cpp" "$src/mcp2515.cpp" "-DSJ_PURE_ONLY"
run_test "CSV schema"                     "$here/test_decode.cpp"  "$src/decode.cpp" "$src/dbc.cpp"
run_test "logger"                         "$here/test_logger.cpp"  "$src/logger.cpp"
run_test "MCP2515 driver and transmit"    "$here/test_mcp2515.cpp" "$src/mcp2515.cpp"
run_test "frame-map heap budget"          "$here/test_heapfit.cpp" "$src/dbc.cpp"
run_test "the setup bundle unpacks"       "$here/test_bundle.cpp"  "$src/bundle.cpp"
run_test "a Send that cannot get on the bus" "$here/test_cantx.cpp" "$src/cantx.cpp" "$src/dash.cpp" "$src/dbc.cpp"
run_test "SD write recovery"            "$here/test_sdutil.cpp"
run_test "the radio is configured first"  "$here/test_netcfg.cpp"  "$src/netcfg.cpp"
run_test "signal encoding"                "$here/test_encode.cpp"  "$src/dbc.cpp"
run_test "dashboard configuration"        "$here/test_dash.cpp"    "$src/dash.cpp" "$src/dbc.cpp"

echo
echo "=== the example frame maps parse ==="
"$CXX" "${FLAGS[@]}" -x c++ - "$src/dbc.cpp" -o "$out/t_example" <<'CPP' && \
    for f in "$here"/../examples/*.dbc; do "$out/t_example" "$f" || fail=1; done
#include "dbc.h"
#include <stdio.h>
uint32_t g_fakeMs = 0;
FakeSerial Serial;
FakeEsp    ESP;
int main(int argc, char **argv) {
  if (argc < 2) return 1;
  FILE *fp = fopen(argv[1], "r");
  if (!fp) { printf("  FAIL cannot open %s\n", argv[1]); return 1; }
  DbcDb db = {};
  std::string text;
  char line[DBC_LINE_MAX];
  while (fgets(line, sizeof(line), fp)) text += line;
  fclose(fp);
  dbcLoadText(db, text.c_str(), text.size());
  const bool ok = db.loaded && db.msgCount > 0 && db.sigCount > 0 &&
                  db.lineErrors == 0 && !db.overflow;
  printf("  %s %u messages, %u signals, %u value labels, %u line errors\n",
         ok ? "ok  " : "FAIL", db.msgCount, db.sigCount, db.valCount, db.lineErrors);
  return ok ? 0 : 1;
}
CPP

echo
echo "=== the page (DOM ids, JSON fields, JS syntax) ==="
python3 - "$src/webpage.cpp" "$src/webui.cpp" "$src/config.h" "$src/sdo_job.cpp" <<'PAGECHECK' || fail=1
import re, subprocess, sys, shutil, tempfile, os
page = open(sys.argv[1]).read()
# Every source that builds a JSON reply, not just the one that holds most
# of them: a field produced elsewhere is still a field a handler produces.
api  = "".join(open(p).read() for p in sys.argv[2:] if p.endswith(('.cpp', '.h')))
conf = open(sys.argv[3]).read()

# The page is several PROGMEM chunks that the root handler concatenates. The
# browser only ever sees the whole thing, so that is what gets checked.
parts = re.findall(r'R"HTML\((.*?)\)HTML"', page, re.S)
html  = "".join(parts)
bad = 0
print(f"  ok   {len(parts)} page chunks, {len(html)} bytes")

# Every id the script reaches for must exist in the markup. This is the check
# that catches a rename made in one half and not the other.
ids = set(re.findall(r"q\('([^']+)'\)", html))
missing = sorted(i for i in ids if 'id="%s"' % i not in html)
print("  %s %d DOM ids referenced%s" % ("ok  " if not missing else "FAIL",
      len(ids), "" if not missing else " - missing %s" % missing))
bad |= bool(missing)

# Controls that exist in more than one place are hooked by class instead of by
# id. Same failure mode as above - a rename in one half only - so same check.
cls  = set(re.findall(r"querySelectorAll\('\.([A-Za-z0-9_-]+)'\)", html))
def has_class(c):
    return any(c in a.split() for a in re.findall(r'class="([^"]*)"', html))
gone = sorted(c for c in cls if not has_class(c))
print("  %s %d class hooks resolve%s" % ("ok  " if not gone else "FAIL",
      len(cls), "" if not gone else " - missing %s" % gone))
bad |= bool(gone)

# The page carries its own copy of the two capacity limits, because it has to
# draw something before the first fetch answers. A copy that disagrees with the
# firmware would let somebody build a layout the logger then silently truncates.
def cdefine(name):
    m = re.search(r'#define\s+%s\s+(\d+)' % name, conf)
    return int(m.group(1)) if m else None
def jsvar(name):
    m = re.search(r'\b%s\s*=\s*(\d+)' % name, page)
    return int(m.group(1)) if m else None
lim = [("MAXCELLS", "DASH_MAX_CELLS"), ("MAXSEND", "TX_MAX_COMMANDS")]
off = [(j, jsvar(j), c, cdefine(c)) for j, c in lim if jsvar(j) != cdefine(c)]
print("  %s the page's capacity limits match config.h%s" %
      ("ok  " if not off else "FAIL",
       "" if not off else " - " + ", ".join("%s=%s but %s=%s" % o for o in off)))
bad |= bool(off)

# Every JSON field the page reads must be one a handler actually produces.
# [a-zA-Z_]+ on both sides: a field with an underscore in it must be findable
# where it is produced as well as where it is used.
made = set(re.findall(r'\\"([a-zA-Z_][a-zA-Z0-9_]*)\\":', api))
used = set(re.findall(r'\bd\.([a-zA-Z_][a-zA-Z0-9_]*)', html)) - {"lines", "seq"}
gap  = sorted(f for f in used if f not in made)
print("  %s %d JSON fields all produced by a handler%s" %
      ("ok  " if not gap else "FAIL", len(used),
       "" if not gap else " - missing %s" % gap))
bad |= bool(gap)

# A field emitted twice in one document is not an error any JSON parser
# reports: the second one silently wins. That cost the dashboard its grid size
# once already, when "rows" meant both the grid's rows and the recording's.
for fn in ("handleDash", "handleStatus"):
    start = api.find("static void " + fn + "(")
    if start < 0:
        print("  FAIL %s not found" % fn); bad = 1; continue
    end  = api.find("\nstatic ", start + 10)
    body = api[start:end if end > 0 else len(api)]
    keys = re.findall(r'\\"([a-zA-Z_]+)\\":', body)     # underscores too, as above
    dupes = sorted({k for k in keys if keys.count(k) > 1})
    print("  %s %s emits no field twice%s" % ("ok  " if not dupes else "FAIL",
          fn, "" if not dupes else " - %s" % dupes))
    bad |= bool(dupes)

# The page must not name any bus-specific signal: everything it shows comes out
# of the frame map at runtime.
if "g_dbc" not in api or "g_live" not in api:
    print("  FAIL the status handler does not read the frame map"); bad = 1
else:
    print("  ok   the live view is driven by the frame map, not by the firmware")

scripts = re.findall(r"<script>(.*?)</script>", html, re.S)
if shutil.which("node"):
    # Each block, then all of them together, because they share globals.
    cases = [("block %d" % (i + 1), s) for i, s in enumerate(scripts)]
    cases.append(("all blocks together", "\n".join(scripts)))
    for name, js in cases:
        with tempfile.NamedTemporaryFile("w", suffix=".js", delete=False) as f:
            f.write(js); pth = f.name
        r = subprocess.run(["node", "--check", pth], capture_output=True, text=True)
        os.unlink(pth)
        print("  %s JS syntax, %s%s" % ("ok  " if r.returncode == 0 else "FAIL",
              name, "" if r.returncode == 0 else "\n" + r.stderr))
        bad |= (r.returncode != 0)
else:
    print("  skip JS syntax (node not installed)")

# A name declared with `var` twice inside one function is legal JavaScript and
# silently wrong: `var` is function-scoped, so the second declaration reaches
# back and overwrites the first for every closure already holding it. That cost
# a real bug - two `var mates`, one meaning "the values that LEAVE together"
# (excluding this card) and one meaning "the values that are REMOVED together"
# (including it). The Remove button captured the first and was handed the
# second, so it deleted every value of a message except the one whose button was
# pressed, while its label, computed before the overwrite, still read correctly.
# Nothing about that is a syntax error, so only a check like this notices it.
def _close(text, open_brace):
    """Index of the } matching the { at open_brace."""
    d = 0
    for k in range(open_brace, len(text)):
        if text[k] == "{":
            d += 1
        elif text[k] == "}":
            d -= 1
            if d == 0:
                return k
    return len(text)


def scopes(text, label="(top level)"):
    """Every function body in `text`, each paired with a name, innermost too.

    EVERY function, not only the declared ones: the bug this exists for lived in
    an anonymous forEach callback, which a check that only walks `function foo()`
    would have blanked out as somebody else's scope and never looked at.
    """
    out = []
    for m in re.finditer(r"\bfunction\b\s*(\w*)\s*\([^)]*\)\s*\{", text):
        b = m.end() - 1
        e = _close(text, b)
        nm = m.group(1) or label + " callback"
        body = text[b + 1:e]
        out.append((nm, body))
        out.extend(scopes(body, nm))
    return out


dupes = []
for block in scripts:
    for name, body in scopes(block):
        # Blank every nested function body: a `var` inside one belongs to that
        # function, not this one, and it is visited as its own scope anyway.
        flat, j = [], 0
        while True:
            f = body.find("function", j)
            if f < 0:
                flat.append(body[j:]); break
            b = body.find("{", f)
            if b < 0:
                flat.append(body[j:]); break
            e = _close(body, b)
            flat.append(body[j:b])
            flat.append(" " * (e - b))           # keep offsets, drop content
            j = e
        flat, seen = "".join(flat), set()

        for v in re.finditer(r"\bvar\s+(\w+)\b", flat):
            if v.group(1) in seen:
                dupes.append("%s: var %s declared twice" % (name, v.group(1)))
            seen.add(v.group(1))
if dupes:
    print("  FAIL a var is declared twice in one function scope:")
    for d in sorted(set(dupes)):
        print("       " + d)
    bad = 1
else:
    print("  ok   no var is declared twice in one function scope")

sys.exit(1 if bad else 0)
PAGECHECK

echo
echo "=== the example layout loads against the example frame map ==="
"$CXX" "${FLAGS[@]}" -x c++ - "$src/dash.cpp" "$src/dbc.cpp" -o "$out/t_cfg" <<'CFGCHECK' && \
    "$out/t_cfg" "$here/../examples/dash.cfg" "$here/../examples/machine.dbc" || fail=1
#include "dash.h"
#include <stdio.h>
#include <vector>
uint32_t g_fakeMs = 0;
FakeSerial Serial;
FakeEsp    ESP;
int main(int argc, char **argv) {
  if (argc < 3) return 1;
  FILE *f = fopen(argv[1], "rb");
  if (!f) { printf("  FAIL cannot open %s\n", argv[1]); return 1; }
  std::vector<char> txt;
  int c;
  while ((c = fgetc(f)) != EOF) txt.push_back((char)c);
  fclose(f);

  DashConfig cfg;
  dashReset(cfg);
  const uint16_t errors = dashParse(cfg, txt.data(), txt.size());

  DbcDb db = {};
  FILE *d = fopen(argv[2], "r");
  if (!d) { printf("  FAIL cannot open %s\n", argv[2]); return 1; }
  std::string dtxt;
  char line[DBC_LINE_MAX];
  while (fgets(line, sizeof(line), d)) dtxt += line;
  fclose(d);
  dbcLoadText(db, dtxt.c_str(), dtxt.size());

  /* One map per bus. These desk-tool checks are about a single-bus layout, so
   * both entries get the same map - which is also what proves such a layout
   * still resolves exactly as it did before the bus column existed. */
  DbcDb maps[CAN_BUSES];
  for (int i = 0; i < CAN_BUSES; i++) maps[i] = db;

  const uint16_t missing = dashResolve(cfg, maps);

  /* Serialising twice must produce the same bytes, or the boot rule would
   * decide the card had been edited on every single start. */
  std::vector<char> a(DASH_CFG_MAX), b(DASH_CFG_MAX);
  const size_t na = dashSerialize(cfg, a.data(), a.size());
  DashConfig again;
  dashReset(again);
  dashParse(again, a.data(), na);
  const size_t nb = dashSerialize(again, b.data(), b.size());
  const bool stable = (na == nb) && memcmp(a.data(), b.data(), na) == 0;

  int cells = 0, sends = 0;
  for (int i = 0; i < DASH_MAX_CELLS; i++) if (dashCellUsed(cfg.cell[i])) cells++;
  for (int i = 0; i < TX_MAX_COMMANDS; i++) if (txCommandUsed(cfg.tx[i])) sends++;

  const bool ok = !errors && !missing && cells && sends && stable &&
                  na < DASH_CFG_MAX;
  printf("  %s %d cells, %d sendable values, %u parse errors, %u unresolved, "
         "%zu bytes, round trip %s\n",
         ok ? "ok  " : "FAIL", cells, sends, errors, missing, na,
         stable ? "stable" : "NOT STABLE");
  return ok ? 0 : 1;
}
CFGCHECK

echo
echo "=== the desk tools read a frame map the same way the firmware does ==="
# tools/check_dbc.py and tools/preview_dashboard.py share one DBC reader written
# in Python, so they run on any machine with no compiler. That is a SECOND
# implementation of src/dbc.cpp, which is normally a reason to distrust it - so
# this asserts the two agree, message for message and signal for signal, on
# every frame map in examples/. Drift becomes a test failure rather than a
# dashboard that works at a desk and not in a field.
"$CXX" "${FLAGS[@]}" -x c++ - "$src/dbc.cpp" -o "$out/t_dump" <<'CPP' || fail=1
#include "dbc.h"
#include <stdio.h>
uint32_t g_fakeMs = 0;
FakeSerial Serial;
FakeEsp    ESP;
int main(int argc, char **argv) {
  if (argc < 2) return 1;
  FILE *fp = fopen(argv[1], "r");
  if (!fp) return 1;
  if (argc > 2) dbcSetNameMax((uint16_t)atoi(argv[2]));
  DbcDb db = {};
  std::string text;
  char line[DBC_LINE_MAX];
  while (fgets(line, sizeof(line), fp)) text += line;
  fclose(fp);
  dbcLoadText(db, text.c_str(), text.size());
  fprintf(stderr, "clipped %u errors %u\n", (unsigned)db.nameClipped,
          (unsigned)db.lineErrors);
  for (uint16_t mi = 0; mi < db.msgCount; mi++) {
    const DbcMessage &m = db.msg[mi];
    printf("M\t%s\t%lu\t%s\t%d\n", m.name, (unsigned long)m.id,
           dbcTxNode(db, m), m.muxSignal >= 0 ? 1 : 0);
    for (uint16_t k = 0; k < m.signalCount; k++) {
      const uint16_t si = (uint16_t)(m.firstSignal + k);
      if (si >= db.sigCount) break;
      const DbcSignal &s = db.sig[si];
      printf("S\t%s\t%s\t%u\t%d\t%u\t%s\t%u\n", m.name, s.name, s.bits,
             s.muxValue, s.exact ? s.dec : 3, s.unit, (unsigned)s.valCount);
    }
  }
  return 0;
}
CPP

# One signal name, two messages, two DIFFERENT value tables - the J1939 shape.
# A reader that keys VAL_ by signal name alone merges them and hangs the merged
# list off both; the firmware keys by message too, and so must the desk tools.
cat > "$out/valdup.dbc" <<'VALDUP'
BO_ 100 First: 8 N
 SG_ Mode : 0|8@1+ (1,0) [0|255] "" X
BO_ 200 Second: 8 N
 SG_ Mode : 0|8@1+ (1,0) [0|255] "" X
VAL_ 100 Mode 0 "off" 1 "on" ;
VAL_ 200 Mode 0 "low" 1 "mid" 2 "high" ;
VALDUP

for f in "$here"/../examples/*.dbc "$out/valdup.dbc"; do
    "$out/t_dump" "$f" > "$out/c.txt" 2>/dev/null
    python3 - "$f" "$out/c.txt" <<'AGREE' || fail=1
import sys, os
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(sys.argv[2])), ""))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__ if '__file__' in dir() else sys.argv[0])))
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
from preview_dashboard import load_dbc

path, cdump = sys.argv[1], sys.argv[2]
db = load_dbc(path)
mine = []
for m in db["m"]:
    mid = int(m["id"], 16)
    mine.append("M\t%s\t%d\t%s\t%d" % (m["n"], mid, m["tx"], m["mux"]))
    for s in m["s"]:
        mine.append("S\t%s\t%s\t%d\t%d\t%d\t%s\t%d"
                    % (m["n"], s["n"], s["b"], s["mx"], s["d"], s["u"], len(s["v"])))
theirs = [l for l in open(cdump).read().splitlines() if l]

name = os.path.basename(path)
if mine == theirs:
    print("  ok   %-16s %d messages, %d signals - both parsers agree"
          % (name, len(db["m"]), sum(len(m["s"]) for m in db["m"])))
    sys.exit(0)
print("  FAIL %s - the Python reader and src/dbc.cpp disagree" % name)
for a, b in zip(mine + [""] * len(theirs), theirs + [""] * len(mine)):
    if a != b:
        print("       python: %s" % a)
        print("       c     : %s" % b)
        break
sys.exit(1)
AGREE
done

echo
echo "=== names shortened for name_max 16 / 32 lose nothing ==="
# tools/dbc_abbrev.py shortens names so the firmware never has to cut them.
# Read back through src/dbc.cpp at that name_max, a shortened map must hold the
# same messages, signals and value labels in the same order, clip nothing, and
# keep every Message.Signal distinct - two signals sharing a name is the one
# thing this exists to prevent.
cat > "$out/longnames.dbc" <<'LONG'
BU_: SteeringControllerUnit Vector__XXX
BO_ 100 EngineTemperatureInformation: 8 SteeringControllerUnit
 SG_ EngineCoolantTemperatureMeasured : 0|8@1+ (1,-40) [-40|215] "degC" Vector__XXX
 SG_ EngineCoolantTemperatureDesired : 8|8@1+ (1,-40) [-40|215] "degC" Vector__XXX
 SG_ AccelerometerLongitudinalAxis_X : 16|8@1- (0.1,0) [-12.8|12.7] "g" Vector__XXX
 SG_ AccelerometerLongitudinalAxis_Y : 24|8@1- (0.1,0) [-12.8|12.7] "g" Vector__XXX
BO_ 200 TransmissionOilTemperatureInformation: 8 SteeringControllerUnit
 SG_ TransmissionOilTemperature1 : 0|8@1+ (1,-40) [-40|215] "degC" Vector__XXX
 SG_ TransmissionOilTemperature2 : 8|8@1+ (1,-40) [-40|215] "degC" Vector__XXX
 SG_ EngineCoolantTemperatureMeasured : 16|8@1+ (1,-40) [-40|215] "degC" Vector__XXX
CM_ SG_ 100 EngineCoolantTemperatureMeasured "the one the gauge shows";
BA_ "GenSigStartValue" SG_ 200 TransmissionOilTemperature1 40;
VAL_ 100 EngineCoolantTemperatureDesired 255 "not available" ;
VAL_ 200 TransmissionOilTemperature2 254 "error" 255 "not available" ;
LONG
for f in "$here"/../examples/*.dbc "$out/longnames.dbc"; do
  for nm in 16 32; do
    python3 "$here/../tools/dbc_abbrev.py" "$f" --name-max "$nm" -o "$out/ab.dbc" > /dev/null || fail=1
    "$out/t_dump" "$f" 64 > "$out/orig.txt" 2>/dev/null
    "$out/t_dump" "$out/ab.dbc" "$nm" > "$out/ab.txt" 2> "$out/ab.err"
    python3 - "$out/orig.txt" "$out/ab.txt" "$out/ab.err" "$nm" "$(basename "$f")" <<'ABBR' || fail=1
import sys
orig, short, err, nm, name = sys.argv[1:6]
nm = int(nm)
o = [l.split("\t") for l in open(orig).read().splitlines() if l]
a = [l.split("\t") for l in open(short).read().splitlines() if l]
problems = []
if [r[0] for r in o] != [r[0] for r in a]:
    problems.append("a different number of messages or signals")
for x, y in zip(o, a):
    if x[0] == "M" and x[2] != y[2]:
        problems.append("message %s changed id" % x[1])
    if x[0] == "S" and (x[3:] != y[3:]):
        problems.append("signal %s.%s changed: %s -> %s" % (x[1], x[2], x[3:], y[3:]))
for r in a:
    for n in (r[1:3] if r[0] == "S" else r[1:2]):
        if len(n) > nm - 1:
            problems.append("%s is longer than %d" % (n, nm - 1))
refs = ["%s.%s" % (r[1], r[2]) for r in a if r[0] == "S"]
orefs = ["%s.%s" % (r[1], r[2]) for r in o if r[0] == "S"]
if len(set(refs)) != len(set(orefs)):
    problems.append("two signals became one name")
e = open(err).read().split()
if e[1] != "0":
    problems.append("the firmware still clipped %s name(s)" % e[1])
if e[3] != "0":
    problems.append("the shortened map has %s unparsable line(s)" % e[3])
if problems:
    print("  FAIL %-18s at %d: %s" % (name, nm, "; ".join(problems[:3])))
    sys.exit(1)
print("  ok   %-18s at %d: %d names checked, nothing clipped or merged"
      % (name, nm, len(refs) + sum(1 for r in a if r[0] == "M")))
ABBR
  done
done
python3 - "$here/../tools" <<'SHORT' || fail=1
import sys
sys.path.insert(0, sys.argv[1])
from dbc_abbrev import shorten
cases = [("EngineCoolantTemperature", 15, "EngineCoolTemp"),
         ("IMU_Accelerometer_X", 15, "IMU_Accel_X"),
         ("TransmissionOilTemperature1", 15, "TransOilTemp1"),
         ("ShortName", 15, "ShortName")]
bad = [(n, want, shorten(n, lim)) for n, lim, want in cases if shorten(n, lim) != want]
for n, want, got in bad:
    print("  FAIL shorten(%s) gave %s, wanted %s" % (n, got, want))
if not bad:
    print("  ok   abbreviations read the way an engineer would write them")
sys.exit(1 if bad else 0)
SHORT

echo
echo "=== trimming keeps what the dashboard and the Send tab use ==="
if python3 "$here/test_desk.py" > "$out/desk.txt" 2>&1; then
    grep -E "^  (ok|FAIL)" "$out/desk.txt" | head -6
    echo "  ok   test_desk.py: every check passed"
else
    sed "s/^/       /" "$out/desk.txt" | tail -40; fail=1
fi
echo
echo "=== a bundle from the desk tool unpacks on the logger, and still resolves ==="
# tools/make_bundle.py shortens names and rewrites the layout to match; the
# firmware unpacks the result and loads it at the bundle's name_max. What has to
# hold end to end: the bytes that come out are the bytes that went in, nothing
# is clipped, and not one cell, setpoint or role is dropped as unresolvable -
# which is exactly what happens if a map is shortened and its layout is not.
"$CXX" "${FLAGS[@]}" -x c++ - "$src/bundle.cpp" "$src/dash.cpp" "$src/dbc.cpp" \
    -o "$out/t_bundle" <<'TBUNDLE' || fail=1
#include "bundle.h"
#include "dash.h"
#include "logger.h"
#include "SD.h"
#include <stdio.h>
uint32_t g_fakeMs = 0;
FakeSerial Serial;
FakeEsp    ESP;
FakeSD     SD;
void logPost(LogLevel, bool, const char *, ...) {}
static std::string slurp(const char *path) {
  std::string t;
  FILE *f = fopen(path, "rb");
  if (!f) return t;
  int c;
  while ((c = fgetc(f)) != EOF) t += (char)c;
  fclose(f);
  return t;
}
static void spill(const std::string &dir, const char *name) {
  const std::string body = SDFiles::get((std::string("/") + name).c_str());
  FILE *f = fopen((dir + "/" + name).c_str(), "wb");
  if (f) { fwrite(body.data(), 1, body.size(), f); fclose(f); }
}
int main(int argc, char **argv) {
  if (argc < 3) return 1;
  SDFiles::clear();
  SDFiles::put("/logger.bundle", slurp(argv[1]));
  const BundleInfo bi = bundleUnpack();
  dbcSetNameMax(bi.nameMax);
  for (const char *n : {"frames.dbc", "frames2.dbc", "dash.cfg"}) spill(argv[2], n);

  DbcDb maps[CAN_BUSES];
  const std::string d1 = SDFiles::get("/frames.dbc"), d2 = SDFiles::get("/frames2.dbc");
  dbcLoadText(maps[0], d1.c_str(), d1.size());
  dbcLoadText(maps[1], d2.c_str(), d2.size());
  const std::string ct = SDFiles::get("/dash.cfg");
  DashConfig cfg;
  dashReset(cfg);
  dashParse(cfg, ct.data(), ct.size());
  unsigned cells = 0, sends = 0;
  for (int i = 0; i < DASH_MAX_CELLS; i++) cells += dashCellUsed(cfg.cell[i]);
  for (int i = 0; i < TX_MAX_COMMANDS; i++) sends += txCommandUsed(cfg.tx[i]);
  const unsigned dropped = dashDropUnresolved(cfg, maps);
  printf("ok %d files %u name_max %u clipped1 %u clipped2 %u dropped %u cells %u sends %u "
         "role1 %s role2 %s\n",
         bi.ok ? 1 : 0, (unsigned)bi.files, (unsigned)maps[0].nameMax,
         (unsigned)maps[0].nameClipped, (unsigned)maps[1].nameClipped, dropped,
         cells, sends, cfg.role[0][0] ? cfg.role[0] : "-",
         cfg.role[1][0] ? cfg.role[1] : "-");
  return 0;
}
TBUNDLE

# A layout that reads both buses, with names far too long for 16, and a role on
# CAN2 that has to be shortened along with the node it names.
python3 - "$here/../examples/dash.cfg" "$out/both.cfg" <<'BOTH'
import sys
src, dst = sys.argv[1], sys.argv[2]
lines = open(src).read().splitlines()
lines += [
    'role "SteeringControllerUnit" bus=2',
    "cell 20 widget=gauge sig=EngineTemperatureInformation.EngineCoolantTemperatureMeasured bus=2 lo=-40 hi=215",
    "cell 21 widget=number sig=TransmissionOilTemperatureInformation.EngineCoolantTemperatureMeasured bus=2",
    "cell 22 widget=bar sig=EngineTemperatureInformation.AccelerometerLongitudinalAxis_Y bus=2 lo=-12 hi=12",
]
open(dst, "w").write("\n".join(lines) + "\n")
BOTH
mkdir -p "$out/unpacked"
for nm in 16 32 64; do
    python3 - "$here/../tools" "$here/../examples/machine.dbc" "$out/longnames.dbc" \
        "$out/both.cfg" "$nm" "$out/b.bundle" "$out/b.json" <<'MKB' || fail=1
import json, sys
sys.path.insert(0, sys.argv[1])
import make_bundle
d1, d2, cfg = (open(p).read() for p in sys.argv[2:5])
data, rep = make_bundle.build(d1, d2, cfg, int(sys.argv[5]))
open(sys.argv[6], "wb").write(data)
nm, files = make_bundle.unpack(data)
assert nm == int(sys.argv[5]) and files["dash.cfg"] == rep["cfg"], "python round trip"
json.dump({"texts": rep["texts"], "cfg": rep["cfg"]}, open(sys.argv[7], "w"))
MKB
    "$out/t_bundle" "$out/b.bundle" "$out/unpacked" > "$out/tb.txt"
    python3 - "$out/b.json" "$out/unpacked" "$out/tb.txt" "$nm" "$out/both.cfg" <<'CHKB' || fail=1
import json, os, re, sys
rep = json.load(open(sys.argv[1]))
d, res, nm = sys.argv[2], open(sys.argv[3]).read().split(), int(sys.argv[4])
got = dict(zip(res[0::2], res[1::2]))
want = rep["texts"]
want["dash.cfg"] = rep["cfg"]
problems = []
for name, body in want.items():
    if open(os.path.join(d, name), encoding="utf-8").read() != body:
        problems.append("%s came out different" % name)
src = open(sys.argv[5]).read()
cells = len(re.findall(r"^cell ", src, re.M))
sends = len(re.findall(r"^send ", src, re.M))
if got["ok"] != "1" or got["files"] != "3":
    problems.append("unpacked %s file(s), ok=%s" % (got["files"], got["ok"]))
if int(got["name_max"]) != nm:
    problems.append("loaded at name_max %s" % got["name_max"])
if got["clipped1"] != "0" or got["clipped2"] != "0":
    problems.append("names were clipped")
if got["dropped"] != "0":
    problems.append("%s layout item(s) no longer resolve" % got["dropped"])
if int(got["cells"]) != cells or int(got["sends"]) != sends:
    problems.append("%s cells / %s sends, wanted %d / %d"
                    % (got["cells"], got["sends"], cells, sends))
if got["role2"] == "-" or len(got["role2"]) > nm - 1:
    problems.append("the CAN2 role is %r" % got["role2"])
if problems:
    print("  FAIL name_max %d: %s" % (nm, "; ".join(problems)))
    sys.exit(1)
print("  ok   name_max %-2d  3 files byte-exact, %d cells + %d sends all resolve, "
      "role %s" % (nm, cells, sends, got["role2"]))
CHKB
done

if python3 "$here/../tools/check_dbc.py" "$here/../examples/example.dbc" > "$out/chk" 2>&1; then
    echo "  ok   check_dbc.py reports a clean file as clean"
else
    echo "  FAIL check_dbc.py"; sed 's/^/       /' "$out/chk" | head -20; fail=1
fi
printf 'BU_: X\nBO_ 100 T: 8 X\n SG_ Broken : not a signal\n' > "$out/bad.dbc"
if python3 "$here/../tools/check_dbc.py" "$out/bad.dbc" > "$out/chk2" 2>&1; then
    echo "  FAIL check_dbc.py called a broken file clean"; fail=1
else
    echo "  ok   check_dbc.py reports an unreadable line and exits nonzero"
fi

echo
echo "=== a setup and a frame map that do not belong together ==="
# The firmware drops what a newly loaded map cannot account for
# (dashDropUnresolved) and so does the desk tool (prune_cfg in
# tools/preview_dashboard.py). Two implementations of one rule is how a page
# comes to write a layout back over a card that had just been cleaned, so this
# asserts they agree: same survivors, same order, same answer about the role.
"$CXX" "${FLAGS[@]}" -x c++ - "$src/dash.cpp" "$src/dbc.cpp" -o "$out/t_prune" <<'PRUNE' || fail=1
#include "dash.h"
#include <stdio.h>
#include <vector>
uint32_t g_fakeMs = 0;
FakeSerial Serial;
FakeEsp    ESP;
static std::string slurp(const char *path) {
  std::string t;
  FILE *f = fopen(path, "rb");
  if (!f) return t;
  int c;
  while ((c = fgetc(f)) != EOF) t += (char)c;
  fclose(f);
  return t;
}
int main(int argc, char **argv) {
  if (argc < 3) return 1;
  const std::string ctext = slurp(argv[1]), dtext = slurp(argv[2]);
  /* A third path gives CAN2 a DIFFERENT map, which is the case where per-bus
   * resolution can go wrong: a cell reading CAN2 must be held to CAN2's map
   * and not rescued by CAN1's happening to describe a signal of that name. */
  const std::string dtext2 = (argc > 3) ? slurp(argv[3]) : dtext;

  DashConfig cfg;
  dashReset(cfg);
  dashParse(cfg, ctext.data(), ctext.size());
  DbcDb db = {}, db2 = {};
  dbcLoadText(db,  dtext.c_str(),  dtext.size());
  dbcLoadText(db2, dtext2.c_str(), dtext2.size());

  DbcDb maps[CAN_BUSES];
  for (int i = 0; i < CAN_BUSES; i++) maps[i] = (i == 0) ? db : db2;

  printf("dropped\t%u\n", (unsigned)dashDropUnresolved(cfg, maps));
  /* One line per bus. Printing only bus 1's would leave the CAN2 role
   * uncompared, which is where the two implementations could quietly part. */
  for (int b = 0; b < CAN_BUSES; b++)
    printf("role%d\t%s\n", b + 1, cfg.role[b]);
  for (int i = 0; i < DASH_MAX_CELLS; i++)
    if (dashCellUsed(cfg.cell[i])) printf("cell\t%s\n", cfg.cell[i].ref);
  for (int i = 0; i < TX_MAX_COMMANDS; i++)
    if (txCommandUsed(cfg.tx[i]))
      printf("send\t%s\n", cfg.tx[i].kind == TXK_SIGNAL ? cfg.tx[i].ref : "-raw-");
  return 0;
}
PRUNE

for f in "$here"/../examples/*.dbc; do
    "$out/t_prune" "$here/../examples/dash.cfg" "$f" > "$out/prune.txt" 2>/dev/null
    python3 - "$here/../examples/dash.cfg" "$f" "$out/prune.txt" "$f" <<'SAME' || fail=1
import os, sys
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import re
from preview_dashboard import load_dbc, prune_cfg, _sig_of, _bus_of

cfg_path, dbc_path, cdump = sys.argv[1], sys.argv[2], sys.argv[3]
dbc2_path = sys.argv[4] if len(sys.argv) > 4 else dbc_path


def index(db):
    return {m["n"] + "." + s["n"]: s for m in db["m"] for s in m["s"]}


db, db2 = load_dbc(dbc_path), load_dbc(dbc2_path)
nodes = [list(db.get("nodes", [])), list(db2.get("nodes", []))]
text, gone = prune_cfg(open(cfg_path).read(), [index(db), index(db2)], nodes)

mine = ["dropped\t%d" % gone]
# One entry per bus, matching the C dump: a bus whose role was dropped prints
# empty rather than shifting the other bus's answer up a line.
roles = ["", ""]
for l in text.splitlines():
    if not l.startswith("role "):
        continue
    m = re.match(r'role\s+("([^"]*)"|(\S+))', l)
    if m:
        roles[_bus_of(l) - 1] = m.group(2) if m.group(2) is not None else m.group(3)
for b in (0, 1):
    mine.append("role%d\t%s" % (b + 1, roles[b]))
for line in text.splitlines():
    if line.startswith("cell "):
        mine.append("cell\t%s" % _sig_of(line))
    elif line.startswith("send "):
        mine.append("send\t%s" % (_sig_of(line) or "-raw-"))
theirs = [l for l in open(cdump).read().splitlines() if l]

name = os.path.basename(dbc_path)
if mine == theirs:
    print("  ok   dash.cfg against %-16s %s dropped, both agree"
          % (name, gone))
    sys.exit(0)
print("  FAIL dash.cfg against %s - prune_cfg and dashDropUnresolved disagree"
      % name)
for a, b in zip(mine + [""] * len(theirs), theirs + [""] * len(mine)):
    if a != b:
        print("       python: %s" % a)
        print("       c     : %s" % b)
        break
sys.exit(1)
SAME
done

# The same rule again, but with a DIFFERENT map on each bus and a layout that
# reads from both. This is the case the desk tool used to get wrong: it held one
# frame map, so a CAN2 cell was judged against CAN1's signals - which either
# kept a cell that will never update, or dropped one that was fine. Half the
# cells are retagged to CAN2 here, against a map that does not describe them, so
# an implementation that consults the wrong bus disagrees loudly.
python3 - "$here/../examples/dash.cfg" "$out/cross.cfg" <<'RETAG'
import sys
src, dst = sys.argv[1], sys.argv[2]
out, n = [], 0
for line in open(src).read().splitlines():
    if line.startswith("cell "):
        if n % 2:
            line += " bus=2"
        n += 1
    out.append(line)

# Two roles, and neither is decoration. examples/dash.cfg carries no role line
# at all, so every comparison above comes down to ""=="" - a passing assertion
# about nothing. These two make it mean something against machine.dbc (BU_
# Drive Chassis Hydraulic Host) on CAN1 and example.dbc (BU_ NodeA NodeB Host)
# on CAN2:
#   NodeA on CAN1 is named ONLY by CAN2's map, so per-bus resolution must clear
#     it - and a rule that accepts either map keeps it. That is the discriminator.
#   NodeB on CAN2 is named by CAN2's own map and must survive, so the line above
#     is about consulting the wrong bus and not about dropping roles freely.
out.insert(1, 'role "NodeA"')
out.insert(2, 'role "NodeB" bus=2')
open(dst, "w").write("\n".join(out) + "\n")
RETAG

"$out/t_prune" "$out/cross.cfg" "$here/../examples/machine.dbc" \
               "$here/../examples/example.dbc" > "$out/prune2.txt" 2>/dev/null
python3 - "$out/cross.cfg" "$here/../examples/machine.dbc" "$out/prune2.txt" \
         "$here/../examples/example.dbc" <<'SAME2' || fail=1
import os, sys
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import re
from preview_dashboard import load_dbc, prune_cfg, _sig_of, _bus_of

cfg_path, dbc_path, cdump, dbc2_path = sys.argv[1:5]


def index(db):
    return {m["n"] + "." + s["n"]: s for m in db["m"] for s in m["s"]}


db, db2 = load_dbc(dbc_path), load_dbc(dbc2_path)
nodes = [list(db.get("nodes", [])), list(db2.get("nodes", []))]
text, gone = prune_cfg(open(cfg_path).read(), [index(db), index(db2)], nodes)

mine = ["dropped\t%d" % gone]
# One entry per bus, matching the C dump: a bus whose role was dropped prints
# empty rather than shifting the other bus's answer up a line.
roles = ["", ""]
for l in text.splitlines():
    if not l.startswith("role "):
        continue
    m = re.match(r'role\s+("([^"]*)"|(\S+))', l)
    if m:
        roles[_bus_of(l) - 1] = m.group(2) if m.group(2) is not None else m.group(3)
for b in (0, 1):
    mine.append("role%d\t%s" % (b + 1, roles[b]))
for line in text.splitlines():
    if line.startswith("cell "):
        mine.append("cell\t%s" % _sig_of(line))
    elif line.startswith("send "):
        mine.append("send\t%s" % (_sig_of(line) or "-raw-"))
theirs = [l for l in open(cdump).read().splitlines() if l]

if mine == theirs:
    print("  ok   a different map on each bus     %s dropped, both agree" % gone)
    sys.exit(0)
print("  FAIL a different map on each bus - prune_cfg and dashDropUnresolved "
      "disagree")
for a, b in zip(mine + [""] * len(theirs), theirs + [""] * len(mine)):
    if a != b:
        print("       python: %s" % a)
        print("       c     : %s" % b)
        break
sys.exit(1)
SAME2

echo
echo "=== the compressed page matches webpage.cpp ==="
# src/webpage_gz.h is generated and committed. If webpage.cpp changes and the
# header is not regenerated, the board serves the OLD page - which looks like a
# browser cache rather than a build fault.
python3 "$here/../tools/gen_page_gz.py" --check || fail=1

echo
echo "=== webui.cpp compiles with the compressed page on and off ==="
for gzflag in 0 1; do
  if "$CXX" "${FLAGS[@]}" -DWEB_PAGE_GZIP=$gzflag -fsyntax-only "$src/webui.cpp" 2>/dev/null; then
    echo "  ok   WEB_PAGE_GZIP=$gzflag"
  else
    echo "  FAIL WEB_PAGE_GZIP=$gzflag"; fail=1
  fi
done

echo
echo "=== the Arduino sketch folder regenerates from src/ ==="
if "$here/../arduino/sync.sh" --check; then
    echo "  ok   sketch folder regenerates byte-for-byte from src/"
else
    echo "  FAIL run arduino/sync.sh"; fail=1
fi

echo
if [ "$fail" -eq 0 ]; then echo "ALL TESTS PASSED"; else echo "TESTS FAILED"; fi
exit "$fail"
