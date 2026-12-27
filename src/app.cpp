/* ============================================================================
 *  Dual CAN Logger ESP32 - two MCP2515 bus recorders writing one decoded CSV
 *
 *  ---------------------------------------------------------------------------
 *  HOW THE RECEIVE PATH AVOIDS BOTH LOSS AND LATENCY, TWICE OVER
 *
 *  A busy 500 kbit/s bus delivers thousands of frames a second and an MCP2515
 *  has room for exactly two. At 500 kbit/s a third frame arrives about 200 us
 *  after the first, against SD block writes that can stall for 320 ms on a bad
 *  card. Polling cannot bridge that, so the path is staged, and the first stage
 *  is deliberately tiny:
 *
 *   1. INT falls  ->  ISR (a few microseconds, IRAM-resident), one per bus
 *        Takes the arrival timestamp with esp_timer_get_time() - this is the
 *        number that ends up in the CSV, so it is captured before any queuing
 *        or scheduling delay can smear it - pushes it into that bus's ring and
 *        unblocks the reader task. NO SPI IN THE ISR: an SPI transaction can
 *        block, and blocking in an interrupt handler is how frames are lost.
 *        The work done here is bounded and constant, whatever the bus is doing.
 *
 *        Both buses share one esp_timer, so a frame on CAN1 and a frame on CAN2
 *        are directly comparable to the microsecond. That is the entire reason
 *        to log two buses on one device instead of two devices.
 *
 *   2. CAN reader task, priority 20, application core - ONE task, BOTH buses
 *        Drains every receive buffer on controller 1, then controller 2, and
 *        keeps draining each until it reports empty. This is what makes the
 *        edge-triggered interrupt safe: if a second frame arrives while INT is
 *        still low there is no new edge, but the drain loop picks it up anyway.
 *        A 20 ms timeout on the wait re-runs the drain unconditionally, so even
 *        a completely missed interrupt costs latency, never data.
 *
 *        ONE task rather than one per bus, and that is a deliberate choice.
 *        Two tasks would contend for the SPI bus mutex on the one path with a
 *        hard deadline, adding a priority-inversion surface for nothing: the
 *        work is identical either way, and serialising it here makes the worst
 *        case something you can compute. Drain time is measured directly into
 *        g_rec.drainMaxUs, and the design is only honest while that stays well
 *        under 200 us.
 *
 *   3. Writer task, priority 10, application core
 *        Decodes against that bus's frame map, formats CSV text, fills a 32 KB
 *        block, hands it to the SD card. While it is blocked in that write the
 *        reader task simply preempts it.
 *
 *   4. Wi-Fi and HTTP live on core 0 and in loop() at the lowest priority,
 *        where they cannot interfere with any of the above.
 *
 *  Every place a frame could still be lost is counted and reported, per bus for
 *  the controller's own overflow flags (stage 1->2) and once for the shared
 *  queue-full counter (stage 2->3). A recording that ends with `lost 0` is
 *  provably complete - on both buses.
 * ==========================================================================*/

#include "app.h"
#include <Arduino.h>
#include <SPI.h>

#include "config.h"
#include "mcp2515.h"
#include "dbc.h"
#include "decode.h"
#include "logger.h"
#include "recorder.h"
#if defined(ARDUINO_ARCH_ESP32)
#include "esp_freertos_hooks.h"
#endif
#include "netcfg.h"
#include "webui.h"
#include "dash.h"
#include "dashstore.h"
#include "cantx.h"
#include "canopen_boot.h"
#include "sdo_job.h"
#include "drvlog.h"
#include "psram.h"
#include "mem.h"
#include "memtrace.h"
#include "bundle.h"

#if ENABLE_OTA
#include <ArduinoOTA.h>
#endif

/* One SPI bus, two controllers. Only CS and INT are unique per controller -
 * MISO tri-states while CS is high - so the wiring cost of the second bus is
 * two pins. Both objects share s_canSpi, and because only the CAN task ever
 * touches either of them, the bus mutex inside SPIClass is never contended. */
static SPIClass s_canSpi(VSPI);
static MCP2515  s_can1(s_canSpi, PIN_CAN1_CS, CAN_SPI_HZ);
static MCP2515  s_can2(s_canSpi, PIN_CAN2_CS, CAN_SPI_HZ);

/* Indexed by bus, matching CanFrame::bus and g_rec.bus[]: 0 = CAN1, 1 = CAN2.
 * Pointers rather than an array of objects because MCP2515 holds a reference,
 * and this keeps the initialisation obvious on every C++ dialect the Arduino
 * cores have shipped. */
static DRAM_ATTR MCP2515 *const s_can[CAN_BUSES] = { &s_can1, &s_can2 };
static const uint8_t  s_intPin[CAN_BUSES]   = { PIN_CAN1_INT, PIN_CAN2_INT };
/* Not const: with CANn_AUTODETECT these hold what the search found, and every
 * later user of them - the log line, the health card, the "no traffic" hint -
 * has to see the rate the bus is actually running at rather than the guess it
 * started from. */
static uint16_t s_bitrate[CAN_BUSES]        = { CAN1_BITRATE_KBPS, CAN2_BITRATE_KBPS };
static uint8_t  s_crystal[CAN_BUSES]        = { CAN1_CRYSTAL_MHZ, CAN2_CRYSTAL_MHZ };
static const bool     s_listen[CAN_BUSES]   = { CAN1_LISTEN_ONLY, CAN2_LISTEN_ONLY };
static const bool     s_enabled[CAN_BUSES]  = { true, CAN2_ENABLED ? true : false };
static const bool     s_autoDet[CAN_BUSES]  = { CAN1_AUTODETECT ? true : false,
                                                CAN2_AUTODETECT ? true : false };

static TaskHandle_t s_canTask = nullptr;

/* ---- ISR -> task timestamp hand-off ------------------------------------ */
/* Power of two so the wrap is a mask. Sized well above the two frames a
 * controller can hold, to absorb a burst of interrupts during an SD stall.
 * One ring per bus: a timestamp that cannot be attributed to a controller is
 * worthless once there are two of them. */
#define TS_RING 32
static void *s_isrTaskAtWake = nullptr;   /* see latNearTask in recorder.h */
static uint8_t  s_ringAtBlock    = 0;     /* see latNearRing in recorder.h */
static uint8_t  s_suspAtWake = 0, s_wokenAtWake = 0, s_phaseAtWake = 0;
static uint8_t  s_coreAtWake = 0;
static uint32_t s_stepT0 = 0;
static inline void IRAM_ATTR canStep(uint8_t next) {
  const uint32_t now = micros();
  const uint8_t  cur = g_rec.canPhase;
  if (cur && cur < 9 && cur != 1) {
    const uint32_t d = now - s_stepT0;
    if (d > g_rec.stepMaxUs[cur]) g_rec.stepMaxUs[cur] = d;
  }
  s_stepT0 = now;
  g_rec.canPhase = next;
}
static uint32_t s_ticksAtWake = 0;
static uint32_t s_ringAgeAtBlock = 0;
static volatile uint64_t s_ts[CAN_BUSES][TS_RING];
static volatile uint8_t  s_tsHead[CAN_BUSES] = { 0, 0 };
static volatile uint8_t  s_tsTail[CAN_BUSES] = { 0, 0 };

/* Kept in IRAM: the flash cache can be disabled during an SPI flash write, and
 * an ISR that lives in flash would fault if it ran at that moment. Both
 * handlers share this body, and it is IRAM-resident for the same reason they
 * are - a call out to flash would defeat the point of putting them there. */
/* Frames read by the interrupt itself (v2.1.38), waiting for the CAN task.
 *
 * The MCP2515 holds two frames - about 1 ms of traffic here. Until v2.1.37
 * the frames stayed in the chip until the CAN task got round to them, so the
 * deadline was the task's wake-up latency. Soak 185 showed that latency can
 * be a whole scheduler tick: the interrupt asks for an immediate switch from
 * the SD writer, and the switch happens at the next tick, 600+ us later. With
 * the SPI path in IRAM a frame is read in ~20 us, so the interrupt now empties
 * the chip on the spot and the task only moves frames from this ring to the
 * queue. The deadline becomes interrupt latency, microseconds.
 * Single producer side at a time: the ISR, or the task with interrupts off
 * (pullFrames under g_mcpMux) - both on core 1. */
#define RX_RING 32
static CanFrame s_rx[CAN_BUSES][RX_RING];
static volatile uint8_t  s_rxHead[CAN_BUSES] = { 0, 0 };
static volatile uint8_t  s_rxTail[CAN_BUSES] = { 0, 0 };
static volatile uint32_t s_rxRingDropped = 0;
static volatile uint8_t  s_rxRingPeak = 0;
static bool s_isrRead[CAN_BUSES] = { false, false };

/* Empty controller b into the ring. Called from the ISR, or from the task
 * inside g_mcpMux. Bounded: an INT line held low by an error flag must not
 * keep the interrupt spinning - the task deals with flags. */
static void IRAM_ATTR pullFrames(uint8_t b, uint64_t stamp) {
  CanFrame f;
  for (uint8_t i = 0; i < 4; i++) {
    if (!s_can[b]->readFrame(f)) break;
    f.esp_us = stamp;
    f.bus    = b;
    const uint8_t head = s_rxHead[b];
    const uint8_t next = (uint8_t)((head + 1) & (RX_RING - 1));
    if (next == s_rxTail[b]) { s_rxRingDropped++; }
    else {
      s_rx[b][head] = f;
      s_rxHead[b]   = next;
      const uint8_t occ = (uint8_t)((next - s_rxTail[b]) & (RX_RING - 1));
      if (occ > s_rxRingPeak) s_rxRingPeak = occ;
    }
    stamp = (uint64_t)esp_timer_get_time();   /* a later frame is no older */
  }
}

/* Level of a CAN INT line straight from the GPIO input register: IRAM-safe
 * (digitalRead is in flash) and a single load. Active low. */
