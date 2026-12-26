/* ============================================================================
 *  canopen_boot.h - the one part of this firmware that talks first
 *
 *  canopen.cpp READS CANopen. This WRITES it, once, at boot, to a fixed set of
 *  nodes, because some devices produce nothing at all until they are told to.
 *
 *  Some devices boot into PRE-OPERATIONAL and stay there: no PDO is produced
 *  until an NMT Start arrives, and some will not honour the Start until a set
 *  of vendor objects has been written over SDO first. Point a logger at such a
 *  bus and you get a flawless recording of nothing but heartbeats - complete,
 *  provably lossless, and worthless.
 *
 *  WHY THIS IS NOT cantx.cpp
 *  -------------------------
 *  Two reasons, and they are not stylistic:
 *
 *   1. THE ARM GATE IS THE WRONG SHAPE FOR IT. That gate exists so a stray tap
 *      on a phone cannot move a hydraulic ram, and it expires by itself for the
 *      same reason. This sequence is configured on the card and has to run at
 *      boot - when there is no browser to arm anything and no
 *      operator to ask. Routing it through the gate would mean auto-arming the
 *      whole send path at every power-up, which would weaken the gate for the
 *      case it was actually built for.
 *
 *   2. AN SDO IS A CONVERSATION. cantx hands back a ticket and forgets; this has
 *      to match the reply at 0x580+node against the request it just put out at
 *      0x600+node, and decide - within a timeout - whether to retry, record an
 *      abort code, or move on. A fire-and-forget queue cannot express that.
 *
 *  WHY IT IS A STATE MACHINE AND NOT A FUNCTION
 *  --------------------------------------------
 *  An earlier firmware ran a sequence like this as straight-line code with
 *  delay() and a blocking read loop, called from loop() with the receive
 *  interrupt live. Two consequences, both real:
 *  its blocking reads raced the ISR on the same chip select, and it stopped the
 *  queue draining for 150 ms every time the watchdog re-ran it.
 *
 *  So the sequence is split into steps that each return immediately. The CAN
 *  task ticks it between drains, which is the same task that owns the
 *  controller, so no lock is needed and the receive path is never held up. The
 *  cost is that the code reads as a table of states rather than as a recipe;
 *  the benefit is that a logger cannot lose a frame because it was busy talking.
 *
 *  THE SPLIT IN THIS FILE
 *  ----------------------
 *  Everything above the line is pure: coBootFrameIn() and coBootStep() take a
 *  clock reading and a frame, and return "send this" or "wait". No SPI, no
 *  millis(), no logging. That is what test/test_canopen_boot.cpp drives, so the
 *  whole sequence - retries, aborts, the fallback, the watchdog - is verified on
 *  a host with no hardware. Below the line is the thin part that cannot be
 *  tested that way: it calls sendFrame() and pushes the result into the
 *  recording.
 * ==========================================================================*/
#pragma once

#include <Arduino.h>
#include "config.h"
#include "mcp2515.h"   /* CanFrame, and the controller the glue talks to */

/* ---- the object dictionary writes, in the order they go out -------------- *
 * Read from the card at boot; nothing is compiled in. The values are whatever
 * the device's own documentation says - often a signature it checks rather
 * than settings with meanings.
 *
 * `len` is the payload width in bytes, which is also what picks the expedited
 * SDO command specifier (1 -> 0x2F, 2 -> 0x2B, 3 -> 0x27, 4 -> 0x23). */
struct CoSdoObject {
  uint16_t index;
  uint8_t  sub;
  uint8_t  len;      /* 1..4 */
  uint32_t value;    /* little-endian on the wire */
};


/* ---- what to send, read from the card ------------------------------------
 *
 * Nothing is compiled in. /canopen.txt names the node, the objects to write
 * and, optionally, a second node that only needs an NMT Start:
 *
 *     # Everything a device needs before it will produce PDOs.
 *     node       = 1
 *     start_also = 2                 # optional; omit or 0 for none
 *     sdo        = 0x1017:00:2:1000  # index:sub:bytes:value, in order
 *     sdo        = 0x1400:02:1:255
 *
 * With no file the bring-up does not run and the logger transmits nothing -
 * which is the right default for the one part of this firmware that writes to
 * a bus without being armed. */
#define CO_SDO_MAX 16

struct CoBootCfg {
  uint8_t     node;        /* gets the objects and the Start                */
  uint8_t     startAlso;   /* only needs a Start; 0 = no such node          */
  uint8_t     sdoCount;
  uint8_t     loaded;      /* 1 = a file was read and understood            */
  CoSdoObject sdo[CO_SDO_MAX];
};

extern CoBootCfg g_coCfg;

/* Reads `path` into g_coCfg. Returns false - and leaves the bring-up
 * disarmed - when the file is absent, unreadable, or names no node. Errors in
 * individual lines are counted and logged rather than failing the file: a
 * typo in object nine should not silently cancel objects one to eight. */
bool coBootLoad(const char *path);

