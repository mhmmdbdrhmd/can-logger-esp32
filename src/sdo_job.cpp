#include "sdo_job.h"
#include <string.h>

/* CiA 301 function codes the job listens for. */
#define FC_SDO_TX     0xB
#define FC_HEARTBEAT  0xE

static inline uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ==========================================================================
 *  Building a job
 * ========================================================================*/
void sjClear(SdoJob &j, uint8_t node) {
  memset(&j, 0, sizeof(j));
  j.node        = node;
  j.cleanupFrom = SJ_MAX_STEPS;      /* "none" until sjCleanupHere()       */
}

static bool add(SdoJob &j, const SjStep &s) {
  if (j.count >= SJ_MAX_STEPS) return false;
  j.step[j.count++] = s;
  return true;
}

bool sjRead(SdoJob &j, uint16_t index, uint8_t sub) {
  SjStep s; memset(&s, 0, sizeof(s));
  s.kind = SJ_READ; s.index = index; s.sub = sub;
  return add(j, s);
}

bool sjWrite(SdoJob &j, uint16_t index, uint8_t sub, uint8_t len,
             uint32_t value, uint8_t flags, uint16_t timeoutMs) {
  SjStep s; memset(&s, 0, sizeof(s));
  s.kind = SJ_WRITE; s.index = index; s.sub = sub;
  s.len = (len < 1) ? 1 : (len > 4 ? 4 : len);
  s.value = value; s.flags = flags; s.timeoutMs = timeoutMs;
  return add(j, s);
}

bool sjNmt(SdoJob &j, uint8_t command, uint16_t waitMs) {
  SjStep s; memset(&s, 0, sizeof(s));
  s.kind = SJ_NMT; s.value = command; s.timeoutMs = waitMs;
  return add(j, s);
}

bool sjDelay(SdoJob &j, uint16_t ms) {
  SjStep s; memset(&s, 0, sizeof(s));
  s.kind = SJ_DELAY; s.timeoutMs = ms;
  return add(j, s);
}

bool sjWaitBoot(SdoJob &j, uint16_t ms) {
  SjStep s; memset(&s, 0, sizeof(s));
  s.kind = SJ_WAIT_BOOT; s.timeoutMs = ms;
  return add(j, s);
}

void sjCleanupHere(SdoJob &j) { j.cleanupFrom = j.count; }

/* ==========================================================================
 *  Running it
 * ========================================================================*/
static void beginStep(SdoJob &j, uint32_t nowMs) {
  j.sent = 0; j.tries = 0; j.answer = 0; j.widths = 0;
  j.ansLen = 0; j.ansValue = 0; j.ansAbort = 0;
  j.sinceMs = nowMs;
}

void sjStart(SdoJob &j, uint32_t nowMs) {
  if (j.cleanupFrom > j.count) j.cleanupFrom = j.count;
  for (uint8_t i = 0; i < j.count; i++) memset(&j.res[i], 0, sizeof(j.res[i]));
  j.idx = 0; j.failed = 0;
  beginStep(j, nowMs);
  j.state = j.count ? SJS_RUN : SJS_DONE;
}

void sjFrameIn(SdoJob &j, uint32_t nowMs, uint32_t id, bool ext,
               const uint8_t *data, uint8_t len) {
  (void)nowMs;
  if (j.state != SJS_RUN || ext || id > 0x7FFu || j.idx >= j.count) return;
  const SjStep &s = j.step[j.idx];
  const uint8_t fc   = (uint8_t)((id >> 7) & 0xFu);
  const uint8_t node = (uint8_t)(id & 0x7Fu);
  if (node != j.node) return;

  if (s.kind == SJ_WAIT_BOOT) {
    /* Boot-up is a heartbeat-shaped frame with state 0. A plain heartbeat
     * (127, 5, 4) is the node still running its OLD session, not news. */
    if (fc == FC_HEARTBEAT && len >= 1 && data[0] == 0x00) j.answer = 1;
    return;
  }

  if (fc != FC_SDO_TX || len < 8 || !j.sent || j.answer) return;
  if (s.kind != SJ_READ && s.kind != SJ_WRITE) return;

  /* Index and subindex must match the request: a late reply to the previous
   * step's retry must not be taken as this step's answer. */
  const uint16_t idx = (uint16_t)(data[1] | (data[2] << 8));
  if (idx != s.index || data[3] != s.sub) return;

  const uint8_t cs = data[0];
  if (cs == 0x80) {
    j.answer = 2; j.ansAbort = le32(&data[4]);
    return;
  }
  if (s.kind == SJ_WRITE) {
    if (cs == 0x60) j.answer = 1;
    return;
  }
  /* Upload response: 010n nnes. Expedited with size, or expedited without
   * size (all four bytes), or segmented - which this does not speak. */
  if ((cs & 0xE0) != 0x40) return;
  if (cs & 0x02) {
    j.ansLen   = (cs & 0x01) ? (uint8_t)(4 - ((cs >> 2) & 0x03)) : 4;
    j.ansValue = le32(&data[4]);
    if (j.ansLen < 4) j.ansValue &= (1u << (8 * j.ansLen)) - 1u;
    j.answer   = 1;
  } else {
    j.answer   = 3;
  }
}

