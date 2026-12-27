/* ============================================================================
 *  config.h - compile-time configuration
 *
 *  Everything a user normally changes lives here or in two files on the SD
 *  card:
 *
 *      /frames.dbc   the frame map for CAN1 (optional - without it the logger
 *                    records raw payload bytes and decodes nothing)
 *      /frames2.dbc  the frame map for CAN2, kept separate because the same
 *                    identifier routinely means different things on two buses
 *      /config.txt   Wi-Fi credentials and hostname
 *
 *  Nothing below is specific to any particular bus. The defaults describe two
 *  plain 250 kbit/s classical CAN networks and a stock ESP32 DevKit v1.
 * ==========================================================================*/
#pragma once

#include <Arduino.h>

/* ---------------------------------------------------------------------------
 *  1. PIN MAP  (ESP32 DevKit v1)
 *
 *   MCP2515 #1 - CAN1           ESP32            SD card module      ESP32
 *   -----------------           -----            --------------      -----
 *     VCC ....................  3V3                VCC ............. 5V (VIN)
 *     GND ....................  GND                GND ............. GND
 *     CS  ....................  D22                CS  ............. D4
 *     INT ....................  D21                SCK ............. D14
 *     SCK ....................  D18  (VSPI)        MISO ............ D27
 *     MISO ...................  D19                MOSI ............ D13
 *     MOSI ...................  D23                                  (HSPI)
 *
 *   MCP2515 #2 - CAN2           ESP32
 *   -----------------           -----
 *     VCC ....................  3V3
 *     GND ....................  GND
 *     CS  ....................  D5
 *     INT ....................  D17   <- silkscreened TX2 on a DevKit v1
 *     SCK ....................  D18  (VSPI, shared)
 *     MISO ...................  D19  (shared)
 *     MOSI ...................  D23  (shared)
 *
 *  BOTH CONTROLLERS SHARE ONE SPI BUS, and that is fine: MISO tri-states while
 *  CS is high, so only CS and INT have to be unique. They are also driven from
 *  ONE task, which is what keeps it fine - two tasks would contend for the
 *  bus mutex on the one path that has a hard deadline. See app.cpp.
 *
 *  The SD card is on a SECOND, INDEPENDENT SPI BUS on purpose: it is written
 *  from a lower-priority task, and sharing one bus would serialise them - a
 *  32 KB SD write would stall CAN reads for milliseconds, which at thousands
 *  of frames a second is measured in lost frames.
 *
 *  D22 and D21 are the ESP32's default I2C pins, unused in this project.
 *  Neither is a strapping pin, and unlike GPIO16/17 neither is taken by PSRAM
 *  on a WROVER module - which is why CAN1 lives there rather than on D16.
 * -------------------------------------------------------------------------*/
#define PIN_CAN1_CS     22
#define PIN_CAN1_INT    21

#define PIN_CAN2_CS     5
#define PIN_CAN2_INT    17

/* Shared by both controllers. */
#define PIN_CAN_SCK     18
#define PIN_CAN_MISO    19
#define PIN_CAN_MOSI    23

#define PIN_SD_CS       4
#define PIN_SD_SCK      14
#define PIN_SD_MISO     27
#define PIN_SD_MOSI     13

/* Optional LED mirroring the recording state (blink = recording, fast blink =
 * fault). Set to -1 to disable. GPIO2 is the on-board LED of most DevKit v1s.
 *
 * CAUTION - GPIO2 is an ESP32 STRAPPING PIN. It must be LOW or floating at
 * reset for the chip to enter download mode. The on-board LED wiring
 * (GPIO2 -> resistor -> LED -> GND) is fine and even helps. An EXTERNAL LED
 * wired active-low (3V3 -> resistor -> LED -> GPIO2) holds GPIO2 HIGH and makes
 * the board impossible to flash - esptool reports "Wrong boot mode detected".
 * Rewire it active-high, or set this to -1; nothing depends on it.
 *
 * The only other strapping pin in this map is GPIO5 (PIN_CAN2_CS), which must be
 * HIGH at reset - an MCP2515 chip-select idles high, so that matches.
 *
 * One more board quirk, because it costs people an hour: many DevKit v1s have
 * NO PIN MARKED D17. That board labels UART2 by function - the pin silkscreened
 * TX2 is GPIO17 and RX2 is GPIO16. CAN2's INT goes to TX2. USB upload and the
 * serial monitor run on UART0 and are unaffected. */
#define PIN_STATUS_LED  2

/* ---------------------------------------------------------------------------
 *  2. CAN BUSES
 *
 *  Every setting here is PER BUS. That is not symmetry for its own sake: two
 *  buses on one machine routinely run at different bit rates, and two MCP2515
 *  modules out of the same order routinely carry different crystals.
 * -------------------------------------------------------------------------*/
#define CAN_BUSES           2       /* fixed by the pin map above            */

#ifndef CAN1_BITRATE_KBPS
#define CAN1_BITRATE_KBPS   250     /* 100, 125, 250, 500 or 1000            */
#endif
#define CAN2_BITRATE_KBPS   500

/* Crystal soldered on EACH MCP2515 board - check them separately. The common
 * blue "MCP2515 + TJA1050" modules ship with 8 MHz; some clones use 16 MHz.
 * If a bus reports "no CAN traffic" but is alive, this is the first thing to
 * change, and it is the first thing to change for THAT bus only. */
#define CAN1_CRYSTAL_MHZ    8       /* 8 or 16 */
#define CAN2_CRYSTAL_MHZ    8

/* Find this bus's bit rate and crystal at boot instead of trusting the two
 * settings above.
 *
 *  1 = listen at each (bit rate, crystal) pair the driver has timings for and
 *      keep the first one that decodes real frames. The pair configured above
 *      is tried FIRST, so a correct config.h costs one window and usually far
 *      less - a busy bus answers in a few milliseconds.
 *  0 = use the settings above, unconditionally.
 *
 * Detection is done in LISTEN-ONLY mode whatever CANn_LISTEN_ONLY says: a
 * wrong bit rate on a live bus would otherwise make this logger flood it with
 * error frames while it guesses, which is exactly the damage a diagnostic tool
 * must not do. It also needs TRAFFIC - a quiet bus is indistinguishable from a
 * wrong bit rate, and on a quiet bus detection fails and the settings above
 * are used. That is the whole failure mode: it never leaves the bus
 * unconfigured.
 *
 * WHAT IT CAN GET WRONG. A crystal and a bit rate multiply: the registers for
 * 250 kbit/s on an 8 MHz module produce 500 kbit/s on a 16 MHz one. Both
 * decode the same wire perfectly, so detection cannot tell them apart, and it
 * would report the pair it happened to try first. It therefore sweeps the
 * crystal set HERE first and only then the other one - which means a correct
 * CANn_CRYSTAL_MHZ above gives a correct bit rate in the log, and a wrong one
 * still gets you a working bus with a warning that the reported rate is scaled
 * by the same factor. If the reported rate is not the rate you expect, the
 * crystal setting is what to fix.
 *
 * The cost is boot time: worst case (nothing on the bus) is every pair tried
 * for CAN_AUTODETECT_MS, about 3 s per bus. Nothing is recorded during that
 * time - detection runs before the reader task exists and the frames it hears
 * are thrown away. */
#define CAN1_AUTODETECT     0
#define CAN2_AUTODETECT     0

/* How long to listen at each candidate pair, and how many frames have to
 * decode before it counts as the answer.
 *
 * Two frames, not one: at a wrong bit rate the CRC check makes a whole valid
 * frame essentially impossible, but "essentially" is not "never", and a single
 * fluke would otherwise pick the wrong rate for the entire recording.
 *
 * 300 ms therefore needs a bus carrying roughly 7 frames/s or better to be
 * detectable, which covers any machine with a running controller on it. Raise
 * it for a bus that only speaks when spoken to; that multiplies the worst-case
 * boot delay above by the same factor. */
#define CAN_AUTODETECT_MS   300
#define CAN_AUTODETECT_FRAMES 2

/* 0 = normal mode: the logger acknowledges frames, which is what you want when
 *     it is the only other node on the bus (otherwise the talker goes
 *     error-passive and eventually bus-off).
 * 1 = listen-only: fully passive, never drives the bus. Correct when another
 *     node is already acknowledging, and the safe choice on a live machine.
 * Independent per bus, because the two buses are often not in the same state:
 * a diagnostic bus you may drive, a live powertrain bus you may not. */
#ifndef CAN1_LISTEN_ONLY
#define CAN1_LISTEN_ONLY    0
#endif
#define CAN2_LISTEN_ONLY    1       /* never ACK or send error frames on this bus */

