/* ============================================================================
 *  sdo_job.h - read and write a CANopen node's object dictionary, on request
 *
 *  canopen_boot.cpp talks to a node once, at boot, from the script on the
 *  card. This talks to any node on request: read an object, write an object,
 *  or read back what a node has mapped into its TPDOs. It turns a laptop, a
 *  serial cable and a vendor tool into a page on the phone already in your
 *  hand next to the machine.
 *
 *  A JOB IS A LIST OF STEPS
 *  ------------------------
 *  Each step is one SDO read, one SDO write, one NMT command, a pause, or
 *  "wait for the node to announce its boot-up". The list is built in full
 *  before the first frame goes out, then executed one step at a time by the
 *  CAN task - the only task that touches a controller - exactly like the boot
 *  sequence. A step never blocks; the receive path keeps draining between
 *  every frame this puts on the wire.
 *
 *  WHY A FAILURE JUMPS TO THE END, NOT OUT
 *  ---------------------------------------
 *  A configuration that half-applied is worse than one that failed: a TPDO
 *  disabled for re-mapping and never re-enabled is a node that has gone
 *  silent. So steps that matter are marked critical, and when one fails the
 *  job skips to its cleanup steps rather than stopping. For a configuration
 *  job the cleanup is an NMT Reset Node - and since the EEPROM "save" is the
 *  last critical step, a reset before it throws away every unsaved change and
 *  the node comes back exactly as it was.
 *
 *  THE SPLIT IN THIS FILE
 *  ----------------------
 *  As in canopen_boot.h: everything above the line is pure (sjFrameIn and
 *  sjStep take a clock and a frame and return "send this" or "wait"), and is
 *  what test/test_sdo_job.cpp drives on the host. Below the line is the glue.
 * ==========================================================================*/
#pragma once

#include <Arduino.h>
#include "config.h"
#include "mcp2515.h"   /* CanFrame, and the controller the glue talks to */

/* Retries per SDO step before it counts as failed. More than the boot
 * sequence uses: on the bench about 1 read in 200 went unanswered twice in a
 * row on a 360 frame/s bus, and a mapping entry that silently fails to read
 * is one the page would then leave out of the next write. */
#ifndef SJ_RETRIES
#define SJ_RETRIES 3
#endif

#ifndef SJ_MAX_STEPS
#define SJ_MAX_STEPS 112
#endif

enum SjKind : uint8_t {
  SJ_READ = 0,      /* expedited upload, index:sub                          */
  SJ_WRITE,         /* expedited download, len bytes of value               */
  SJ_NMT,           /* 0x000 [value node]; then waits timeoutMs             */
  SJ_DELAY,         /* waits timeoutMs                                      */
  SJ_WAIT_BOOT      /* waits for 0x700+node [00], up to timeoutMs           */
};

enum SjFlag : uint8_t {
  SJF_CRITICAL = 0x01,  /* failure skips to the cleanup steps               */
  SJF_ANYWIDTH = 0x02   /* a write the node refuses for its LENGTH (abort
                           0x0607001x) is sent again 4 -> 1 -> 2 bytes wide.
                           Devices do document an object as one width and then
                           refuse it as that width, and the manual is not the
                           thing on the bus.                                */
};

enum SjStatus : uint8_t {
  SJ_PENDING = 0,
  SJ_OK,
  SJ_ABORTED,       /* the node answered with an SDO abort                  */
  SJ_TIMEOUT,
  SJ_SKIPPED,       /* never run: an earlier critical step failed           */
  SJ_UNSUPPORTED    /* a segmented (more than 4 byte) reply                 */
};

enum SjState : uint8_t {
  SJS_IDLE = 0,     /* nothing loaded                                       */
  SJS_READY,        /* built, waiting for the CAN task to pick it up        */
  SJS_RUN,
  SJS_DONE
};

struct SjStep {
  uint16_t index;
  uint8_t  sub;
  uint8_t  kind;      /* SjKind                                             */
  uint8_t  len;       /* SJ_WRITE: 1..4                                     */
  uint8_t  flags;     /* SjFlag                                             */
  uint16_t timeoutMs;
  uint32_t value;     /* SJ_WRITE payload, SJ_NMT command                   */
};

