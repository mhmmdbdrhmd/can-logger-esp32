#include "canopen_boot.h"
#include <string.h>

/* Empty until something fills it: no node, no objects, nothing sent. The
 * host tests write it directly; on the logger coBootLoad() does. */
CoBootCfg g_coCfg = {};

/* CiA 301 function codes, bits 7..10 of the COB-ID. Repeated here rather than
 * shared with canopen.cpp because that file's are private to its decoder and
 * this one needs only four of them. */
#define FC_NMT        0x0
#define FC_TPDO1      0x3
#define FC_TPDO2      0x5
#define FC_TPDO3      0x7
#define FC_TPDO4      0x9
#define FC_SDO_TX     0xB     /* server -> client: the reply we wait for     */
#define FC_HEARTBEAT  0xE

#define NMT_START     0x01
#define NMT_PREOP     0x80

/* How long each state waits after its frame has gone out. The three NMT gaps
 * are the sensor's, not ours: START, 100 ms, PRE-OPERATIONAL, 50 ms, START.
 * The re-kick is what actually moves a device that ignored the first Start,
 * and it only works if it is given time to act on each one. */
#define WAIT_AFTER_START   100
#define WAIT_AFTER_PREOP    50
#define WAIT_AFTER_START2   20
#define WAIT_AFTER_PLAIN     20
#define WAIT_AFTER_ALL      50

static inline uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Expedited download, size indicated: 1 byte -> 0x2F, 2 -> 0x2B, 3 -> 0x27,
 * 4 -> 0x23. The unused data bytes are specified as "don't care" and are sent
 * as zero, which is what every tool on the market does. */
static inline uint8_t sdoCs(uint8_t len) {
  switch (len) {
    case 1:  return 0x2F;
    case 2:  return 0x2B;
    case 3:  return 0x27;
    default: return 0x23;
  }
}

static void enter(CoBoot &b, uint8_t state, uint32_t nowMs) {
  b.state   = state;
  b.sent    = 0;
  b.sinceMs = nowMs;
}

static CoBootOut nothing() {
  CoBootOut o;
  memset(&o, 0, sizeof(o));
  return o;
}

static CoBootOut nmt(CoBoot &b, uint8_t command, uint8_t target, uint32_t nowMs) {
  CoBootOut o = nothing();
  o.send        = 1;
  o.frame.id    = 0x000;
  o.frame.len   = 2;
  o.frame.data[0] = command;
  o.frame.data[1] = target;
  o.note        = CO_NOTE_NMT;
  o.arg         = ((uint32_t)command << 8) | target;
  b.sent        = 1;
  b.sinceMs     = nowMs;
  return o;
}

void coBootReset(CoBoot &b, uint32_t nowMs) {
  memset(&b, 0, sizeof(b));
  b.state   = CO_WAIT;
  b.node    = g_coCfg.node;
  b.sinceMs = nowMs;
}