/* Set to 0 to run this firmware on single-bus hardware - the second controller
 * is never probed, no interrupt is attached to PIN_CAN2_INT, and the CSV still
 * carries its bus column (always 1). Useful for a board that has not been
 * rewired yet, and the control case when measuring what the second bus costs.
 *
 * Guarded, because the experiment builds set it from platformio: with no second
 * module fitted, probing it costs a boot-time timeout and a permanent WARN on
 * every status line. */
#ifndef CAN2_ENABLED
#define CAN2_ENABLED        1
#endif

/* SPI clock for both MCP2515s. The datasheet allows 10 MHz; at 10 MHz a full
 * frame read is ~13 us of clock, and the driver issues it as one block
 * transfer so the per-byte call overhead does not multiply that. See the
 * timing note at the top of mcp2515.cpp - with two controllers on one bus
 * this is the difference between meeting the deadline and missing it. */
#define CAN_SPI_HZ          10000000UL

/* ---------------------------------------------------------------------------
 *  3. FRAME MAP  (the DBC file)
 *
 *  If this file exists on the SD card it is parsed at boot and every frame it
 *  describes is decoded into named signals in physical units. If it is absent
 *  the logger still records everything, as raw payload bytes - no frame is ever
 *  dropped for being unrecognised.
 *
 *  See examples/example.dbc and the README for the supported subset.
 * -------------------------------------------------------------------------*/
/* One map per bus. They are separate files rather than one shared map because
 * the same identifier routinely means two different things on two buses - a
 * shared map would decode bus 2 with bus 1's meanings and be confidently,
 * silently wrong, which is the worst failure a logger has.
 *
 * Either file may be absent. That bus then records raw payload bytes, exactly
 * as a logger with no map at all does. */
/* Overridable from the build so a diagnostic binary can pin itself to one map
 * file and the card never has to be swapped between runs. See the experiment
 * matrix in section 16 and EXPERIMENTS.md: every map lives on the card at once
 * under its own name, and the build - not the operator - decides which one is
 * loaded. That removes the one mistake that would invalidate the whole
 * session, which is running two experiments against the same file by
 * accident. */
#ifndef DBC_PATH
#define DBC_PATH            "/frames.dbc"
#endif
#ifndef DBC2_PATH
#define DBC2_PATH           "/frames2.dbc"
#endif

/* A frame map uploaded from the web app lands here first and is renamed over
 * its DBC path only once the whole file has arrived. A dropped Wi-Fi connection
 * halfway through an upload then costs you the upload, not the map you were
 * already using. */
#define DBC_TMP_PATH        "/frames.tmp"
#define DBC2_TMP_PATH       "/frames2.tmp"

/* CEILINGS on the frame map, not its size.
 *
 * The tables are counted from the file and allocated to fit it (see dbc.h), so
 * a twenty-signal bus costs two kilobytes and only a genuinely large file gets
 * anywhere near these. They exist so a corrupt or hostile file cannot ask for
 * a gigabyte, and so the arithmetic stays in uint16_t.
 *
 * They were 64 / 256 / 128 and FIXED, which cost real data: a field recording
 * of a 104-message, 707-signal steering bus decoded the first 256 signals and
 * wrote the other 451 as raw payload, with one line in the CSV header to say
 * so. Nothing about the numbers was wrong for the bus they were chosen for -
 * being fixed at all was the problem. */
/* Raised for PSRAM builds: a real vendor DBC runs to ~1100 messages and
 * ~8400 signals, and the old 256/1024 turned that into a 12 % map before
 * the heap arithmetic below even got a say. These are still only CEILINGS -
 * they bound the arithmetic and stop a corrupt file asking for a gigabyte.
 * What is actually allocated is fitted to the memory available, so raising
 * them costs a board with no PSRAM nothing at all.
 *
 * The index types set the hard limit: valFirst and muxSignal are int16_t,
 * so signals and value descriptors must stay under 32767. */
/* -D-overridable: experiments/matrix_pin.py caps these to move the
 * table size in one-signal steps without touching the SD card. */
#ifndef DBC_MAX_MESSAGES
#define DBC_MAX_MESSAGES    4096
#endif
/* -D-overridable: experiments/matrix_pin.py caps these to move the
 * table size in one-signal steps without touching the SD card. */
#ifndef DBC_MAX_SIGNALS
#define DBC_MAX_SIGNALS     16384
#endif
#define DBC_MAX_VALDESC     16384

/* Heap the frame map will NOT take, whatever the file asks for.
 *
 * The map is loaded before the radio starts, so an unbounded map could leave
 * the Wi-Fi stack with nothing and take the web app down to decode a few more
 * signals - the wrong trade in both directions. When the file needs more than
 * the budget allows, the request is scaled down proportionally and the load
 * reports what it kept, which is the same "map did not fit" path that has
 * always existed.
 *
 * RECALIBRATED, and the old value must not come back. 90000 was chosen against
 * ESP.getFreeHeap(), which counts the ~41 KB of 32-bit-only IRAM that no map
 * table can ever be allocated from (UPSTREAM_BUGS.md #17). Once the gauge was
 * corrected to MALLOC_CAP_8BIT the real free heap at this point turned out to
 * be 76696 bytes, not 124508 - so `free - 90000` underflowed to ZERO and every
 * map on every bus was scaled to nothing:
 *
 *     W frame map wants 18 KB but only 0 KB of internal heap is free
 *     W CAN2: /frames2_v1.dbc has no BO_ messages - recording raw payload bytes
 *
 * which is a dashboard with the right panels and no values in any of them.
 * Twenty runs of the second matrix were lost to it.
 *
 * The new figure is derived, not guessed. Measured on this board, with no map
 * loaded, both numbers MALLOC_CAP_8BIT:
 *
 *     free after Wi-Fi, before the maps   76696      <- the budget is taken here
 *     free once the server is up          54108      <- what is left at ready
 *     ---------------------------------------------
 *     the rest of boot still needs        22588
 *
 * plus the web server's working set - the 4 KB /api/status buffer, the 2 KB
 * page slices, and the lwIP pbufs behind them - call it 16 KB. So
 *
 *     22588 + 16000 = 38588  ->  40000
 *
 * Deliberately on the permissive side: exceeding it is not a failure, it fits
 * the map down and says so, and the experiment matrix exists to find where the
 * real ceiling is rather than have this constant assert one. */
#ifndef DBC_HEAP_RESERVE
#define DBC_HEAP_RESERVE    40000UL
#endif

/* Wall-clock ceiling on sending one response, in milliseconds.
 *
 * connected() is not enough on its own. A client that ABANDONS a request
 * without closing its socket - which is what every HTTP timeout on the far end
 * does - still reads as connected, while it has stopped draining the window.
 * WiFiClient::write() answers that by retrying ten times with a one-second
 * select() each, so a single 2 KB slice can take ten seconds and the 169 KB
 * page is 83 slices.
 *
 * That is not theoretical. Runs 6, 7, 9 and 10 of the second matrix each
 * reported `appLoop 0/s` - the loop task blocked inside one send for the rest
 * of the run - while the board went on recording at 350 frames/s. With
 * handleClient() never called again, nothing accepted new connections, and a
 * bare TCP connect to port 80 was REFUSED for the remaining two minutes. From
 * the outside that is indistinguishable from a crash; the board had not
 * crashed.
 *
 * A deadline catches both the closed client and the silent one, and it has to
 * sit above every send that really succeeds and below anything that would cost
 * the run. Measured, host side, across the matrices:
 *
 *     the 169 KB page, laptop on the same network    1389 - 3924 ms
 *     /api/dash                                        28 -   55 ms
 *     /api/signals?bus=2, 14 KB                              204 ms
 *
 * 12000 is three times the slowest page that ever arrived, so a genuinely slow
 * but real client still finishes, while a dead one costs twelve seconds
 * instead of the 830 the retry budget allows. After it fires the socket is
 * closed and the next request is served normally - the cost is bounded per
 * request, not per run.
 *
 * Deliberately LONGER than the experiment harness's own 8 s timeout: the host
 * should be the one to give up on a slow response, and the board's deadline is
 * the backstop for when the host has already gone. */
/*  WEB_SEND_MAX_MS - how long one page send may block the server.
 *
 *  WAS 12000, AND THAT WAS BACKWARDS. The Arduino WebServer serves ONE client
 *  at a time, so this is not just a limit on the page - it is how long every
 *  OTHER request waits. Traced during a collapse:
 *
 *      page trace  80 KB in 12002 ms: 13:7K 371:7K 424:1K 1088:1K
 *      page trace  74 KB in 12087 ms:  8:7K 968:7K 1324:7K 1985:1K
 *
 *  A stalled send held the server for twelve seconds while a healthy one takes
 *  630. The probe's own timeout is EIGHT seconds, and a browser's is similar -
 *  so every request arriving in that window times out by construction,
 *  /api/dash included, and the dashboard reads as dead. Then the next page
 *  request stalls the same way and it never recovers.
 *
 *  4000 is under any sane client timeout, so the server gives up before the
 *  client does and the queue drains. A page that cannot be sent in four
 *  seconds was not going to arrive: the healthy case is 630 ms. */
