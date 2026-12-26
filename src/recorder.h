/* ============================================================================
 *  recorder.h - SD card, file numbering, and the single task that owns them
 *
 *  Exactly one task ever touches the SD card. Producers (the CAN reader task,
 *  the web task, anything that logs) only ever push into lock-free FreeRTOS
 *  queues, so a slow card can never stall the receive path - it can only make
 *  the queues deeper, which is visible as `queuePeak` in the status line.
 * ==========================================================================*/
#pragma once

#include <Arduino.h>
#include "config.h"
#include "mcp2515.h"

/* ---------------------------------------------------------------------------
 *  Everything that is true of ONE bus.
 *
 *  Split out from RecStatus rather than suffixed onto it, because with two
 *  controllers the important distinction is which numbers are per bus and
 *  which are shared - and a reader should not have to know the field names to
 *  tell them apart. Frames, interrupts, overflows and load belong to a bus.
 *  The queue, the card and the writer are shared by both, and summing a
 *  per-bus figure into a global one would hide exactly the fault you are
 *  looking for: one bus healthy, the other deaf.
 * -------------------------------------------------------------------------*/
struct BusHealth {
  /* Interrupt timestamps thrown away because no frame was behind them (an
   * error-flag edge). See dropStampsBefore() in app.cpp. */
  uint32_t staleStamps = 0;
  /* Two different kinds of "not there", kept apart on purpose: `enabled` is a
   * build-time decision, `present` is what the hardware answered. Collapsing
   * them would make a missing module look like a config choice, which is the
   * one message that stops somebody checking their wiring. */
  bool     enabled     = false; /* compiled in at all (see CAN2_ENABLED)    */
  bool     present     = false; /* the controller answered at boot          */
  uint16_t bitrateKbps = 0;     /* what this bus was configured for         */
  uint8_t  crystalMHz  = 0;     /* and the crystal that rate was figured on */

  /* Where those two came from. Reported separately because "500 kbit/s" the
   * machine told us and "500 kbit/s" somebody typed into config.h are worth
   * different amounts of trust, and because a detection that FAILED and fell
   * back is the case where the number on screen may be wrong - which is
   * exactly when a reader needs to be told. */
  bool     autoDetect  = false; /* CANn_AUTODETECT asked for a search       */
  bool     autoFound   = false; /* and a pair decoded real frames           */
  bool     listenOnly  = false;

  /* ---- frame map: one per bus, because an identifier means different
   * things on different buses ---- */
  bool     dbcLoaded   = false;
  uint16_t dbcMessages = 0;
  uint16_t dbcSignals  = 0;

  /* ---- traffic ---- */
  uint32_t framesRx    = 0;     /* frames pulled out of this controller     */
  uint32_t frameRate   = 0;     /* frames/s over the last second            */
  uint32_t lastFrameMs = 0;
  bool     canOk       = false;

  /* Two different things, kept apart because conflating them made the loss
   * figure wrong by about forty percent in ten hours of field recordings.
   *
   * canOvfEvents counts SERVICE PASSES that found this controller's overflow
   * flags set. In the wedged state that is one per 20 ms poll, so it converges
   * on a flat ~51/s - a poll rate wearing a loss figure's clothes.
   *
   * canOvfFramesMin is a LOWER BOUND on frames actually lost. EFLG has one
   * sticky bit per receive buffer, so a pass that finds both set means at
   * least two frames went missing; how many more is not knowable from the
   * controller, which only remembers that it happened. Measured against the
   * rolling counters carried by the bus itself, the true figure was roughly
   * 1.7x this - so treat it as the floor it is, never as the total. */
  uint8_t  canOvfEflg   = 0;   /* EFLG bits of the last receive overflow    */
  uint8_t  canIntfLast  = 0;   /* last sticky CANINTF cleared off this bus   */
  uint32_t canRxErrs    = 0;   /* passes with ERRIF/MERRF only (not TXnIF)  */
  uint32_t canOvfEvents    = 0;
  uint32_t canOvfFramesMin = 0;