#if defined(ARDUINO_ARCH_ESP32)
#include "soc/gpio_struct.h"
/* DRAM copy: s_intPin is const and may be placed in flash, which an
 * interrupt must not touch while a flash write has the cache off. */
static DRAM_ATTR uint8_t s_intPinIsr[CAN_BUSES] = { PIN_CAN1_INT, PIN_CAN2_INT };
static inline bool IRAM_ATTR intLow(uint8_t b) {
  const uint8_t p = s_intPinIsr[b];
  const uint32_t in = p < 32 ? GPIO.in : GPIO.in1.data;
  return ((in >> (p & 31)) & 1u) == 0;
}
#else
static inline bool intLow(uint8_t) { return false; }
#endif

static void IRAM_ATTR canIsrBody(uint8_t b) {
  const uint64_t now = (uint64_t)esp_timer_get_time();
  g_rec.bus[b].lastIsrUs = (uint32_t)now;
  g_rec.wakeMask = (uint8_t)(g_rec.wakeMask | (1u << b));
  g_rec.isrUs = (uint32_t)now;
  g_rec.isrTask = (void *)xTaskGetCurrentTaskHandle();
  g_rec.isrSchedSusp = (uint8_t)(xTaskGetSchedulerState() == taskSCHEDULER_SUSPENDED);
  g_rec.isrPhase = g_rec.canPhase;
  g_rec.isrCore  = (uint8_t)xPortGetCoreID();
  g_rec.isrTick  = (uint32_t)xTaskGetTickCountFromISR();

  if (s_isrRead[b]) {
    pullFrames(b, now);
    /* The INT input is edge-triggered and the
     * MCP2515 holds INT low while ANY enabled flag is set, ERRIF and MERRF
     * included. If one of those is latched when we leave, no later frame can
     * make a new edge: this bus is deaf until something else wakes the task
     * and it clears the flag - 6.2 ms on the bench, three frames. So clear
     * error flags here, and read whatever arrived meanwhile. Bounded: two
     * rounds, a few microseconds each; the task still counts and reports. */
    for (uint8_t k = 0; k < 2 && intLow(b); k++) {
      const uint8_t fl = s_can[b]->clearErrorInterrupts();
      if (fl) {
        BusHealth &h = g_rec.bus[b];
        h.isrFlagClears = h.isrFlagClears + 1;
        h.isrFlagLast   = fl;
      }
      pullFrames(b, (uint64_t)esp_timer_get_time());
    }
  } else {
    const uint8_t head = s_tsHead[b];
    const uint8_t next = (uint8_t)((head + 1) & (TS_RING - 1));
    if (next != s_tsTail[b]) {     /* drop the timestamp, never the frame */
      s_ts[b][head] = now;
      s_tsHead[b]   = next;
    }
  }

  g_rec.bus[b].irqCount++;        /* proves THIS INT line is actually firing */

  /* Both buses wake the same task. It drains both controllers on every pass,
   * so a notification from either is enough - and the count of pending
   * notifications is irrelevant, which is why pdTRUE clears it below. */
  BaseType_t woken = pdFALSE;
  vTaskNotifyGiveFromISR(s_canTask, &woken);
  g_rec.isrWoken = (uint8_t)woken;
  if (woken) portYIELD_FROM_ISR();
}

static void IRAM_ATTR canIsr1() { canIsrBody(0); }
static void IRAM_ATTR canIsr2() { canIsrBody(1); }

static void (*const s_isr[CAN_BUSES])() = { canIsr1, canIsr2 };

/* The CAN interrupts are registered with the IDF GPIO service directly, with
 * ESP_INTR_FLAG_IRAM, instead of through attachInterrupt().
 *
 * Soak 186 (v2.1.38): one frame lost at 60.1 s - the moment the new image
 * confirmed itself, which writes the OTA data sector in flash. A flash erase
 * turns the cache off for ~40 ms, and every interrupt that is not
 * IRAM-registered waits it out. Arduino's attachInterrupt() goes through its
 * own dispatcher, which lives in flash, and installs the service without the
 * IRAM flag - so the CAN interrupt was blind for 43 ms and the two-frame chip
 * overflowed. Registered here, the handler (and everything it touches: the
 * SPI fast path, the frame ring, s_can) is IRAM/DRAM-resident and keeps
 * emptying the chip through any flash write - an NVS save, an OTA confirm. */
#if defined(ARDUINO_ARCH_ESP32)
#include "driver/gpio.h"
static bool s_gpioIram = false;
static void IRAM_ATTR canGpioIsr(void *arg) { canIsrBody((uint8_t)(uintptr_t)arg); }
static void canAttach(uint8_t b) {
  static bool svc = false;
  if (!svc) {
    const esp_err_t e = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    s_gpioIram = (e == ESP_OK);           /* INVALID_STATE: someone was first */
    svc = (e == ESP_OK || e == ESP_ERR_INVALID_STATE);
  }
  const gpio_num_t pin = (gpio_num_t)s_intPin[b];
  gpio_set_intr_type(pin, GPIO_INTR_NEGEDGE);
  gpio_isr_handler_add(pin, canGpioIsr, (void *)(uintptr_t)b);
  gpio_intr_enable(pin);
}
static void canDetach(uint8_t b) {
  const gpio_num_t pin = (gpio_num_t)s_intPin[b];
  gpio_intr_disable(pin);
  gpio_isr_handler_remove(pin);
}
#else
static bool s_gpioIram = false;
static void canAttach(uint8_t b) {
  attachInterrupt(digitalPinToInterrupt(s_intPin[b]), s_isr[b], FALLING);
}
static void canDetach(uint8_t b) { detachInterrupt(digitalPinToInterrupt(s_intPin[b])); }
#endif

/* See tickGapMaxUs / preemptTicks in recorder.h. Runs in the core-1 tick
 * interrupt: IRAM, DRAM data, no calls that can block. */
static volatile uint32_t s_lastTickUs = 0;
static void *volatile s_idle1 = nullptr;   /* core 1's idle task (DRAM) */
static void *volatile s_idle0 = nullptr;   /* core 0's idle task */
static void IRAM_ATTR core0TickHook() {
  g_rec.ticks0 = g_rec.ticks0 + 1;
  if ((void *)xTaskGetCurrentTaskHandle() == s_idle0) g_rec.idleTicks0 = g_rec.idleTicks0 + 1;
}
static void IRAM_ATTR core1TickHook() {
  const uint32_t now = (uint32_t)esp_timer_get_time();
  void *cur = (void *)xTaskGetCurrentTaskHandle();
  g_rec.ticks1 = g_rec.ticks1 + 1;
  if (cur == s_idle1) g_rec.idleTicks1 = g_rec.idleTicks1 + 1;
  if (s_lastTickUs) {
    const uint32_t gap = now - s_lastTickUs;
    if (gap > g_rec.tickGapMaxUs) { g_rec.tickGapMaxUs = gap; g_rec.tickGapTask = cur; }
  }
  s_lastTickUs = now;
  const uint8_t ph = g_rec.canPhase;
  if (ph >= 2 && cur != (void *)s_canTask) {
    g_rec.preemptTicks = g_rec.preemptTicks + 1;
    g_rec.preemptTask  = cur;
    g_rec.preemptPhase = ph;
  }
}

/* Arrival timestamp for the frame we are about to read off bus `b`. Falls back
 * to "now" if that ring ran dry, which can only happen after an interrupt
 * storm. */
static inline void IRAM_ATTR dropStampsBefore(uint8_t b, uint64_t t) {
  while (s_tsTail[b] != s_tsHead[b] && s_ts[b][s_tsTail[b]] < t) {
    s_tsTail[b] = (uint8_t)((s_tsTail[b] + 1) & (TS_RING - 1));
    g_rec.bus[b].staleStamps++;
  }
}

static inline uint64_t IRAM_ATTR popTimestamp(uint8_t b) {
  if (s_tsTail[b] != s_tsHead[b]) {
    const uint64_t t = s_ts[b][s_tsTail[b]];
    s_tsTail[b] = (uint8_t)((s_tsTail[b] + 1) & (TS_RING - 1));
    return t;
  }
  return (uint64_t)esp_timer_get_time();
}

/* ---- finding a bus's bit rate ------------------------------------------- */
/* Listen at one (bit rate, crystal) pair and report how many whole frames
 * decoded. A frame only reaches a receive buffer after its CRC has passed, so
 * this is not "did the line wiggle" - at the wrong bit rate the count stays at
 * zero however busy the bus is, which is what makes the search possible at
 * all.
 *
 * LISTEN-ONLY, always, whatever this bus is configured for: at the wrong bit
 * rate a normal-mode node reads valid traffic as malformed and answers with
 * error frames, and a diagnostic logger that corrupts the bus while it works
 * out how to read it would be worse than no logger. Listen-only never drives
 * the wire, so every wrong guess here is silent.
 *
 * Runs during setup, before the reader task and the interrupts exist, so
 * draining the controller by hand here cannot race anything - and the frames
 * it hears are discarded rather than recorded, which is honest: nobody asked
 * to log a bus at a bit rate that had not been established yet. */
static uint16_t autoListen(MCP2515 &can, uint16_t kbps, uint8_t crystalMHz) {
  /* begin() reprograms the timing and leaves the chip silent in configuration
   * mode; it fails only for a pair the driver has no timings for, which the
   * caller's tables already exclude. */
  if (!can.begin(kbps, crystalMHz))  return 0;
  if (!can.startReceiving(true))     return 0;

  uint16_t   frames = 0;
  CanFrame   f;
  const uint32_t deadline = millis() + CAN_AUTODETECT_MS;

  while ((int32_t)(millis() - deadline) < 0) {
    while (can.readFrame(f)) {
      if (++frames >= CAN_AUTODETECT_FRAMES) return frames;
    }
    /* At a wrong bit rate this is where the evidence piles up - overflow and
     * message-error flags, sticky and interrupt-latching. Cleared so the next
     * candidate starts from a clean chip rather than inheriting the last one's
     * complaints. */
    can.clearErrorInterrupts();
    can.takeRxOverflow();
    delay(1);
  }
  return frames;
}

