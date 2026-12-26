/* ============================================================================
 *  mcp2515.h - minimal, interrupt-friendly MCP2515 driver
 *
 *  Deliberately hand-rolled instead of pulling in a library:
 *    - the receive path is a single 13-byte SPI burst (READ RX BUFFER), which
 *      auto-clears the interrupt flag; no read-modify-write round trips,
 *    - nothing allocates, nothing blocks, so it is safe to call from a
 *      high-priority FreeRTOS task woken directly by the INT pin,
 *    - the error counters and overflow flags are exposed, so the logger can
 *      prove it did not silently drop frames.
 * ==========================================================================*/
#pragma once

#include <Arduino.h>
#include <SPI.h>
#include "config.h"

#if defined(ARDUINO_ARCH_ESP32)
/* Guards the controllers' SPI fast path. The receive interrupt reads frames
 * itself (see canIsrBody in app.cpp), so a task-side access must not be split
 * by it: every fast-path transaction, and readFrame's status+read pair as a
 * whole, runs inside this (recursive, same-core) critical section. */
extern portMUX_TYPE g_mcpMux;
#endif

struct CanFrame {
  uint64_t esp_us;    /* host timestamp captured in the INT service routine  */
  uint32_t id;
  uint8_t  len;

  /* The flags are bitfields rather than four bytes because the struct had no
   * padding left to spend. 8 + 4 + 4 + 8 was exactly 24 bytes, and a plain
   * `uint8_t bus` would have aligned it up to 32 - a third more RAM for a
   * queue that is thousands of entries deep. Packed, `bus` is free, and every
   * call site is unchanged because these only ever hold 0 or 1 anyway. */
  uint8_t  ext : 1;   /* 1 = 29-bit identifier                               */
  uint8_t  rtr : 1;

  /* 1 = this logger sent it, rather than receiving it. An MCP2515 does not
   * hear its own transmissions, so a frame the dashboard sent would otherwise
   * be missing from the recording it was sent during - and a setpoint whose
   * effect you can see but whose cause you cannot is worse than useless. */
  uint8_t  tx  : 1;

  /* Which controller it came from: 0 = CAN1, 1 = CAN2. Zero-based here and
   * one-based in the CSV, because the wire and the wiring diagram both count
   * from one and a log nobody can read against the diagram is no use. */
  uint8_t  bus : 1;

  uint8_t  data[8];
};

/* The queue holds thousands of these, so the size is load-bearing rather than
 * incidental. Asserted here so that adding a field is a compile error and not
 * a silent 30 % increase in the frame queue. */
static_assert(sizeof(CanFrame) == 24, "CanFrame must stay 24 bytes");

/* The bit rates and crystals this driver holds timings for.
 *
 * Exposed rather than kept private because a bit-rate search has to walk
 * exactly the pairs setBitrate() will accept: a candidate the driver rejects
 * is a candidate silently skipped, and a bus running at that rate would then
 * be reported as undetectable. Ordered most-likely-first, so a search spends
 * its first windows where the answer usually is. Kept beside the timing table
 * in mcp2515.cpp, and asserted against it in test/test_mcp2515.cpp. */
extern const uint16_t MCP_RATES[];
extern const uint8_t  MCP_RATE_COUNT;
extern const uint8_t  MCP_CRYSTALS[];
extern const uint8_t  MCP_CRYSTAL_COUNT;

class MCP2515 {
public:
  MCP2515(SPIClass &spi, int8_t csPin, uint32_t spiHz);

  /* Hard-resets the controller and programs the bit timing, but deliberately
   * LEAVES IT IN CONFIGURATION MODE - it does not touch the bus and receives
   * nothing yet. Returns false if the chip does not answer (wiring / power).
   *
   * Separated from startReceiving() because the controller holds only two
   * frames: on a busy bus it overflows a couple of milliseconds after it
   * starts listening. If reception began here, every boot would lose frames in
   * the gap before the reader task and the interrupt exist. */
  bool begin(uint16_t bitrateKbps, uint8_t crystalMHz);
  bool fastPath() const { return _fast; }

  /* Opens the bus. Call this LAST, once the reader task is running and the
   * interrupt is attached, so the very first frame is already being watched
   * for. */
  bool startReceiving(bool listenOnly);
  /* Change the bit rate of a running controller: config mode, new timing,
   * back to receiving. Interrupt must be detached by the caller. */
  bool rebitrate(uint16_t kbps, uint8_t crystalMHz, bool listenOnly);

  /* True while at least one of the two receive buffers holds a frame. */
  bool framePending();

  /* Pops one frame. Returns false when both buffers are empty. */
  bool readFrame(CanFrame &out);

  /* EFLG receive-overflow flags; reading clears them. Non-zero means the
   * controller itself dropped a frame because we were too slow.
   *
   * The result contains ONLY the two receive-buffer overflow bits, one per
   * buffer, so the number of set bits is the number of buffers that
   * overflowed - and therefore a floor on how many frames were lost. It is a
   * floor and not a count: each bit is sticky and says "at least once since
   * you last cleared me", never how many times. */
  uint8_t takeRxOverflow();

  /* Raw CANINTF. Bit 0/1 are the receive buffers, bit 5 ERRIF, bit 7 MERRF. */
  uint8_t interruptFlags();