static SjOut nothing() {
  SjOut o; memset(&o, 0, sizeof(o));
  return o;
}

/* Records the outcome of the current step and moves on - to the next step,
 * or past every remaining non-cleanup step if this one was critical and
 * failed. */
static void finish(SdoJob &j, uint8_t status, uint32_t nowMs) {
  SjResult &r = j.res[j.idx];
  r.status = status;
  r.value  = j.ansValue;
  r.len    = j.ansLen;
  r.abort  = j.ansAbort;

  const bool bad = (status != SJ_OK);
  if (bad && (j.step[j.idx].flags & SJF_CRITICAL) && j.idx < j.cleanupFrom) {
    j.failed = 1;
    for (uint8_t i = j.idx + 1; i < j.cleanupFrom; i++)
      j.res[i].status = SJ_SKIPPED;
    j.idx = j.cleanupFrom;
  } else {
    j.idx++;
  }
  beginStep(j, nowMs);
  if (j.idx >= j.count) j.state = SJS_DONE;
}

static uint16_t timeoutOf(const SjStep &s) {
  if (s.timeoutMs) return s.timeoutMs;
  return (uint16_t)CANOPEN_SDO_TIMEOUT_MS;
}

SjOut sjStep(SdoJob &j, uint32_t nowMs) {
  /* A bare transition (a pause that ran out, an answer that arrived) is
   * followed straight through, like coBootStep; at most one frame per call. */
  for (uint8_t guard = 0; guard < 4 && j.state == SJS_RUN; guard++) {
    const SjStep &s = j.step[j.idx];
    const uint32_t held = nowMs - j.sinceMs;

    switch (s.kind) {
      case SJ_DELAY:
        if (held < s.timeoutMs) return nothing();
        finish(j, SJ_OK, nowMs);
        continue;

      case SJ_NMT:
        if (!j.sent) {
          SjOut o = nothing();
          o.send = 1;
          o.frame.id = 0x000; o.frame.len = 2;
          o.frame.data[0] = (uint8_t)s.value;
          o.frame.data[1] = j.node;
          j.sent = 1; j.sinceMs = nowMs;
          return o;
        }
        if (held < s.timeoutMs) return nothing();
        finish(j, SJ_OK, nowMs);
        continue;

      case SJ_WAIT_BOOT:
        if (j.answer == 1) { finish(j, SJ_OK, nowMs); continue; }
        if (held < s.timeoutMs) return nothing();
        finish(j, SJ_TIMEOUT, nowMs);
        continue;

      case SJ_READ:
      case SJ_WRITE: {
        if (!j.sent) {
          SjOut o = nothing();
          o.send = 1;
          o.frame.id  = 0x600u + j.node;
          o.frame.len = 8;
          if (s.kind == SJ_READ) {
            o.frame.data[0] = 0x40;
          } else {
            static const uint8_t cs[5] = { 0x23, 0x2F, 0x2B, 0x27, 0x23 };
            o.frame.data[0] = cs[s.len];
            for (uint8_t i = 0; i < 4; i++)
              o.frame.data[4 + i] = (i < s.len) ? (uint8_t)(s.value >> (8 * i)) : 0;
          }
          o.frame.data[1] = (uint8_t)(s.index & 0xFF);
          o.frame.data[2] = (uint8_t)(s.index >> 8);
          o.frame.data[3] = s.sub;
          j.sent = 1; j.sinceMs = nowMs;
          return o;
        }
        if (j.answer == 1) { finish(j, SJ_OK, nowMs); continue; }
        if (j.answer == 2) {
          SjStep &w = j.step[j.idx];
          if (w.kind == SJ_WRITE && (w.flags & SJF_ANYWIDTH) &&
              (j.ansAbort & 0xFFFFFFF0u) == 0x06070010u && j.widths < 2) {
            /* 4 -> 1 -> 2 -> 4: each of the three widths once, starting
             * from the documented one. The value is unchanged - only the
             * small numbers this is used for fit every width. */
            w.len = (w.len == 4) ? 1 : (w.len == 1 ? 2 : 4);
            j.widths++;
            j.answer = 0; j.ansAbort = 0;
            j.tries = 0; j.sent = 0; j.sinceMs = nowMs;
            continue;                                   /* try the next width */
          }
          finish(j, SJ_ABORTED, nowMs); continue;
        }
        if (j.answer == 3) { finish(j, SJ_UNSUPPORTED, nowMs); continue; }
        if (held < timeoutOf(s)) return nothing();
        if (j.tries < (uint8_t)SJ_RETRIES) {
          j.tries++; j.sent = 0; j.sinceMs = nowMs;
          continue;                                   /* send it again      */
        }
        finish(j, SJ_TIMEOUT, nowMs);
        continue;
      }

      default:
        finish(j, SJ_SKIPPED, nowMs);
        continue;
    }
  }
  return nothing();
}

