#include "cantx.h"
#include "dbc.h"
#include "decode.h"
#include "logger.h"
#include "recorder.h"

#include <string.h>

TxState g_tx;

/* One queued request. Small and flat so it can go through a FreeRTOS queue by
 * value - nothing here points at anything that could be freed underneath it.
 *
 * It carries the FINISHED FRAME. Whoever asked for the send built it, in their
 * own task, before it ever reached this queue; the CAN task receives bytes to
 * put on the wire and has nothing left to work out. That is not a
 * micro-optimisation, it is the difference between a Send costing a received
 * frame and costing nothing - see the note at the top of cantx.h.
 *
 * It also makes a retry trivially correct. A grouped or multiplexed command is
 * assembled from values held in s_pending, and that buffer is consumed when
 * the frame is finished; a second build would put the selector on the wire
 * with a zeroed payload, which is a valid-looking command carrying wrong
 * values. With the frame already here, a later pass sends exactly what the
 * first one tried to send. */
struct TxRequest {
  uint32_t ticket;
  uint8_t  tries;        /* passes of the CAN task this one has cost already */
  uint8_t  noRetry;      /* 1 = never put back, whatever happens            */
  uint8_t  cmd;          /* index into g_dash.tx, or 0xFF for a raw frame   */
  uint8_t  bus;          /* which controller sends it: 0 = CAN1, 1 = CAN2   */
  uint8_t  clamped;      /* the value did not fit and was brought in range  */
  float    value;        /* what was asked for, for the outcome             */
  float    applied;      /* what the bits could actually represent          */
  CanFrame frame;        /* ready to transmit, byte for byte                */
};

/* One frame under construction.
 *
 * Some messages only mean anything whole. On a multiplexed command frame the
 * selector and the payload are two signals that MUST leave together - writing
 * a wheel diameter without the opcode that says "this is a wheel diameter"
 * arrives as opcode zero and is discarded. The same is true, less obviously,
 * of any frame whose signals are read as a set.
 *
 * So a group of values is assembled here as the requests arrive, and only the
 * last member puts anything on the transmit queue. Everything that touches
 * this buffer - the dashboard's Send handler and the cyclic repeats - runs in
 * the loop task, which is also the task the web server is serviced from, so
 * the group is assembled start to finish with nothing able to interleave. The
 * CAN task never sees it. */
struct TxPending {
  int16_t  msg;          /* index into that bus's map, -1 = nothing in progress */
  int16_t  mux;          /* the selector code the frame carries, -1 = none    */
  uint8_t  len;
  uint8_t  data[8];
};

/* One per bus. A group under construction for CAN1 must not be completed, or
 * cancelled, by a request that happens to be for CAN2 - the two are different
 * frames on different wires, and sharing one buffer would let an interleaved
 * pair of groups emit each other's payloads. */
static TxPending s_pending[CAN_BUSES] = {
  { -1, -1, 0, {0, 0, 0, 0, 0, 0, 0, 0} },
  { -1, -1, 0, {0, 0, 0, 0, 0, 0, 0, 0} },
};

static QueueHandle_t s_queue  = nullptr;
static uint32_t      s_ticket = 0;

static void (*s_wakeHook)(void *) = nullptr;
static void  *s_wakeCtx           = nullptr;

void txSetWakeHook(void (*hook)(void *), void *ctx) {
  s_wakeHook = hook;
  s_wakeCtx  = ctx;
}

#define TX_RAW_CMD 0xFF

const char *txStatusText(uint8_t status) {
  switch (status) {
    case TXS_OK:              return "sent and acknowledged";
    case TXS_NO_ACK:          return "nothing on the bus acknowledged it";
    case TXS_ARB_LOST:        return "the bus was too busy to get on";
    case TXS_ABORTED:         return "the controller gave up on it";
    case TXS_TIMEOUT:         return "the controller did not finish it";
    case TXS_BUSY:            return "a previous frame is still going out";
    case TXS_NOT_LISTENING:   return "listen-only mode: the logger cannot drive the bus";
    case TXS_BAD_FRAME:       return "the identifier or length is out of range";
    case TXS_NOT_ARMED:       return "the dashboard is not armed";
    case TXS_NO_SIGNAL:       return "this frame map has no such signal";
    case TXS_OUT_OF_RANGE:    return "the value does not fit the signal";
    case TXS_QUEUE_FULL:      return "too many sends at once";
    case TXS_UNKNOWN_COMMAND: return "no such setpoint";
    case TXS_PENDING:         return "queued";
  }
  return "unknown";
}