#define WEB_SEND_MAX_MS     4000UL

/*  WEB_PAGE_SLICE / WEB_PAGE_SLICE_PAUSE_MS - how hard the page is pushed.
 *
 *  Serving the 169 KB dashboard is what kills the dashboard. Across 12 runs
 *  where the web server died, the FIRST request to fail was GET / in nine of
 *  them, and the deaths fall twenty seconds apart - exactly the interval at
 *  which the probe re-requests it. If death struck at a random moment the
 *  first casualty would be /api/dash about 70% of the time, because that is
 *  70% of all requests. It is not.
 *
 *  The mechanism: each slice handed to the client becomes a dynamic TX buffer
 *  in the Wi-Fi driver, and each of those is the same ~2.3 KB allocation an
 *  inbound connection needs (MEM_CONN_BYTES). Pushed flat out, a dozen are
 *  outstanding at once and the largest free block falls from 40 KB to 2 KB -
 *  at which point the next SYN is dropped rather than refused, and the client
 *  sits through its 1-2-4 second retransmission ladder and times out at 8 s.
 *
 *  A pause between slices lets the radio drain instead of queueing. It costs
 *  the page load, not the recording: 83 slices at 1 ms is 83 ms on a transfer
 *  that already takes 700.
 *
 *  0 = the original behaviour, delay(0) only. */
#ifndef WEB_PAGE_SLICE
#define WEB_PAGE_SLICE          2048
#endif
/*  WEB_ABORT_ON_ABANDON - discard a page nobody is reading, rather than
 *  keeping it queued.
 *
 *  THE SINGLE MOST IMPORTANT SETTING IN THIS FILE FOR THE DASHBOARD.
 *
 *  When a client abandons a 169 KB page - it times out at 8 s, the board is
 *  busy and the send takes longer - lwIP keeps the unsent remainder queued and
 *  retransmits it with exponential backoff for minutes. Those buffers come
 *  from the same pool an inbound TCP connection takes its 2308 bytes from, so
 *  the board cannot accept anything else. Every later request then times out
 *  the same way and strands more, and the dashboard never comes back.
 *
 *  Two runs of one identical configuration, twenty minutes apart, differing
 *  only in whether the FIRST page load happened to complete:
 *
 *      survived   GET / answered in 685 ms; heap 25K -> 16K, flat for 10 min
 *      died       GET / abandoned at 8018 ms; heap 22K -> 2K, flat for 10 min
 *                 and 4.8% of requests served against 100%
 *
 *  SO_LINGER with a zero timeout makes the close a RST: the queue is dropped
 *  and the memory returns at once. Nothing is lost - the response had already
 *  been abandoned.
 *
 *  0 restores the old behaviour, for A/B only. */
/*  WEB_PAGE_MIN_BLOCK - the largest free block below which the dashboard page
 *  is refused with a 503 rather than sent.
 *
 *  The page is 169 KB and costs tens of kilobytes of Wi-Fi and lwIP buffers
 *  while it is in flight, out of the same pool an inbound connection needs.
 *  Starting that send without the room to finish it is what turns a working
 *  board into one that accepts no connections at all, permanently - measured
 *  in two runs of one identical configuration, twenty minutes apart:
 *
 *      survived   page answered in  685 ms; largest block 25K -> 16K, flat
 *      died       page abandoned at 8018 ms; 22K ->  2K, flat for ten minutes
 *
 *  Whether the send is starved depends on what the SD writer is doing at that
 *  instant, which no .dbc file can predict. Refusing cheaply removes the bet:
 *  a 503 leaves the board exactly as it was and the browser retries.
 *
 *  12288 sits between the two states - a healthy board in the marginal band
 *  holds 16 KB steady, a starved one 1-2 KB - so this cannot fire on a board
 *  that would have served the page successfully. */
/*  WEB_PAGE_TRACE - record the largest free block DURING a page send.
 *
 *  Every threshold tried so far has been checked before the send starts, and
 *  none of them works, because the block still reads 22-25 KB at that moment
 *  on a board that is about to collapse to 2 KB. The collapse happens inside
 *  the send loop, and nothing so far has watched it happen.
 *
 *  This samples every eighth slice into a small array - never a log line
 *  inside the loop, which would cost more than it measures - and prints one
 *  line afterwards:
 *
 *      page trace 169 KB in 690 ms: 0:25K 40:24K 88:23K ... 660:16K
 *
 *  Diagnostic only. Off in normal builds. */
/*  WEB_SEND_SLICE_TIMEOUT_MS - how long ONE write of the page may block.
 *
 *  Without this, WEB_SEND_MAX_MS cannot be enforced. The deadline is checked
 *  between slices, and WiFiClient::write() answers a full send buffer by
 *  retrying ten times with a one-second select() each - so a single slice can
 *  block for ten seconds and the deadline is never consulted. Traced:
 *
 *      page trace 165 KB in  1386 ms     healthy
 *      page trace  18 KB in 21006 ms     one stalled slice, 12 s deadline
 *
 *  The server handles one client at a time, so that is twenty-one seconds in
 *  which no other request is answered. The probe gives up after eight, a
 *  browser sooner. That is the whole of what "the dashboard is dead" has meant.
 *
 *  500 ms is generous: a healthy page completes in 630 ms end to end.
 *  0 leaves the socket as the core sets it, for A/B only. */
/*  BUNDLE_PATH - one file on the card carrying the whole setup.
 *
 *  /frames.dbc, /frames2.dbc and /dash.cfg have to agree with each other: the
 *  layout names signals as "Message.Signal", so a map whose names were
 *  shortened, paired with a layout that was not, comes up as a dashboard full
 *  of "unknown". tools/make_bundle.py packs all three plus the DBC_NAME_MAX
 *  they were prepared for, and the firmware unpacks it at boot.
 *
 *  If a bundle is present it WINS - it is rewritten over the three files on
 *  every boot. The alternative is a card whose files have drifted from the
 *  bundle that made them, which is the failure this removes. Delete it to edit
 *  the files directly again. */
#define BUNDLE_PATH         "/logger.bundle"
#define BUNDLE_TMP_PATH     "/logger.tmp"   /* an upload, until it is complete */
#define BUNDLE_DONE_PATH    "/logger.applied" /* a bundle, once unpacked       */

/*  WEB_PAGE_GZIP - serve the dashboard pre-compressed.
 *
 *  Serving the page is what kills the dashboard. The server handles ONE client
 *  at a time, so a stalled send blocks every other request for as long as it
 *  lasts - traced at 12002 ms and 21006 ms, against clients that give up after
 *  8000. Everything else in that window fails, /api/dash included, and that is
 *  what has read as "the board is dead" throughout.
 *
 *  Four attempts to manage the stall all failed, and all four had the same
 *  shape: they tried to handle a 170 KB transfer better. This makes the
 *  transfer smaller - 170397 bytes to 51989, 3.3x - which shrinks the blocked
 *  window by the same factor.
 *
 *  The bytes are compressed in flash by tools/gen_page_gz.py; the board only
 *  sets a header. run_tests.sh checks the generated header still matches
 *  webpage.cpp, so it cannot go stale.
 *
 *  0 serves the page uncompressed, for A/B only. */