  /* ---- receive-path diagnostics ----
   * Without these, a wedged interrupt is invisible: the logger keeps writing
   * rows, just ninety percent fewer of them. Per bus because one INT line can
   * die while the other is fine, and a shared counter would hide it. */
  uint32_t irqCount      = 0;   /* times THIS INT line actually fired        */
  uint32_t irqRate       = 0;   /* per second                                */
  uint8_t  intLevel      = 1;   /* current level of this MCP2515's INT pin   */
  bool     intStuck      = false;/* frames arriving but the line never fires */
  uint32_t canIntfSticky = 0;   /* ERRIF/MERRF events cleared                */
  /* An error flag latched on one controller holds its INT line low, so the
   * edge-triggered interrupt cannot fire for the frames that follow; that bus
   * is deaf until something else wakes the task and clears the flag. Measured
   * on the bench: 6.2 ms of deafness and three frames overrun. The interrupt
   * now clears such a flag itself, and the task re-runs at once if a line is
   * still low after a pass. These say how often each of those had to step in. */
  volatile uint32_t isrFlagClears = 0;  /* error flags cleared in the interrupt */
  volatile uint8_t  isrFlagLast   = 0;  /* CANINTF bits of the last one         */
  volatile uint32_t lastIsrUs     = 0;  /* when this INT line last fired        */
  uint32_t intLowRescues = 0;   /* passes that found the line still low      */
  uint32_t flagSecCount  = 0;   /* error-flag clears this second (task+ISR)  */
  uint8_t  flagSecBits   = 0;   /* OR of the CANINTF bits this second        */

  /* ---- bus load ---- */
  uint64_t rxBits        = 0;   /* bits seen, incl. stuffing and IFS estimate */
  uint32_t busLoadPct    = 0;   /* percent of this bus's bit rate in use      */

  uint32_t lifeOverflow  = 0;   /* lifetime, survives across recordings       */
};

struct RecStatus {
  /* ---- storage ---- */
  bool     sdOk        = false;
  bool     sdError     = false;   /* a write failed after mounting          */
  /* Per recording. A failed write is now retried after remounting the card
   * and reopening the file for append, instead of being given up on for the
   * rest of the recording - which is how one bad write used to cost 23
   * minutes of data while rows kept counting and `lost` stayed 0. */
  uint32_t sdWriteFails  = 0;     /* writes that came back short            */
  uint32_t sdRecoveries  = 0;     /* of those, rescued by remount + reopen  */
  uint64_t sdLostBytes   = 0;     /* CSV bytes that never reached the card  */
  uint64_t sdSizeMB    = 0;
  const char *sdType   = "-";

  /* ---- per bus ----
   * Indexed 0 = CAN1, 1 = CAN2, matching CanFrame::bus. */
  BusHealth bus[CAN_BUSES];

  /* ---- current recording ---- */
  bool     recording   = false;
  uint16_t fileIndex   = 0;
  uint16_t rollovers   = 0;   /* CSV files continued in during this recording */
  uint32_t staleSkipped = 0;
  uint32_t heldBack     = 0;  /* frames before the bring-up finished, log only */  /* queued frames older than the start, not written */
  char     csvName[24] = "";
  char     logName[24] = "";
  char     metaName[24] = "";
  uint32_t startMs     = 0;
  uint64_t rows        = 0;
  uint64_t bytes       = 0;