void coBootFrameIn(CoBoot &b, uint32_t nowMs, uint32_t id, bool ext,
                   const uint8_t *data, uint8_t len) {
  if (ext || id > 0x7FFu || b.state == CO_IDLE) return;

  const uint8_t fc   = (uint8_t)((id >> 7) & 0xFu);
  const uint8_t node = (uint8_t)(id & 0x7Fu);
  if (!node) return;                   /* SYNC, TIME, NMT - not about a node */

  /* Who is on this bus. Collected during CO_LISTEN and never after: changing
   * the target half way through a sequence would leave the SDOs written to one
   * device and the Start sent to another. */
  if (fc == FC_HEARTBEAT && len >= 1 && b.state == CO_LISTEN) {
    if (node == g_coCfg.node) b.hbPinned = 1;
    else if (!b.hbOther)           b.hbOther  = node;
    return;
  }

  /* The reply to the object we are waiting on. Matched on the identifier, so a
   * reply from another node on the same bus - 0x587, say - cannot be
   * mistaken for ours. */
  if (fc == FC_SDO_TX && node == b.node && b.state == CO_SDO_WRITE && b.sent &&
      !b.sdoAnswer && len >= 1) {
    if (data[0] == 0x60) {
      b.sdoAnswer = 1;
    } else if (data[0] == 0x80) {
      b.sdoAnswer = 2;
      b.sdoAbort  = (len >= 8) ? le32(&data[4]) : 0;
    }
    return;
  }

  /* Proof of life. Any transmit PDO from the node counts: which of the four it
   * uses is the device's business, and a watchdog that insisted on TPDO1 would
   * re-run the whole sequence against a sensor that was working perfectly. */
  if (node == b.node &&
      (fc == FC_TPDO1 || fc == FC_TPDO2 || fc == FC_TPDO3 || fc == FC_TPDO4)) {
    b.lastPdoMs = nowMs;
    if (!b.pdoEver) b.pdoNew = 1;
    b.pdoEver = 1;
    b.failing = 0;
  }
}

/* Moves to the next object, or on to the NMT phase when they are all done. */
static void nextObject(CoBoot &b, uint32_t nowMs) {
  b.sdoIndex++;
  b.sdoTries  = 0;
  b.sdoAnswer = 0;
  b.sdoAbort  = 0;
  if (b.sdoIndex >= g_coCfg.sdoCount) enter(b, CO_NMT_START, nowMs);
  else                            enter(b, CO_SDO_WRITE, nowMs);
  /* Between objects, NOT back through CO_NMT_PREP: the node is already in
   * pre-operational by now and re-sending it would restart its timers. */
}

/* One state's worth of work. May transition without producing anything, which
 * is why coBootStep() below keeps calling it. */