/* Walk the pairs and keep the first that decodes. Returns true and writes back
 * through `kbps`/`crystalMHz`; leaves both alone when nothing decoded, so the
 * caller's config.h values survive a failed search untouched.
 *
 * Order matters and is not arbitrary. The configured pair goes first, so a
 * correct config.h is confirmed in one window instead of paying for the whole
 * sweep. Then the rest of the CONFIGURED crystal's rates, and only then the
 * other crystal - because a crystal and a bit rate multiply, and 250 kbit/s
 * timings on an 8 MHz part decode a 500 kbit/s bus on a 16 MHz one perfectly.
 * Nothing visible over SPI separates those two cases, so the search cannot
 * discover the crystal; what it can do is trust the one in config.h first, and
 * say so when it had to fall back to the other. */
static bool autoDetect(MCP2515 &can, uint8_t b,
                       uint16_t *kbps, uint8_t *crystalMHz) {
  const uint16_t wantKbps = *kbps;
  const uint8_t  wantXtal = *crystalMHz;

  /* Both loops run one extra step, with index 0 meaning "what config.h says"
   * and the rest walking the driver's tables while skipping that same value.
   * Written the same way twice so the two orderings read as one rule. */
  for (uint8_t ci = 0; ci <= MCP_CRYSTAL_COUNT; ci++) {
    const uint8_t x = (ci == 0) ? wantXtal : MCP_CRYSTALS[ci - 1];
    if (ci && x == wantXtal) continue;           /* already tried, first */

    for (uint8_t ri = 0; ri <= MCP_RATE_COUNT; ri++) {
      const uint16_t r = (ri == 0) ? wantKbps : MCP_RATES[ri - 1];
      if (ri && r == wantKbps) continue;         /* already tried, first */

      const uint16_t got = autoListen(can, r, x);
      LOG_FILE(LVL_DEBUG, "CAN%u autodetect: %u kbit/s @ %u MHz -> %u frame(s)",
               (unsigned)(b + 1), (unsigned)r, (unsigned)x, (unsigned)got);

      if (got >= CAN_AUTODETECT_FRAMES) {
        *kbps = r;
        *crystalMHz = x;
        return true;
      }
    }
  }
  return false;
}

/* ---- draining, which now happens from two places ------------------------
 *
 * Frames are pulled out of the controllers here and nowhere else, and this is
 * deliberately callable while a TRANSMIT is in flight: sendFrame() waits up to
 * 20 ms per attempt for the controller to finish, and without something
 * emptying the receive buffers during that wait the controller overflows and
 * frames are lost. See MCP2515::setBusyHook().
 *
 * Kept to the receive path only - no EFLG read, no CANINTF housekeeping, no
 * digitalRead - because it may run every 100 us during a transmit and those
 * are per-pass concerns, not per-frame ones. The task does them itself, once
 * a pass, below.
 * ---------------------------------------------------------------------- */
#define LAT_NEAR_US 600

/* Hands one ring frame on - the same per-frame work as the controller loop
 * in drainFrames below. */
static void IRAM_ATTR deliverFrame(uint8_t b, CanFrame &f) {
  BusHealth &h = g_rec.bus[b];
  f.bus = b;
  coBootObserve(f);
  if (sdoBusy()) sdoObserve(f);
  h.framesRx++;
  h.lastFrameMs = millis();
  h.rxBits += (f.ext ? 67u : 47u) + 8u * f.len
            + ((f.ext ? 54u : 34u) + 8u * f.len) / 5u;
  if (xQueueSend(g_frameQueue, &f, 0) != pdTRUE) g_rec.queueDropped++;
}

static void IRAM_ATTR drainFrames() {
  CanFrame f;

  for (uint8_t b = 0; b < CAN_BUSES; b++) {
    /* `present` and not just `enabled`: with no module fitted, that chip
     * select selects nothing and MISO is left floating. A float that happens
     * to read back as 0xFF looks like READ STATUS reporting a full receive
     * buffer, and readFrame() would then never return false - this loop would
     * spin until the watchdog fired. Skipping a controller that did not answer
     * at boot is what makes "fit one module, leave the other socket empty" a
     * supported configuration rather than a hang. */
    if (!s_enabled[b] || !g_rec.bus[b].present) continue;

    if (s_isrRead[b]) {
      /* Catch anything the interrupt has not (a missed edge), in order, via
       * the same ring - polling the chip directly here could put a frame
       * ahead of an older one already waiting in the ring. */
      portENTER_CRITICAL(&g_mcpMux);
      pullFrames(b, (uint64_t)esp_timer_get_time());
      const uint32_t dropped = s_rxRingDropped;
      s_rxRingDropped = 0;
      portEXIT_CRITICAL(&g_mcpMux);
      g_rec.queueDropped += dropped;
      while (s_rxTail[b] != s_rxHead[b]) {
        f = s_rx[b][s_rxTail[b]];
        s_rxTail[b] = (uint8_t)((s_rxTail[b] + 1) & (RX_RING - 1));
        deliverFrame(b, f);
      }
      continue;
    }

    BusHealth &h = g_rec.bus[b];
    MCP2515   &c = *s_can[b];

    /* Drain until this controller is empty. Both of its receive buffers are
     * checked on every pass, which is what covers the missed-edge case. */
    uint8_t inPass = 0;
    uint64_t tCheck;
    for (;;) {
      tCheck = (uint64_t)esp_timer_get_time();
      if (!c.readFrame(f)) break;
      f.esp_us = popTimestamp(b);
      inPass++;
      {
        const uint32_t lat = (uint32_t)((uint64_t)esp_timer_get_time() - f.esp_us);
        if (lat > g_rec.latSecMaxUs) g_rec.latSecMaxUs = lat;
        if (lat > g_rec.latMaxUs)    g_rec.latMaxUs = lat;
        if (lat > LAT_NEAR_US && lat > g_rec.latNearUs) {
          g_rec.latNearUs     = lat;
          g_rec.latNearAtMs   = millis();
          g_rec.latNearSd     = g_rec.sdBusy;
          g_rec.latNearWeb    = g_rec.webUri;
          g_rec.latNearInPass = inPass;
          g_rec.latNearWakeUs = g_rec.passWakeLatUs;
          g_rec.latNearIdleUs = g_rec.passIdleUs;
          g_rec.latNearTask   = s_isrTaskAtWake;
          g_rec.latNearRing      = s_ringAtBlock;
          g_rec.latNearSchedSusp = s_suspAtWake;
          g_rec.latNearWoken     = s_wokenAtWake;
          g_rec.latNearPhase     = s_phaseAtWake;
          g_rec.latNearCore      = s_coreAtWake;
          g_rec.latNearTicks     = s_ticksAtWake;
          g_rec.latNearRingAgeUs = s_ringAgeAtBlock;
          g_rec.latNear       = g_rec.latNear + 1;
        }
      }
      f.bus    = b;

      /* Before anything else does anything with it. The bring-up is waiting
       * on heartbeats and SDO replies that arrive here and nowhere else, and
       * it must see them whether or not the queue below has room. */
      coBootObserve(f);
  if (sdoBusy()) sdoObserve(f);
    
      h.framesRx++;
      h.lastFrameMs = millis();

      /* Bits this frame occupied on the wire, for the bus-load figure. A
       * standard data frame is 44 fixed bits + 8 per data byte, plus 3 bits
       * of inter-frame space, plus stuffing - which applies to the 34 + 8*len
       * bits from SOF to CRC and adds at most one bit per five. Extended
       * frames carry 20 more bits of identifier. */
      h.rxBits += (f.ext ? 67u : 47u) + 8u * f.len
                + ((f.ext ? 54u : 34u) + 8u * f.len) / 5u;

      if (xQueueSend(g_frameQueue, &f, 0) != pdTRUE) {
        /* The writer could not keep up. Counted once, not per bus: there is
         * one queue, and a frame that did not fit is lost whichever
         * controller it came from. A recording is only trustworthy if this
         * stays at zero. */
        g_rec.queueDropped++;
      }
    }

    /* The controller is empty now, so any timestamp taken BEFORE that last
     * check belongs to no frame: the INT line also falls for error flags
     * (ERRIF, MERRF), and each such edge queued a stamp with no frame behind
     * it. Left in the ring, every later frame popped a stamp several frames
     * old - soak 170 (v2.1.22): five error events at 07:32:38 and every CAN1
     * frame stamped ~20 ms early for the next 18 s, until missed edges
     * happened to bring the ring back in step. Stamps taken after the check
     * are kept; they are frames arriving now. */
    dropStampsBefore(b, tCheck);
  }
}

/* What the driver calls while it is waiting for a transmit to complete. */
static void canBusyHook(void *ctx) {
  (void)ctx;
  drainFrames();
}

/* ---- listen-only bit-rate fallback, at run time --------------------------
 *
 * The boot search above (CANn_AUTODETECT) needs traffic at boot. A machine
 * started after the logger has none, and the bus is then opened at the
 * config.h rate whatever it really is. At the wrong bit rate a listen-only
 * MCP2515 with its filters open does NOT go quiet: it hands over garbage -
 * measured on the bench, a 250 kbit/s bus read at 500: ~720 "frames"/s with
 * random identifiers, the receive buffers overflowing, and the error flags
 * (MERRF/ERRIF, counted in canRxErrs) set on ~72 passes a second. At the
 * right rate that counter is ~0. So the error rate decides, not the frame
 * count: AUTOBR_ERR_SECS seconds in a row with >= AUTOBR_ERR_PER_S -> try the
 * other common rate (500 <-> 250). Five clean seconds with frames lock the
 * rate for good, so a bus that later goes quiet (ignition off) or has the odd
 * real error is never touched. Listen-only buses only: the controller
 * transmits nothing, not even an ACK or an error flag, so trying a rate is
 * invisible to the machine. Every switch is logged. */