/* ==========================================================================
 *  Results
 * ======================================================================== */
static void record(const TxOutcome &o) {
  const uint8_t slot = (uint8_t)(g_tx.ringCount % TX_RESULT_RING);
  g_tx.ring[slot] = o;
  g_tx.ringCount++;                     /* published last: see the header */
}

/* A refusal that never reached the controller still has to be reported, or the
 * browser sees a Send that did nothing and no reason why. */
static uint32_t refuse(uint8_t cmd, uint8_t bus, float value, uint8_t status) {
  TxOutcome o;
  memset(&o, 0, sizeof(o));
  o.ticket    = ++s_ticket;
  o.ms        = millis();
  o.status    = status;
  o.cmd       = cmd;
  o.bus       = bus;
  o.requested = value;
  record(o);

  LOG_FILE(LVL_WARN, "TX refused on CAN%u: %s", (unsigned)(bus + 1),
           txStatusText(status));
  return 0;
}

/* ==========================================================================
 *  The arm gate
 * ======================================================================== */
bool txArmed() {
  if (!g_tx.armed) return false;
  /* Signed comparison so the millis() wrap at 49 days does not read as an
   * expiry that already happened. */
  return (int32_t)(g_tx.armUntilMs - millis()) > 0;
}

uint32_t txArmRemainingMs() {
  if (!g_tx.armed) return 0;
  const int32_t left = (int32_t)(g_tx.armUntilMs - millis());
  return left > 0 ? (uint32_t)left : 0;
}

void txArm(bool on, const char *who) {
  if (on) {
    const bool wasArmed = txArmed();
    g_tx.armed      = 1;
    g_tx.armUntilMs = millis() + TX_ARM_TIMEOUT_MS;
    if (!wasArmed) {
      /* LIVE, not FILE: this belongs on the operator's screen as well as in
       * the recording. Somebody standing next to the machine should be able to
       * see that the logger has been given permission to drive the bus. */
      LOG_LIVE(LVL_WARN, "TRANSMIT ARMED by %s - the dashboard can now write "
                         "to the bus for %lu s",
               who ? who : "the dashboard",
               (unsigned long)(TX_ARM_TIMEOUT_MS / 1000UL));
    }
  } else {
    if (g_tx.armed) {
      LOG_LIVE(LVL_INFO, "transmit disarmed by %s", who ? who : "the dashboard");
    }
    g_tx.armed    = 0;
    g_tx.cyclicOn = 0;          /* repeats never outlive the gate */
  }
}

/* ==========================================================================
 *  Requests - and the frames they carry
 *
 *  Everything in this section runs in the task that ASKED for the send: the
 *  loop task, which is where the web server is serviced from and where cyclic
 *  repeats come due. A few hundred microseconds spent here cost nothing. The
 *  same work in the CAN task costs received frames.
 * ======================================================================== */

/* Builds the payload for a setpoint.
 *
 * The message's OTHER signals are the interesting part. A command that sets
 * one signal must not command every other signal in the same message to zero
 * as a side effect, so the payload starts as the last thing the bus said that
 * message contained, and only the target signal's bits are changed. With
 * nothing ever seen for that identifier - a message this logger originates -
 * zeros are the only available starting point, and are correct. */