static CoBootOut stepOnce(CoBoot &b, uint32_t nowMs) {
  const uint32_t held = nowMs - b.sinceMs;      /* wraps correctly, unsigned */

  switch (b.state) {

    case CO_IDLE:
      return nothing();

    case CO_WAIT:
      if (held >= (uint32_t)CANOPEN_BOOT_DELAY_MS) enter(b, CO_LISTEN, nowMs);
      return nothing();

    case CO_LISTEN: {
      /* Ends the moment the configured node is heard, so a sensor that is
       * already up costs nothing at all. */
      const bool done = b.hbPinned || held >= (uint32_t)CANOPEN_HB_WINDOW_MS;
      if (!done) return nothing();

      CoBootOut o = nothing();
      if (b.hbPinned) {
        b.node = g_coCfg.node;
        o.note = CO_NOTE_NODE_PINNED;
      } else if (CANOPEN_NODE_FALLBACK && b.hbOther) {
        b.node = b.hbOther;
        o.note = CO_NOTE_NODE_FALLBACK;
      } else {
        /* Nobody answered. Go ahead with the configured node anyway: a device
         * with heartbeat production switched off is perfectly legal, and the
         * sequence costs six timeouts to find out it was not there. */
        b.node = g_coCfg.node;
        o.note = CO_NOTE_NODE_SILENT;
      }
      o.arg = b.node;
      b.sdoIndex = 0;
      b.sdoTries = 0;
      b.sdoOk    = 0;
      b.runs++;
      enter(b, CANOPEN_PREOP_BEFORE_SDO ? CO_NMT_PREP : CO_SDO_WRITE, nowMs);
      return o;
    }

    case CO_NMT_PREP: {
      /* 0x000 [80 node] - pre-operational, so the object dictionary will
       * accept writes. See CANOPEN_PREOP_BEFORE_SDO in config.h for why a
       * node that was never power-cycled needs this. */
      if (!b.sent) return nmt(b, NMT_PREOP, b.node, nowMs);
      if (held >= (uint32_t)CANOPEN_PREOP_SETTLE_MS) enter(b, CO_SDO_WRITE, nowMs);
      return nothing();
    }

    case CO_SDO_WRITE: {
      if (b.sdoIndex >= g_coCfg.sdoCount) { enter(b, CO_NMT_START, nowMs); return nothing(); }
      const CoSdoObject &ob = g_coCfg.sdo[b.sdoIndex];

      if (!b.sent) {
        CoBootOut o = nothing();
        o.send          = 1;
        o.frame.id      = (uint32_t)0x600u + b.node;
        o.frame.len     = 8;
        o.frame.data[0] = sdoCs(ob.len);
        o.frame.data[1] = (uint8_t)(ob.index & 0xFF);
        o.frame.data[2] = (uint8_t)(ob.index >> 8);
        o.frame.data[3] = ob.sub;
        for (uint8_t i = 0; i < 4; i++)
          o.frame.data[4 + i] = (i < ob.len) ? (uint8_t)(ob.value >> (8 * i)) : 0;
        o.note   = CO_NOTE_SDO_SENT;
        o.arg    = b.sdoIndex;
        b.sent   = 1;
        b.sinceMs = nowMs;
        return o;
      }

      if (b.sdoAnswer == 1) {
        CoBootOut o = nothing();
        o.note = CO_NOTE_SDO_OK;
        o.arg  = b.sdoIndex;
        b.sdoOk++;
        nextObject(b, nowMs);
        return o;
      }
      if (b.sdoAnswer == 2) {
        CoBootOut o = nothing();
        o.note = CO_NOTE_SDO_ABORT;
        o.arg  = b.sdoAbort;
        nextObject(b, nowMs);
        return o;
      }
      if (held >= (uint32_t)CANOPEN_SDO_TIMEOUT_MS) {
        if (b.sdoTries < (uint8_t)CANOPEN_SDO_RETRIES) {
          b.sdoTries++;
          b.sent    = 0;             /* send the same object again           */
          b.sinceMs = nowMs;
          return nothing();
        }
        /* Out of tries. Move on rather than stop: an object this device does
         * not implement must not cost it its NMT Start. */
        CoBootOut o = nothing();
        o.note = CO_NOTE_SDO_TIMEOUT;
        o.arg  = b.sdoIndex;
        nextObject(b, nowMs);
        return o;
      }
      return nothing();
    }

    case CO_NMT_START:
      if (!b.sent) return nmt(b, NMT_START, b.node, nowMs);
      if (held >= WAIT_AFTER_START) enter(b, CO_NMT_PREOP, nowMs);
      return nothing();

    case CO_NMT_PREOP:
      if (!b.sent) return nmt(b, NMT_PREOP, b.node, nowMs);
      if (held >= WAIT_AFTER_PREOP) enter(b, CO_NMT_START2, nowMs);
      return nothing();

    case CO_NMT_START2:
      if (!b.sent) return nmt(b, NMT_START, b.node, nowMs);
      if (held >= WAIT_AFTER_START2) enter(b, CO_NMT_PLAIN, nowMs);
      return nothing();

    case CO_NMT_PLAIN:
      /* A second device that needs no configuring, only permission to talk.
       * Skipped when it is not fitted, or when it is the node just started. */
      if (g_coCfg.startAlso == 0 || g_coCfg.startAlso == b.node) {
        enter(b, CO_NMT_ALL, nowMs);
        return nothing();
      }
      if (!b.sent) return nmt(b, NMT_START, g_coCfg.startAlso, nowMs);
      if (held >= WAIT_AFTER_PLAIN) enter(b, CO_NMT_ALL, nowMs);
      return nothing();

    case CO_NMT_ALL:
      /* Start all nodes - node 0 is the broadcast address. Off by default:
       * see CANOPEN_START_ALL in config.h. It would reach every device on the
       * bus, which is more than the reference firmware ever did. */
      if (!CANOPEN_START_ALL) {
        CoBootOut o = nothing();
        o.note = CO_NOTE_DONE;
        o.arg  = b.sdoOk;
        b.pdoEver   = 0;
        b.pdoNew    = 0;
        b.lastPdoMs = nowMs;
        enter(b, CO_RUNNING, nowMs);
        return o;
      }
      if (!b.sent) return nmt(b, NMT_START, 0x00, nowMs);
      if (held >= WAIT_AFTER_ALL) {
        CoBootOut o = nothing();
        o.note = CO_NOTE_DONE;
        o.arg  = b.sdoOk;
        /* The next PDO is news again - and anything heard DURING the sequence
         * is not that news: it was produced under the old state, before this
         * pass had finished asking for a new one. */
        b.pdoEver   = 0;
        b.pdoNew    = 0;
        b.lastPdoMs = nowMs;
        enter(b, CO_RUNNING, nowMs);
        return o;
      }
      return nothing();

    case CO_RUNNING: {
      if (b.pdoNew) {
        b.pdoNew = 0;
        CoBootOut o = nothing();
        o.note = CO_NOTE_OPERATIONAL;
        o.arg  = b.node;
        return o;
      }
      if (!CANOPEN_TPDO_TIMEOUT_MS) return nothing();

      /* Once it has failed once, stop waiting the full window between
       * attempts - a sensor that never came up is not going to be helped by
       * fifty seconds of patience. */
      const uint32_t limit = b.failing ? (uint32_t)CANOPEN_RETRY_MS
                                       : (uint32_t)CANOPEN_TPDO_TIMEOUT_MS;
      if (nowMs - b.lastPdoMs >= limit) {
        CoBootOut o = nothing();
        o.note = CO_NOTE_TPDO_LOST;
        o.arg  = b.node;
        b.failing   = 1;
        b.lastPdoMs = nowMs;
        b.sdoIndex  = 0;
        b.sdoTries  = 0;
        b.sdoAnswer = 0;
        b.sdoOk     = 0;
        b.runs++;
        /* Through pre-operational again, same as the first pass: a node that
         * dropped its PDOs may well still be OPERATIONAL, and an operational
         * node refuses the safety objects. */
        enter(b, CANOPEN_PREOP_BEFORE_SDO ? CO_NMT_PREP : CO_SDO_WRITE, nowMs);
        return o;
      }
      return nothing();
    }
  }
  return nothing();
}