/* ---- states ------------------------------------------------------------- */
enum CoBootState : uint8_t {
  CO_IDLE = 0,      /* not started                                          */
  CO_WAIT,          /* holding off so the recording file opens first        */
  CO_LISTEN,        /* watching for heartbeats to settle the node id        */
  CO_NMT_PREP,      /* 0x000 [80 node] - configure in pre-operational        */
  CO_SDO_WRITE,     /* writing the configured objects, one at a time       */
  CO_NMT_START,     /* 0x000 [01 node]                                      */
  CO_NMT_PREOP,     /* 0x000 [80 node]                                      */
  CO_NMT_START2,    /* 0x000 [01 node] again - the deliberate re-kick       */
  CO_NMT_PLAIN,     /* 0x000 [01 node] - a node that needs no configuring  */
  CO_NMT_ALL,       /* 0x000 [01 00]  - broadcast, the safety net           */
  CO_RUNNING        /* done; watching that the PDOs keep coming             */
};

/* Things worth saying out loud. The pure core cannot log - it has no business
 * knowing what a log is - so it names what happened and the caller writes it. */
enum CoBootNote : uint8_t {
  CO_NOTE_NONE = 0,
  CO_NOTE_NODE_PINNED,     /* arg = node. Heard the configured node.        */
  CO_NOTE_NODE_FALLBACK,   /* arg = node. Configured one silent, using this */
  CO_NOTE_NODE_SILENT,     /* arg = node. Nobody answered; going ahead.     */
  CO_NOTE_SDO_SENT,        /* arg = object index                            */
  CO_NOTE_SDO_OK,          /* arg = object index                            */
  CO_NOTE_SDO_ABORT,       /* arg = CiA 301 abort code                      */
  CO_NOTE_SDO_TIMEOUT,     /* arg = object index                            */
  CO_NOTE_NMT,             /* arg = (command << 8) | target                 */
  CO_NOTE_DONE,            /* arg = objects acknowledged out of the configured count */
  CO_NOTE_OPERATIONAL,     /* arg = node. First PDO since the last attempt.  */
  CO_NOTE_TPDO_LOST        /* arg = node. Watchdog fired; running it again.  */
};

struct CoBootFrame {
  uint32_t id;
  uint8_t  len;
  uint8_t  data[8];
};

/* What one step wants done. `send` and `note` are independent: a step can do
 * both, either, or neither. */
struct CoBootOut {
  uint8_t     send;      /* 1 = put `frame` on the wire                     */
  CoBootFrame frame;
  uint8_t     note;      /* CoBootNote                                      */
  uint32_t    arg;
};

struct CoBoot {
  uint8_t  state;
  uint8_t  node;         /* who is being addressed - see CANOPEN_NODE_FALLBACK */
  uint8_t  sent;         /* this state has already put its frame on the wire   */
  uint8_t  sdoIndex;
  uint8_t  sdoTries;
  uint8_t  sdoAnswer;    /* 0 none, 1 acknowledged, 2 aborted               */
  uint32_t sdoAbort;
  uint8_t  sdoOk;        /* acknowledged this pass                          */
  uint8_t  hbPinned;     /* the configured node has been heard              */
  uint8_t  hbOther;      /* first other node heard, 0 = none                */
  uint8_t  pdoNew;       /* a PDO arrived and has not been reported yet     */
  uint8_t  pdoEver;      /* a PDO has been seen at least once               */
  uint8_t  failing;      /* the watchdog has fired at least once            */
  uint8_t  runs;         /* how many times the sequence has been run        */
  uint32_t sinceMs;      /* when the current state was entered              */
  uint32_t lastPdoMs;
};

/* ---- the pure core ------------------------------------------------------ */

/* Arms the sequence. Nothing goes out until CANOPEN_BOOT_DELAY_MS has passed. */
void coBootReset(CoBoot &b, uint32_t nowMs);

/* Every frame received on the bring-up bus, in arrival order. Cheap: a couple
 * of shifts and a compare for the overwhelming majority that are neither a
 * heartbeat, an SDO reply, nor a PDO from the node being configured. */
void coBootFrameIn(CoBoot &b, uint32_t nowMs, uint32_t id, bool ext,
                   const uint8_t *data, uint8_t len);

/* One step. Call as often as convenient; it decides for itself when anything is
 * due. Returns what the caller should do about it. */
CoBootOut coBootStep(CoBoot &b, uint32_t nowMs);

const char *coBootStateText(uint8_t state);
const char *coBootNoteText(uint8_t note);

/* ---- the firmware half -------------------------------------------------- */
#if CANOPEN_BOOT_ENABLE

void    coBootBegin();                          /* from appSetup()          */
void    coBootObserve(const CanFrame &f);       /* from the CAN drain loop  */
void    coBootService(MCP2515 &can, uint8_t bus); /* from the CAN task      */

/* For the status page: which state, which node, how many objects took. */
uint8_t coBootStateNow();
uint8_t coBootNodeNow();
uint8_t coBootSdoOkNow();

/* Runs the whole sequence again from the top, as at power-on. Used after the
 * Sensor tab has reset the node: it comes back pre-operational and needs its
 * safety objects and its Start exactly like a sensor that was just powered. */
void    coBootRestart();
uint64_t coBootDoneUs();    /* when the first bring-up finished, 0 = not yet  */
bool     coBootPending();   /* a first bring-up is armed or running           */

#else

static inline void    coBootBegin() {}
static inline void    coBootObserve(const CanFrame &) {}
static inline void    coBootService(MCP2515 &, uint8_t) {}
static inline uint8_t coBootStateNow()  { return CO_IDLE; }
static inline uint8_t coBootNodeNow()   { return 0; }
static inline uint8_t coBootSdoOkNow()  { return 0; }
static inline void    coBootRestart()   {}
static inline uint64_t coBootDoneUs()   { return 0; }
static inline bool     coBootPending()  { return false; }

#endif