static bool buildSignalFrame(const TxCommand &c, uint8_t bus, float value,
                             CanFrame &f, uint8_t &status, float &applied,
                             bool &clamped) {
  const DbcDb &db = g_dbc[bus];
  TxPending   &pend = s_pending[bus];

  if (c.sig < 0 || c.msg < 0 || c.msg >= (int16_t)db.msgCount) {
    status = TXS_NO_SIGNAL;
    return false;
  }
  const DbcMessage &m  = db.msg[c.msg];
  const DbcSignal  &sg = db.sig[c.sig];

  memset(&f, 0, sizeof(f));
  f.id  = m.id;
  f.ext = m.ext;
  f.tx  = 1;
  f.bus = bus;
  f.len = m.dlc ? m.dlc : 8;

  /* Which selector code this value travels under, and which signal carries it.
   * The frame map's own M / m<code> first; failing that, the manual override on
   * the value, for a file that multiplexes in fact and does not say so. Nothing
   * is inferred from the bit layout - a guess here writes a real command to a
   * real ECU. */
  int16_t selSig  = m.muxSignal;
  int16_t selCode = sg.muxValue;
  if (selSig < 0) {
    const int16_t ov = txOverrideSelector(c, db);
    if (ov >= 0) { selSig = ov; selCode = c.muxCode; }
  }

  if (pend.msg == c.msg) {
    /* Continuing a frame: keep what the earlier members already wrote.
     *
     * Unless the two are under different selector codes, which is not a frame
     * anyone can send: the payload bytes mean different things under each code,
     * and the selector can only hold one of them. One frame would go out with
     * the last member's code over both payloads - a command that looks sent and
     * is not what anyone asked for. The page cannot build such a request any
     * more; a setup file written before it could still can, so it is refused
     * here as well as prevented there. */
    if (selCode >= 0 && pend.mux >= 0 && selCode != pend.mux) {
      status = TXS_BAD_FRAME;
      return false;
    }
    memcpy(f.data, pend.data, 8);
    if (pend.len > f.len) f.len = pend.len;
  } else if (selSig < 0) {
    /* Start from what the bus last said, so any signal of the message that was
     * not set up keeps the value it already had rather than being zeroed. A
     * MULTIPLEXED message is the exception: its bytes mean different things
     * under different codes, so carrying a previous code's bytes forward would
     * send garbage under a new opcode. */
    uint8_t seenLen = 0;
    if (busLastPayload(g_bus[bus], m.id, m.ext != 0, f.data, &seenLen)) {
      if (seenLen > f.len) f.len = seenLen;
    }
  }

  /* The selector, written from the code this value belongs to. This is not a
   * setting anyone should have to remember: the frame map already says that
   * WheelDia_mm is the payload of opcode 32, so opcode 32 is what goes out
   * with it. The code is a raw bit pattern by definition, so it is inserted
   * directly rather than pushed through the selector's scaling. */
  if (selCode >= 0 && selSig >= 0 && (uint16_t)selSig < db.sigCount) {
    const DbcSignal &ms = db.sig[selSig];
    if (!dbcInsertBits(f.data, f.len, ms.startBit, ms.bits, ms.intel != 0,
                       (uint64_t)selCode)) {
      status = TXS_BAD_FRAME;
      return false;
    }
  }

  DbcEncoded e = dbcEncodeSignal(sg, (double)value, f.data, f.len);
  if (!e.ok) { status = TXS_BAD_FRAME; return false; }

  applied = (float)e.applied;
  clamped = e.clamped;
  return true;
}

/* A group that will never be completed - the next member was refused, or the
 * gate shut under it. Dropped rather than left behind, or its bytes would turn
 * up inside the next frame built for the same message. */
static void dropGroups() {
  for (uint8_t b = 0; b < CAN_BUSES; b++) { s_pending[b].msg = -1; s_pending[b].mux = -1; }
}

static uint32_t enqueue(const TxRequest &r) {
  if (!s_queue) return refuse(r.cmd, r.bus, r.value, TXS_QUEUE_FULL);
  if (xQueueSend(s_queue, &r, 0) != pdTRUE) {
    return refuse(r.cmd, r.bus, r.value, TXS_QUEUE_FULL);
  }
  /* Wake the CAN task NOW rather than letting the next arriving frame do it -
   * see the note on txSetWakeHook in cantx.h. This is the difference between
   * transmitting in the quiet gap and transmitting into the next burst. */
  if (s_wakeHook) s_wakeHook(s_wakeCtx);
  return r.ticket;
}

uint32_t txSendCommand(uint8_t cmdIndex, float value) {
  return txSendPart(cmdIndex, value, false);
}