CoBootOut coBootStep(CoBoot &b, uint32_t nowMs) {
  /* A step that only moves to the next state has produced nothing to do, and
   * making the caller come back for it would add a whole tick to every gap in
   * the sequence. The gaps are the sensor's, not ours - 100 ms means 100 ms -
   * so a bare transition is followed through immediately.
   *
   * It stops the moment there is something to say or to send: at most one frame
   * leaves per call, which is what keeps this from holding up the receive path.
   * The bound is the number of states, and every iteration advances through one
   * of them, so it cannot spin. */
  for (uint8_t guard = 0; guard <= CO_RUNNING + g_coCfg.sdoCount; guard++) {
    const uint8_t before = b.state;
    const CoBootOut o = stepOnce(b, nowMs);
    if (o.send || o.note) return o;
    if (b.state == before) return o;
  }
  return nothing();
}

const char *coBootStateText(uint8_t state) {
  switch (state) {
    case CO_IDLE:       return "idle";
    case CO_WAIT:       return "waiting";
    case CO_LISTEN:     return "listening";
    case CO_NMT_PREP:   return "pre-operational for config";
    case CO_SDO_WRITE:        return "configuring";
    case CO_NMT_START:  return "start";
    case CO_NMT_PREOP:  return "pre-operational";
    case CO_NMT_START2: return "start again";
    case CO_NMT_PLAIN:  return "start the second node";
    case CO_NMT_ALL:    return "start all";
    case CO_RUNNING:    return "running";
    default:            return "?";
  }
}