/*  WIFI_STATIC_BUFFERS - who owns the radio's buffers, the driver or the map.
 *
 *  The mechanism behind the dashboard dying is not in this firmware. The
 *  Arduino core overrides the SDK's buffer configuration in WiFiGeneric.cpp:
 *
 *      if (!WiFiGenericClass::useStaticBuffers()) {
 *          cfg.static_rx_buf_num  = 4;    cfg.dynamic_rx_buf_num = 32;
 *          cfg.tx_buf_type        = 1;    cfg.static_tx_buf_num  = 0;
 *          cfg.cache_tx_buf_num   = 4;
 *      }
 *
 *  Dynamic buffers come out of the same heap the DBC tables live in, one per
 *  packet, and Espressif's own documentation says plainly that this is how a
 *  system runs out of memory. So a large frame map does not merely leave the
 *  web server less room - it can leave the RADIO unable to buffer an arriving
 *  packet. The refused allocation is 2308 bytes every time, and a dropped
 *  packet that happens to be an inbound SYN is lost rather than refused: the
 *  client retransmits at 1, 2 and 4 seconds and gives up at 8, while the board
 *  sits at 40% idle answering nothing. See UPSTREAM_BUGS.md #28.
 *
 *  Setting this to 1 calls WiFi.useStaticBuffers(true) before the radio is
 *  first touched, so the block above is skipped and the configuration stays as
 *  WIFI_INIT_CONFIG_DEFAULT() built it from the framework's sdkconfig:
 *
 *                    core's override     sdkconfig default
 *      static rx           4                    8
 *      dynamic rx         32                   32
 *      tx type             1 (dynamic)          0 (STATIC)
 *      static tx           0                    8
 *      cache tx            4                   16
 *
 *  BE CLEAR ABOUT WHAT THIS DOES AND DOES NOT DO. It doubles the static
 *  receive buffers and moves the whole transmit path off the shared heap. It
 *  does NOT reduce dynamic_rx_buf_num: that lives in sdkconfig, which belongs
 *  to the precompiled framework, so changing it means building the framework
 *  from source. This is the largest measure available short of that, and it is
 *  a partial one.
 *
 *  It costs heap up front, at netBegin(), which is BEFORE the frame map is
 *  read - so the map is fitted to what is left rather than competing with the
 *  radio for it later. The boot ladder in the log shows the exact price: watch
 *  "before Wi-Fi" against "after Wi-Fi, before the frame maps".
 *
 *  DO NOT reintroduce the earlier approach of stopping and re-initialising the
 *  driver to set these counts directly. It hangs the board: the core creates
 *  the netifs and registers its event handlers around its own esp_wifi_init()
 *  and tracks that in a private flag, so a teardown from outside leaves it
 *  holding pointers into a driver that no longer exists. setup() never
 *  returns, loop() never runs, and since logService() drains the log queue
 *  from loop() the serial capture is empty - which makes it look like a dead
 *  board rather than a bad call. It cost two experiment runs.
 *
 *  MEASURED ON THIS BOARD, AND THIS IS WHY IT DEFAULTS TO 0.
 *
 *  One boot of each arm, same map, same everything else:
 *
 *                              core's override    useStaticBuffers(true)
 *      block before Wi-Fi          86004                 86004
 *      block after Wi-Fi           73716                 29684
 *      ------------------------------------------------------------
 *      the radio costs             12288              >> 44032 <<
 *
 *  Forty-four kilobytes. The static transmit path alone is eight buffers plus
 *  sixteen cache buffers where the core used none and four, and all of it is
 *  taken at esp_wifi_init() out of the one contiguous region the frame map and
 *  the dashboard both need.
 *
 *  For scale: the whole distance from "no measured run served 10%" (28660) to
 *  "every measured run served everything" (36852) is EIGHT kilobytes. This
 *  spends forty-four to buy four extra static receive buffers. On that boot the
 *  frame map could not be loaded at all - 32772 bytes free against a
 *  DBC_HEAP_RESERVE of 40000 - and the block at ready was 9716.
 *
 *  So the diagnosis in UPSTREAM_BUGS.md #28 stands and the cure does not:
 *  reducing dynamic_rx_buf_num needs CONFIG_ESP32_WIFI_DYNAMIC_RX_BUFFER_NUM,
 *  that lives in the precompiled framework's sdkconfig, and changing it means
 *  building the framework from source. Until that is worth doing, the way to a
 *  dashboard that reliably answers is to keep the block above 36852 by
 *  budgeting the frame map correctly - see DBC_HEAP_RESERVE.
 *
 *  Left in, defaulting to 0, because the measurement is worth keeping and a
 *  board with a small map and no second bus may yet be able to afford it. */
#ifndef WIFI_STATIC_BUFFERS
#define WIFI_STATIC_BUFFERS  0
#endif

#ifndef WEB_PAGE_GZIP
#define WEB_PAGE_GZIP 1
#endif

#ifndef WEB_SEND_SLICE_TIMEOUT_MS
#define WEB_SEND_SLICE_TIMEOUT_MS 500
#endif

#ifndef WEB_PAGE_TRACE
#define WEB_PAGE_TRACE 0
#endif

/* v2.1.51: a second way through. The page is sent if the largest block is
 * >= WEB_PAGE_MIN_BLOCK (unchanged, 12 KB) OR, failing that, if the largest
 * block is >= WEB_PAGE_FRAG_BLOCK (4 KB) and the total free is >= 24 KB.
 *
 * Why: the heap does not always heal. After file switches and a low-memory
 * pause at full bus load the board sat at 29 KB free with a 9.7 KB largest
 * block, flat, with no browser connected - and refused the page to everyone
 * until reboot. The page goes out in 2 KB slices and the network buffers are
 * ~1.6 KB each, so with that much free in total it does not need one big block
 * (bench: 30 KB free -> six pages in a row, 0.6-0.9 s each).
 *
 * Why not just the second rule: with a browser already polling at full bus
 * load the board idles at ~23 KB free with a 14 KB block - the old rule serves
 * that, the total rule alone refused it. And why the total floor: a page sent
 * at ~21 KB free (8 KB held by a test hook) took the network stack down until
 * reset. */
#ifndef WEB_PAGE_MIN_BLOCK
#define WEB_PAGE_MIN_BLOCK  12288UL
#endif
#ifndef WEB_PAGE_FRAG_BLOCK
#define WEB_PAGE_FRAG_BLOCK 4096UL
#endif
#ifndef WEB_PAGE_MIN_FREE
#define WEB_PAGE_MIN_FREE   24576UL
#endif

#ifndef WEB_ABORT_ON_ABANDON
#define WEB_ABORT_ON_ABANDON 1
#endif

#ifndef WEB_PAGE_SLICE_PAUSE_MS
#define WEB_PAGE_SLICE_PAUSE_MS 0
#endif

/* Sample the heap between page slices? 0 = once per page, 1 = once per slice.
 *
 * THIS IS INSTRUMENTATION THAT BECAME THE BUG. handleRoot() called memSample()
 * after every 2 KB slice - 83 times for the 169 KB page - to catch the heap
 * trough in the middle of the biggest thing this firmware puts on a socket.
 *
 * memSample() calls heap_caps_get_largest_free_block(), which per the IDF docs
 * "calls multi_heap_info() on all heaps": it WALKS EVERY BLOCK in the heap,
 * under the heap's portMUX spinlock, which disables interrupts on that core
 * for the duration. Doing that 83 times in the ~700 ms a page takes holds the
 * CAN interrupt off long enough for both of the MCP2515's receive buffers to
 * fill - 5.7 ms at 350 frames/s - and the frames in them are gone.
 *
 * The evidence, from the 14-run CAN1 sweep. Every loss event lines up with a
 * page load, and the worse the heap looks the better, the more is lost:
 *
 *     run  largest block  page send    frames lost
 *      1        36852     1063-2747ms       0
 *     14        34804      721-1697ms      12
 *     13        47092       680- 845ms     54
 *
 * which is backwards until you see the mechanism: MORE free memory means MORE
 * free blocks to walk, so a longer interrupts-off window each time. Run 13,
 * the healthiest heap in the matrix, lost the most frames in it.
 *
 * The second-by-second counters say the same thing. In the second a page is
 * served, CAN1 reports `rx=310/s irq=262/s` against a steady 350/350 - 88
 * interrupts that never arrived. Not a wedged INT line (that reads irq=0 and
 * rx=100, the 20 ms poll rate); interrupts simply held off too long.
 *
 * 0 is the default because a recording that loses frames is worth less than
 * any diagnostic. The heap is still sampled once before the page and once
 * after, which brackets the trough without standing in the interrupt's way.
 * Set to 1 only to reproduce the fault. */
#ifndef WEB_HEAP_SAMPLE_PER_CHUNK
#define WEB_HEAP_SAMPLE_PER_CHUNK 0
#endif

/* Lines read from a DBC before the loader decides the file is not one.
 * 20000 was under a real vendor file: ~1100 BO_ plus ~8400 SG_ plus VAL_,
 * CM_ and BA_ lines runs well past it, and the tail was silently dropped
 * in BOTH passes - so the map was short and the count that sized it was
 * short by the same amount, which hid the truncation. */
#define DBC_MAX_LINES       200000UL
/* Nodes named in BU_. Kept because a DBC says who TRANSMITS each message, and
 * that is the only thing in the file that separates "a reading to watch" from
 * "a command to send". Names are stored once and referenced by index, so this
 * is a fixed table and the only one left in static memory - 32 names is a
 * kilobyte. Eight was not enough: a real J1939 steering bus named 24. */
#define DBC_MAX_NODES       32

/* ---------------------------------------------------------------------------
 *  4. CANopen
 *
 *  An optional framing layer for buses that speak CANopen. It does NOT need a
 *  node map: the COB-ID itself carries the function code and the node ID, so
 *  0x18C is decoded as "TPDO1 from node 12" on any network.
 *
 *  It only ever fills in what the DBC did not: a frame described by the DBC is
 *  decoded from the DBC, always. Turn it off for a plain CAN bus so that
 *  unknown identifiers stay plain hex instead of being labelled with CANopen
 *  names that mean nothing there.
 * -------------------------------------------------------------------------*/
#define CANOPEN_DECODE      0       /* 1 = label unknown ids CANopen-style   */

/* ---------------------------------------------------------------------------
 *  5. CSV OUTPUT
 * -------------------------------------------------------------------------*/