uint32_t txSendPart(uint8_t cmdIndex, float value, bool hold) {
  if (cmdIndex >= TX_MAX_COMMANDS || !txCommandUsed(g_dash.tx[cmdIndex])) {
    dropGroups();
    return refuse(cmdIndex, 0, value, TXS_UNKNOWN_COMMAND);
  }
  const TxCommand &c = g_dash.tx[cmdIndex];
  const uint8_t bus = (c.bus < CAN_BUSES) ? c.bus : 0;

  if (!txArmed()) { dropGroups(); return refuse(cmdIndex, bus, value, TXS_NOT_ARMED); }
  if (c.kind == TXK_SIGNAL && c.sig < 0) {
    dropGroups();
    return refuse(cmdIndex, bus, value, TXS_NO_SIGNAL);
  }

  /* Refuse rather than clamp. The slider already stops at the limits, so a
   * value outside them arrived by some other route - a stale bookmark, a
   * hand-written request - and quietly moving it somewhere else is how an
   * operator ends up believing they set something they did not. */
  if (c.kind == TXK_SIGNAL && c.hi > c.lo &&
      (value < c.lo - 1e-6f || value > c.hi + 1e-6f)) {
    dropGroups();
    return refuse(cmdIndex, bus, value, TXS_OUT_OF_RANGE);
  }

  CanFrame f;
  uint8_t  status  = TXS_OK;
  float    applied = value;
  bool     clamped = false;

  if (c.kind == TXK_RAW) {
    memset(&f, 0, sizeof(f));
    f.id  = c.id;
    f.ext = c.ext;
    f.len = c.len;
    f.tx  = 1;
    f.bus = bus;
    memcpy(f.data, c.data, 8);
  } else if (!buildSignalFrame(c, bus, value, f, status, applied, clamped)) {
    dropGroups();
    return refuse(cmdIndex, bus, value, status);
  }

  /* Hold the frame for the next member of the group. Nothing is queued yet -
   * a half-written command frame is worse than none - but the ticket is
   * answered now, with what this member put in the frame, so the page can show
   * every member of the group rather than only the one that sent it. */
  if (hold && c.kind == TXK_SIGNAL) {
    TxPending &pend = s_pending[bus];
    pend.msg = c.msg;
    /* The code this frame is being built under, by the same rule the frame
     * itself was built by: the map's own, else the manual override's. */
    pend.mux = g_dbc[bus].sig[c.sig].muxValue;
    if (pend.mux < 0 && txOverrideSelector(c, g_dbc[bus]) >= 0) {
      pend.mux = c.muxCode;
    }
    pend.len = f.len;
    memcpy(pend.data, f.data, 8);

    TxOutcome o;
    memset(&o, 0, sizeof(o));
    o.ticket  = ++s_ticket;
    o.ms      = millis();
    o.status  = TXS_PENDING;
    o.cmd     = cmdIndex;
    o.bus     = bus;
    o.requested = value;
    o.id      = f.id;
    o.ext     = f.ext;
    o.len     = f.len;
    o.applied = applied;
    o.clamped = clamped ? 1 : 0;
    memcpy(o.data, f.data, 8);
    record(o);
    return o.ticket;
  }

  s_pending[bus].msg = -1;         /* this frame is complete */
  s_pending[bus].mux = -1;

  TxRequest r;
  memset(&r, 0, sizeof(r));
  r.ticket  = ++s_ticket;
  r.cmd     = cmdIndex;
  r.bus     = bus;
  r.value   = value;
  r.applied = applied;
  r.clamped = clamped ? 1 : 0;
  r.frame   = f;
  return enqueue(r);
}

uint32_t txSendRaw(uint8_t bus, uint32_t id, bool ext, const uint8_t *data,
                   uint8_t len) {
  if (bus >= CAN_BUSES) return refuse(TX_RAW_CMD, 0, 0.0f, TXS_BAD_FRAME);
  if (!txArmed()) return refuse(TX_RAW_CMD, bus, 0.0f, TXS_NOT_ARMED);
  if (len > 8)    return refuse(TX_RAW_CMD, bus, 0.0f, TXS_BAD_FRAME);

  TxRequest r;
  memset(&r, 0, sizeof(r));
  r.ticket    = ++s_ticket;
  r.cmd       = TX_RAW_CMD;
  r.bus       = bus;
  r.frame.id  = id;
  r.frame.ext = ext ? 1 : 0;
  r.frame.len = len;
  r.frame.tx  = 1;
  r.frame.bus = bus;
  if (data && len) memcpy(r.frame.data, data, len);
  return enqueue(r);
}