const char *coBootNoteText(uint8_t note) {
  switch (note) {
    case CO_NOTE_NODE_PINNED:   return "node heard";
    case CO_NOTE_NODE_FALLBACK: return "node fallback";
    case CO_NOTE_NODE_SILENT:   return "no heartbeat";
    case CO_NOTE_SDO_SENT:      return "sdo sent";
    case CO_NOTE_SDO_OK:        return "sdo ok";
    case CO_NOTE_SDO_ABORT:     return "sdo abort";
    case CO_NOTE_SDO_TIMEOUT:   return "sdo timeout";
    case CO_NOTE_NMT:           return "nmt";
    case CO_NOTE_DONE:          return "done";
    case CO_NOTE_OPERATIONAL:   return "operational";
    case CO_NOTE_TPDO_LOST:     return "pdo lost";
    default:                    return "";
  }
}

/* ==========================================================================
 *  The firmware half: everything below here touches hardware.
 * ========================================================================*/
#if CANOPEN_BOOT_ENABLE

#include "logger.h"
#include "recorder.h"
#include "sdo_job.h"


/* ---- /canopen.txt -------------------------------------------------------
 *
 * key = value, one per line, '#' to end of line is a comment. `sdo` repeats
 * and the order of those lines is the order the objects go out in, because
 * for a device that checks a sequence the order IS the content. */
#include <SD.h>

static bool parseSdo(const char *v, CoSdoObject &o) {
  /* index:sub:bytes:value - every field base-prefixed or decimal, so both
   * 0x1017 and 4119 are accepted and neither needs explaining. */
  char *end = nullptr;
  const unsigned long idx = strtoul(v, &end, 0);
  if (end == v || *end != ':' || idx > 0xFFFF) return false;
  const char *p = end + 1;
  const unsigned long sub = strtoul(p, &end, 0);
  if (end == p || *end != ':' || sub > 0xFF) return false;
  p = end + 1;
  const unsigned long len = strtoul(p, &end, 0);
  if (end == p || *end != ':' || len < 1 || len > 4) return false;
  p = end + 1;
  const unsigned long val = strtoul(p, &end, 0);
  if (end == p) return false;
  o.index = (uint16_t)idx;
  o.sub   = (uint8_t)sub;
  o.len   = (uint8_t)len;
  o.value = (uint32_t)val;
  return true;
}