  /* ---- health, shared by both buses ----
   * One queue, one card, one writer task, so these are global by construction.
   * Anything that belongs to a single controller lives in bus[] above. */
  uint32_t queueDropped  = 0;   /* frame queue was full - data WAS lost     */
  uint32_t queuePeak     = 0;   /* deepest the frame queue has ever been    */
  uint32_t idlePermille  = 1000; /* core 1 left over, last profile second    */
  /* v2.1.54: the REAL idle share - core 1's tick interrupt (1000/s) counts
   * the ticks that land in the idle task. The old figure, 1000 minus the three
   * task spans, double-counted preemption (recording 5: 14+53+60 = 127 %) and
   * read 0 % for the whole run, which is what put System health on AT RISK. */
  volatile uint32_t ticks1     = 0;
  volatile uint32_t idleTicks1 = 0;
  volatile uint32_t ticks0     = 0;  /* same for core 0 (Wi-Fi, web)        */
  volatile uint32_t idleTicks0 = 0;
  uint32_t cpu0Permille = 0, cpu1Permille = 0;  /* busy share, last second */
  uint32_t idleSpanPermille    = 0;  /* the old estimate, kept for comparison */
  /* The last SD write that failed, so the fault names itself on the page:
   * how much was asked for and written, how long the write took (the card
   * driver waits 100 ms per CRC or no-answer retry, so a long one says the
   * card or its wiring did not answer), and when. */
  uint32_t sdFailAtS     = 0;   /* recording seconds at the last failure     */
  uint32_t sdFailWant    = 0;
  uint32_t sdFailGot     = 0;
  uint32_t sdFailUs      = 0;
  uint32_t writeCount    = 0;
  uint32_t writeMaxUs    = 0;

  uint32_t wakeCount     = 0;   /* reader wake-ups, interrupt or timeout      */
  uint32_t wakeRate      = 0;

  /* HOW OFTEN appLoop() ACTUALLY RUNS, per second.
   *
   * This is not a curiosity, it is the one number that says whether the web
   * server is being scheduled at all. The Arduino loop task runs at priority 1
   * on core 1 (CONFIG_ARDUINO_RUNNING_CORE is 1), and this firmware pins the
   * CAN reader at 20 and the writer at 10 to that same core. FreeRTOS is
   * strictly preemptive, so the loop - and with it handleClient(), which IS
   * the whole web server - only runs when both of those are blocked.
   *
   * appLoop() ends in delay(2), so a healthy board sits somewhere around
   * 300-500 passes a second. The writer's duty cycle rises with the number of
   * signals the frame map decodes, because every decoded signal is another CSV
   * row: a bigger map does not merely cost heap, it costs the web server its
   * share of core 1. If this figure collapses while the map grows, that is the
   * mechanism - and no amount of heap will fix it. */
  uint32_t loopCount     = 0;
  uint32_t loopRate      = 0;

  /* ---- WHERE CORE 1 ACTUALLY GOES -------------------------------------
   *
   * Hand-instrumented, because CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS is not
   * set in the sdkconfig arduino-esp32 ships, so uxTaskGetSystemState()
   * reports no runtime counters. Each of the three tasks brackets its own work
   * with esp_timer_get_time() and adds the span here; statusTick() converts
   * the accumulators into per-second figures and zeroes them.
   *
   * PERMILLE, not percent: at 1000 Hz tick and microsecond spans, busyUs
   * divided by the interval in milliseconds IS permille, exactly, with no
   * rounding step. 1000 = one whole core.
   *
   * sdBusyUs is a SUBSET of writerBusyUs - it is the part of the writer's time
   * spent inside SD.write()/flush(). Subtracting it leaves the cost of
   * decoding and formatting, and that split is the whole point: it decides
   * whether a bigger frame map costs CPU or costs card. */
  uint32_t canBusyUs     = 0;
  uint32_t writerBusyUs  = 0;
  uint32_t loopBusyUs    = 0;
  uint32_t sdBusyUs      = 0;

  uint32_t canPermille   = 0;
  uint32_t writerPermille= 0;
  uint32_t loopPermille  = 0;
  uint32_t sdPermille    = 0;

  uint32_t rowRate       = 0;   /* CSV rows a second                        */
  uint32_t frameRateAll  = 0;   /* frames a second, both buses              */
  uint32_t rowsPerFrame10= 0;   /* tenths - the map's multiplier            */
  uint32_t usPerRow10    = 0;   /* tenths of a us to decode+format one row  */
  uint32_t usPerFlush    = 0;   /* mean us inside one SD block write        */
  uint32_t flushRate     = 0;   /* SD block writes a second                 */

  uint64_t rowsAtLastStatus  = 0;
  uint32_t flushAtLastStatus = 0;