/* Repeat the raw payload bytes on the first row of every decoded frame. Costs
 * ~17 bytes per frame and makes the CSV independently re-decodable later, which
 * is worth it when a factor or a start bit in the DBC is still in doubt. Rows
 * for frames that could not be decoded always carry the raw bytes regardless. */
#ifndef CSV_INCLUDE_RAW
#define CSV_INCLUDE_RAW     0       /* 1 = every decoded frame also keeps its
                                     * full payload, at the cost of a column
                                     * on every row */
#endif

/* ---------------------------------------------------------------------------
 *  6. SD CARD / STORAGE
 * -------------------------------------------------------------------------*/
/* Starting point only. Most micro-SD breakout boards carry a 3V3 regulator and
 * level shifters and want 5V on VCC - the ESP32's VIN pin - even though the SPI
 * lines themselves are 3V3. Wired to 3V3 they often brown out under a write and
 * look exactly like a missing card.
 *
 * recorderBeginSD() falls back to 10, 4 and 1 MHz if the card will not mount at
 * this speed, because breadboard jumpers and cheap adapters frequently will not
 * carry 20 MHz and the failure is indistinguishable from "no card". */
/* 10 MHz from v2.1.10. At 20 MHz the trailer board had recovered write
 * failures during recordings (one in 157.csv, 2026-12-18; the 129.csv stall
 * before it). Its MISO is on GPIO 27, through the GPIO matrix rather than
 * the HSPI IOMUX pin, which costs input timing margin, and this card is
 * already known to need several tries to start after a USB flash - both say
 * the link has little margin. 10 MHz still moves ~1 MB/s, about 15x what
 * the bus needs; the price is CPU on core 1, which the System health tile
 * shows. */
#define SD_SPI_HZ           10000000UL

/* CSV rows accumulate in RAM and are handed to the card one full block at a
 * time. 32 KB / ~45 bytes per row = ~700 rows of data per write.
 *
 * Raised from 8 KB for the second bus. SD cards are far more efficient with
 * large writes - the erase-block and wear-levelling work is per write, not per
 * byte - and two busy buses can ask for several hundred kilobytes a second,
 * which is the regime where that stops being a nicety.
 *
 * Back down to 16 KB in v2.1.1. This buffer is static DRAM taken straight out
 * of the heap the radio lives on, and at 32 KB the web UI started every
 * recording already in the marginal band (largest block ~35 KB at boot, ~10 KB
 * after 10 minutes of recording, then allocFail and the board fell off Wi-Fi
 * at minute 13 - OTA unreachable with it). The card is synced every second
 * anyway (SD_SYNC_INTERVAL_MS), so at one bus's ~55 KB/s a 32 KB block was
 * rarely full before it was flushed; 16 KB costs about one extra write a
 * second. Raise it only after measuring heap with both buses live.
 *
 * 8 KB from v2.1.19. 166.csv (2026-12-18) ran with ~34 KB free and a 6-second
 * Wi-Fi outage at 01:41 took 27 KB of it for the radio and TCP backlog: the
 * largest block fell to 2.3 KB and five inbound connections were refused.
 * Halving this buffer gives that 8 KB back permanently. One bus fills 8 KB
 * about nine times a second, ~11 ms per write at 10 MHz - the profile line's
 * "flush/s" shows it. CAN2 live at full rate would want this revisited. */
#ifndef SD_BLOCK_BYTES
#define SD_BLOCK_BYTES      8192
#endif

/* ---- surviving a sudden power cut --------------------------------------
 *
 *  Two different things have to reach the card, and only the second one makes
 *  a recording readable again:
 *
 *    1. the rows still sitting in the RAM block buffer  -> flushBuffer()
 *    2. the FAT and the directory entry, which is what records the file's new
 *       LENGTH. Bytes handed to write() may already be on the card, but until
 *       the metadata is synced the file still reports its old size and a
 *       remount truncates everything written since -> File::flush()
 *
 *  So this interval, not SD_BLOCK_BYTES, is what actually bounds the damage:
 *  an unannounced power loss costs up to this many ms of data.
 *
 *  A sync rewrites 2-3 sectors. At 1 Hz that is well under 1 % duty and the
 *  frame queue absorbs it completely, so 1000 ms is a much better default than
 *  the 5000 ms it is tempting to pick. Below ~250 ms it starts to cost real
 *  bandwidth and card wear for very little extra safety - use the power-fail
 *  input below instead if you need a hard guarantee. */
/* How long after a recording starts before the health counters are taken
 * seriously.
 *
 * The bus is already running when the file opens. The controllers have been
 * receiving since `CAN1 bus open`, the queue has been filling, and the first
 * SD writes are the slowest ones the card will ever do - so the first few
 * hundred milliseconds routinely produce a handful of dropped frames and a
 * drain time that no later pass comes near. Those are startup, not a fault,
 * and leaving them in the high-water marks means `lost 7` and `drain 914 us`
 * follow the recording forever and train you to ignore both.
 *
 * Nothing is hidden: at the end of this window the startup figures are logged
 * live, and written again into the closing summary in the .log, so they are
 * attributed rather than discarded. The live counters then restart from zero so
 * that anything they report afterwards happened during steady running.
 * Set to 0 to count from the first frame, as it did before. */
#define REC_SETTLE_MS       500

#define SD_SYNC_INTERVAL_MS 1000

/* A CSV file is closed and the recording continues in the next number once it
 * holds this many bytes. The card is FAT32, which cannot hold a file of 4 GiB
 * or more (4,294,967,295 bytes is the hard ceiling), and the logger's file
 * system has no exFAT. 188.csv reached 3.4 GB in 13.7 h at 350 frames/s, so a
 * long run meets the ceiling in about 16 h. The switch happens inside the
 * running recording - no stop/start, nothing dropped, the .log carries on -
 * with ~290 MB (over an hour) of margin for retries if the new file cannot be
 * created at the first attempt. Overridable for a bench test. */
#ifndef SD_ROLLOVER_BYTES
#define SD_ROLLOVER_BYTES   4000000000ULL
#endif

/* Bench test only: make one CSV write fail once the file reaches this many KB,
 * to prove the recovery in recorder.cpp on a real card. 0 = off. Never ship
 * a build with it on. */
#ifndef SD_FAULT_TEST_AT_KB
#define SD_FAULT_TEST_AT_KB 0
#endif

/* Optional POWER-FAIL INPUT - the only way to lose nothing at all.
 *
 *  Feed the logger from a bulk capacitor behind a diode, and bring a divided
 *  copy of the *upstream* supply into this pin. When the machine's supply
 *  collapses the pin changes state while the capacitor still holds the ESP32
 *  up, and the logger immediately flushes and closes the files.
 *
 *  Sizing: the emergency close needs ~50 ms to be comfortable. Holding 150 mA
 *  for 50 ms across a 5 V -> 3.6 V droop needs C = I*t/dV = 0.15*0.05/1.4
 *  ~= 5400 uF, so a 6800 uF / 10 V electrolytic is a sensible choice.
 *
 *  Set to -1 to disable (default): with no such circuit the pin would float and
 *  fire spuriously. */
#define PIN_POWER_FAIL          -1
#define POWER_FAIL_ACTIVE_LOW    1      /* 1 = supply is good while pin HIGH */

/* ---------------------------------------------------------------------------
 *  7. QUEUES / TASKS
 * -------------------------------------------------------------------------*/
/* Raw frames buffered between the CAN reader task and the decode/write task.
 *
 * 512 * 24 B = 12 KB. Sized against the SD card, not against the bus: a single
 * write on a healthy card is under 5 ms, but the outliers are ~320 ms, and the
 * queue exists entirely to absorb those.
 *
 * This was 2048 (48 KB), sized for two buses at 500 kbit/s and 80 % load -
 * ~6250 frames/s, where 2048 entries is ~330 ms of cover. That is the right
 * arithmetic for a bus nobody has measured yet, and the wrong one to keep once
 * somebody has: on this hardware the reported queue peak is 13-14 entries out
 * of 2048 at a steady 350 frames/s. The other 48 KB was not idle - it was a
 * contiguous block that Wi-Fi needed and could not have, and the radio failed
 * to start because of it.
 *
 * 512 keeps ~340 ms of cover at 1500 frames/s, which is well past anything
 * either bus here produces, and still 35x the observed peak.
 *
 * Check `peak` on the dashboard against this number when CAN2 goes live. It is
 * the number to raise first if `lost` is ever non-zero while `maxWr` shows a
 * long write - but raise it knowing what it costs the radio. Each entry is 24
 * bytes. */
/* -D-overridable: experiments/matrix_alloc.py varies this to hand heap
 * back without touching the frame map. */