bool coBootLoad(const char *path) {
  memset(&g_coCfg, 0, sizeof(g_coCfg));

  File f = SD.open(path, FILE_READ);
  if (!f) {
    LOG_FILE(LVL_INFO, "no %s - the CANopen bring-up stays off and this "
                       "logger transmits nothing of its own", path);
    return false;
  }

  uint16_t bad = 0, lineNo = 0;
  char line[160];
  while (f.available()) {
    size_t n = 0;
    while (f.available()) {
      const int c = f.read();
      if (c < 0 || c == '\n') break;
      if (c != '\r' && n + 1 < sizeof(line)) line[n++] = (char)c;
    }
    line[n] = '\0';
    lineNo++;

    char *h = strchr(line, '#');
    if (h) *h = '\0';
    char *eq = strchr(line, '=');
    if (!eq) {
      for (char *q = line; *q; q++) if (!isspace((unsigned char)*q)) { bad++; break; }
      continue;
    }
    *eq = '\0';
    char *key = line, *val = eq + 1;
    while (*key && isspace((unsigned char)*key)) key++;
    for (char *e = key + strlen(key); e > key && isspace((unsigned char)e[-1]); ) *--e = '\0';
    while (*val && isspace((unsigned char)*val)) val++;
    for (char *e = val + strlen(val); e > val && isspace((unsigned char)e[-1]); ) *--e = '\0';

    if (!strcmp(key, "node")) {
      const unsigned long v = strtoul(val, nullptr, 0);
      if (v >= 1 && v <= 0x7F) g_coCfg.node = (uint8_t)v; else bad++;
    } else if (!strcmp(key, "start_also")) {
      const unsigned long v = strtoul(val, nullptr, 0);
      if (v <= 0x7F) g_coCfg.startAlso = (uint8_t)v; else bad++;
    } else if (!strcmp(key, "sdo")) {
      if (g_coCfg.sdoCount >= CO_SDO_MAX) {
        LOG_LIVE(LVL_WARN, "%s line %u: more than %u objects - the rest are "
                           "ignored", path, (unsigned)lineNo, (unsigned)CO_SDO_MAX);
        bad++;
      } else if (parseSdo(val, g_coCfg.sdo[g_coCfg.sdoCount])) {
        g_coCfg.sdoCount++;
      } else {
        LOG_LIVE(LVL_WARN, "%s line %u: cannot read \"%s\" - expected "
                           "index:sub:bytes:value", path, (unsigned)lineNo, val);
        bad++;
      }
    } else {
      bad++;   /* a key from a later version: counted, not fatal */
    }
  }
  f.close();

  if (!g_coCfg.node) {
    LOG_LIVE(LVL_WARN, "%s names no node - the CANopen bring-up stays off",
             path);
    return false;
  }
  g_coCfg.loaded = 1;
  LOG_LIVE(LVL_INFO, "%s: node %u, %u object(s)%s%s", path,
           (unsigned)g_coCfg.node, (unsigned)g_coCfg.sdoCount,
           g_coCfg.startAlso ? ", plus a Start for node " : "",
           g_coCfg.startAlso ? "" : "");
  if (g_coCfg.startAlso)
    LOG_LIVE(LVL_INFO, "%s: node %u also gets an NMT Start", path,
             (unsigned)g_coCfg.startAlso);
  if (bad)
    LOG_LIVE(LVL_WARN, "%s: %u line(s) not understood and skipped", path,
             (unsigned)bad);
  return true;
}

static CoBoot s_boot;

/* Hold the bring-up until the recording is really running, so ALL of it lands
 * in the file. Starting CANOPEN_BOOT_DELAY_MS after boot was not enough: the
 * files take ~1 s to open, and recording 210 began with SDO 4/6 - SDOs 1-3
 * and the first NMT were only in the .log. The delay now counts from the
 * recording's start. Bounded, so the sensor is still brought up when no
 * recording starts (no card, auto-start off). */
static bool     s_waitRec   = false;
/* esp_timer time at which the FIRST bring-up finished (0 = not yet). The
 * recorder holds the CSV back until then; s_doneSet is written after the
 * value, so a reader on the other core never sees half of the 64 bits. */
static uint64_t          s_doneUs  = 0;
static volatile bool     s_doneSet = false;
uint64_t coBootDoneUs()  { return s_doneSet ? s_doneUs : 0; }
bool     coBootPending() { return !s_doneSet && s_boot.state != CO_IDLE; }
static uint32_t s_waitRecMs = 0;

void coBootBegin() {
  coBootReset(s_boot, millis());
#if AUTO_START_RECORDING
  s_waitRec   = g_rec.sdOk && !g_rec.recording;
  s_waitRecMs = millis();
#endif
  /* Describes what will ACTUALLY go out. The optional frames are config
   * flags, and a boot line that announces frames the firmware no longer sends
   * is worse than no line at all - it is the thing you check the log against
   * when the sensor stays silent. */
  LOG_LIVE(LVL_INFO, "CANopen bring-up armed on CAN%u: %u objects for node %u, "
                     "then Start/Pre-Op/Start%s%s. First frame in %u ms.",
           (unsigned)(CANOPEN_BOOT_BUS + 1), (unsigned)g_coCfg.sdoCount,
           (unsigned)g_coCfg.node,
           g_coCfg.startAlso ? " + a Start for the second node" : "",
           CANOPEN_START_ALL ? " + a broadcast Start" : "",
           (unsigned)CANOPEN_BOOT_DELAY_MS);
}