  /* Worst time one service pass took to drain BOTH controllers, in
   * microseconds. This is the number the whole dual-bus design turns on.
   *
   * A controller holds two frames. At 500 kbit/s a third arrives roughly
   * 200 us after the first, so a pass that takes longer than that can lose a
   * frame the counters above would only report as a floor. Measuring it
   * directly turns "we believe it keeps up" into something a recording can
   * show. Expect ~115 us with both buses busy; anything approaching 200 means
   * the margin is gone. */
  uint32_t drainMaxUs    = 0;

  /* THE GAP BETWEEN DRAINS, which is the figure drainMaxUs cannot see.
   *
   * drainMaxUs times the drain itself. It says nothing about how long the CAN
   * task was away between drains - and that is where frames are actually lost.
   * A transmit that spins for 20 ms waiting on TXREQ, or a scheduling delay,
   * leaves drainMaxUs looking healthy at a few hundred microseconds while the
   * controller quietly overflows.
   *
   * Measured end-of-drain to start-of-next-drain, so a gap longer than two
   * frame times means a frame COULD have been lost and a gap longer than that
   * plus the queue means one WAS. txBusyUs is the part of that gap spent
   * inside sendFrame(), which separates "we were transmitting" from "we were
   * not scheduled" - two different faults with two different fixes. */
  uint32_t drainGapMaxUs = 0;
  /* The pass that FOUND a controller overflow, written by the CAN task and
   * logged by the status tick: how long nothing was draining before it (the
   * window the frame was lost in), whether the interrupt or the 20 ms poll
   * woke it, and the previous pass's transmit time. ovfSeen counts events;
   * the status tick logs each new one once. */
  volatile uint32_t ovfSeen   = 0;
  /* How long a frame sat in the controller before the CAN task read it:
   * read time minus the interrupt's timestamp. The controller holds two
   * frames, so at this bus's burst spacing (~450 us a frame) anything near a
   * millisecond is one frame from an overflow. latNear* is a snapshot of the
   * worst such wait, with what the rest of core 1 was doing at the time:
   * sdBusy 1 = writing the CSV, 2 = committing (sync); webUri = the web
   * handler running, if any. Logged by the status tick. */
  volatile uint8_t  sdBusy    = 0;
  const char *volatile webUri = nullptr;
  /* v2.1.55: millis() when a Share logs piece was last being served. That
   * handler holds the loop task on purpose (it paces itself to the heap), so
   * the web-starvation warning and verdict ignore seconds near it. */
  volatile uint32_t shareAtMs = 0;
  uint32_t latMaxUs     = 0;      /* worst since boot                      */
  uint32_t latSecMaxUs  = 0;      /* worst this status second              */
  volatile uint32_t latNear = 0;  /* waits over LAT_NEAR_US                */
  uint32_t latNearUs    = 0;
  uint32_t latNearAtMs  = 0;
  uint8_t  latNearSd    = 0;
  uint8_t  latNearInPass = 0;     /* frames that pass read                 */
  const char *latNearWeb = nullptr;
  /* Where the wait went. isrUs is stamped by the CAN interrupt; the task
   * stamps passWakeLatUs (interrupt -> task running) and passIdleUs (how long
   * it was blocked before this pass) before each drain. heapWalkMaxUs is the
   * longest heap_caps_get_largest_free_block() - it walks the heap with
   * interrupts off on the calling core. */
  volatile uint32_t isrUs  = 0;
  void *volatile isrTask   = nullptr;   /* task running when the IRQ hit    */
  void *latNearTask        = nullptr;
  /* Timestamps already in the ring when the CAN task went to sleep, and how
   * old the oldest was. After a full drain both should be 0: a stamp that
   * survives into the sleep has no frame behind it yet, or a frame was left
   * in the controller. Soak 173 (v2.1.25) showed a 941 us wait whose stamp
   * predated the sleep, which this pins down. */
  uint8_t  latNearRing      = 0;
  /* At the waking interrupt: was the scheduler on that core suspended (the
   * switch to the CAN task is then deferred until it resumes), and did the
   * notify ask for a switch at all. Soak 174 (v2.1.26): wake +731 us with the
   * interrupt landing in the writer, which at priority 10 should have been
   * preempted on the spot. */
  volatile uint8_t isrSchedSusp = 0, isrWoken = 0;
  /* Which step of its pass the CAN task was in when the interrupt hit
   * (canPhase, set by the task; isrPhase, copied by the ISR). Soak 175
   * (v2.1.27): the IRQ landed in loopTask while the CAN task was NOT waiting
   * for it - so it was stuck inside a step of its own pass. This names it. */
  volatile uint8_t canPhase = 0, isrPhase = 0;
  /* Core the ISR ran on, and the RTOS tick at the ISR and at the wake. Soak
   * 177 (v2.1.29): "yield asked" yet the task woke ~1 ms after going idle -
   * as if the switch waited for the next tick. Same tick = switched on the
   * yield; one tick later = it waited for the tick. */
  volatile uint8_t isrCore = 0;
  /* Longest time spent in each step of the CAN pass this second (index =
   * canPhase). Soak 180 (v2.1.32): a 753 us wait with the task running and
   * draining between every step, so one step itself took that long. */
  uint32_t stepMaxUs[9] = {0};
  /* SPI flash operations (NVS, partition reads/writes...). Both cores lose
   * their flash cache for the duration, so the CAN task - which runs from
   * flash - is frozen. Soak 181 (v2.1.33): a single drain took 952 us with
   * nothing slow inside it. Per second, reset by the status tick. */
  volatile uint32_t flashOps = 0, flashSecCount = 0, flashSecMaxUs = 0;
  /* Core-1 tick hook (1 kHz). tickGap: longest gap between ticks this second
   * - over 1000 us means interrupts were off on core 1 for the excess.
   * preempt: ticks that found ANOTHER task running while the CAN task was
   * mid-pass (phase 2..8) - only a higher-priority task can do that. Soak 182
   * (v2.1.34): 800 us drains with no flash op, Wi-Fi IRQ and system tasks
   * all on core 0. This says which of the two it is. */
  volatile uint32_t tickGapMaxUs = 0, preemptTicks = 0;
  void *volatile tickGapTask = nullptr;
  void *volatile preemptTask = nullptr;
  volatile uint8_t preemptPhase = 0;
  void *volatile flashSecTask = nullptr;
  volatile uint32_t isrTick = 0;
  uint8_t  latNearCore = 0;
  uint32_t latNearTicks = 0;
  uint8_t  latNearPhase = 0;
  uint8_t  latNearSchedSusp = 0, latNearWoken = 0;
  uint32_t latNearRingAgeUs = 0;
  uint32_t passWakeLatUs   = 0;
  uint32_t passIdleUs      = 0;
  uint32_t latNearWakeUs   = 0;
  uint32_t latNearIdleUs   = 0;
  volatile uint32_t heapWalkMaxUs = 0;
  /* low-memory guard (webui.cpp): times the server stepped aside, failed
   * `new`s that waited it out, and the ones that had to be dropped */
  volatile uint32_t webPauses   = 0;
  volatile uint32_t newWaited   = 0;
  volatile uint32_t newDropped  = 0;
  volatile uint8_t  webPaused   = 0;
  volatile uint32_t webRstCloses = 0;   /* stranded web connections aborted to free memory */
  uint32_t ovfAtMs    = 0;
  uint32_t ovfGapUs   = 0;
  uint32_t ovfPrevTxUs = 0;
  uint32_t ovfDrainUs = 0;
  uint8_t  ovfBus     = 0;
  uint8_t  ovfFlags   = 0;
  bool     ovfByIrq   = false;
  uint8_t  ovfWakeMask = 0;     /* which INT line(s) woke that pass (bit/bus) */
  uint8_t  ovfIntLowAtWake = 0; /* INT lines already low at wake (bit/bus)   */
  uint8_t  ovfIntLowAfter  = 0; /* INT lines still low after the drain       */
  uint32_t ovfIsrAgeUs = 0;     /* last interrupt on the overflowing bus     */
  uint8_t  ovfIntf    = 0;      /* its CANINTF after the drain               */
  uint8_t  ovfEflgNow = 0;      /* its EFLG (after the overflow bits)        */
  uint8_t  ovfRec     = 0;      /* its receive error counter                 */
  uint8_t  ovfSticky  = 0;      /* sticky flags this pass cleared            */
  volatile uint8_t wakeMask = 0;/* set by the ISR, taken by the task          */
  uint32_t txBusyUs      = 0;
  uint32_t txMaxUs       = 0;
  uint32_t rxDeadlineUs  = 0;   /* two frame times at this bus's bit rate    */
  uint32_t gapOverruns   = 0;   /* gaps that exceeded it                     */