/* 256 in v2.1.1 (was 512): hands 6 KB back to the radio. The deepest the
 * queue has been on the trailer bus is 55, during a 144 ms SD write - 256 is
 * still 4.6x that, and ~730 ms of cover at 350 frames/s. */
#ifndef FRAME_QUEUE_LEN
#define FRAME_QUEUE_LEN     512
#endif

/* Log lines buffered between any task and the single SD-owning writer task. */
#define LOG_QUEUE_LEN       48
#define LOG_LINE_CHARS      160

/* Lines of "live" log kept in RAM for the web terminal. Each line is 176
 * bytes of static DRAM; 40 (was 80) hands 7 KB back to the radio and still
 * holds ~13 s of the 3-lines-a-second status output. */
/* Lines of "live" log kept in RAM for the web terminal. 80 -> 24: 2.8 KB
 * back on the heap where 2.3 KB decides whether the dashboard can still
 * accept a connection, and still ~8 s of status lines. */
#define WEB_LOG_LINES       24
/* Lines per /api/log reply. The reply is built in one buffer, and a full ring
 * (since=0, i.e. every fresh page load) needed 7.8 KB at once - the largest
 * single allocation the web server made (memtrace, v2.1.40). The dashboard
 * already continues from the seq it is given, so it now catches up 12 lines
 * a poll (~2.3 KB) instead. */
#define WEB_LOG_MAX_REPLY   12
/* The buffer one /api/log reply is built in, taken once and kept: at most
 * WEB_LOG_MAX_REPLY lines of LOG_LINE_CHARS, with room for escaping. */
#define WEB_LOG_RESERVE     2048

#define TASK_PRIO_CAN       20      /* CAN reader   - must never be starved  */
#define TASK_PRIO_WRITER    10      /* decode + SD                            */
#define TASK_CORE_CAN       1       /* app core; core 0 is left to Wi-Fi      */
#define TASK_CORE_WRITER    1

#define TASK_STACK_CAN      4096
/* 8192 -> 6144 (v2.1.40): memtrace measured 5684 B never used, under a web
 * soak with the recording running; 3.6 KB of margin is left. */
#define TASK_STACK_WRITER   6144
/* Arduino's loopTask (web server + OTA) is 8192 by default; 4780 B of it was
 * never used. 6144 leaves 2.7 KB. */
#define LOOP_TASK_STACK     6144

/* Most Wi-Fi receive buffers allowed out at once. Arduino asks for 32, which
 * lets a burst of incoming packets take ~50 KB of heap; memtrace caught
 * Wi-Fi holding 18.5 KB at a low. 16 caps it at ~26 KB. Packets beyond that
 * are dropped by the radio and TCP sends them again. Applied by wrapping
 * esp_wifi_init (-Wl,--wrap=esp_wifi_init, platformio.ini); without that
 * flag - the Arduino IDE build - Arduino's 32 stays. */
#ifndef WIFI_DYN_RX_BUFS
#define WIFI_DYN_RX_BUFS    16
#endif

/* ---------------------------------------------------------------------------
 *  8. LOGGING CADENCE
 * -------------------------------------------------------------------------*/
#define STATUS_PERIOD_MS    1000    /* one compact status line per second     */

/* 115200 rather than something faster: the serial log is one line per second,
 * so there is nothing to gain, and 115200 is the speed every USB-serial chip,
 * driver and terminal handles without argument. */
#define SERIAL_BAUD         115200

/* ---------------------------------------------------------------------------
 *  9. NETWORK DEFAULTS  (overridden by /config.txt on the SD card)
 * -------------------------------------------------------------------------*/
#define DEF_WIFI_MODE       "ap"        /* "ap" = hotspot, "sta" = join Wi-Fi */
#define DEF_STA_SSID        "MyNetwork"
#define DEF_STA_PASS        "MyPassword"
/* Deliberately the same hotspot name and hostname the single-bus logger uses.
 * This firmware is meant to be flashed onto that logger's hardware and judged
 * against it, and a bookmark or a saved Wi-Fi network that stops working on
 * upgrade is friction for no gain. Both are overridable in /config.txt. */
#define DEF_AP_SSID         "CAN-Logger"
#define DEF_AP_PASS         "canlogger"     /* >= 8 chars, or "" for open AP  */
#define DEF_HOSTNAME        "can-logger"
#define DEF_HTTP_PORT       80

/* If mode=sta and the network cannot be joined within this many ms, fall back
 * to hotspot mode so there is always a way in. 0 disables the fallback. */
#define DEF_STA_TIMEOUT_MS  15000

/* ---------------------------------------------------------------------------
 *  10. BEHAVIOUR
 * -------------------------------------------------------------------------*/
/* Begin recording automatically as soon as the SD card and CAN controller are
 * up, so nothing is missed on power-up. The web UI can stop/start afterwards. */
#define AUTO_START_RECORDING 1

/* The bus counts as alive if a frame arrived within this window. Drives the
 * green/red indicator on the web page. */
#define CAN_ALIVE_TIMEOUT_MS 500

/* How many distinct identifiers the live bus-activity table tracks. Frames with
 * ids beyond this are still recorded in full; they just do not get their own
 * row on the dashboard. */
#define BUS_TRACK_IDS       24

/* How many decoded signals the live page shows at once. The rest are still
 * decoded and written to the CSV - this only bounds the size of the status
 * document the browser polls twice a second. */
#define WEB_MAX_SIGNALS     48

/* ---------------------------------------------------------------------------
 *  11. OVER-THE-AIR UPDATES
 *
 *  Flash the board over Wi-Fi instead of USB. This exists because a DevKit's
 *  auto-reset circuit can fail (a dead transistor on the GPIO0 side leaves the
 *  board flashable only by holding BOOT by hand), and because pressing a button
 *  on a machine in the field is not a workflow.
 *
 *  After ONE successful USB flash of a build with this enabled, every
 *  subsequent upload goes over the network.
 *
 *  REQUIRES AN OTA-CAPABLE PARTITION TABLE - two app slots:
 *      PlatformIO   board_build.partitions = min_spiffs.csv   (already set)
 *      Arduino IDE  Tools > Partition Scheme >
 *                   "Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)"
 *  The "Huge APP" scheme has a single app slot and CANNOT do OTA.
 *
 *  Recording is stopped and the files closed before an update starts - an OTA
 *  rewrites the flash, and a half-written CSV must not survive into that.
 * -------------------------------------------------------------------------*/
#define ENABLE_OTA          1

/* Leave empty for no password. Anyone on the same network (or joined to the
 * hotspot) can otherwise reflash the logger. */
#define OTA_PASSWORD        "canlogger"

/* ---------------------------------------------------------------------------
 *  12. THE OPERATOR'S DASHBOARD
 *
 *  A grid of cells, each drawing one signal from the frame map the way the
 *  user asked for it. Nothing here is bus-specific either: the layout is a
 *  file, the same way the frame map is.
 *
 *  The layout lives in the ESP32's own NVS flash so it survives a card swap,
 *  and is mirrored to DASH_PATH on the card so it can be edited in a text
 *  editor and copied between loggers. See dash.h for which one wins.
 * -------------------------------------------------------------------------*/
#define DASH_PATH           "/dash.cfg"

/* Written first, then renamed over DASH_PATH. A power cut partway through a
 * direct write would leave a half-parsed layout on the card, which the boot
 * rule would then read as somebody's edit and import over the good copy. */
#define DASH_TMP_PATH       "/dash.tmp"

/* Grid limits. Six across is about where a cell stops being readable on a
 * phone; eight down is more than fits on any screen without scrolling, which
 * is the point at which a dashboard has stopped being a dashboard.
 *
 * DASH_MAX_CELLS covers the whole 6x8 grid. It used to be 36 - less than
 * cols x rows - because the configuration sat in static RAM and static RAM is
 * the binding constraint on this chip: the first version of the dashboard
 * overflowed `dram0_0_seg` outright. It now lives on the heap (see dash.h), so
 * the grid no longer has to be clipped to fit the segment.
 *
 * Raising these is bounded by the heap rather than by the link step, so the
 * honest test is the free-memory figure on the Dashboard tab after a boot with
 * a full configuration loaded, not a build that succeeds. */
#define DASH_MAX_COLS       6
#define DASH_MAX_ROWS       8
#define DASH_MAX_CELLS      48

/* How often the browser asks for the cell values, and the floor it is clamped
 * to. 200 ms is five updates a second: a needle with a CSS transition across
 * that interval looks continuous, and the request itself only carries the
 * cells actually on screen, so it is far cheaper than the status document.
 * Below ~100 ms the ESP32 pays real time for smoothness nobody can see. */
#define DASH_POLL_MS        200
#define DASH_STALE_MS       3000    /* a cell fades if its message stops     */
#define DASH_POLL_MIN_MS    100

/* Longest BU_ node name the role can hold. A role longer than this simply
 * cannot be selected, which is why it is generous rather than tight. */
#define DASH_ROLE_MAX       32