void coBootObserve(const CanFrame &f) {
  if (f.bus != CANOPEN_BOOT_BUS || f.tx) return;
  coBootFrameIn(s_boot, millis(), f.id, f.ext != 0, f.data, f.len);
}

/* Says out loud what a step decided. Kept apart from the step itself so the
 * state machine stays testable on a host with no logger. */
static void report(const CoBootOut &o) {
  switch (o.note) {
    case CO_NOTE_NONE:
      return;

    case CO_NOTE_NODE_PINNED:
      LOG_FILE(LVL_INFO, "CANopen: node %u is on the bus", (unsigned)o.arg);
      return;

    case CO_NOTE_NODE_FALLBACK:
      /* Loud, and specific about the consequence: the frame map names the
       * configured node's identifiers, so this boot's PDOs will be recorded as
       * raw payload. Captured in full, decoded by nobody. */
      LOG_LIVE(LVL_WARN, "CANopen: node %u never sent a heartbeat - addressing "
                         "node %u instead. Its PDOs will be RECORDED BUT NOT "
                         "DECODED, because the frame map names node %u. Fix "
                         "the device's node id or the one in /canopen.txt.",
               (unsigned)g_coCfg.node, (unsigned)o.arg,
               (unsigned)g_coCfg.node);
      return;

    case CO_NOTE_NODE_SILENT:
      LOG_LIVE(LVL_WARN, "CANopen: no heartbeat from anybody in %u ms - "
                         "configuring node %u anyway",
               (unsigned)CANOPEN_HB_WINDOW_MS, (unsigned)o.arg);
      return;

    case CO_NOTE_SDO_SENT:
      LOG_FILE(LVL_DEBUG, "CANopen: SDO %u/%u -> 0x%04X:%02X",
               (unsigned)(o.arg + 1), (unsigned)g_coCfg.sdoCount,
               (unsigned)g_coCfg.sdo[o.arg].index, (unsigned)g_coCfg.sdo[o.arg].sub);
      return;

    case CO_NOTE_SDO_OK:
      LOG_FILE(LVL_INFO, "CANopen: 0x%04X:%02X written",
               (unsigned)g_coCfg.sdo[o.arg].index, (unsigned)g_coCfg.sdo[o.arg].sub);
      return;

    case CO_NOTE_SDO_ABORT:
      LOG_LIVE(LVL_WARN, "CANopen: SDO abort 0x%08lX - the node refused an "
                         "object; carrying on with the rest",
               (unsigned long)o.arg);
      return;

    case CO_NOTE_SDO_TIMEOUT:
      LOG_LIVE(LVL_WARN, "CANopen: no answer for 0x%04X:%02X after %u tries - "
                         "carrying on",
               (unsigned)g_coCfg.sdo[o.arg].index, (unsigned)g_coCfg.sdo[o.arg].sub,
               (unsigned)(CANOPEN_SDO_RETRIES + 1));
      return;

    case CO_NOTE_NMT:
      LOG_FILE(LVL_INFO, "CANopen: NMT %s -> %s",
               ((o.arg >> 8) == 0x01) ? "START" : "PRE-OPERATIONAL",
               (o.arg & 0xFF) ? "node" : "all nodes");
      return;

    case CO_NOTE_DONE:
      if (!s_doneSet) { s_doneUs = (uint64_t)esp_timer_get_time(); s_doneSet = true; }
      LOG_LIVE(o.arg == g_coCfg.sdoCount ? LVL_INFO : LVL_WARN,
               "CANopen bring-up finished: %u/%u objects written, node %u "
               "started", (unsigned)o.arg, (unsigned)g_coCfg.sdoCount,
               (unsigned)s_boot.node);
      return;

    case CO_NOTE_OPERATIONAL:
      LOG_LIVE(LVL_INFO, "CANopen: node %u is producing PDOs", (unsigned)o.arg);
      return;

    case CO_NOTE_TPDO_LOST:
      LOG_LIVE(LVL_WARN, "CANopen: nothing from node %u in %u ms - running the "
                         "bring-up again (attempt %u)", (unsigned)o.arg,
               (unsigned)(s_boot.failing ? CANOPEN_RETRY_MS
                                         : CANOPEN_TPDO_TIMEOUT_MS),
               (unsigned)s_boot.runs);
      return;

    default:
      return;
  }
}