uint8_t sjDone(const SdoJob &j) {
  uint8_t n = 0;
  for (uint8_t i = 0; i < j.count; i++) if (j.res[i].status != SJ_PENDING) n++;
  return n;
}

uint8_t sjFails(const SdoJob &j) {
  uint8_t n = 0;
  for (uint8_t i = 0; i < j.count; i++) {
    const uint8_t s = j.res[i].status;
    if (s != SJ_PENDING && s != SJ_OK) n++;
  }
  return n;
}

/* ==========================================================================
 *  The the node (SIKO IMS365R) specifically
 * ========================================================================*/


/* ==========================================================================
 *  The tool, on top of the engine
 *
 *  Everything below here touches the controller, the log and the recording,
 *  and is therefore not what the host tests drive. The engine above is.
 * ======================================================================== */
#if CANOPEN_BOOT_ENABLE && SDO_TOOL_ENABLE && !defined(SJ_PURE_ONLY)

#include "logger.h"
#include "recorder.h"
#include "esp_timer.h"

static SdoJob  s_job;
static bool    s_active = false;
static uint8_t s_node   = 0;

/* What the job was asked to do, so the page can say what it is looking at
 * without the browser having to remember across a reload. */
static uint16_t s_index = 0;
static uint8_t  s_sub   = 0;
static uint8_t  s_kind  = 0;      /* 0 read, 1 write, 2 TPDO mapping        */
static uint8_t  s_count = 0;      /* TPDOs asked for, when s_kind == 2      */

bool sdoBusy() { return s_active; }

/* Shared with the bring-up, which stands aside while this runs: two masters
 * on one SDO channel take each other's replies. */
static const char *begin(uint8_t node, uint8_t kind) {
  if (s_active)       return "a job is already running";
  if (!node || node > 0x7F) return "node must be 1..127";
  /* Writing stops a node for as long as it takes to answer, and a node that
   * stops is a hole in the recording. Reading is harmless and always allowed. */
  if (kind == 1 && g_rec.recording)
    return "stop the recording before writing to a node";
  s_node = node;
  s_kind = kind;
  return nullptr;
}

const char *sdoStartRead(uint8_t node, uint16_t index, uint8_t sub) {
  const char *why = begin(node, 0);
  if (why) return why;
  sjClear(s_job, node);
  if (!sjRead(s_job, index, sub)) return "could not build the job";
  s_index = index; s_sub = sub; s_count = 0;
  sjStart(s_job, millis());
  s_active = true;
  LOG_FILE(LVL_INFO, "SDO read node %u object %04X:%02X",
           (unsigned)node, (unsigned)index, (unsigned)sub);
  return nullptr;
}

const char *sdoStartWrite(uint8_t node, uint16_t index, uint8_t sub,
                          uint8_t len, uint32_t value) {
  if (len < 1 || len > 4) return "size must be 1, 2, 3 or 4 bytes";
  const char *why = begin(node, 1);
  if (why) return why;
  sjClear(s_job, node);
  if (!sjWrite(s_job, index, sub, len, value, SJF_CRITICAL))
    return "could not build the job";
  s_index = index; s_sub = sub; s_count = 0;
  sjStart(s_job, millis());
  s_active = true;
  /* In the log before it goes out, because this is the one page control that
   * changes a device rather than this logger. */
  LOG_LIVE(LVL_WARN, "SDO WRITE node %u object %04X:%02X = %lu (%u byte%s)",
           (unsigned)node, (unsigned)index, (unsigned)sub,
           (unsigned long)value, (unsigned)len, len == 1 ? "" : "s");
  return nullptr;
}