/* Serialised size of the whole configuration - layout and setpoints. Also the
 * size of the buffer it is built in, so it is charged to the stack of whoever
 * saves, not held permanently. */
#define DASH_CFG_MAX        6144

/* ---------------------------------------------------------------------------
 *  13. SENDING VALUES BACK TO THE BUS
 *
 *  Everything above is passive. This is not: it lets the dashboard write a
 *  value into an ECU - a tyre size, a limit, a calibration - while a recording
 *  is running, so the change and its effect land in the same file.
 *
 *  READ THIS BEFORE ENABLING IT ON A MACHINE. A CAN frame sent to a live
 *  controller can move hydraulics, release a brake or enable a drive. The
 *  logger cannot know which; it sends what it is told. The protections it does
 *  offer are:
 *
 *    - CAN_LISTEN_ONLY above overrides everything here. A logger in listen-only
 *      mode physically cannot drive the bus, and Send says so rather than
 *      failing quietly.
 *    - the dashboard must be ARMED before any Send button works, and disarms
 *      itself again after TX_ARM_TIMEOUT_MS without a send,
 *    - every arm, disarm and send is written to the recording's .log,
 *    - one-shot mode in the controller means an unacknowledged frame is
 *      reported once instead of being retried into bus-off (see mcp2515.h).
 * -------------------------------------------------------------------------*/
/* Saved values the Send tab offers.
 *
 * 32, and 32 is a hard ceiling rather than a budget: whether a value is
 * repeating is carried as a bit in a 32-bit mask, in the firmware and in the
 * browser alike, and JavaScript's bitwise operators are 32-bit whatever you do
 * to them. Going further means a different representation, not a bigger number
 * here.
 *
 * It used to be ten, because each one costs about 200 bytes and they sat in
 * static RAM. They are on the heap now (see dash.h), which is what paid for
 * the other twenty-two. */
#define TX_MAX_COMMANDS     32

/* The option list behind a "pick one of these" input, as text. Enough for six
 * or so labelled choices - more than anyone should be asked to scan while
 * standing next to a running machine. */
#define TX_CHOICES_MAX      80

/* Requests queued from the web handler to the CAN task, which is the only task
 * allowed to touch the controller. Small on purpose: this is an operator
 * pressing a button, not a data path. */
#define TX_QUEUE_LEN        8

/* Results kept for the browser to collect. The dashboard polls several times a
 * second and reads four at a time, so a burst cannot outrun this. */
#define TX_RESULT_RING      4

/* How long the dashboard stays armed with nothing being sent. Long enough to
 * work through a set of values, short enough that a forgotten browser tab on a
 * phone in someone's pocket is not still armed an hour later. */
#define TX_ARM_TIMEOUT_MS   300000UL

/* Fastest a cyclic setpoint may repeat. The CAN task wakes every 20 ms, so
 * anything below that would simply be rounded up to it. */
#define TX_CYCLIC_MIN_MS    50

/* Attempts before a send is reported as having lost arbitration. Losing it once
 * on a busy bus is normal; losing it three times running means the identifier
 * is too low a priority to get on the wire. */
#define TX_ATTEMPTS         3

/* How many further passes of the CAN task may retry a send that lost
 * arbitration every time. The request goes back on the queue and is tried
 * again on the next pass, which is after the receive buffers have been drained
 * and, at 350 frames/s, a few milliseconds later - long enough for a burst to
 * end, where more immediate attempts only land inside the same burst.
 *
 * Measured on the bench, twice, at 5 sends/s into a bursty 350 frames/s bus.
 * Two rounds in the same order because the bus phase drifts over minutes and
 * one round would credit whichever arm ran in a quiet stretch - round 2 caught
 * the bad phase, which is what makes it the useful one:
 *
 *                              round 1        round 2
 *     3 attempts, no passes    9 failed       602 of 1265 failed
 *     6 attempts, no passes    1 failed       1 failed
 *     3 attempts, 3 passes     0 failed       0 failed
 *
 * No frames were lost in any of the six runs. Six attempts back to back work
 * nearly as well and were not taken: on a bus with nothing to acknowledge a
 * frame, each attempt waits the full 20 ms, so six of them block the receive
 * path for 120 ms. Passes cost nothing while the bus is quiet.
 *
 * 0 restores the old behaviour. */
#ifndef TX_RETRY_PASSES
#define TX_RETRY_PASSES     3
#endif

/* Wi-Fi reachability check (netcfg.cpp): probe the gateway this often; this
 * many unanswered in a row force a reconnect. An association can survive the
 * access point having forgotten it, and the dashboard then answers nothing
 * while the status line still says "connected". */
#ifndef WIFI_PROBE_EVERY_MS
#define WIFI_PROBE_EVERY_MS     30000UL
#endif
#ifndef WIFI_PROBE_MISSES
#define WIFI_PROBE_MISSES       3
#endif

/* ---------------------------------------------------------------------------
 *  14. CANopen BRING-UP  (making a device talk in the first place)
 *
 *  Some CANopen devices say nothing until they are told to: they boot into
 *  PRE-OPERATIONAL, produce no PDO, and some will not accept the NMT Start
 *  until a set of vendor objects has been written over SDO first.
 *
 *  OFF BY DEFAULT, and that is deliberate: this is the one part of the
 *  firmware that transmits without being armed, so a logger plugged into a bus
 *  it was not configured for must stay a pure listener. See canopen_boot.h.
 * -------------------------------------------------------------------------*/
#ifndef CANOPEN_BOOT_ENABLE
#define CANOPEN_BOOT_ENABLE     1
#endif

/* Where the sequence is described. With no such file on the card the
 * bring-up does not run, whatever the switch above says. */
#define CANOPEN_CFG_PATH        "/canopen.txt"

/* The SDO tool on the Sensor tab: read or write any object of any node,
 * and read back what a node has mapped into its TPDOs. Writing is refused
 * while recording. 0 removes the endpoints and the tab from the build. */
#ifndef SDO_TOOL_ENABLE
#define SDO_TOOL_ENABLE         1
#endif
/* TPDOs the mapping read asks about. CiA 301 defines four; a device may
 * have more, and reading one that is not there costs one abort. */
#define SDO_TPDO_MAX            4

/* Which controller the devices are on. 0 = CAN1. */
#ifndef CANOPEN_BOOT_BUS
#define CANOPEN_BOOT_BUS        0
#endif

/* Held off this long after boot so the recording file is already open when the
 * first frame goes out. Without it the bring-up happens in the gap between
 * "bus open" and "file created" and is missing from the very file it belongs
 * in. */
#ifndef CANOPEN_BOOT_DELAY_MS
#define CANOPEN_BOOT_DELAY_MS   500
#endif

/* CSV rows wait at most this long for a bring-up to finish before they start
 * being written anyway. */
/* How long to watch for heartbeats before acting. Ends early the moment the
 * configured node is heard, so a device that is already up costs nothing. */
#define CANOPEN_HB_WINDOW_MS    5000

/* 1 = if the configured node never heartbeats but some OTHER node does,
 * address that one instead and say so loudly. A rescue, not a feature: it
 * gets a mis-addressed device talking, but the frame map still names the
 * configured node, so that boot's PDOs are recorded as raw payload. The
 * warning in the log is the thing to act on. 0 = never guess. */
#define CANOPEN_NODE_FALLBACK   1

/* CiA 301 expects configuration to happen in PRE-OPERATIONAL, and a node that
 * is already OPERATIONAL may refuse a write to its object dictionary. That is
 * not theoretical: reflashing over USB resets this board but not the device,
 * whose supply never drops, so the second and every later flash finds a node
 * still running from the previous session. One extra frame before the first
 * object, harmless when the node is already pre-operational. */
#define CANOPEN_PREOP_BEFORE_SDO 1
#define CANOPEN_PREOP_SETTLE_MS  100

/* One SDO transfer. CiA 301 puts no number on this. */
#define CANOPEN_SDO_TIMEOUT_MS  300

/* Retries per object before moving on. The sequence never abandons the whole
 * bring-up over one object: a device that rejects an index still deserves its
 * NMT Start. */
#define CANOPEN_SDO_RETRIES     1

/* A device can drop back to PRE-OPERATIONAL on its own - a power dip, a
 * guarding timeout, an NMT Reset from another master. This long without a
 * single PDO from it means it has stopped talking and the sequence runs
 * again. 0 disables the watchdog. */
#define CANOPEN_TPDO_TIMEOUT_MS 50000

/* Once it HAS failed, stop waiting the full timeout between attempts. */
#define CANOPEN_RETRY_MS        5000

/* An NMT Start addressed to node 0, which every node on the bus obeys. Off:
 * turn it on only for a bus whose nodes are all meant to be started by this
 * logger. */
#define CANOPEN_START_ALL       0