void coBootService(MCP2515 &can, uint8_t bus) {
  if (bus != CANOPEN_BOOT_BUS || s_boot.state == CO_IDLE) return;

  if (s_waitRec) {
    const uint32_t waited = millis() - s_waitRecMs;
    if (!g_rec.recording && waited < (uint32_t)CANOPEN_WAIT_REC_MS) {
      s_boot.sinceMs = millis();            /* keep CO_WAIT's delay from running */
      return;
    }
    s_waitRec = false;
    s_boot.sinceMs = millis();
    if (!g_rec.recording)
      LOG_LIVE(LVL_WARN, "CANopen bring-up: no recording after %lu ms - "
               "starting it anyway, it will not be in a file",
               (unsigned long)waited);
  }

  /* The SDO tool has the channel. Stand aside entirely - two masters on one
   * channel take each other's replies - and keep the watchdog from counting
   * the silence: a node being re-configured sends no PDOs, and that is not
   * the fault the watchdog is there for. */
  if (sdoBusy()) {
    s_boot.lastPdoMs = millis();
    return;
  }

  /* One step per pass, not a loop. A pass happens at least every 20 ms and the
   * shortest gap in the sequence is 20 ms, so nothing is ever late enough to
   * matter - and the receive path gets back its turn between every frame this
   * puts on the wire. */
  const CoBootOut o = coBootStep(s_boot, millis());
  report(o);
  if (!o.send) return;

  CanFrame f;
  memset(&f, 0, sizeof(f));
  f.id  = o.frame.id;
  f.len = o.frame.len;
  f.ext = 0;
  f.tx  = 1;
  f.bus = bus;
  memcpy(f.data, o.frame.data, sizeof(f.data));

  const MCP2515::TxResult res = can.sendFrame(f, TX_ATTEMPTS, nullptr);
  if (res != MCP2515::TX_OK) {
    /* Not fatal, and not retried here: the state machine's own timeout will
     * take another run at it. Worth saying, because a bring-up frame that
     * cannot leave means the bus has no other node to acknowledge it, and that
     * is the actual fault. */
    LOG_LIVE(LVL_ERROR, "CANopen: 0x%03lX would not go out (result %u) - is "
                        "anything else on this bus?",
             (unsigned long)f.id, (unsigned)res);
    return;
  }

  /* Into the recording, exactly as cantx.cpp does for an operator's send. The
   * controller does not hear its own transmissions, so without this the whole
   * bring-up would be missing from the file it happened during - and the one
   * thing you want to measure afterwards is how long the sensor took to answer
   * it. */
  f.esp_us = (uint64_t)esp_timer_get_time();
  if (g_frameQueue && xQueueSend(g_frameQueue, &f, 0) != pdTRUE) {
    LOG_FILE(LVL_WARN, "CANopen: 0x%03lX went out but did not fit in the "
                       "recording", (unsigned long)f.id);
  }
}

uint8_t coBootStateNow() { return s_boot.state; }
uint8_t coBootNodeNow()  { return s_boot.node; }
uint8_t coBootSdoOkNow() { return s_boot.sdoOk; }

void coBootRestart() {
  coBootReset(s_boot, millis());
  LOG_LIVE(LVL_INFO, "CANopen bring-up restarted - the sensor was reset");
}

#else
/* Bring-up compiled out: there is no sequence to load. */
bool coBootLoad(const char *) { return false; }
#endif /* CANOPEN_BOOT_ENABLE */