void txSetCyclic(uint8_t cmdIndex, bool on, float value) {
  if (cmdIndex >= TX_MAX_COMMANDS) return;
  const uint32_t bit = 1UL << cmdIndex;

  if (!on) {
    g_tx.cyclicOn &= ~bit;
    LOG_FILE(LVL_INFO, "cyclic send stopped: %s", g_dash.tx[cmdIndex].label);
    return;
  }
  if (!txCommandUsed(g_dash.tx[cmdIndex]) || !g_dash.tx[cmdIndex].cyclicMs) return;
  if (!txArmed()) {
    (void)refuse(cmdIndex, g_dash.tx[cmdIndex].bus, value, TXS_NOT_ARMED);
    return;
  }

  g_tx.cyclicValue[cmdIndex]  = value;
  g_tx.cyclicNextMs[cmdIndex] = millis();       /* first one goes out now */
  g_tx.cyclicOn |= bit;
  LOG_LIVE(LVL_WARN, "cyclic send started: %s every %u ms",
           g_dash.tx[cmdIndex].label, (unsigned)g_dash.tx[cmdIndex].cyclicMs);
}

bool txCyclicOn(uint8_t cmdIndex) {
  return cmdIndex < TX_MAX_COMMANDS && (g_tx.cyclicOn & (1UL << cmdIndex));
}


/* ==========================================================================
 *  Doing it - and ONLY this part runs in the CAN task
 *
 *  Drain, transmit, record, requeue. There is deliberately no decision left to
 *  make here and nothing to look up: the frame arrived finished.
 * ======================================================================== */

/* True when the caller should put this request back for a later pass: it lost
 * arbitration every attempt and has passes left. */
static bool perform(MCP2515 &can, uint8_t bus, TxRequest &r) {
  TxOutcome o;
  memset(&o, 0, sizeof(o));
  o.ticket    = r.ticket;
  o.cmd       = r.cmd;
  o.bus       = bus;
  o.requested = r.value;

  /* Checked here as well as at the door. A request can sit in the queue while
   * the gate expires, and a cyclic repeat comes through this path with no door
   * to be checked at. This is the gate that actually counts: it is the one in
   * front of the wire. */
  if (!txArmed()) {
    o.status = TXS_NOT_ARMED;
    o.ms     = millis();
    record(o);
    return false;
  }

  CanFrame f = r.frame;

  /* The receive path was drained just before txService() was called, but a
   * queue holding several requests means the pass before this one ended in the
   * bookkeeping below. Cheap insurance, and it is the last thing that happens
   * before the chip select goes down. */
  MCP2515::serviceBusy();

  int16_t tec = 0;
  const MCP2515::TxResult res = can.sendFrame(f, TX_ATTEMPTS, &tec);

  o.ms       = millis();
  o.status   = (uint8_t)res;            /* the first eight codes line up */
  o.id       = f.id;
  o.ext      = f.ext;
  o.len      = f.len;
  o.applied  = r.applied;
  o.clamped  = r.clamped;
  o.tecDelta = tec;
  memcpy(o.data, f.data, 8);

  /* Losing arbitration is not the frame's fault and not the bus's: a burst was
   * in the way. The attempts inside sendFrame() are back to back, so all of
   * them land inside that same burst. Giving it back to the queue costs
   * nothing and tries again on a later pass, after the receive path has been
   * drained and the burst has had time to end.
   *
   * Decided BEFORE record(). The dashboard keys outcomes on the ticket and
   * keeps the first one it sees for that ticket, so recording this pass would
   * report a Send that then went out perfectly well as having failed. */
  if (res == MCP2515::TX_ARB_LOST && !r.noRetry && r.tries < TX_RETRY_PASSES) {
    MCP2515::serviceBusy();
    return true;
  }

  record(o);
  MCP2515::serviceBusy();

  if (res != MCP2515::TX_OK) {
    g_tx.failed++;
    return false;              /* txLogService() says so, from loop() */
  }

  g_tx.sent++;

  /* Into the recording. The controller does not hear its own transmissions, so
   * without this the command would be missing from the very file it was sent
   * during. Timestamped now, which is when it went on the wire.
   *
   * Measured over 3044 sends on the bench, the bookkeeping after the frame
   * went out averaged 802 us and reached 1471 us - two frames inside a sensor
   * burst - hence a drain between the steps rather than one at the end. */
  f.esp_us = (uint64_t)esp_timer_get_time();
  if (g_frameQueue) {
    if (xQueueSend(g_frameQueue, &f, 0) != pdTRUE) {
      LOG_FILE(LVL_WARN, "TX CAN%u 0x%lX went out but did not fit in the "
                         "recording", (unsigned)(bus + 1), (unsigned long)f.id);
    }
  }
  return false;              /* the log line comes from txLogService() */
}