/* Hold the bring-up until a recording is running, at most this long. */
#ifndef CANOPEN_WAIT_REC_MS
#define CANOPEN_WAIT_REC_MS     15000
#endif

#ifndef CSV_HOLD_MAX_MS
#define CSV_HOLD_MAX_MS         10000
#endif

/* ============================================================================
 *  15. THE MEMORY WATCH
 *
 *  Two failures on this board were memory, and neither showed up in the total
 *  free heap - both were the LARGEST FREE BLOCK. See mem.h for the arithmetic.
 *  These are the two marks the watch reports on, chosen from what actually
 *  broke:
 *
 *  RE-DERIVED, because the old pair was calibrated against a gauge that was
 *  measuring the wrong pool. "esp_wifi_init() failed with a 47 KB largest
 *  block" was never a measurement of anything: 47092 was the fixed lump of
 *  32-bit-only IRAM that ESP.getMaxAllocHeap() reports and malloc() can never
 *  use, and it read 47092 whatever the firmware did (UPSTREAM_BUGS.md #17).
 *  Setting the warning just above that constant meant it fired on EVERY boot -
 *  all twenty runs of the second matrix logged
 *
 *      W largest free block is down to 49140 bytes (51520 total free)
 *
 *  on a board that was in perfect health. A warning that always fires is not a
 *  warning.
 *
 *  What the corrected gauge (MALLOC_CAP_8BIT) actually measures on this board:
 *
 *      before Wi-Fi                     86004
 *      after Wi-Fi, before the maps     73716
 *      server up, no map                53236     <- healthy steady state
 *
 *  and the largest single allocation the firmware makes once it is running is
 *  the 4 KB /api/status reply buffer (2 KB page slices, 3.3 KB for /api/dash).
 *  So:
 *
 *    MEM_WARN_BLOCK   24576 - half the healthy steady state, and still six
 *                     times the largest allocation. Room to notice a leak
 *                     long before anything fails.
 *
 *    MEM_CRIT_BLOCK    8192 - twice the largest allocation. Below this the
 *                     reply buffers genuinely start failing and the endpoints
 *                     answer 503 while the total free heap still reads
 *                     healthy, which is the failure this watch exists for.
 *
 *  Both are reported ONCE, on the way down. Set either to 0 to silence it.
 * ==========================================================================*/
#define MEM_WARN_BLOCK      24576UL
#define MEM_CRIT_BLOCK       8192UL

/*    LOW-MEMORY GUARD - the web server steps aside so the recording cannot be
 *    taken down with it.
 *
 *    The recording itself allocates nothing once it is running (static
 *    buffers, a preallocated queue and ring); only opening a file does. What
 *    CAN end a recording on an empty heap is a crash: the web server's
 *    request parser uses `new`, and an uncaught std::bad_alloc aborts and
 *    reboots the board. 188 dipped to 6.9 KB free with ~42 KB normal.
 *
 *    MEM_PAUSE_FREE   below this much free heap the server stops listening
 *                     (new connections are refused at once, costing no
 *                     buffers) and the open one is dropped.
 *    MEM_RESUME_FREE  it listens again once free heap has stayed at or above
 *    MEM_RESUME_HOLD_MS  this for this long.
 *    MEM_NEW_WAIT_MS  a `new` that fails on the web task waits this long, in
 *                     10 ms steps, for Wi-Fi to hand buffers back before it
 *                     gives up; the failure is then caught and the request
 *                     dropped instead of rebooting the board. */
/*    WEB_RST_BELOW_FREE  below this much free heap every web connection is
 *                     closed with a RST instead of politely. A polite close
 *                     keeps the reply in lwIP until the browser ACKs it, and
 *                     retransmits for minutes if it never does. On a weak
 *                     link (-77..-79 dBm in recording 200, -69..-72 in 188)
 *                     the 1 s dashboard polls stranded 1-7 KB each and took
 *                     the heap from 45 KB to 8.6 KB in 50 s. On a healthy link
 *                     a reply is ACKed in milliseconds and nothing changes. */
#define WEB_RST_BELOW_FREE  32768UL
#define MEM_PAUSE_FREE      12288UL
/* 18 KB, was 24 KB. At a sustained ~2,300 frames/s on the bench
 * the board idles at ~23 KB free with a browser open - the web server's own
 * reply buffers come out of that - so a 24 KB bar was never cleared and a
 * pause lasted as long as anybody kept the page open (seen: 4+ minutes until
 * the browser was closed). 18 KB is still 6 KB above the pause level. */
#define MEM_RESUME_FREE     18432UL
#define MEM_RESUME_HOLD_MS   3000UL
#define MEM_NEW_WAIT_MS       200UL

/* Bench test only: /api/memtest?kb=N grabs N KB of heap in 1 KB pieces and
 * holds it for ?ms= (default 10000) to drive the board into the low-memory
 * guard on purpose. 0 = the endpoint does not exist. Never ship with it on. */
#ifndef MEM_TEST_ENDPOINT
#define MEM_TEST_ENDPOINT 0
#endif

/*    MEM_WEB_SERVES / MEM_WEB_DEAD - the two edges of the web UI's survival,
 *                      measured as the largest free block at the "ready, with
 *                      the server up" checkpoint.
 *
 *  THERE ARE THREE ANSWERS, NOT TWO, AND NO SINGLE LINE.
 *
 *  Two attempts to draw one line through this were wrong. The first
 *  (UPSTREAM_BUGS #22) put it at ~35 KB; a seven-run sweep produced two runs on
 *  the SAME block, 34804 to the byte, that did opposite things. The second
 *  blamed DBC_NAME_MAX and split the threshold in two; the next eight-run sweep
 *  broke that as well - at 31732 the name_max 64 run served 89% of its requests
 *  and the name_max 32 run served 76%, and at 34804 it was 62% against 99%.
 *  Both directions. See UPSTREAM_BUGS.md #27.
 *
 *  Pooled, 15 runs sort cleanly into three zones and messily inside the middle:
 *
 *      >= 36852        3 runs    100% of requests served, every time
 *      28660..36852    6 runs    58, 62, 76, 87, 89, 99 percent - scattered
 *      <= 28660        5 runs    5-9 percent; the dashboard is gone
 *
 *  The middle band is not predicted by block size, name_max, signal count or
 *  message count. Anything landing in it gets a dashboard that mostly works and
 *  intermittently stalls, and which of those two it looks like on the day is
 *  not currently derivable from the frame map.
 *
 *  In all fifteen the RECORDING was unaffected - zero frames lost, including
 *  every run where the page was dead. These numbers govern whether you can
 *  watch, never whether the data is captured.
 *
 *  tools/predict_web.py answers the same question from the .dbc files before
 *  anything is compiled, using a fit to these runs, and customize.py prints it
 *  while the dashboard is being laid out. */
/*    MEM_CONN_BYTES - what an inbound TCP connection costs, measured.
 *
 *  heap_caps_register_failed_alloc_callback caught the refusals on a board
 *  whose dashboard had died, and every one of them asked for the same thing:
 *  2308 bytes. When the heap cannot hand that over the packet is DROPPED
 *  rather than refused, so the client retransmits its SYN at 1 s, 2 s and 4 s
 *  and gives up at 8 s - which is why every failure in the logs reads as an
 *  8-second timeout while the requests beside it answer in 30-44 ms, and why
 *  the distribution is bimodal with nothing in between.
 *
 *  This is the real threshold. Everything else in this section is derived from
 *  it plus the peak transient working set, which measures 29.7-33.8 KB. */
#define MEM_CONN_BYTES      2308U

#define MEM_WEB_SERVES      36852UL   /* at or above: 3 of 3 runs served 100%  */
#define MEM_WEB_DEAD        28660UL   /* at or below: 5 of 5 runs under 10%    */

/* Add the heap figures to the once-a-second status line. Cheap, and it is the
 * only way to see a slow leak: a single boot-time reading cannot show one. */
#define MEM_IN_STATUS_LINE  1

/* Passes of appLoop() per second below which the web server is declared
 * starved and it is said out loud once. appLoop() ends in delay(2), so a board
 * with nothing in its way runs a few hundred; the warning is set well under
 * that so it means "not being scheduled", not "busy". Set to 0 to silence it.
 *
 * Why this can happen at all: the Arduino loop task is priority 1 on core 1,
 * and TASK_PRIO_CAN (20) and TASK_PRIO_WRITER (10) are pinned to that same
 * core. handleClient() lives in that loop and nowhere else. */
#define WEB_LOOP_RATE_MIN   30

/* The per-second breakdown of where core 1 goes, as its own live line. This is
 * the line that turns "the dashboard feels slow" into arithmetic; leave it on
 * while diagnosing and set it to 0 once the answer is known. */
#define PROF_LIVE_LINE      1

#define FIRMWARE_NAME    "Dual CAN Logger ESP32"
#define FIRMWARE_VERSION "2.2.3"