  /* What the first REC_SETTLE_MS cost, kept separately so it is reported
   * rather than discarded. See REC_SETTLE_MS in config.h. */
  uint8_t  settled       = 0;
  uint32_t settleDropped = 0;
  uint32_t settleOvf     = 0;
  uint32_t settleDrainUs = 0;

  /* Lifetime totals. The counters above are zeroed when a recording starts so
   * that "lost" describes THAT recording and not something that happened at
   * boot - otherwise one frame lost before any file existed marks every later
   * recording as lossy forever. */
  uint32_t lifeDropped   = 0;
  bool     powerFail     = false; /* a recording was closed by a supply loss */
  uint32_t syncCount     = 0;
  uint32_t syncMaxUs     = 0;     /* worst metadata sync - the exposure window*/
};

extern RecStatus g_rec;

/* Queue of raw frames, filled by the CAN reader task. */
extern QueueHandle_t g_frameQueue;

/* Mounts the card and reports what it found. Safe to call again to retry. */
bool recorderBeginSD();

/* Reads DBC_PATH and DBC2_PATH off the card into the two frame maps. Call
 * after the card is mounted and before the first recording starts. Absence of
 * either file is not an error: that bus then records raw payload bytes. */
void recorderLoadDbc();

/* Reconciles the dashboard layout on the card with the one in flash. Call
 * after dashStoreBegin() and after recorderLoadDbc(); see dashstore.h for the
 * rule that decides which copy wins. Absence of the file is not an error. */