  /* Clears everything in CANINTF EXCEPT the two receive-buffer flags, and
   * returns what was cleared.
   *
   * This is not optional housekeeping. The INT pin is LEVEL active-low: it
   * stays asserted until every flag enabled in CANINTE is clear. Reading a
   * receive buffer auto-clears its own flag, but ERRIF and MERRF are sticky.
   * The moment one of them latches - a single receive overflow is enough - INT
   * never rises again, so a FALLING-edge interrupt never fires again either,
   * and reception silently degrades to whatever the fallback poll manages
   * (~100 frames/s). Call this on every service pass. */
  uint8_t clearErrorInterrupts();

  uint8_t txErrorCount();
  uint8_t rxErrorCount();
  uint8_t errorFlags();

  /* CANSTAT >> 5: 0=normal 1=sleep 2=loopback 3=listen-only 4=config */
  uint8_t mode();

  /* -------------------------------------------------------------------------
   *  TRANSMIT
   *
   *  The controller is put in ONE-SHOT mode, which is not the obvious choice
   *  and is the important one. Left to itself an MCP2515 retries a frame that
   *  nobody acknowledges forever, and each failed attempt adds 8 to the
   *  transmit error counter: at 250 kbit/s a frame sent to an ECU that is not
   *  there drives TEC from 0 to 255 in about 30 ms and the controller goes
   *  BUS-OFF - which stops it receiving too. A logger that goes deaf because
   *  someone pressed Send on a disconnected bus is a worse logger than one
   *  that cannot send at all.
   *
   *  One-shot attempts the frame exactly once, so TEC moves by 8 and the
   *  failure is reported instead of escalating. Arbitration lost is retried in
   *  software a bounded number of times, because on a busy bus losing
   *  arbitration is normal and is not a failure.
   * ---------------------------------------------------------------------- */
  enum TxResult : uint8_t {
    TX_OK = 0,        /* transmitted and acknowledged by at least one node   */
    TX_NO_ACK,        /* nothing on the bus acknowledged it                  */
    TX_ARB_LOST,      /* still losing arbitration after every attempt        */
    TX_ABORTED,       /* the controller gave up on it                        */
    TX_TIMEOUT,       /* TXREQ never cleared - the controller is wedged      */
    TX_BUSY,          /* the transmit buffer still holds an earlier frame    */
    TX_NOT_LISTENING, /* listen-only or configuration mode: cannot drive     */
    TX_BAD_FRAME      /* identifier or length out of range                   */
  };

  /* ---- WHILE A TRANSMIT IS WAITING, SOMEBODY MUST STILL BE RECEIVING -----
   *
   * sendFrame() waits for the controller to finish with the frame, and that
   * wait is bounded at 200 x 100 us PER ATTEMPT - up to 20 ms, and up to 60 ms
   * across three attempts when arbitration keeps being lost. It runs in the
   * CAN task, which is the only task allowed to touch these chips, so for the
   * whole of that wait NOTHING IS DRAINING THE RECEIVE BUFFERS.
   *
   * An MCP2515 holds two frames. At 250 kbit/s a third arrives about 5.8 ms
   * after the first on a bus running 343 frames/s, so a single 20 ms wait is
   * three lost frames - reported as a controller overflow, with no hint that a
   * transmit caused it. The old single-bus firmware never showed this because
   * it did all of its transmitting before attachInterrupt() and before the
   * recording started; this one brings a CANopen node up a second INTO the
   * recording, and pays for it in dropped frames.
   *
   * The hook is called between register polls inside that wait - never inside
   * an SPI transaction - and is expected to drain every controller. It is
   * static because it belongs to the bus, not to one chip: a transmit on CAN1
   * must not stall CAN2 either.
   *
   * Set it once at start-up. Passing nullptr restores the plain wait, which is
   * what the host tests use. */
  typedef void (*BusyHook)(void *ctx);
  static void setBusyHook(BusyHook hook, void *ctx);
  /* Runs the hook once, re-entrancy guarded. Called from the send path
   * after every lost arbitration and after the send itself, so a Send
   * never costs a received frame. */
  static void serviceBusy();

  /* Sends one frame and waits for the controller to finish with it. Blocks for
   * at most a few milliseconds - it is called from the CAN task, which is the
   * only task allowed to touch this chip. See setBusyHook() above: without a
   * hook installed that wait is time in which no frame is being received.
   *
   * `tecDelta`, when given, receives the change in the transmit error counter,
   * which is the evidence behind a TX_NO_ACK: an unacknowledged frame moves it
   * by 8, a successful one by -1. */
  TxResult sendFrame(const CanFrame &f, uint8_t attempts = 3,
                     int16_t *tecDelta = nullptr);

  /* True when the controller is in a mode that can drive the bus at all. */
  bool canTransmit();

private:
  SPIClass  &_spi;
  int8_t     _cs;
  SPISettings _cfg;

  /* Set at the end of begin(): from then on xfer() drives the SPI block's
   * registers directly from IRAM (see xfer in mcp2515.cpp). */
  bool       _fast = false;

  inline void select()   { digitalWrite(_cs, LOW);  }
  inline void deselect() { digitalWrite(_cs, HIGH); }

  /* One SPI transaction, clocked as a single block. Every register access and
   * both frame paths go through this - see the comment in mcp2515.cpp for why
   * a byte-at-a-time version does not meet the deadline with two controllers
   * sharing the bus. `rx` must be as long as `tx`. */
  void    xfer(const uint8_t *tx, uint8_t *rx, size_t n);

  void    reset();
  void    abortTx();
  uint8_t readReg(uint8_t addr);
  void    writeReg(uint8_t addr, uint8_t val);
  void    modifyReg(uint8_t addr, uint8_t mask, uint8_t val);
  uint8_t readStatus();
  bool    setMode(uint8_t mode);
  bool    setBitrate(uint16_t kbps, uint8_t crystalMHz);
};