#ifndef AUTOBR_ERR_SECS
#define AUTOBR_ERR_SECS  3
#endif
#ifndef AUTOBR_MAX_TRIES
#define AUTOBR_MAX_TRIES 8
#endif
#ifndef AUTOBR_ERR_PER_S
#define AUTOBR_ERR_PER_S 20
#endif
static void autoBitrateService() {
  static uint32_t last = 0;
  const uint32_t now = millis();
  if (now - last < 1000) return;
  last = now;
  static bool     locked[CAN_BUSES]   = { false, false };
  static uint32_t frames0[CAN_BUSES]  = { 0, 0 };
  static uint32_t errs0[CAN_BUSES]    = { 0, 0 };
  static uint8_t  errSecs[CAN_BUSES]  = { 0, 0 };
  static uint8_t  tries[CAN_BUSES]    = { 0, 0 };
  static uint8_t  goodSecs[CAN_BUSES] = { 0, 0 };
  for (uint8_t b = 0; b < CAN_BUSES; b++) {
    if (!s_listen[b] || !s_enabled[b] || !g_rec.bus[b].present || locked[b]) continue;
    BusHealth &h = g_rec.bus[b];
    const uint32_t fr = h.framesRx, er = h.canRxErrs;   /* not TXnIF: see canRxErrs */
    const uint32_t dErr = (er >= errs0[b]) ? er - errs0[b] : 0;
    const bool gotFrames = fr != frames0[b];
    frames0[b] = fr; errs0[b] = er;
    goodSecs[b] = (gotFrames && dErr <= 2) ? (uint8_t)(goodSecs[b] + 1) : 0;
    if (goodSecs[b] >= 5) {
      locked[b] = true;
      if (tries[b]) {
        /* What was counted at the wrong rate was never real traffic: garbage
         * identifiers in the Bus tab's table and "lost" frames that were
         * overflowing noise. Logged, then cleared, so the counters describe
         * the bus as it really is. The garbage rows stay in the CSV, before
         * this line's timestamp. */
        LOG_LIVE(LVL_WARN, "CAN%u: clearing what the wrong rate produced - %lu overflow "
                           "frame(s) of noise and the identifier table",
                 (unsigned)(b + 1), (unsigned long)h.canOvfFramesMin);
        h.canOvfFramesMin = 0;
        h.canOvfEvents    = 0;
        busReset(g_bus[b]);
        /* The rate is now a measurement, not an assumption - and the next
         * file's .meta says so. */
        h.autoDetect = true;
        h.autoFound  = true;
      }
      LOG_LIVE(tries[b] ? LVL_WARN : LVL_INFO,
               "CAN%u: clean frames at %u kbit/s - bit rate confirmed and kept%s",
               (unsigned)(b + 1), (unsigned)h.bitrateKbps,
               tries[b] ? " (NOT the configured rate - set it in config.h)" : "");
      continue;
    }
    errSecs[b] = (dErr >= AUTOBR_ERR_PER_S) ? (uint8_t)(errSecs[b] + 1) : 0;
    if (errSecs[b] < AUTOBR_ERR_SECS || tries[b] >= AUTOBR_MAX_TRIES) continue;
    errSecs[b] = 0;
    tries[b]++;
    const uint16_t from = (uint16_t)h.bitrateKbps;
    const uint16_t to   = (from == 500) ? 250 : 500;
    canDetach(b);
    const bool ok = s_can[b]->rebitrate(to, s_crystal[b], true);
    canAttach(b);
    if (ok) { h.bitrateKbps = to; s_bitrate[b] = to; }
    goodSecs[b] = 0;
    LOG_LIVE(LVL_ERROR, "CAN%u: receive errors every pass for %u s at %u kbit/s "
                        "- %s %u kbit/s (try %u of %u; listen-only, invisible to the bus) "
                        "[%lu err/s, flags 0x%02X, EFLG 0x%02X]",
             (unsigned)(b + 1), (unsigned)AUTOBR_ERR_SECS, (unsigned)from,
             ok ? "now trying" : "COULD NOT switch to", (unsigned)to,
             (unsigned)tries[b], (unsigned)AUTOBR_MAX_TRIES,
             (unsigned long)dErr, (unsigned)h.canIntfLast, (unsigned)h.canOvfEflg);
  }
}

/* ---- CAN reader task ---------------------------------------------------- */
static uint32_t s_prevTxUs = 0;   /* last pass's transmit time - see ovfPrevTxUs */

/* INT watchdog. Every 500 us, from the esp_timer task (core 0), look
 * at both INT lines - two register reads. A line that is low means a frame or
 * flag is waiting that no edge announced: wake the CAN
 * task now. Bench (hidden-edge injection) before this: worst 2.26 ms to
 * recover, bounded only by the task's 2 ms poll; at the engine-start burst a
 * 2-frame controller fills in ~0.6 ms. Cost: ~2,000 calls/s on core 0, which
 * the same bench measured at 0.4 % busy. */
#include "esp_timer.h"
static volatile uint32_t s_wdKicks = 0;
static void intWatchdogCb(void *) {
  if (!s_canTask) return;
  for (uint8_t b = 0; b < CAN_BUSES; b++) {
    if (s_enabled[b] && g_rec.bus[b].present && intLow(b)) {
      if (eTaskGetState(s_canTask) == eBlocked) {
        s_wdKicks = s_wdKicks + 1;
        xTaskNotifyGive(s_canTask);
      }
      return;
    }
  }
}
static void intWatchdogStart() {
  static esp_timer_handle_t t;
  const esp_timer_create_args_t a = { intWatchdogCb, nullptr, ESP_TIMER_TASK, "intwd" };
  if (esp_timer_create(&a, &t) == ESP_OK && esp_timer_start_periodic(t, 500) == ESP_OK)
    LOG_LIVE(LVL_INFO, "INT watchdog: both CAN INT lines checked every 500 us");
  else
    LOG_LIVE(LVL_ERROR, "INT watchdog could not start - stuck INT lines fall back to the 2 ms poll");
}
uint32_t intWatchdogKicks() { return s_wdKicks; }

/* v2.1.54 - see the wait at the top of canTaskFn. */
static uint8_t  s_intLowPasses = 0;   /* lines still low after the last pass */
static uint8_t  s_intLowRun    = 0;   /* consecutive such passes             */
static bool     s_ovfPending   = false;
static uint32_t s_isrFlagSeen[CAN_BUSES] = { 0, 0 };