const char *sdoStartMapping(uint8_t node, uint8_t count) {
  if (count < 1) count = 1;
  if (count > SDO_TPDO_MAX) count = SDO_TPDO_MAX;
  const char *why = begin(node, 2);
  if (why) return why;
  sjClear(s_job, node);
  /* For each TPDO: its COB-ID and transmission type from 0x1800+n, then how
   * many objects it carries and each mapping word from 0x1A00+n. That is
   * everything needed to write the frame-map lines for what this node sends. */
  for (uint8_t n = 0; n < count; n++) {
    if (!sjRead(s_job, (uint16_t)(0x1800 + n), 0x01)) break;   /* COB-ID     */
    if (!sjRead(s_job, (uint16_t)(0x1800 + n), 0x02)) break;   /* trigger    */
    if (!sjRead(s_job, (uint16_t)(0x1A00 + n), 0x00)) break;   /* how many   */
    for (uint8_t e = 1; e <= 8; e++)
      if (!sjRead(s_job, (uint16_t)(0x1A00 + n), e)) break;
  }
  if (!s_job.count) return "could not build the job";
  s_index = 0x1800; s_sub = 0; s_count = count;
  sjStart(s_job, millis());
  s_active = true;
  LOG_FILE(LVL_INFO, "SDO reading the TPDO mapping of node %u (%u TPDOs)",
           (unsigned)node, (unsigned)count);
  return nullptr;
}

void sdoObserve(const CanFrame &f) {
  if (!s_active) return;
  sjFrameIn(s_job, millis(), f.id, f.ext != 0, f.data, f.len);
}

void sdoService(MCP2515 &can, uint8_t bus) {
  if (!s_active) return;

  SjOut o = sjStep(s_job, millis());
  if (o.send) {
    CanFrame f;
    memset(&f, 0, sizeof(f));
    f.id  = o.frame.id;
    f.len = o.frame.len;
    f.tx  = 1;
    memcpy(f.data, o.frame.data, 8);
    f.bus = bus;
    can.sendFrame(f, TX_ATTEMPTS, nullptr);
    /* Into the recording, exactly as the bring-up does: the controller does
     * not hear its own transmissions, so without this the exchange would be
     * missing from the file it happened during - and how long the node took
     * to answer is the thing worth measuring afterwards. */
    f.esp_us = (uint64_t)esp_timer_get_time();
    if (g_frameQueue && xQueueSend(g_frameQueue, &f, 0) != pdTRUE) {
      LOG_FILE(LVL_WARN, "SDO: 0x%03lX went out but did not fit in the "
                         "recording", (unsigned long)f.id);
    }
  }

  if (s_job.state != SJS_DONE) return;

  s_active = false;
  const uint8_t fails = sjFails(s_job);
  if (fails) LOG_LIVE(LVL_WARN, "SDO job finished with %u step(s) failed",
                      (unsigned)fails);
  else       LOG_FILE(LVL_INFO, "SDO job finished");
}

/* What the page draws. One step per entry: what was asked, what came back,
 * and - for a failure - the CiA 301 abort code, because that code is the
 * entire diagnosis and paraphrasing it loses it. */
void sdoJson(String &out) {
  out += "{\"busy\":";   out += s_active ? 1 : 0;
  out += ",\"node\":";   out += (uint32_t)s_node;
  out += ",\"kind\":";   out += (uint32_t)s_kind;
  out += ",\"tpdos\":";  out += (uint32_t)s_count;
  out += ",\"done\":";   out += (uint32_t)sjDone(s_job);
  out += ",\"steps\":";  out += (uint32_t)s_job.count;
  out += ",\"failed\":"; out += (uint32_t)sjFails(s_job);
  out += ",\"r\":[";
  for (uint8_t i = 0; i < s_job.count; i++) {
    const SjStep   &st = s_job.step[i];
    const SjResult &rr = s_job.res[i];
    if (i) out += ',';
    out += "{\"ix\":";    out += (uint32_t)st.index;
    out += ",\"sub\":";   out += (uint32_t)st.sub;
    out += ",\"st\":";    out += (uint32_t)rr.status;
    out += ",\"v\":";     out += (uint32_t)rr.value;
    out += ",\"abort\":"; out += (uint32_t)rr.abort;
    out += '}';
  }
  out += "]}";
}

#endif /* CANOPEN_BOOT_ENABLE && SDO_TOOL_ENABLE */