struct SjResult {
  uint8_t  status;    /* SjStatus                                           */
  uint8_t  len;       /* bytes in value, for a read                         */
  uint32_t value;
  uint32_t abort;     /* CiA 301 abort code                                 */
};

struct SjFrame {
  uint32_t id;
  uint8_t  len;
  uint8_t  data[8];
};

struct SjOut {
  uint8_t send;
  SjFrame frame;
};

struct SdoJob {
  volatile uint8_t state;   /* SjState - the hand-over flag between tasks   */
  uint8_t  node;
  uint8_t  count;
  uint8_t  cleanupFrom;     /* first cleanup step; == count when none       */
  uint8_t  idx;             /* the step being run                           */
  uint8_t  sent;
  uint8_t  tries;
  uint8_t  widths;          /* SJF_ANYWIDTH: widths tried for this step     */
  uint8_t  failed;          /* a critical step failed                       */
  uint8_t  answer;          /* 0 none, 1 ok, 2 abort, 3 segmented           */
  uint8_t  ansLen;
  uint32_t ansValue;
  uint32_t ansAbort;
  uint32_t sinceMs;
  SjStep   step[SJ_MAX_STEPS];
  SjResult res[SJ_MAX_STEPS];
};

/* ---- the pure core ------------------------------------------------------ */

void sjClear(SdoJob &j, uint8_t node);
/* Each returns false when the job is full - the whole job is then refused. */
bool sjRead (SdoJob &j, uint16_t index, uint8_t sub);
bool sjWrite(SdoJob &j, uint16_t index, uint8_t sub, uint8_t len,
             uint32_t value, uint8_t flags = 0, uint16_t timeoutMs = 0);
bool sjNmt  (SdoJob &j, uint8_t command, uint16_t waitMs);
bool sjDelay(SdoJob &j, uint16_t ms);
bool sjWaitBoot(SdoJob &j, uint16_t ms);
/* Everything added after this runs even when a critical step has failed. */
void sjCleanupHere(SdoJob &j);

void  sjStart  (SdoJob &j, uint32_t nowMs);
void  sjFrameIn(SdoJob &j, uint32_t nowMs, uint32_t id, bool ext,
                const uint8_t *data, uint8_t len);
SjOut sjStep   (SdoJob &j, uint32_t nowMs);

/* How many steps have finished, and how many of those did not succeed. */
uint8_t sjDone (const SdoJob &j);
uint8_t sjFails(const SdoJob &j);

/* ---- the tool, on top of the engine -------------------------------------
 *
 * Deliberately thin. Anything a device-specific procedure needs - a sequence
 * of writes, a save-to-EEPROM, a reset afterwards - is a list of these built
 * by whoever knows the device, which on this logger is /canopen.txt. What the
 * page offers is the primitives, because those are the part that is the same
 * on every CANopen node. */

/* One object, read or written. `len` is 1..4 bytes. Returns a reason when the
 * job could not be started (busy, recording, no node), or nullptr on success. */
const char *sdoStartRead (uint8_t node, uint16_t index, uint8_t sub);
const char *sdoStartWrite(uint8_t node, uint16_t index, uint8_t sub,
                          uint8_t len, uint32_t value);

/* Everything 0x1800+n and 0x1A00+n say about TPDO n: how it is triggered and
 * which objects it carries, for as many TPDOs as CANopen defines. Enough to
 * write the frame-map lines for what this node actually sends. */
const char *sdoStartMapping(uint8_t node, uint8_t count);

/* The job's state and whatever it has read, for the page. */
void sdoJson(String &out);

/* ---- what the CAN task and the drain loop call ------------------------- */
#if CANOPEN_BOOT_ENABLE && SDO_TOOL_ENABLE && !defined(SJ_PURE_ONLY)
bool sdoBusy();
void sdoObserve(const CanFrame &f);
void sdoService(MCP2515 &can, uint8_t bus);
#else
/* No tool (or no bring-up to share the channel with): never busy, nothing to do. */
static inline bool sdoBusy() { return false; }
static inline void sdoObserve(const CanFrame &) {}
static inline void sdoService(MCP2515 &, uint8_t) {}
#endif