static void IRAM_ATTR canTaskFn(void *arg) {
  (void)arg;

  /* End of the previous drain, so the GAP between drains can be measured -
   * see drainGapMaxUs in recorder.h for why the drain's own duration is not
   * the number that matters. */
  uint32_t lastDrainEnd = micros();

  for (;;) {
    /* Woken by either ISR, or every 20 ms as a safety net so a lost edge can
     * never wedge the receiver. */
    /* That safety net is a last resort, not a mode of operation: 50 wake-ups/s
     * x 2 receive buffers caps throughput at ~100 frames/s per bus. If the
     * status line ever shows a healthy rx with irq=0/s on a bus, that bus's
     * interrupt is dead and this poll is all that is left. */
    const uint32_t blockedAt = micros();
    {
      const uint8_t h = s_tsHead[0], t = s_tsTail[0];
      s_ringAtBlock    = (uint8_t)((h - t) & (TS_RING - 1));
      s_ringAgeAtBlock = s_ringAtBlock
          ? (uint32_t)((uint64_t)esp_timer_get_time() - s_ts[0][t]) : 0;
    }
    canStep(1);   /* waiting */
    /* v2.1.54: if the last pass ended with an INT line still low, no edge is
     * coming for that bus - go round again at once instead of sleeping (a
     * run of 8 such passes falls back to a 1-tick sleep so a line held low
     * by something this task cannot clear never starves core 1). The safety
     * poll is 2 ms, not 20: 2 ms is what a missed edge can cost at most. */
    const TickType_t waitTicks = s_intLowPasses ? 0
                               : (s_intLowRun >= 8 ? 1 : pdMS_TO_TICKS(2));
    const bool byIrq = ulTaskNotifyTake(pdTRUE, waitTicks) != 0;
    canStep(8);   /* woke */
    uint8_t wakeMask, intLowAtWake = 0;
    {
      portENTER_CRITICAL(&g_mcpMux);
      wakeMask = g_rec.wakeMask;
      g_rec.wakeMask = 0;
      portEXIT_CRITICAL(&g_mcpMux);
      for (uint8_t b = 0; b < CAN_BUSES; b++)
        if (s_enabled[b] && g_rec.bus[b].present && intLow(b)) intLowAtWake |= (uint8_t)(1u << b);
    }
    {
      const uint32_t woke = micros();
      g_rec.passWakeLatUs = byIrq ? (woke - g_rec.isrUs) : 0;
      s_isrTaskAtWake     = g_rec.isrTask;
      s_suspAtWake        = g_rec.isrSchedSusp;
      s_wokenAtWake       = g_rec.isrWoken;
      s_phaseAtWake       = g_rec.isrPhase;
      s_coreAtWake        = g_rec.isrCore;
      s_ticksAtWake       = (uint32_t)xTaskGetTickCount() - g_rec.isrTick;
      g_rec.passIdleUs    = woke - blockedAt;
    }
    g_rec.wakeCount++;

    /* Measured across BOTH controllers, because that is what the deadline is
     * about: a frame arriving on CAN2 does not care that the task was busy
     * with CAN1. Started here and stopped before txService below - a transmit
     * blocks for milliseconds by design and would swamp a figure that is only
     * meaningful in microseconds. */
    const uint32_t drainStart = micros();

    /* How long nothing was being drained. This is the window a frame is lost
     * in.
     *
     * COUNTED, NEVER LOGGED. This block used to call LOG_FILE on every
     * overrun, from inside the one task in the firmware with a hard
     * microsecond deadline, and it was the largest single cause of the frame
     * loss it was put here to measure.
     *
     * The deadline is 376 us - two minimum-length frames back to back at
     * 250 kbit/s - while this bus actually delivers a frame every 2857 us. So
     * the "overrun" fired on essentially every normal wake: 15832 times in a
     * 120-second run, 132 a second. Each one formatted a string and queued it
     * for the SD writer, and the writer put it on the same card as the CSV:
     *
     *     exp_1.log   1.7 MB    15832 warnings
     *     exp_5.log   152 MB  1378618 warnings   <- during a 120-second run
     *
     * That is a feedback loop, not a measurement. The log write lengthens the
     * next gap, the longer gap logs another warning, and the card spends its
     * bandwidth on complaints about being busy instead of on the recording.
     *
     * The counter and the high-water mark cost two comparisons and are
     * reported once, in the status line and the closing verdict, where they
     * belong. Nothing in this task writes to the card any more. */
    const uint32_t gapThisPass = drainStart - lastDrainEnd;
    {
      const uint32_t gap = gapThisPass;
      if (gap > g_rec.drainGapMaxUs) g_rec.drainGapMaxUs = gap;
      if (g_rec.rxDeadlineUs && gap > g_rec.rxDeadlineUs) g_rec.gapOverruns++;
    }

    canStep(2);   /* draining */
    drainFrames();
    canStep(3);   /* overflow / error flags */

    for (uint8_t b = 0; b < CAN_BUSES; b++) {
      if (!s_enabled[b] || !g_rec.bus[b].present) continue;

      BusHealth &h = g_rec.bus[b];
      MCP2515   &c = *s_can[b];

      /* This controller itself overflowed: a frame was lost before we saw it. */
      const uint8_t ovf = c.takeRxOverflow();
      if (ovf) {
        h.canOvfEvents++;
        /* Snapshot for the status tick to log - see ovfSeen in recorder.h.
         * Plain stores; the reader only acts on a changed ovfSeen. */
        g_rec.ovfAtMs     = millis();
        g_rec.ovfGapUs    = gapThisPass;
        g_rec.ovfPrevTxUs = s_prevTxUs;
        g_rec.ovfDrainUs  = micros() - drainStart;
        g_rec.ovfBus      = b;
        g_rec.ovfFlags    = ovf;
        g_rec.ovfByIrq    = byIrq;
        g_rec.ovfWakeMask = wakeMask;
        g_rec.ovfIntLowAtWake = intLowAtWake;
        g_rec.ovfIsrAgeUs = (uint32_t)drainStart - h.lastIsrUs;
        g_rec.ovfIntf     = c.interruptFlags();
        g_rec.ovfEflgNow  = c.errorFlags();
        g_rec.ovfRec      = c.rxErrorCount();
        g_rec.ovfIntLowAfter = 0;
        for (uint8_t k = 0; k < CAN_BUSES; k++)
          if (s_enabled[k] && g_rec.bus[k].present && intLow(k)) g_rec.ovfIntLowAfter |= (uint8_t)(1u << k);
        s_ovfPending = true;   /* sticky flags of this pass go in too, below */
        g_rec.ovfSeen     = g_rec.ovfSeen + 1;

        /* One sticky bit per receive buffer, so both set means at least two
         * frames went missing. How many MORE is not knowable here - the
         * controller only remembers THAT it happened, not how often - so this
         * is a floor and is named like one. Against the rolling counters this
         * bus carries, the true figure was about 1.7x it.
         *
         * Counted by set bits rather than by naming the two constants, because
         * takeRxOverflow() is documented to return those bits and nothing else,
         * and a popcount stays right if that ever widens. */
        uint8_t buffers = 0;
        for (uint8_t bit = ovf; bit; bit &= (uint8_t)(bit - 1)) buffers++;
        h.canOvfFramesMin += buffers ? buffers : 1;

        /* Not logged from here either, for the same reason as the gap above:
         * an overflow means the card is already struggling, and answering it
         * with another card write is the worst possible response. The count
         * and the EFLG bits are on the status line and in the verdict. */
        h.canOvfEflg = ovf;
      }

      /* MUST happen every pass, for every controller. ERRIF and MERRF are
       * sticky and the INT pin is level active-low, so one latched flag kills
       * every future edge and drops that bus into the 20 ms poll above -
       * permanently, and only for that bus, which is exactly the kind of
       * half-failure the per-bus counters exist to make visible. */
      const uint8_t sticky = c.clearErrorInterrupts();
      if (s_ovfPending && b == g_rec.ovfBus) { g_rec.ovfSticky = sticky; s_ovfPending = false; }
      /* Flags the interrupt cleared since the last pass (v2.1.54) count the
       * same as the ones cleared here - the bit-rate fallback and the wrong-
       * rate hint both read canRxErrs. */
      uint8_t isrBits = 0;
      {
        const uint32_t n = h.isrFlagClears;
        if (n != s_isrFlagSeen[b]) {
          const uint32_t d = n - s_isrFlagSeen[b];
          s_isrFlagSeen[b] = n;
          isrBits = h.isrFlagLast;
          h.canIntfSticky += d;
          if (isrBits & 0xE0) { h.flagSecCount += d; h.flagSecBits |= (uint8_t)(isrBits & 0xE0); }
          if (isrBits & 0xA0) h.canRxErrs += d;
          h.canIntfLast = isrBits;
        }
      }
      if (sticky) {
        h.canIntfSticky++;
        /* The per-second warning is about ERRORS: MERRF, WAKIF, ERRIF. The
         * transmit-done flags (TXnIF) are normal on a bus we send on. */
        if (sticky & 0xE0) { h.flagSecCount++; h.flagSecBits |= (uint8_t)(sticky & 0xE0); }
        /* Counted only - see the note on the gap measurement above. */
        h.canIntfLast = sticky;
        if (sticky & 0xA0) h.canRxErrs++;   /* MERRF|ERRIF: real bus errors */
      }

      h.intLevel = (uint8_t)digitalRead(s_intPin[b]);
    }

    /* Read the controllers again between the per-pass steps. Soak 176
     * (v2.1.28): every near-miss was a frame that landed just after the
     * drain, while this task was still in its own tail - flags, transmit
     * queue, CANopen - about 550 us of SPI work before it came back
     * round. With a 2-frame controller that tail is most of the margin.
     * An empty drain is one READ STATUS, ~10 us. */
    canStep(2);
    drainFrames();

    const uint32_t drainUs = micros() - drainStart;
    if (drainUs > g_rec.drainMaxUs) g_rec.drainMaxUs = drainUs;
    /* Accumulated as well as maximised: the peak says whether a frame can be
     * lost, the total says what share of core 1 this task is taking away from
     * the writer and the web server. Two different questions, two numbers. */
    g_rec.canBusyUs += drainUs;

    /* Last, and in this task rather than in the web handler: the receive path
     * has already been drained, so a transmit cannot delay a frame that was
     * waiting, and nothing else ever holds either chip select.
     *
     * A send does block this task for as long as the controller takes to
     * finish with the frame - milliseconds in the worst case, which is far
     * longer than the receive deadline. That is a real cost and it is paid on
     * both buses, but only while somebody is actually pressing Send, and if it
     * ever costs a frame the overflow counters above will say so rather than
     * letting it pass silently. One-shot mode keeps the worst case bounded. */
    const uint32_t txStart = micros();
    for (uint8_t b = 0; b < CAN_BUSES; b++) {
      canStep(4);   /* transmit queue */
      if (s_enabled[b] && g_rec.bus[b].present) txService(*s_can[b], b);
    }
    canStep(2);
    drainFrames();
    autoBitrateService();   /* listen-only buses: find the bit rate - see above */

    /* And the one thing that talks without being asked. In this task for the
     * same reason every other transmit is: it is the only task that touches a
     * controller. It performs at most one frame per pass, so it can never hold
     * the receive path for longer than a single send. */
    if (s_enabled[CANOPEN_BOOT_BUS] && g_rec.bus[CANOPEN_BOOT_BUS].present) {
      canStep(5);   /* CANopen bring-up */
      coBootService(*s_can[CANOPEN_BOOT_BUS], CANOPEN_BOOT_BUS);
      canStep(6);
      sdoService(*s_can[CANOPEN_BOOT_BUS], CANOPEN_BOOT_BUS);
      /* The Sensor tab's read or re-configuration. Same rules, same task:
       * one frame per pass at most. */
    }
    canStep(2);
    drainFrames();

    /* Transmitting is time away from the receive path even with the busy hook
     * installed, so it is measured separately rather than folded into the
     * drain. If frames are being lost, these two numbers say whether it was a
     * transmit or the scheduler. */
    const uint32_t txUs = micros() - txStart;
    s_prevTxUs = txUs;
    g_rec.txBusyUs += txUs;
    if (txUs > g_rec.txMaxUs) g_rec.txMaxUs = txUs;

    canStep(7);   /* pass bookkeeping */
    s_intLowPasses = 0;
    for (uint8_t b = 0; b < CAN_BUSES; b++) {
      if (s_enabled[b] && g_rec.bus[b].present && intLow(b)) {
        g_rec.bus[b].intLowRescues++;
        s_intLowPasses++;
      }
    }
    s_intLowRun = s_intLowPasses ? (uint8_t)(s_intLowRun < 255 ? s_intLowRun + 1 : 255) : 0;
    if (s_intLowRun >= 8) s_intLowPasses = 0;   /* sleep a tick - see the wait */
    lastDrainEnd = micros();
  }
}