/* ---- the log lines, written from loop() and not from the CAN task --------
 *
 * A Send used to log from perform(), which runs in the task with the receive
 * deadline. Formatting and queueing two lines there is hundreds of
 * microseconds in which nothing empties the controllers, and inside a sensor
 * burst frames arrive every ~0.5 ms. Measured on the bench with dashboard and
 * one-off sends alternating every 0.2 s in ONE run, so both saw the same bus:
 * 1282 dashboard sends cost 357 received frames and 1282 one-off sends cost
 * none. The dashboard send is the one that carries a label and a value to
 * format.
 *
 * So the CAN task now only records the outcome - a struct copy - and this
 * walks the same ring from loop(), where a few hundred microseconds cost
 * nothing at all. */
static uint32_t s_logged = 0;

void txLogService() {
  const uint32_t seq = g_tx.ringCount;
  if (seq == s_logged) return;

  /* The ring is four deep and the loop runs hundreds of times a second, so
   * falling behind means a burst of Sends, not a stall: say how many were
   * missed rather than pretending to report them. */
  if (seq - s_logged > TX_RESULT_RING) {
    LOG_FILE(LVL_WARN, "%lu send result(s) went past before they could be "
                       "logged", (unsigned long)(seq - s_logged - TX_RESULT_RING));
    s_logged = seq - TX_RESULT_RING;
  }

  while (s_logged != seq) {
    const TxOutcome o = g_tx.ring[s_logged % TX_RESULT_RING];
    s_logged++;
    if (o.status == TXS_PENDING) continue;      /* a held group member */

    if (o.status != TXS_OK) {
      LOG_LIVE(LVL_ERROR, "TX CAN%u 0x%lX failed: %s", (unsigned)(o.bus + 1),
               (unsigned long)o.id, txStatusText(o.status));
      continue;
    }
    if (o.cmd != TX_RAW_CMD && o.cmd < TX_MAX_COMMANDS &&
        g_dash.tx[o.cmd].kind == TXK_SIGNAL) {
      LOG_FILE(LVL_INFO, "TX CAN%u %s = %s%.4g %s (0x%lX)", (unsigned)(o.bus + 1),
               g_dash.tx[o.cmd].label, o.clamped ? "clamped to " : "",
               (double)o.applied, g_dash.tx[o.cmd].unit, (unsigned long)o.id);
    } else {
      LOG_FILE(LVL_INFO, "TX CAN%u raw 0x%lX, %u bytes", (unsigned)(o.bus + 1),
               (unsigned long)o.id, (unsigned)o.len);
    }
  }
}

void txBegin() {
  memset(&g_tx, 0, sizeof(g_tx));
  s_queue = xQueueCreate(TX_QUEUE_LEN, sizeof(TxRequest));
  if (!s_queue) {
    LOG_LIVE(LVL_WARN, "no memory for the transmit queue - Send is unavailable");
  }
}

/* Requests that arrived for the OTHER controller while this one was being
 * serviced. A single FIFO keeps a group of values indivisible, which is the
 * whole reason it is a FIFO - so a request for the other bus is set aside and
 * put back rather than performed out of order or dropped. At most TX_QUEUE_LEN
 * of them can exist, so this is bounded by the queue it came from. */
/* Note that this does NOT wake the task, and enqueue() is not used: the whole
 * point of a later pass is to let the burst that won arbitration finish. */
static void requeueOthers(TxRequest *held, uint8_t n) {
  for (uint8_t i = 0; i < n; i++) {
    if (xQueueSend(s_queue, &held[i], 0) != pdTRUE) {
      (void)refuse(held[i].cmd, held[i].bus, held[i].value, TXS_QUEUE_FULL);
    }
  }
}