void recorderLoadDash();

/* Asks the writer task to mirror the current layout back to DASH_PATH, so the
 * card keeps agreeing with flash after an edit in the browser. Asynchronous,
 * like the start/stop requests, because the web handler must never wait on the
 * SD card - a slow card would stall the HTTP loop, not just this write. */
void recorderRequestSaveDash();

/* Asynchronous requests - honoured by the writer task on its next pass, so
 * they are safe to call from the web handler or from setup(). */
void recorderRequestStart();
void recorderRequestStop();
/* v2.1.54: the folder holding the current recording, or the most recent one
 * on the card ("/rec0029"), for the dashboard's Share logs. False if none. */
bool recorderLogFolder(char *out, size_t cap);
/* Writes "uptime U = real time T" to the log, if the clock has been set (see
 * /api/time). With the "CSV time base" line it turns t_us into real time. */
void recorderLogClock(const char *why);
bool recorderStartPending();

/* The writer task body: decode -> CSV buffer -> SD, plus log servicing and the
 * once-per-second status lines. */
void recorderTask(void *arg);

/* Called from the power-fail interrupt. Only sets a flag - the actual flush and
 * close happen in the writer task, because closing a file is not something that
 * can be done from an ISR. Safe to call at any time. */
void recorderSignalPowerFail();

/* Blocking stop, for use before an over-the-air update. An OTA rewrites the
 * flash, and neither a half-written file on the SD card nor a CAN interrupt
 * firing mid-erase may survive into that. Returns true if the recording was
 * closed within the timeout. */
bool recorderStopAndWait(uint32_t timeoutMs);

/* Elapsed recording time, milliseconds. */
uint32_t recorderElapsedMs();