/* ---- over-the-air updates ----------------------------------------------- */
#if ENABLE_OTA
static void setupOta() {
  ArduinoOTA.setHostname(g_net.hostname.c_str());
  if (OTA_PASSWORD[0] != '\0') ArduinoOTA.setPassword(OTA_PASSWORD);

  /* v2.1.53: onStart stops the recording; a FAILED update has to start it
   * again. Before this, a dropped upload (weak Wi-Fi at the machine, a
   * truncated image) left the logger running but recording nothing until
   * someone power-cycled it - measured on the bench. */
  static bool s_otaWasRecording;
  s_otaWasRecording = false;
  ArduinoOTA.onStart([]() {
    /* An OTA erases and rewrites the flash. Two things must be true first:
     *
     *  1. no file may be open on the SD card - the update reboots the board the
     *     moment it finishes, and a CSV whose length was never committed would
     *     lose everything since the last sync,
     *  2. the CAN interrupt must not fire during the update - the flash cache
     *     is disabled while flash is being written, and although both handlers
     *     are in IRAM, the Arduino core's shared GPIO dispatcher they are
     *     reached through may not be. Detaching removes the question. */
    for (uint8_t b = 0; b < CAN_BUSES; b++) {
      if (s_enabled[b] && g_rec.bus[b].present) {
        canDetach(b);
      }
    }

    s_otaWasRecording = g_rec.recording;
    LOG_LIVE(LVL_WARN, "OTA UPDATE STARTING - closing files, pausing recording");
    if (!recorderStopAndWait(4000)) {
      LOG_LIVE(LVL_ERROR, "recording did not close in time - continuing anyway");
    }
    dashStoreService();    /* safe now, and the flash is about to be rewritten */
    logService();          /* flush the log queue while the card is still ours */
  });

  ArduinoOTA.onEnd([]() {
    LOG_LIVE(LVL_INFO, "OTA complete - rebooting into the new firmware");
    logService();
  });

  ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
    static uint8_t lastPct = 255;
    const uint8_t pct = total ? (uint8_t)((done * 100UL) / total) : 0;
    if (pct != lastPct && (pct % 10) == 0) {   /* one line per 10%, not per packet */
      lastPct = pct;
      LOG_LIVE(LVL_INFO, "OTA %u%%", (unsigned)pct);
      logService();
    }
  });

  ArduinoOTA.onError([](ota_error_t err) {
    const char *what = "unknown";
    switch (err) {
      case OTA_AUTH_ERROR:    what = "authentication failed - wrong OTA password"; break;
      case OTA_BEGIN_ERROR:   what = "begin failed - partition table has no OTA slot?"; break;
      case OTA_CONNECT_ERROR: what = "connection lost"; break;
      case OTA_RECEIVE_ERROR: what = "receive failed"; break;
      case OTA_END_ERROR:     what = "end failed"; break;
    }
    LOG_LIVE(LVL_ERROR, "OTA FAILED: %s", what);
    logService();
    /* Put the receive path back so the logger keeps working on the old firmware
     * rather than sitting there deaf until someone power-cycles it. Both
     * buses: half a logger is harder to diagnose than none. */
    for (uint8_t b = 0; b < CAN_BUSES; b++) {
      if (s_enabled[b] && g_rec.bus[b].present) {
        canAttach(b);
      }
    }
    if (s_otaWasRecording) {
      s_otaWasRecording = false;
      LOG_LIVE(LVL_WARN, "OTA failed - still on the old firmware, recording again (new file)");
      recorderRequestStart();
    }
  });

  ArduinoOTA.begin();

  LOG_LIVE(LVL_INFO, "OTA ready on %s - upload over Wi-Fi, no cable needed",
           netIp().c_str());
  LOG_FILE(LVL_INFO, "OTA: hostname=%s password=%s",
           g_net.hostname.c_str(), OTA_PASSWORD[0] ? "set" : "NONE");
}
#endif

/* ---- power-fail input --------------------------------------------------- */
#if PIN_POWER_FAIL >= 0
/* Runs while the supply is already collapsing and the ESP32 is living off its
 * hold-up capacitor. Does nothing but raise a flag - opening, flushing and
 * closing files are all forbidden from an ISR. The writer task picks it up on
 * its next pass, at most 20 ms later. */
static void IRAM_ATTR powerFailIsr() {
  recorderSignalPowerFail();
}
#endif

/* ---- status LED --------------------------------------------------------- */
static void serviceLed() {
#if PIN_STATUS_LED >= 0
  static uint32_t last = 0;
  static bool     on   = false;
  const uint32_t  now  = millis();

  if (!g_rec.sdOk || g_rec.sdError) {           /* fast blink = fault       */
    if (now - last >= 120) { last = now; on = !on; digitalWrite(PIN_STATUS_LED, on); }
  } else if (g_rec.recording) {                 /* slow blink = recording   */
    if (now - last >= 500) { last = now; on = !on; digitalWrite(PIN_STATUS_LED, on); }
  } else {                                      /* steady off = idle        */
    if (on) { on = false; digitalWrite(PIN_STATUS_LED, LOW); }
  }
#endif
}

/* ======================================================================== */

/* ---- OTA safety net: automatic rollback --------------------------------
 *
 * The USB cable on the field board is not reliable, so OTA is the only way
 * back in - and OTA is served from core 1, the same core as the CAN interrupt.
 * A new image that hung core 1 would lock us out for good. So a freshly
 * OTA'd image starts unconfirmed (the bootloader has rollback compiled in;
 * Arduino would otherwise confirm it at once): it is only marked valid after
 * running healthy - loop() alive, CAN task waking - for 60 s. If it reboots
 * before that (watchdog, crash), the bootloader starts the previous image. If
 * it hangs without rebooting, a timer on core 0 rolls it back at 120 s. */
#if defined(ARDUINO_ARCH_ESP32)
#include "esp_ota_ops.h"
extern "C" bool verifyRollbackLater() { return true; }

static volatile bool s_otaPending = false;
static esp_timer_handle_t s_otaGuard = nullptr;

static void otaGuardFire(void *) {
  if (s_otaPending) esp_ota_mark_app_invalid_rollback_and_reboot();
}

static void otaGuardBegin() {
  esp_ota_img_states_t st;
  const esp_partition_t *run = esp_ota_get_running_partition();
  if (run && esp_ota_get_state_partition(run, &st) == ESP_OK &&
      st == ESP_OTA_IMG_PENDING_VERIFY) {
    s_otaPending = true;
    esp_timer_create_args_t a = {};
    a.callback = otaGuardFire;
    a.name = "otaguard";
    if (esp_timer_create(&a, &s_otaGuard) == ESP_OK)
      esp_timer_start_once(s_otaGuard, 120ULL * 1000000ULL);
    LOG_LIVE(LVL_WARN, "new firmware on trial: confirmed after 60 s healthy, "
                       "else the previous image comes back");
  } else {
    /* USB-flashed or already confirmed: nothing to verify. */
    esp_ota_mark_app_valid_cancel_rollback();
  }
}

static void otaGuardService() {
  static uint32_t w0 = 0;
  static bool armed = false;
  if (!s_otaPending || millis() < 60000) return;
  if (!armed) { w0 = g_rec.wakeCount; armed = true; return; }
  if (g_rec.wakeCount == w0) return;          /* CAN task must be alive too */
  if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
    s_otaPending = false;
    if (s_otaGuard) esp_timer_stop(s_otaGuard);
    LOG_LIVE(LVL_INFO, "new firmware confirmed after 60 s healthy - rollback cancelled");
  }
}
#else
static inline void otaGuardBegin() {}
static inline void otaGuardService() {}
#endif