void txService(MCP2515 &can, uint8_t bus) {
  if (bus >= CAN_BUSES || !s_queue) return;

  TxRequest r;
  TxRequest held[TX_QUEUE_LEN];
  uint8_t   nHeld = 0;

  while (xQueueReceive(s_queue, &r, 0) == pdTRUE) {
    if (r.bus == bus) {
      /* Held, not requeued here: the queue is drained in this loop, so a
       * request put straight back would be picked up again in the same pass
       * and lose to the same burst. requeueOthers() runs after the loop. */
      if (perform(can, bus, r)) {
        if (nHeld < TX_QUEUE_LEN) {
          r.tries++;
          held[nHeld++] = r;
        } else {
          /* Nowhere to put it back. Reported rather than dropped: a Send that
           * simply disappears is worse than one that says it failed. */
          (void)refuse(r.cmd, r.bus, r.value, TXS_QUEUE_FULL);
        }
      }
    } else if (nHeld < TX_QUEUE_LEN) {
      held[nHeld++] = r;
    } else {
      (void)refuse(r.cmd, r.bus, r.value, TXS_QUEUE_FULL);
    }
  }
  requeueOthers(held, nHeld);
}

/* ==========================================================================
 *  Cyclic repeats and the arm gate - from loop(), for the same reason
 *
 *  A repeat is a setpoint, so servicing one means BUILDING a frame. Doing that
 *  in the CAN task is exactly what this refactor removed from the one-shot
 *  path, and a repeat running at 20 ms would have done it fifty times a second
 *  rather than once per press. So the schedule is kept here and the finished
 *  frame goes on the same queue every other send uses.
 *
 *  The period does not suffer: loop() runs hundreds of times a second, which
 *  is far finer than the milliseconds a cyclic period is measured in, and the
 *  schedule steps from the deadline rather than from now either way.
 * ======================================================================== */
void txCyclicService() {
  /* The gate expiring is not a quiet event: a cyclic setpoint stops when it
   * happens, and the operator needs to know why. */
  if (g_tx.armed && !txArmed()) {
    LOG_LIVE(LVL_INFO, "transmit disarmed itself after %lu s idle",
             (unsigned long)(TX_ARM_TIMEOUT_MS / 1000UL));
    g_tx.armed    = 0;
    g_tx.cyclicOn = 0;
    dropGroups();
  }

  if (!g_tx.cyclicOn) return;

  const uint32_t now = millis();
  for (uint8_t i = 0; i < TX_MAX_COMMANDS; i++) {
    if (!(g_tx.cyclicOn & (1UL << i))) continue;

    const TxCommand &c = g_dash.tx[i];
    if (!txCommandUsed(c) || !c.cyclicMs) { g_tx.cyclicOn &= ~(1UL << i); continue; }
    if ((int32_t)(now - g_tx.cyclicNextMs[i]) < 0) continue;

    /* Step the schedule from the deadline, not from now, so a period does not
     * drift outwards by however long this task took to get here. */
    g_tx.cyclicNextMs[i] += c.cyclicMs;
    if ((int32_t)(now - g_tx.cyclicNextMs[i]) > (int32_t)c.cyclicMs) {
      g_tx.cyclicNextMs[i] = now + c.cyclicMs;   /* we fell far behind; resync */
    }

    const uint8_t bus = (c.bus < CAN_BUSES) ? c.bus : 0;
    const float   value = g_tx.cyclicValue[i];

    CanFrame f;
    uint8_t  status  = TXS_OK;
    float    applied = value;
    bool     clamped = false;

    if (c.kind == TXK_RAW) {
      memset(&f, 0, sizeof(f));
      f.id  = c.id;
      f.ext = c.ext;
      f.len = c.len;
      f.tx  = 1;
      f.bus = bus;
      memcpy(f.data, c.data, 8);
    } else if (!buildSignalFrame(c, bus, value, f, status, applied, clamped)) {
      /* A repeat whose signal has gone - the frame map was replaced under it -
       * stops rather than reporting the same refusal every period. */
      g_tx.cyclicOn &= ~(1UL << i);
      (void)refuse(i, bus, value, status);
      continue;
    }
    /* A repeat is never part of a group: it arrives on its own schedule and
     * would otherwise be able to complete somebody else's half-built frame. */
    s_pending[bus].msg = -1;
    s_pending[bus].mux = -1;

    TxRequest r;
    memset(&r, 0, sizeof(r));
    r.ticket  = ++s_ticket;
    r.cmd     = i;
    r.bus     = bus;
    r.value   = value;
    r.applied = applied;
    r.clamped = clamped ? 1 : 0;
    r.frame   = f;
    /* A cyclic repeat is not retried across passes: the next period is along
     * in a few milliseconds and carries the same value. Its own flag, so that
     * `tries` keeps meaning what it says. */
    r.noRetry = 1;
    (void)enqueue(r);
  }
}