void appSetup() {
  Serial.begin(SERIAL_BAUD);
  drvLogBegin();          /* SD and other driver warnings into the log - see drvlog.h */
  delay(300);

  logInit();

#if PIN_STATUS_LED >= 0
  pinMode(PIN_STATUS_LED, OUTPUT);
  digitalWrite(PIN_STATUS_LED, LOW);
#endif

  LOG_LIVE(LVL_INFO, "==== %s v%s ====", FIRMWARE_NAME, FIRMWARE_VERSION);
  /* Said first, said loudly, and said again on every profile line - build AND
   * map together, because either one alone makes a log that proves nothing. A
   * diagnostic build that cannot be told from the real one at a glance will
   * eventually be mistaken for it, and then a recording that was never made
   * will be trusted. */
  LOG_FILE(LVL_INFO, "build %s %s, chip %s rev %d, %d MHz, flash %lu KB",
           __DATE__, __TIME__, ESP.getChipModel(), ESP.getChipRevision(),
           (int)ESP.getCpuFreqMHz(), (unsigned long)(ESP.getFlashChipSize() / 1024));
  LOG_FILE(LVL_INFO, "pins  VSPI: sck=%d miso=%d mosi=%d @ %lu Hz (shared)",
           PIN_CAN_SCK, PIN_CAN_MISO, PIN_CAN_MOSI, (unsigned long)CAN_SPI_HZ);
  LOG_FILE(LVL_INFO, "pins  CAN1: cs=%d int=%d | CAN2: cs=%d int=%d%s",
           PIN_CAN1_CS, PIN_CAN1_INT, PIN_CAN2_CS, PIN_CAN2_INT,
           CAN2_ENABLED ? "" : " (DISABLED)");
  LOG_FILE(LVL_INFO, "pins  SD : cs=%d sck=%d miso=%d mosi=%d @ %lu Hz",
           PIN_SD_CS, PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, (unsigned long)SD_SPI_HZ);

  g_frameQueue = xQueueCreate(FRAME_QUEUE_LEN, sizeof(CanFrame));
  if (!g_frameQueue) {
    LOG_LIVE(LVL_ERROR, "out of memory allocating the frame queue - halted");
    for (;;) { logService(); delay(1000); }
  }
  for (uint8_t b = 0; b < CAN_BUSES; b++) {
    busReset(g_bus[b]);
    liveReset(g_live[b]);
  }
  txBegin();

  /* ---- SD card ---- */
  if (recorderBeginSD()) {
    LOG_LIVE(LVL_INFO, "SD card OK: %s, %lu MB", g_rec.sdType,
             (unsigned long)g_rec.sdSizeMB);

    /* A bundle, if there is one, BEFORE anything reads the frame maps - it is
     * what puts them on the card. See bundle.h for why it wins over the loose
     * files rather than deferring to them. */
    {
      const BundleInfo bi = bundleUnpack();
      if (bi.found && bi.ok) {
        LOG_LIVE(LVL_INFO, "setup bundle: unpacked %u file(s), prepared for "
                           "name_max %u", (unsigned)bi.files,
                 (unsigned)bi.nameMax);
        /* EITHER DIRECTION OF MISMATCH MATTERS, and they go wrong differently.
         * The first version of this warned only when the bundle wanted a
         * LARGER name_max than the build, and missed the case that actually
         * turned up on the bench:
         *
         *   a bundle prepared for name_max 32, flashed on a name_max 64 build
         *   -> the maps were sized against 130 bytes a signal and now cost 161
         *   -> CAN2 did not fit and was truncated to 4 messages of 10
         *   -> block 26612, below every threshold, dashboard dead
         *
         * and nothing said a word, because 32 is not greater than 64. */
        if (bi.nameMax && bi.nameMax > (uint16_t)DBC_NAME_MAX) {
          LOG_LIVE(LVL_WARN, "this bundle was built for name_max %u but the "
                             "firmware is name_max %u - longer names will be "
                             "CLIPPED, and any two sharing their first %u "
                             "characters merge into one CSV column. Rebuild "
                             "the bundle for %u, or flash a firmware built "
                             "for %u.",
                   (unsigned)bi.nameMax, (unsigned)DBC_NAME_MAX,
                   (unsigned)(DBC_NAME_MAX - 1), (unsigned)DBC_NAME_MAX,
                   (unsigned)bi.nameMax);
        } else if (bi.nameMax && bi.nameMax < (uint16_t)DBC_NAME_MAX) {
          LOG_LIVE(LVL_WARN, "this bundle was built for name_max %u but the "
                             "firmware is name_max %u - every signal costs "
                             "more here than the maps were sized for, so the "
                             "frame maps may be cut short and the dashboard "
                             "gets less heap than was predicted for them. "
                             "Flash a firmware built for name_max %u, or "
                             "rebuild the bundle for %u.",
                   (unsigned)bi.nameMax, (unsigned)DBC_NAME_MAX,
                   (unsigned)bi.nameMax, (unsigned)DBC_NAME_MAX);
        }
      } else if (bi.found) {
        LOG_LIVE(LVL_ERROR, "setup bundle found but NOT unpacked: %s. The "
                            "files already on the card are untouched and are "
                            "what will be used.", bi.err);
      }
    }
  } else {
    LOG_LIVE(LVL_ERROR, "SD CARD NOT FOUND - nothing will be saved. "
                        "Insert a FAT32 card and restart.");
  }

  /* ---- the network, THEN the frame map: both live on that card ---- *
   *
   * This order is deliberate and it is the opposite of the obvious one.
   *
   * esp_wifi_init() wants tens of kilobytes in a few large CONTIGUOUS blocks.
   * Loading the frame map first satisfies it from a heap that a few hundred
   * small table allocations have already cut to ribbons: on a real vendor DBC
   * this board came up with 80 KB free and no block large enough, and the
   * radio would not start - ESP_ERR_NO_MEM, which the Arduino layer reports as
   * "STA enable failed!" and which reads like a wrong password.
   *
   * So the radio goes first, off a clean heap, and the frame map is fitted to
   * what is left. That is what loadOneDbc()'s heap arithmetic and
   * DBC_HEAP_RESERVE were always for; before this, they were guessing at a
   * budget that Wi-Fi had not yet drawn from.
   *
   * The cost is real and worth stating: a very large map may now decode fewer
   * signals live than it would have. It is still the right trade. Every frame
   * is recorded whole either way and decodes offline against the same DBC -
   * a logger that decodes everything and cannot be reached is the worse half.
   *
   * netLoadConfig() comes first because it reads the SSID off the same card.
   * webBegin() stays where it was, after the map and the layout, so the server
   * never answers a request about a frame map that is still loading. */
  netLoadConfig();

  /* Installed before the radio, so a failure during netBegin() is caught too. */
  memTrapAllocFailures();
  memStartSampler();
  memWatchFlash();
  memLog(LVL_INFO, true, "before Wi-Fi");
  /* 60000 here was picked against the old gauge too, and would have started
   * firing spuriously the moment that was corrected. Measured with the real
   * one: the largest block goes 86004 -> 73716 across netBegin(), so bringing
   * the radio up costs about 12 KB of contiguous heap. 32768 leaves nearly
   * three times that before the warning is worth printing. */
  if (memLargestBlock() < 32768UL) {
    LOG_LIVE(LVL_WARN, "that is tight for Wi-Fi, and it is the BLOCK size that "
                       "decides it, not the total. If the radio does not come "
                       "up, lower FRAME_QUEUE_LEN (now %u, costing %lu bytes) "
                       "and read the queue peak on the dashboard to see how "
                       "much you actually needed.",
             (unsigned)FRAME_QUEUE_LEN,
             (unsigned long)((unsigned long)FRAME_QUEUE_LEN * sizeof(CanFrame)));
  }

  netBegin();
  memLog(LVL_INFO, true, "after Wi-Fi, before the frame maps");

  if (psramSize()) {
    LOG_LIVE(LVL_INFO, "PSRAM: %lu KB fitted, %lu KB free - the frame map "
                       "goes there, not into the %lu KB internal heap",
             (unsigned long)(psramSize() / 1024),
             (unsigned long)(psramFree() / 1024),
             (unsigned long)(memStat().freeNow / 1024));
  } else {
    LOG_FILE(LVL_INFO, "no PSRAM: the frame map competes with Wi-Fi for the "
                       "internal heap, so a large DBC will be fitted down");
  }
  recorderLoadDbc();

  /* The dashboard layout: flash first, then the card reconciles against it.
   * After the frame map, because the layout's signal references are resolved
   * against it. */
  dashStoreBegin();
  recorderLoadDash();
  memLog(LVL_INFO, true, "after the frame maps and the layout");

  /* ---- CAN controllers ----
   * One SPI bus for both. begin() is given CAN1's chip select only because
   * SPIClass wants one to drive; every transaction sets its own CS explicitly,
   * and CAN2's pin is configured below. */
  /* Installed before any controller is opened, so the very first transmit -
   * the CANopen bring-up - already keeps the receive path alive. Without it a
   * send blocks this task for up to 20 ms per attempt and the controller
   * overflows in silence; that is the difference between this firmware and the
   * old single-bus one, which did all its transmitting before recording began. */
  MCP2515::setBusyHook(canBusyHook, nullptr);

  s_canSpi.begin(PIN_CAN_SCK, PIN_CAN_MISO, PIN_CAN_MOSI, PIN_CAN1_CS);
  pinMode(PIN_CAN2_CS, OUTPUT);
  digitalWrite(PIN_CAN2_CS, HIGH);   /* idle high before anything talks */

  for (uint8_t b = 0; b < CAN_BUSES; b++) {
    BusHealth &h = g_rec.bus[b];
    h.enabled     = s_enabled[b];
    h.bitrateKbps = s_bitrate[b];
    h.crystalMHz  = s_crystal[b];
    h.listenOnly  = s_listen[b];
    h.autoDetect  = s_enabled[b] && s_autoDet[b];

    if (!s_enabled[b]) {
      LOG_LIVE(LVL_INFO, "CAN%u disabled in config.h - running single-bus",
               (unsigned)(b + 1));
      continue;
    }

    pinMode(s_intPin[b], INPUT_PULLUP);

    /* Configured but still silent - it does not open the bus until
     * startReceiving() below, once the reader task and the ISRs exist. */
    if (s_can[b]->begin(s_bitrate[b], s_crystal[b])) {
      h.present = true;
      /* Only now, with the controller proven to answer, is it worth listening
       * for the bus's own bit rate - a search against a chip that is not there
       * would just be ten silent windows and a misleading warning. */
      if (h.autoDetect) {
        uint16_t kbps = s_bitrate[b];
        uint8_t  xtal = s_crystal[b];
        const uint8_t cfgXtal = s_crystal[b];   /* before the search moves it */

        LOG_LIVE(LVL_INFO, "CAN%u listening for its bit rate (up to %u ms per "
                           "candidate, listen-only)...",
                 (unsigned)(b + 1), (unsigned)CAN_AUTODETECT_MS);

        h.autoFound = autoDetect(*s_can[b], b, &kbps, &xtal);

        if (h.autoFound) {
          s_bitrate[b] = kbps;
          s_crystal[b] = xtal;
          LOG_LIVE(LVL_INFO, "CAN%u detected: %u kbit/s (%u MHz crystal)",
                   (unsigned)(b + 1), (unsigned)kbps, (unsigned)xtal);
          if (xtal != cfgXtal) {
            /* The one case where the number above is a working setting rather
             * than a measurement: a crystal and a bit rate multiply, so if
             * this module's crystal is really the configured one, the true
             * rate is this rate scaled by the ratio between them. Said out
             * loud, because a CSV labelled with the wrong bit rate is the kind
             * of quiet error that survives into a report. */
            LOG_LIVE(LVL_WARN, "CAN%u decoded only with a %u MHz crystal, not "
                               "the %u MHz in config.h. The bus is readable "
                               "either way, but if this module really carries "
                               "%u MHz then the real rate is not %u kbit/s - "
                               "fix CAN%u_CRYSTAL_MHZ and the rate will be "
                               "right too.",
                     (unsigned)(b + 1), (unsigned)xtal,
                     (unsigned)cfgXtal, (unsigned)cfgXtal,
                     (unsigned)kbps, (unsigned)(b + 1));
          }
        } else {
          LOG_LIVE(LVL_WARN, "CAN%u bit rate not detected - nothing decoded at "
                             "any rate this driver knows. Using config.h: %u "
                             "kbit/s, %u MHz crystal. A bus with no traffic on "
                             "it looks exactly like this, so check there is a "
                             "node talking before doubting the rate.",
                   (unsigned)(b + 1), (unsigned)s_bitrate[b],
                   (unsigned)s_crystal[b]);
        }

        /* Back to configuration mode, programmed with the pair that will
         * actually be used. The search left the chip listening, and the boot
         * sequence's whole point is that no bus is open until the reader task
         * and the ISRs exist. */
        s_can[b]->begin(s_bitrate[b], s_crystal[b]);
      }

      s_isrRead[b] = s_can[b]->fastPath();
      LOG_LIVE(LVL_INFO, "CAN%u SPI path: %s", (unsigned)(b + 1),
               s_isrRead[b] ? "IRAM fast path, frames read in the interrupt"
                            : "Arduino driver (fast path failed its check), frames read by the task");
      LOG_LIVE(LVL_INFO, "CAN%u controller OK: %u kbit/s, %s mode "
                         "(not listening yet)",
               (unsigned)(b + 1), (unsigned)s_bitrate[b],
               s_listen[b] ? "listen-only" : "normal");
      LOG_FILE(LVL_INFO, "CAN%u MCP2515: %u MHz crystal, mode=%u, filters "
                         "disabled, RXB0 rollover enabled",
               (unsigned)(b + 1), (unsigned)s_crystal[b],
               (unsigned)s_can[b]->mode());
    } else if (b > 0) {
      /* The second controller is optional hardware. Say so, at a level that
       * does not read like a fault, and carry on as a single-bus logger -
       * somebody running this firmware on one module must not be told their
       * logger is broken. */
      LOG_LIVE(LVL_WARN, "CAN%u did not answer - continuing on CAN1 alone. If "
                         "a second MCP2515 is fitted, check CS=D%d, INT=D%d, "
                         "3V3 and that module's crystal setting; if not, this "
                         "is expected and can be silenced with CAN2_ENABLED 0.",
               (unsigned)(b + 1), (int)PIN_CAN2_CS, (int)s_intPin[b]);
    } else {
      LOG_LIVE(LVL_ERROR, "CAN%u CONTROLLER NOT RESPONDING - check the MCP2515 "
                          "wiring (CS=D%d, INT=D%d, 3V3) and the crystal "
                          "setting for THAT module",
               (unsigned)(b + 1), (int)PIN_CAN1_CS, (int)s_intPin[b]);
    }
  }

  /* ---- tasks ---- */
  /* Two frame times at the slowest bit rate in use: an MCP2515 holds two
   * frames, so a gap longer than this is a gap in which one could have been
   * dropped. The shortest classical frame is 47 bits (standard, no data,
   * before stuffing), so one frame time is 47000/kbps microseconds. */
  {
    uint32_t slowest = 0;
    for (uint8_t b = 0; b < CAN_BUSES; b++) {
      if (!s_enabled[b] || !g_rec.bus[b].present) continue;
      const uint32_t kbps = g_rec.bus[b].bitrateKbps ? g_rec.bus[b].bitrateKbps : 250;
      if (!slowest || kbps < slowest) slowest = kbps;
    }
    g_rec.rxDeadlineUs = slowest ? (2u * 47000u / slowest) : 0;
    if (g_rec.rxDeadlineUs) {
      LOG_FILE(LVL_INFO, "receive deadline: %lu us (two frame times at %lu kbit/s) "
                         "- a gap longer than this can cost a frame",
               (unsigned long)g_rec.rxDeadlineUs, (unsigned long)slowest);
    }
  }

  xTaskCreatePinnedToCore(canTaskFn, "can", TASK_STACK_CAN, nullptr,
                          TASK_PRIO_CAN, &s_canTask, TASK_CORE_CAN);
#if defined(ARDUINO_ARCH_ESP32)
  s_idle1 = (void *)xTaskGetIdleTaskHandleForCPU(TASK_CORE_CAN);
  s_idle0 = (void *)xTaskGetIdleTaskHandleForCPU(0);
  esp_register_freertos_tick_hook_for_cpu(core0TickHook, 0);
  esp_register_freertos_tick_hook_for_cpu(core1TickHook, TASK_CORE_CAN);
#endif
  xTaskCreatePinnedToCore(recorderTask, "writer", TASK_STACK_WRITER, nullptr,
                          TASK_PRIO_WRITER, nullptr, TASK_CORE_WRITER);
  intWatchdogStart();


  /* Attach the interrupts only once the task exists - an early edge would
   * otherwise notify a null handle. FALLING is correct for the MCP2515's
   * active-low INT; the drain loop covers the level-triggered corner case. */
  for (uint8_t b = 0; b < CAN_BUSES; b++) {
    /* Only for a controller that actually answered. An unconnected INT pin is
     * held high by its pull-up and would never fire anyway, but arming it
     * would leave the ISR free to count edges picked up by a floating wire and
     * report an interrupt rate for a bus that does not exist. */
    if (s_enabled[b] && g_rec.bus[b].present) {
      canAttach(b);
    }
  }
  LOG_LIVE(LVL_INFO, "CAN interrupt: %s",
           s_gpioIram ? "IRAM-registered, keeps running through flash writes"
                      : "shared GPIO service WITHOUT the IRAM flag - blind during flash writes");

  /* NOW open the buses. Everything that has to watch them already exists, so a
   * controller's two receive buffers cannot overflow in a gap - which used to
   * cost frames on every single boot. */
  for (uint8_t b = 0; b < CAN_BUSES; b++) {
    if (!s_enabled[b] || !g_rec.bus[b].present) continue;

    if (s_can[b]->startReceiving(s_listen[b])) {
      LOG_LIVE(LVL_INFO, "CAN%u bus open - listening%s", (unsigned)(b + 1),
               s_listen[b] ? " (listen-only: cannot Send on this bus)" : "");
    } else {
      LOG_LIVE(LVL_ERROR, "CAN%u controller would not leave configuration mode",
               (unsigned)(b + 1));
    }
  }

#if PIN_POWER_FAIL >= 0
  pinMode(PIN_POWER_FAIL, INPUT);
  attachInterrupt(digitalPinToInterrupt(PIN_POWER_FAIL), powerFailIsr,
                  POWER_FAIL_ACTIVE_LOW ? FALLING : RISING);
  LOG_LIVE(LVL_INFO, "power-fail watchdog armed on D%d - recordings will be "
                     "closed cleanly on supply loss", PIN_POWER_FAIL);
#else
  LOG_FILE(LVL_INFO, "no power-fail input configured: an unannounced power cut "
                     "costs up to %u ms of data (SD_SYNC_INTERVAL_MS)",
           (unsigned)SD_SYNC_INTERVAL_MS);
#endif

  /* ---- the dashboard server, once there is something to serve ---- */
  webBegin();

  /* The last reading before anything is asked of the board, and the one that
   * matters: everything the firmware allocates for itself has been allocated
   * by now, so what this line reports is the whole budget the web server and
   * the recording have left to work in. If the largest block here is small,
   * the page will render once and then stop - that failure has happened on
   * this board and this is the number that predicts it. */
  memLog(LVL_INFO, true, "ready, with the server up");
  memWebVerdict();
  memTraceStart();      /* no-op unless built with -DMEM_TRACE=1 */

#if ENABLE_OTA
  setupOta();
  otaGuardBegin();
#endif

#if AUTO_START_RECORDING
  if (g_rec.sdOk) {
    recorderRequestStart();
  } else {
    LOG_LIVE(LVL_WARN, "auto-start skipped: no SD card");
  }
#else
  LOG_LIVE(LVL_INFO, "idle - press START on the dashboard to record");
#endif

  /* Last, and deliberately after the recording has been asked to start: the
   * bring-up holds off for CANOPEN_BOOT_DELAY_MS so its first frame lands in
   * the file rather than in the gap before it existed. */
  if (!g_rec.bus[CANOPEN_BOOT_BUS].present) {
    LOG_FILE(LVL_INFO, "CANopen bring-up skipped: CAN%u did not answer",
             (unsigned)(CANOPEN_BOOT_BUS + 1));
  } else if (coBootLoad(CANOPEN_CFG_PATH)) {
    coBootBegin();
  }
  /* coBootLoad() has already said why when it returns false, and saying it
   * twice would read as two faults. Nothing is sent in that case. */
}

void appLoop() {
  drvLogService();
  /* Counted before anything else in the pass, so the figure means "the loop
   * task was scheduled", not "the loop task finished a pass". See loopRate in
   * recorder.h for why it is worth a global. */
  g_rec.loopCount++;
  const uint32_t loopStart = micros();

#if ENABLE_OTA
  ArduinoOTA.handle();
#endif
  otaGuardService();
  memTraceService();
  webService();
  netService();

  /* Any dashboard change waiting to reach flash goes out here, once nothing is
   * being recorded - writing NVS stops the flash cache, and the CAN interrupt
   * is reached through a dispatcher that may not be resident in IRAM. */
  dashStoreService();

  if (webRebootRequested()) {
    /* Close the CSV before restarting, or the rows written since the last sync
     * are lost - the same discipline as the power-fail path. */
    LOG_LIVE(LVL_WARN, "restarting - closing files first");
    if (!recorderStopAndWait(4000)) {
      LOG_LIVE(LVL_ERROR, "recording did not close in time - restarting anyway");
    }
    /* The recording is closed now, so this is the moment the deferred flash
     * write is both safe and last useful. */
    dashStoreService();
    logService();
    delay(250);          /* let the HTTP reply and the log actually go out */
    ESP.restart();
  }
  serviceLed();

  /* Everything above this line is work; the delay below is not. Measuring the
   * span rather than the whole pass is what makes loopPermille comparable with
   * the two task figures - all three then mean "share of one core". */
  g_rec.loopBusyUs += micros() - loopStart;

  delay(2);          /* yields to the idle task; the real work is in tasks */
}
