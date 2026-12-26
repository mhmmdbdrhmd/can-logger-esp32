#include "webui.h"
#include "config.h"
#include "recorder.h"
#include "decode.h"
#include "logger.h"
#include "netcfg.h"
#include "dbc.h"
#include "dash.h"
#include "dashstore.h"
#include "cantx.h"
#include "canopen_boot.h"
#include "sdo_job.h"
#include "webpage.h"
#include "webpage_gz.h"
#include "mem.h"

#include <SD.h>
#include <esp_heap_caps.h>
#include <WebServer.h>
#include <lwip/sockets.h>
#include <sys/time.h>       /* struct timeval for SO_SNDTIMEO */   /* SO_LINGER, struct linger - see handleRoot */
#include <ESPmDNS.h>
#include <new>

static volatile uint8_t s_rstOn = 1;   /* web reaper: 0 off, 1 under memory pressure, 2 always (bench) */

static WebServer *s_srv = nullptr;

/* How many page requests were turned away because the heap was too low to
 * serve them safely. Surfaced in /api/status so a busy spell is visible as
 * what it is, rather than looking like a dead server. */
static uint32_t s_pageRefused = 0;

/* ------------------------------------------------------------------------ *
 *  Make every write on this request's socket give up after half a second.
 *
 *  WiFiClient::write() answers a full send buffer by retrying 10 times with a
 *  one-second select() each, so one stuck slice blocks for ten seconds - on
 *  the loop task, which is also the only thing that accepts connections. The
 *  deadline checks between slices cannot help while a slice is stuck.
 *
 *  This used to be done by handleRoot alone. /api/signals and sendJson() did
 *  not, and while recording - largest free block ~10 KB, lwIP short of
 *  buffers - a 5 KB /api/signals reply measured 70-93 SECONDS on hardware,
 *  during which every other request, /api/status included, timed out. Every
 *  handler that writes more than one small reply now calls this first.
 * ------------------------------------------------------------------------ */
static void boundSendTimeout(WiFiClient &cl) {
#if WEB_SEND_SLICE_TIMEOUT_MS
  const int fd = cl.fd();
  if (fd < 0) return;
  struct timeval tv;
  tv.tv_sec  = 0;
  tv.tv_usec = WEB_SEND_SLICE_TIMEOUT_MS * 1000;
  if (cl.setSocketOption(SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) != 0) {
    LOG_FILE(LVL_WARN, "could not bound the send timeout - a stalled "
                       "slice can still block every other request");
  }
#else
  (void)cl;
#endif
}

/* ==========================================================================
 *  Handlers
 * ======================================================================== */
/* ------------------------------------------------------------------------ *
 *  One way out for every JSON response.
 *
 *  Handing a whole response to send() is a single WiFiClient::write(). lwIP's
 *  send buffer is a few kilobytes, so anything larger asks it to accept more
 *  than it can hold: the write returns EAGAIN, the body is cut short, and the
 *  Content-Length header still promises the rest. A browser told to expect
 *  15 KB and given 4 KB does not error - it WAITS. The fetch never settles,
 *  the page shows neither data nor "connection lost", and nothing is logged on
 *  either side. That silence is the reason this took so long to find.
 *
 *  Sliced, with a yield between slices so the TCP task can drain, the promise
 *  in the header is one the writes can keep.                                */
/* v2.1.52: ONE reply buffer for /api/status, /api/dash and /api/log. The
 * server answers one request at a time on one task, so three buffers were
 * never in use at once - but /api/status and /api/dash each kept their own
 * for good (3.2 + 2.6 KB) and /api/log took 2.3 KB fresh on every poll, at
 * the very moment the network stack was holding ~18 KB for the replies in
 * flight: the 3.5 KB lows seen at full bus load. */
static String s_reply;

static void sendJson(const String &j) {
  s_srv->sendHeader("Cache-Control", "no-store");
  s_srv->setContentLength(j.length());
  s_srv->send(200, "application/json", "");

  const char  *body = j.c_str();
  const size_t len  = j.length();
  /* By value: WebServer::client() returns a copy, and the copy shares the
   * underlying socket through a shared_ptr - so connected() reports on the
   * real connection and stop() really closes it. */
  WiFiClient   cl   = s_srv->client();
  boundSendTimeout(cl);
  const uint32_t started = millis();
  for (size_t off = 0; off < len; off += 2048) {
    /* Same reason as handleRoot: a write to a client that has gone, or has
     * merely stopped reading, costs up to ten seconds per slice inside
     * WiFiClient::write() - on the loop task, which is also the only thing
     * that accepts new connections. Both cheap to check, so check both. */
    /* Returning is enough: handleClient() drops the client as soon as this
     * request finishes. cl.stop() would only clear this COPY's flag - the
     * server holds its own reference, so the socket would stay open. */
    if (!cl.connected()) return;
    if (millis() - started > WEB_SEND_MAX_MS) return;
    const size_t n = (len - off < 2048) ? (len - off) : 2048;
    s_srv->sendContent(body + off, n);
    delay(0);
  }
}

static void handleRoot() {
  s_srv->sendHeader("Cache-Control", "no-store");

  /* ---- ADMISSION CONTROL: do not start a send the heap cannot afford ----
   *
   * This page is 169 KB. Pushing it takes tens of kilobytes of Wi-Fi and lwIP
   * buffers while it is in flight, and those come from the same pool an
   * inbound TCP connection takes its MEM_CONN_BYTES from. Start the send with
   * too little room and the board stops being able to accept connections -
   * and, measured over ten-minute runs, it never gets that memory back:
   *
   *     survived   page answered in 685 ms; largest block 25K -> 16K, flat
   *     died       page abandoned at 8018 ms; 22K -> 2K, flat for ten minutes
   *
   * Both started from the same place. The difference was whether the send got
   * starved by the SD writer, which is a race nobody can predict from a .dbc
   * file - and it is what made the outcome a coin toss across 25 runs in the
   * marginal band.
   *
   * So: check first, and refuse cheaply rather than fail expensively. A 503 is
   * a couple of hundred bytes and leaves the board exactly as it was, where a
   * failed page send leaves it unusable until the next reboot. The browser
   * retries, and by then the card has usually settled.
   *
   * WEB_PAGE_MIN_BLOCK sits between the two states above - well under the 16K
   * a healthy board holds, well over the 2K a starved one does - so this never
   * fires on a board that could have served the page. */
  /* MEASURED AND FOUND INSUFFICIENT - kept, but it is not the fix.
   *
   * Six runs at a block that dies reliably issued ZERO 503s, and failed
   * exactly as the untreated runs did. Two reasons, both now understood:
   *
   *   - once the board is starved it refuses connections at the TCP accept
   *     layer, so this handler never runs at all. Nothing inside HTTP can
   *     decline a request that never arrived.
   *   - for the FIRST page load - the one that does the damage - the block
   *     still reads 22-25 KB. The collapse happens DURING the send, so no
   *     threshold checked beforehand can separate the send that will be fine
   *     from the one that will not, without also refusing every healthy board
   *     in the marginal band, which sits at 16 KB steady.
   *
   * It stays because declining a page the board genuinely cannot serve is
   * correct, and it costs one heap read per request. It is not load-bearing. */
  const size_t blk = memLargestBlock();
  const bool roomy = blk >= WEB_PAGE_MIN_BLOCK ||
                     (blk >= WEB_PAGE_FRAG_BLOCK &&
                      heap_caps_get_free_size(MALLOC_CAP_8BIT) >= WEB_PAGE_MIN_FREE);
  if (!roomy) {
    s_srv->sendHeader("Retry-After", "3");
    s_srv->send(503, "text/html",
                "<!doctype html><meta http-equiv=refresh content=3>"
                "<style>body{font:15px system-ui;margin:3rem;max-width:32rem}"
                "code{background:#eee;padding:.1em .3em}</style>"
                "<h2>Busy - retrying in 3 s</h2>"
                "<p>The recorder is writing to the card and has not got the "
                "memory to send this page right now. It is still recording; "
                "nothing is being lost.</p>"
                "<p>This happens when the frame map is large. "
                "<code>tools/predict_web.py</code> says how many signals fit "
                "with the dashboard still comfortable.</p>");
    /* Counted, not logged per request: a busy spell is many requests and a log
     * line each would be the very cost this is avoiding. */
    s_pageRefused++;
    return;
  }

  /* Chunked, so the page streams from flash to the socket without ever being
   * assembled in RAM. The parts are only split for readability - the browser
   * sees one document.
   *
   * SLICED, because the parts are not socket-sized. PAGE_5 alone is 73 KB, and
   * handing that to WiFiClient::write() in one call asks lwIP to accept far
   * more than its send buffer holds (TCP_SND_BUF is a few kilobytes). When the
   * window fills, the write returns EAGAIN - logged by the core as
   *
   *     [E][WiFiClient.cpp:429] write(): fail on fd 50, errno: 11
   *
   * and the response dies half-sent, so the browser shows nothing. It survives
   * on an access point, where the client is one hop away and drains fast
   * enough to keep ahead of the write; through a router in station mode the
   * round trip is long enough that it does not.
   *
   * 2 KB a slice sits inside the send buffer with room to spare, and the
   * delay(0) between slices yields to the lwIP task so the window reopens
   * before the next one. The chunk framing costs about 8 bytes a slice - a
   * kilobyte and a half across the whole page, against a page that otherwise
   * does not arrive at all. */
  /* -D-overridable so experiments/matrix_throttle.py can A/B it. See the
   * note on WEB_PAGE_SLICE_PAUSE_MS in config.h for why this matters: the
   * transient that kills the dashboard is the Wi-Fi driver holding many
   * dynamic TX buffers at once while this loop pushes 169 KB at it. */
  const size_t SLICE = WEB_PAGE_SLICE;

  /* GIVING UP WHEN THE CLIENT HAS GONE.
   *
   * Nothing above stops this loop, and the two things underneath it do not
   * stop either. sendContent_P() throws away the return value of the write,
   * so a short write is invisible to it; and WiFiClient::write() answers a
   * full send buffer by retrying WIFI_CLIENT_MAX_WRITE_RETRY (10) times with
   * a one-second select() each, so a single slice can take TEN SECONDS before
   * it gives up. This page is 83 slices.
   *
   * A client that stopped reading therefore costs up to 830 seconds inside
   * one handleClient() call, on the loop task, on the busy core. That is not
   * hypothetical: in run 1 of the experiment matrix the loop task reported
   * `appLoop 0/s mean` for the whole 120-second run - it never came back out
   * of this function - while the board logged 832 `write(): fail on fd 50,
   * errno: 11` (EAGAIN) across the matrix.
   *
   * So between slices, check two things and give up on either: that the socket
   * is still open, and that the whole send has not run past WEB_SEND_MAX_MS.
   * The deadline is the one that matters - see the note beside it in config.h
   * for why connected() alone misses the case that actually happened.
   *
   * NOT CHUNKED, and that is deliberate. A chunked response has to be
   * terminated, WebServer::_finalizeResponse() does it automatically after the
   * handler returns, and that terminator is three more writes to a socket this
   * function has just decided is not draining - another thirty seconds of
   * retry budget on top of the deadline we just enforced, with no way to
   * suppress it from out here. A real Content-Length has no terminator, costs
   * no chunk framing (about 1.5 KB across this page), and cannot desynchronise
   * the way a chunk header that over-promises does.
   *
   * Bailing out then leaves a short body against a declared length. That is
   * the honest signal: handleClient() drops its client as soon as this returns,
   * so the peer sees the connection close on an incomplete response and fails
   * immediately, rather than waiting on a promise nobody is keeping. */
  WiFiClient cl = s_srv->client();   /* a copy, sharing the same socket */

  /* Summed once. The parts are PROGMEM constants, so this cannot change. */
  static size_t pageBytes = 0;
  if (!pageBytes) {
    for (uint8_t i = 0; i < PAGE_PART_COUNT; i++) pageBytes += strlen(PAGE_PARTS[i]);
  }

  /* Bracketing the page rather than sampling inside it: two heap walks per
   * page instead of 83, and neither stands between the CAN controller and its
   * interrupt. */
  memSample();

  /* ---- BOUND HOW LONG ONE WRITE CAN BLOCK --------------------------------
   *
   * WEB_SEND_MAX_MS is checked BETWEEN slices, so it can only bound the send
   * if each slice returns promptly. It does not by default: WiFiClient::write()
   * answers a full send buffer by retrying WIFI_CLIENT_MAX_WRITE_RETRY (10)
   * times with a one-second select() each, so a SINGLE slice can block for ten
   * seconds. Traced during a collapse:
   *
   *     page trace 165 KB in  1386 ms     <- healthy
   *     page trace  18 KB in 21006 ms     <- one stalled slice, deadline 12000
   *
   * Twenty-one seconds against a twelve-second deadline, because the deadline
   * was never consulted while the write was stuck inside the core.
   *
   * The server handles ONE client at a time, so that is twenty-one seconds in
   * which nothing else is answered - including /api/dash, whose caller gives up
   * after eight. That is what has been read as "the board is dead" throughout.
   *
   * SO_SNDTIMEO makes the write return instead of retrying, so the deadline
   * above is actually enforceable. Half a second is generous next to the 630 ms
   * a whole healthy page takes. */
  boundSendTimeout(cl);

  bool   gone    = false;
  bool   slow    = false;
  size_t sent    = 0;
  const uint32_t started = millis();
#if WEB_PAGE_TRACE
  /* Shared by both send paths, which is why it is here rather than inside one
   * of them. It was declared in the uncompressed branch, so switching
   * WEB_PAGE_GZIP on compiled the declarations away and left the reporting
   * block below referring to them - six runs lost to a build failure that only
   * appeared in one of the two configurations.
   *
   * blk in 256-byte units so a whole profile fits in one log line; 64 KB of
   * heap still resolves to 256 steps. */
  struct { uint16_t ms; uint16_t blk; } trace[14];
  int  traceN = 0;
  int  slice  = 0;
#endif

#if WEB_PAGE_GZIP
  /* THE COMPRESSED PAGE. This is the one change that made the transfer
   * smaller rather than trying to manage it being large.
   *
   * 170397 bytes becomes 51989 - 3.3x less to push through a server that
   * handles one client at a time. A healthy send drops from about 630 ms to
   * 190; the degraded case traced at 80 KB in 12002 ms would carry the whole
   * compressed page in well under the eight seconds a client waits, instead of
   * twenty-five. And the window in which every other request is blocked
   * shrinks by the same factor, so there is 3.3x less of it to collide with.
   *
   * The bytes are already compressed in flash: the board does no work for
   * this beyond setting a header. */
  s_srv->sendHeader("Content-Encoding", "gzip");
  s_srv->setContentLength(PAGE_GZ_LEN);
  s_srv->send(200, "text/html", "");
  {
    size_t off = 0;
    while (off < PAGE_GZ_LEN && cl.connected()) {
      if (millis() - started > WEB_SEND_MAX_MS) { slow = true; break; }
      const size_t n = ((PAGE_GZ_LEN - off) < SLICE) ? (PAGE_GZ_LEN - off)
                                                     : SLICE;
      s_srv->sendContent_P((PGM_P)(PAGE_GZ + off), n);
      off += n;
      sent += n;
#if WEB_PAGE_TRACE
      if ((slice & 7) == 0 && traceN < (int)(sizeof(trace)/sizeof(trace[0]))) {
        trace[traceN].ms  = (uint16_t)(millis() - started);
        trace[traceN].blk = (uint16_t)(memLargestBlock() / 256);
        traceN++;
      }
      slice++;
#endif
      delay(0);
    }
    if (off < PAGE_GZ_LEN && !slow) gone = true;
  }
#else
  s_srv->setContentLength(pageBytes);
  s_srv->send(200, "text/html", "");
  for (uint8_t i = 0; i < PAGE_PART_COUNT && !gone && !slow; i++) {
    const char  *part = PAGE_PARTS[i];
    const size_t len  = strlen(part);
    for (size_t off = 0; off < len; off += SLICE) {
      if (!cl.connected()) { gone = true; break; }
      /* connected() alone is not enough. A client that ABANDONED the request
       * without closing - which is what an HTTP timeout on the far end does -
       * still reads as connected while it has stopped draining the window, and
       * then every write costs the full ten-second retry budget. The deadline
       * is what actually bounds this. */
      if (millis() - started > WEB_SEND_MAX_MS) { slow = true; break; }
      const size_t n = (len - off < SLICE) ? (len - off) : SLICE;
      s_srv->sendContent_P(part + off, n);
      sent += n;
#if WEB_PAGE_TRACE
      /* WHERE DOES THE HEAP GO DURING A PAGE SEND?
       *
       * Sampled into an array rather than logged: a log line per slice is 83
       * of them per page, which is the very cost being investigated. One line
       * afterwards carries the whole profile. */
      if ((slice & 7) == 0 && traceN < (int)(sizeof(trace)/sizeof(trace[0]))) {
        trace[traceN].ms  = (uint16_t)(millis() - started);
        trace[traceN].blk = (uint16_t)(memLargestBlock() / 256);
        traceN++;
      }
      slice++;
#endif
#if WEB_PAGE_SLICE_PAUSE_MS
      /* Let the radio actually drain before queueing the next slice.
       *
       * delay(0) yields, but it returns the moment the lwIP task has run -
       * not when the packets have left. At 2 KB a slice with no pause the
       * driver ends up holding a dozen dynamic TX buffers at once, and each
       * one is the same ~2.3 KB allocation an inbound SYN needs. That is the
       * transient which takes the largest free block from 40 KB to 2 KB, and
       * it is why the first request to fail is nearly always this one. */
      delay(WEB_PAGE_SLICE_PAUSE_MS);
#endif
#if WEB_HEAP_SAMPLE_PER_CHUNK
      /* Off by default, and the reason is in config.h beside the flag: this
       * walks the whole heap with interrupts disabled, 83 times a page, and
       * it costs CAN frames. Kept so the fault can be reproduced on demand. */
      memSample();
#endif
      delay(0);            /* let the TCP task drain what we just queued */
    }
  }
#endif  /* WEB_PAGE_GZIP */
#if WEB_PAGE_TRACE
  {
    char line[220];
    int  o = snprintf(line, sizeof(line), "page trace %u KB in %lu ms:",
                      (unsigned)(sent / 1024),
                      (unsigned long)(millis() - started));
    for (int i = 0; i < traceN && o > 0 && o < (int)sizeof(line) - 12; i++) {
      o += snprintf(line + o, sizeof(line) - o, " %u:%uK",
                    (unsigned)trace[i].ms,
                    (unsigned)((trace[i].blk * 256) / 1024));
    }
    LOG_LIVE(LVL_WARN, "%s", line);
  }
#endif
  if (gone || slow) {
    /* Said out loud, because from the other end this is indistinguishable
     * from a hung server and the last two sessions read it as exactly that. */
    LOG_LIVE(LVL_WARN, "%s %u KB into the page (%lu ms) - stopped sending. "
                       "Carrying on would block this task, and with it every "
                       "new connection, for as long as the client stays quiet.",
             gone ? "the browser dropped the connection"
                  : "the client stopped reading",
             (unsigned)(sent / 1024),
             (unsigned long)(millis() - started));
    /* No stop() here: WebServer::client() hands back a COPY, and
     * WiFiClient::stop() clears that copy's own _connected flag and drops its
     * share of the socket handle - the server still holds one, so the socket
     * stays open and the call achieves nothing. handleClient() closes it for
     * real the moment this returns, by assigning a fresh WiFiClient over
     * _currentClient and dropping the last reference.
     *
     * BUT A GRACEFUL CLOSE IS NOT ENOUGH, AND THIS IS THE WHOLE BUG.
     *
     * Abandoning the send leaves up to 169 KB queued in lwIP for a peer that
     * has stopped reading. close() is polite: it keeps that data, and keeps
     * retransmitting it with exponential backoff for minutes. Those buffers
     * are the same pool an inbound connection allocates its 2308 bytes from,
     * so the board is left unable to accept anything - permanently, because
     * every subsequent request times out the same way and strands more.
     *
     * Measured, in two runs of one identical configuration twenty minutes
     * apart. The first page load decides the whole run:
     *
     *   survived   GET / at t=1.7 s answered in 685 ms
     *              board heap  4s:25K  5s:16K  6s:16K ... 16K for ten minutes
     *   died       GET / at t=3 s hung, client gave up at 8018 ms
     *              board heap  4s:22K   5s:8K   6s:2K ...  2K for ten minutes
     *
     * Both start at 22-25K. The one whose page load was abandoned never sees
     * that memory again, and served 4.8% of its requests against 100%.
     *
     * SO_LINGER with a zero timeout turns the close that follows into a RST:
     * the queued data is discarded and the buffers come back immediately,
     * instead of being held hostage to a client that has already gone. It
     * costs nothing - the response was never going to arrive anyway. */
#if WEB_ABORT_ON_ABANDON
    const int fd = cl.fd();
    if (fd >= 0) {
      struct linger sl;
      sl.l_onoff  = 1;
      sl.l_linger = 0;
      if (cl.setSocketOption(SOL_SOCKET, SO_LINGER, &sl, sizeof(sl)) != 0) {
        LOG_FILE(LVL_WARN, "could not set SO_LINGER on the abandoned page "
                           "socket - its buffers stay held until lwIP times "
                           "the retransmits out");
      }
    }
#endif
  }
  memSample();          /* the other half of the bracket */
}

/* Appends a JSON string body (no surrounding quotes). Names and units come out
 * of a file the user wrote, so they cannot be trusted to be JSON-safe. */
static void jsonStr(String &out, const char *s) {
  for (const char *p = s; *p; ++p) {
    if      (*p == '"')  out += "\\\"";
    else if (*p == '\\') out += "\\\\";
    else if ((uint8_t)*p >= 0x20 && (uint8_t)*p < 0x7F) out += *p;
  }
}

/* One bus's worth of status: its health, the identifiers it has seen and the
 * signals its own frame map decoded. Emitted as an element of the "bus" array
 * rather than as two sets of suffixed top-level keys, so the page renders it
 * with one loop and adding a third controller would be a config change. */
/* v2.1.52: the two lists (identifiers, decoded signals) are what made
 * /api/status 5.6 KB at full load - 30 identifiers on one bus with payloads -
 * and the static reply String grew to that and kept it for good the first
 * time anybody opened the Bus tab. They are now sent only for the bus the
 * page shows (?bus=N), and never past STATUS_REPLY_BUDGET: what does not fit
 * is cut and flagged with idMore / sigMore, which the page already explains.
 * The reply can therefore never outgrow its reservation. */
#ifndef STATUS_REPLY_BUDGET
#define STATUS_REPLY_BUDGET 2900u
#endif
static void statusBus(String &j, uint8_t b, bool detail) {
  const BusHealth  &h = g_rec.bus[b];
  const BusStats   &bs = g_bus[b];
  const DbcDb      &db = g_dbc[b];
  const LiveSignals &lv = g_live[b];

  j += "{\"b\":";        j += (uint32_t)(b + 1);
  j += ",\"on\":";       j += h.present ? 1 : 0;
  /* Separate from "on": a bus can be off because it was compiled out or
   * because nothing answered, and only the second one is worth a wiring
   * check. */
  j += ",\"en\":";       j += h.enabled ? 1 : 0;
  j += ",\"kbps\":";     j += (uint32_t)h.bitrateKbps;
  j += ",\"xtal\":";     j += (uint32_t)h.crystalMHz;
  /* Where the rate above came from. A detected rate is what the machine said;
   * a fallen-back one is what somebody typed and the bus never confirmed, and
   * the page has to be able to tell a reader which they are looking at. */
  j += ",\"auto\":";     j += h.autoDetect ? 1 : 0;
  j += ",\"autoOk\":";   j += h.autoFound ? 1 : 0;
  j += ",\"send\":";     j += h.listenOnly ? 0 : 1;
  j += ",\"alive\":";    j += h.canOk ? 1 : 0;
  j += ",\"fps\":";      j += h.frameRate;
  j += ",\"irq\":";      j += h.irqRate;
  j += ",\"intStuck\":"; j += h.intStuck ? 1 : 0;
  j += ",\"intLevel\":"; j += (uint32_t)h.intLevel;
  j += ",\"load\":";     j += h.busLoadPct;

  /* The controller's overflow floor, on its own. Deliberately NOT added to the
   * queue-drop count here: one is a floor and the other is exact, and the page
   * has to be able to say which is which. */
  j += ",\"ovf\":";      j += h.canOvfFramesMin;
  j += ",\"ovfEv\":";    j += h.canOvfEvents;
  j += ",\"sticky\":";   j += h.canIntfSticky;
  j += ",\"dbc\":";      j += h.dbcLoaded ? 1 : 0;
  j += ",\"dbcMsg\":";   j += (uint32_t)h.dbcMessages;
  j += ",\"dbcSig\":";   j += (uint32_t)h.dbcSignals;

  /* ---- identifiers actually seen on this bus, with their latest payload -- */
  bool idCut = false;
  j += ",\"ids\":[";
  char id[16];
  for (uint8_t i = 0; detail && i < bs.used; i++) {
    if (j.length() + 80 > STATUS_REPLY_BUDGET) { idCut = true; break; }
    if (i) j += ',';
    snprintf(id, sizeof(id), bs.ext[i] ? "0x%08lX" : "0x%03lX",
             (unsigned long)bs.id[i]);
    j += "{\"id\":\""; j += id; j += '"';
    j += ",\"d\":\"";  j += bs.last[i]; j += '"';
    j += ",\"n\":";    j += (uint32_t)bs.count[i];
    j += ",\"r\":";    j += (uint32_t)bs.rate[i];
    j += ",\"k\":";    j += bs.known[i] ? 1 : 0;
    j += '}';
  }
  j += ']';
  j += ",\"idMore\":"; j += (bs.untracked || idCut) ? 1 : 0;

  /* ---- live decoded signals, straight out of THIS bus's frame map -------
   * Nothing here knows what any of these are. The names, units and order all
   * come from the DBC on the card, so the page shows a drive, a weather
   * station or a test rig without a line of firmware changing. */
  uint16_t shown = 0;
  j += ",\"sig\":[";
  for (uint16_t mi = 0; detail && mi < db.msgCount && shown < WEB_MAX_SIGNALS; mi++) {
    const DbcMessage &m = db.msg[mi];
    for (uint16_t k = 0; k < m.signalCount && shown < WEB_MAX_SIGNALS; k++) {
      const uint16_t si = m.firstSignal + k;
      if (si >= lv.cap || !lv.seen[si]) continue;
      if (j.length() + 120 > STATUS_REPLY_BUDGET) { mi = db.msgCount; break; }

      if (shown) j += ',';
      j += "{\"m\":\""; jsonStr(j, m.name);
      j += "\",\"s\":\""; jsonStr(j, db.sig[si].name);
      j += "\",\"v\":\""; jsonStr(j, lv.text[si]);
      j += "\",\"u\":\""; jsonStr(j, db.sig[si].unit);
      j += "\"}";
      shown++;
    }
  }
  j += ']';
  j += ",\"sigMore\":"; j += (lv.seenCount > shown) ? 1 : 0;
  j += '}';
}

/* What the System health tile is built from, carried by both /api/status and
 * /api/dash so whichever tab is open can paint it. Every figure is a share of
 * a fixed resource, so the tile means the same thing with one sensor or ten,
 * at 50 frames/s or 5000: the frame queue (every stall anywhere in the chain
 * ends up as queue depth), core 1 (what decoding and the card cost), and the
 * card itself (failed writes, and the last one's details). */
static void healthJson(String &j) {
  j += ",\"qPeak\":";   j += g_rec.queuePeak;
  j += ",\"qLen\":";    j += (uint32_t)FRAME_QUEUE_LEN;
  j += ",\"wrMax\":";   j += g_rec.writeMaxUs;
  j += ",\"idle\":";    j += g_rec.idlePermille;
  j += ",\"cpu0\":";    j += g_rec.cpu0Permille;
  j += ",\"cpu1\":";    j += g_rec.cpu1Permille;
  j += ",\"sdFailAt\":";   j += g_rec.sdFailAtS;
  j += ",\"sdFailWant\":"; j += g_rec.sdFailWant;
  j += ",\"sdFailGot\":";  j += g_rec.sdFailGot;
  j += ",\"sdFailUs\":";   j += g_rec.sdFailUs;
}

static void handleStatus() {
  /* A FLOOR, not a total: the controllers' overflow flags are sticky and say
   * only that it happened, never how often. The queue-drop half IS exact.
   * Summed here for the headline figure, and available separately per bus so
   * the page can show where it came from. */
  /* settle* = what the first REC_SETTLE_MS lost; the running counters are
   * cleared after it, and leaving it out made recording 206 show 0 here
   * while its log said 7. */
  uint32_t lost = g_rec.queueDropped + g_rec.settleDropped + g_rec.settleOvf;
  for (uint8_t b = 0; b < CAN_BUSES; b++) lost += g_rec.bus[b].canOvfFramesMin;

  /* STATIC, and reserved at what the reply MEASURES rather than at its
   * theoretical ceiling.
   *
   * Two mistakes, one after the other, and both are worth keeping written
   * down because they pull in opposite directions.
   *
   * It began as a local String with reserve(4096). Arduino's String does not
   * grow geometrically - concat() calls reserve(needed) and reserve() reallocs
   * to exactly that - so every append past the reservation moved the whole
   * buffer again, a thousand times a reply, five times a second. Static fixed
   * that, and static is still right.
   *
   * The reservation was then raised to the worst case the ceilings allow:
   *
   *     1024 + CAN_BUSES * (BUS_TRACK_IDS * 80 + WEB_MAX_SIGNALS * 120)
   *   = 1024 + 2 * (24 * 80 + 48 * 120) = 16384 bytes
   *
   * against a reply that measures 2111-2126 bytes on this machine. Eight times
   * over-asked, as one unbroken run of heap. Once the frame maps had
   * fragmented DRAM that allocation stopped succeeding and /api/status
   * answered 503 for the rest of the run - in 15 of 20 experiment runs, on
   * every map from v1 (16 KB of tables) upward and never on v0 or with no map.
   *
   * 4096 is double the measured reply. If a bus ever tracks enough signals to
   * pass it the String grows once more and stays grown, which is the same
   * property the worst-case reservation was after and does not need 16 KB of
   * contiguous heap to get.
   *
   * Sent with a real Content-Length through sendJson(), NOT chunked. Chunked
   * framing has to be terminated, and terminating it means another write to a
   * socket that may already be dead - see handleRoot for what that costs. */
  const uint32_t blockNow = memSample();

  /* ?bus=N: lists for that bus only (the page shows one); 0 or absent =
   * every bus, for older pages and the dashboard's fill-from-bus tool. */
  const uint32_t wantBus = s_srv->hasArg("bus")
      ? (uint32_t)strtoul(s_srv->arg("bus").c_str(), nullptr, 10) : 0;
  String &j = s_reply;
  if (!j.reserve(STATUS_REPLY_BUDGET + 256)) {
    LOG_LIVE(LVL_ERROR, "/api/status: could not reserve 3 KB for the "
                        "reply - largest free block is %lu, total free %lu. "
                        "The dashboard will show this as a failed poll.",
             (unsigned long)blockNow, (unsigned long)memStat().freeNow);
    s_srv->send(503, "text/plain", "out of memory");
    return;
  }

  j  = "{\"sd\":";      j += g_rec.sdOk ? 1 : 0;
  j += ",\"sdErr\":";   j += g_rec.sdError ? 1 : 0;
  j += ",\"sdFail\":";  j += g_rec.sdWriteFails;
  j += ",\"sdRec\":";   j += g_rec.sdRecoveries;
  j += ",\"sdLostKb\":"; j += (uint32_t)(g_rec.sdLostBytes / 1024ULL);
  j += ",\"sdType\":\"";j += g_rec.sdType; j += '"';
  j += ",\"sdMB\":";    j += (uint32_t)g_rec.sdSizeMB;
  j += ",\"rec\":";     j += g_rec.recording ? 1 : 0;
  j += ",\"file\":\"";  j += (const char *)(g_rec.csvName[0] ? g_rec.csvName + 1 : "-");
  j += '"';
  j += ",\"elapsed\":"; j += recorderElapsedMs() / 1000UL;
  j += ",\"rows\":";    j += (uint32_t)g_rec.rows;
  j += ",\"kb\":";      j += (uint32_t)(g_rec.bytes / 1024ULL);
  j += ",\"pf\":";      j += g_rec.powerFail ? 1 : 0;
  j += ",\"risk\":";    j += (uint32_t)SD_SYNC_INTERVAL_MS;

  /* ---- shared between the buses: one queue, one card, one reader task ---- */
  j += ",\"lost\":";    j += lost;
  /* How many times the page was refused for want of heap. A busy spell should
   * read as a busy spell, not as a dead server - which is exactly how it has
   * been misread before. */
  j += ",\"pageBusy\":"; j += s_pageRefused;
  j += ",\"qDrop\":";   j += g_rec.queueDropped;
  healthJson(j);

  /* The number the dual-bus design turns on: worst microseconds spent draining
   * BOTH controllers in one pass, against a ~200 us deadline at 500 kbit/s. */
  j += ",\"drain\":";   j += g_rec.drainMaxUs;

  /* Named "can" rather than "bus" because "bus" reads as a single thing and
   * this is the list of controllers. The one remaining top-level "bus" in this
   * API is a transmit outcome saying which one a frame went out on. */
  j += ",\"can\":[";
  for (uint8_t b = 0; b < CAN_BUSES; b++) {
    if (b) j += ',';
    statusBus(j, b, wantBus == 0 || wantBus == b + 1);
  }
  j += ']';

#if CANOPEN_BOOT_ENABLE
  /* The bring-up, so the answer to "why is the sensor silent" is on the page
   * rather than only in the .log. Three fields: where the sequence is, which
   * node it settled on, and how many objects the node accepted. */
  j += ",\"coState\":\""; j += coBootStateText(coBootStateNow()); j += '"';
  j += ",\"coNode\":";   j += (uint32_t)coBootNodeNow();
  j += ",\"coSdo\":";    j += (uint32_t)coBootSdoOkNow();
  j += ",\"coSdoN\":";   j += (uint32_t)g_coCfg.sdoCount;
#endif

  j += ",\"ap\":";      j += netIsAp() ? 1 : 0;
  j += ",\"ip\":\"";    j += netIp(); j += '"';
  j += ",\"up\":";      j += millis();
  /* Three numbers, not one. The total is the reassuring one and the
   * useless one; `heapMax` is the largest block that can still be
   * handed out, which is what decides whether the next allocation
   * succeeds, and `heapLow` is the worst that block has ever been -
   * so a squeeze that has since recovered is still visible. */
  {
    const MemStat mm = memStat();
    j += ",\"heap\":";    j += mm.freeNow;
    j += ",\"heapMax\":"; j += mm.largest;
    j += ",\"heapLow\":"; j += mm.lowBlock;
    j += ",\"heapMin\":"; j += mm.minFree;
    j += ",\"webPauses\":"; j += (uint32_t)g_rec.webPauses;
    j += ",\"newDropped\":"; j += (uint32_t)g_rec.newDropped;
    j += ",\"rollovers\":"; j += (uint32_t)g_rec.rollovers;
    j += ",\"rstCloses\":"; j += (uint32_t)g_rec.webRstCloses;
    { extern uint32_t g_wifiKicks; j += ",\"wifiKicks\":"; j += g_wifiKicks; }
  }
  /* Passes of appLoop() a second. Under a few tens the web server is not being
   * scheduled - which is what a browser sees as "the logger stopped answering"
   * even though the recording is fine. */
  j += ",\"web\":";     j += (uint32_t)g_rec.loopRate;
  j += ",\"fw\":\"";    j += FIRMWARE_NAME " v" FIRMWARE_VERSION; j += "\"}";

  sendJson(j);
}

static void handleLog() {
  const uint32_t since = s_srv->hasArg("since")
                       ? (uint32_t)strtoul(s_srv->arg("since").c_str(), nullptr, 10) : 0;
  /* ONE buffer, sized before anything goes in. This used to build the lines
   * in one String (reserved 2 KB, then grown a character at a time past it)
   * and copy them into a second for the reply: ~13 KB at once for a full
   * ring, plus the fragments the growing left behind. v2.1.16 named this
   * handler as where the heap low-water marks were set. Escaping can at most
   * double a line; a few lines of slack covers lines added while it runs.
   * seq goes last so it is known when written - JSON does not care. */
  const uint32_t n = webLogPending(since) + 2;
  String &j = s_reply;
  if (!j.reserve(n * (LOG_LINE_CHARS + 24) + 48)) {
    s_srv->send(503, "text/plain", "busy - not enough memory for the log right now");
    return;
  }
  j = "{\"lines\":[";
  const uint32_t seq = webLogToJson(since, j);
  j += "],\"seq\":"; j += seq; j += '}';

  s_srv->sendHeader("Cache-Control", "no-store");
  sendJson(j);
}

static void handleStart() {
  recorderRequestStart();
  LOG_LIVE(LVL_INFO, "start requested from the web dashboard");
  s_srv->send(200, "application/json", "{\"ok\":1}");
}

/* /api/time?ms=<Unix ms> - the browser's clock, sent by the page when it opens.
 *
 * The logger has no clock of its own and, in hotspot mode, no internet to ask:
 * every timestamp it writes is time since boot. One line in the .log saying
 * "uptime U = real time T" turns all of them into real time, because the log
 * already says which uptime is t_us 0 of the CSV. Set once, then only again if
 * a browser disagrees by more than 2 s - several phones on one logger must not
 * fill the log. A clock before 2024 is refused: that is a phone that has not
 * set its own yet. */
static void handleTime() {
  const uint64_t ms = strtoull(s_srv->arg("ms").c_str(), nullptr, 10);
  if (ms < 1704067200000ULL || ms > 4102444800000ULL) {
    s_srv->send(400, "text/plain", "bad time");
    return;
  }
  struct timeval now;
  gettimeofday(&now, nullptr);
  const int64_t haveMs = (int64_t)now.tv_sec * 1000 + now.tv_usec / 1000;
  const bool wasSet = now.tv_sec > 1704067200;
  const int64_t diff = (int64_t)ms - haveMs;
  if (!wasSet || diff > 2000 || diff < -2000) {
    struct timeval tv;
    tv.tv_sec  = (time_t)(ms / 1000);
    tv.tv_usec = (suseconds_t)((ms % 1000) * 1000);
    settimeofday(&tv, nullptr);
    recorderLogClock(wasSet ? "corrected by a browser" : "set from a browser");
  }
  s_srv->send(200, "application/json", "{\"ok\":1}");
}

static volatile bool s_wantReboot = false;

bool webRebootRequested() { return s_wantReboot; }

static void handleReboot() {
  /* Answer first, restart later. Rebooting inside the handler would drop the
   * connection before the browser sees a reply, and would abandon an open CSV
   * mid-write. appLoop() picks this up and shuts down properly. */
  s_srv->send(200, "application/json", "{\"ok\":1}");
  LOG_LIVE(LVL_WARN, "REBOOT requested from the web dashboard");
  s_wantReboot = true;
}

static void handleStop() {
  recorderRequestStop();
  LOG_LIVE(LVL_INFO, "stop requested from the web dashboard");
  s_srv->send(200, "application/json", "{\"ok\":1}");
}


/* ==========================================================================
 *  The dashboard
 *
 *  Three endpoints, deliberately shaped around what costs the ESP32 time:
 *
 *    /api/dash        polled several times a second. Carries ONLY the cells
 *                     that are actually configured, as the text the decode
 *                     task already rendered - so the fast path copies strings
 *                     and does no decoding, no formatting and no float work.
 *    /api/dash/cfg    the layout, as the same text that lives on the card.
 *                     One format, one parser, and Export/Import are then just
 *                     this endpoint's body.
 *    /api/signals     the picker list. Fetched once, when the editor opens.
 *                     Streamed rather than assembled, because a full frame map
 *                     is bigger than anything else this firmware puts in RAM.
 * ======================================================================== */

/* Bumped whenever the layout is saved, so a second browser notices that the
 * first one changed it instead of quietly showing a stale grid. */
static uint32_t s_dashGen = 1;

static void handleDash() {
  /* THE endpoint the Dashboard tab polls - the busiest response this firmware
   * produces, and it was reserved at 1 KB. Three arrays of DASH_MAX_CELLS plus
   * a copy of the health block is several times that, and Arduino's String
   * reallocs to the exact size on every append past the reservation. Sized
   * from the grid it actually describes, and static so the buffer is not
   * taken and returned on every poll. */
  /* v2.1.52: from the cells the grid HAS, not the 48 it could have - the
   * 29-cell layout replies 1.2 KB and was holding 3.3 KB. It still grows (once,
   * and keeps it) if a bigger layout is loaded. */
  const size_t DASH_RESERVE = 1024                           /* health block */
                            + (size_t)dashCellCount(g_dash) * 48;
  const uint32_t dashBlockNow = memSample();
  String &j = s_reply;
  if (!j.reserve(DASH_RESERVE)) {
    LOG_LIVE(LVL_ERROR, "/api/dash: could not reserve %lu bytes for the reply - "
                        "largest free block is %lu, total free %lu",
             (unsigned long)DASH_RESERVE, (unsigned long)dashBlockNow,
             (unsigned long)memStat().freeNow);
    s_srv->send(503, "text/plain", "out of memory");
    return;
  }

  const uint8_t cells = dashCellCount(g_dash);
  const uint32_t now  = millis();

  /* Note what is NOT here: the grid's own cols and rows. They were, and they
   * collided with the recording's row count under the same name - the document
   * carried "rows" twice and the second one won. The browser gets the layout
   * from /api/dash/cfg anyway; this endpoint only has to say WHEN it changed,
   * which is what gen is for. */
  j  = "{\"gen\":";   j += s_dashGen;
  j += ",\"poll\":";  j += g_dash.pollMs;
  /* The cap comes from the firmware, so the browser cannot offer a slot the
   * logger has no room to store. */
  j += ",\"max\":";   j += (uint32_t)DASH_MAX_CELLS;

  /* One entry per cell slot. An empty slot, an unresolved signal and a signal
   * that has simply not arrived yet are three different things and the page
   * draws them differently, so they are three different values here:
   *   null   nothing configured in this slot
   *   ""     configured, but the frame map has no such signal
   *   "..."  the value, with `f` saying whether it is still fresh */
  j += ",\"v\":[";
  for (uint8_t i = 0; i < cells; i++) {
    if (i) j += ',';
    const DashCell &c = g_dash.cell[i];
    if (!dashCellUsed(c)) { j += "null";  continue; }   /* empty slot        */
    if (c.sig < 0)        { j += "false"; continue; }   /* no such signal     */
    const LiveSignals &lv = g_live[c.bus < CAN_BUSES ? c.bus : 0];
    if (c.sig >= (int16_t)lv.cap || !lv.seen[c.sig]) {
      j += "\"\"";  continue;                              /* not arrived yet */
    }
    j += '"';
    jsonStr(j, lv.text[c.sig]);
    j += '"';
  }
  j += ']';

  /* Freshness, so a cell whose message stopped arriving fades instead of
   * showing a value that is minutes old as though it were current. */
  j += ",\"f\":[";
  for (uint8_t i = 0; i < cells; i++) {
    if (i) j += ',';
    const DashCell &c = g_dash.cell[i];
    const LiveSignals &lv = g_live[c.bus < CAN_BUSES ? c.bus : 0];
    const bool fresh = dashCellUsed(c) && c.sig >= 0 &&
                       c.sig < (int16_t)lv.cap && lv.seen[c.sig] &&
                       (now - lv.lastMs[c.sig]) < DASH_STALE_MS;
    j += fresh ? '1' : '0';
  }
  j += ']';

  /* Which bus each cell reads from, so the page can badge it without having to
   * fetch the whole layout again on every poll. */
  j += ",\"cb\":[";
  for (uint8_t i = 0; i < cells; i++) {
    if (i) j += ',';
    const DashCell &c = g_dash.cell[i];
    j += (uint32_t)((dashCellUsed(c) ? c.bus : 0) + 1);
  }
  j += ']';

  /* The whole of the logger's state EXCEPT the two big arrays.
   *
   * This is what lets the dashboard be one request. The expensive parts of
   * /api/status are the per-signal and per-identifier tables - they are loops
   * over the frame map that build kilobytes of JSON - and the dashboard needs
   * neither: it has its own values above. Everything else is a handful of
   * counters, so carrying them here costs almost nothing and saves a second
   * poll running alongside the first. */
  j += ",\"rec\":";   j += g_rec.recording ? 1 : 0;
  j += ",\"sd\":";    j += g_rec.sdOk ? 1 : 0;
  j += ",\"sdErr\":"; j += g_rec.sdError ? 1 : 0;
  /* paintHealth() reads these too. Without them the Dashboard's SD tile said
   * "undefined failed write(s)", and - worse - could never say DATA LOST,
   * because that branch keys on sdLostKb. */
  j += ",\"sdFail\":"; j += g_rec.sdWriteFails;
  j += ",\"sdRec\":";  j += g_rec.sdRecoveries;
  j += ",\"sdLostKb\":"; j += (uint32_t)(g_rec.sdLostBytes / 1024ULL);
  j += ",\"sdType\":\""; j += g_rec.sdType; j += '"';
  j += ",\"sdMB\":";  j += (uint32_t)g_rec.sdSizeMB;

  uint32_t dashLost = g_rec.queueDropped + g_rec.settleDropped + g_rec.settleOvf;
  for (uint8_t b = 0; b < CAN_BUSES; b++) {
    dashLost += g_rec.bus[b].canOvfFramesMin;
  }
  j += ",\"lost\":";  j += dashLost;
  j += ",\"qDrop\":"; j += g_rec.queueDropped;
  j += ",\"drain\":"; j += g_rec.drainMaxUs;
  healthJson(j);

  /* The per-bus half, small enough to carry on the dashboard poll: the four
   * numbers a header strip shows for each controller, and nothing else. The
   * full tables stay on /api/status. */
  j += ",\"can\":[";
  for (uint8_t b = 0; b < CAN_BUSES; b++) {
    const BusHealth &h = g_rec.bus[b];
    if (b) j += ',';
    j += "{\"b\":";         j += (uint32_t)(b + 1);
    j += ",\"on\":";        j += h.present ? 1 : 0;
    j += ",\"en\":";        j += h.enabled ? 1 : 0;
    j += ",\"alive\":";     j += h.canOk ? 1 : 0;
    j += ",\"fps\":";       j += h.frameRate;
    j += ",\"irq\":";       j += h.irqRate;
    j += ",\"load\":";      j += h.busLoadPct;
    j += ",\"ovf\":";       j += h.canOvfFramesMin;
    j += ",\"ovfEv\":";     j += h.canOvfEvents;
    j += ",\"intStuck\":";  j += h.intStuck ? 1 : 0;
    j += ",\"intLevel\":";  j += (uint32_t)h.intLevel;
    j += ",\"dbc\":";       j += h.dbcLoaded ? 1 : 0;
    j += ",\"send\":";      j += h.listenOnly ? 0 : 1;
    j += '}';
  }
  j += ']';
  j += ",\"risk\":";  j += (uint32_t)SD_SYNC_INTERVAL_MS;
  j += ",\"file\":\""; j += (const char *)(g_rec.csvName[0] ? g_rec.csvName + 1 : "-");
  j += '"';
  j += ",\"elapsed\":"; j += recorderElapsedMs() / 1000UL;
  j += ",\"rows\":";  j += (uint32_t)g_rec.rows;
  j += ",\"kb\":";    j += (uint32_t)(g_rec.bytes / 1024ULL);
  j += ",\"pf\":";    j += g_rec.powerFail ? 1 : 0;
  j += ",\"up\":";    j += millis();
  {
    const MemStat mm = memStat();
    j += ",\"heap\":";    j += mm.freeNow;
    j += ",\"heapMax\":"; j += mm.largest;
    j += ",\"heapLow\":"; j += mm.lowBlock;
  }
  j += ",\"web\":";     j += (uint32_t)g_rec.loopRate;
  j += ",\"ap\":";    j += netIsAp() ? 1 : 0;
  j += ",\"ip\":\"";  j += netIp(); j += '"';
  j += ",\"fw\":\"";  j += FIRMWARE_NAME " v" FIRMWARE_VERSION; j += '"';

  /* ---- transmit ---- */
  j += ",\"arm\":";     j += txArmed() ? 1 : 0;
  j += ",\"armLeft\":"; j += (uint32_t)(txArmRemainingMs() / 1000UL);
  j += ",\"txOk\":";    j += g_tx.sent;
  j += ",\"txBad\":";   j += g_tx.failed;
  j += ",\"cyc\":";     j += g_tx.cyclicOn;
  /* Whether Send is possible AT ALL. Which bus a given setpoint goes out on,
   * and whether that one is listen-only, is carried per bus above. */
  j += ",\"canTx\":";   j += (CAN1_LISTEN_ONLY && CAN2_LISTEN_ONLY) ? 0 : 1;

  /* The last few outcomes, newest last. The browser matches them by ticket;
   * sending several means a burst of sends is not lost between two polls. */
  j += ",\"n\":"; j += (uint32_t)g_tx.ringCount;
  j += ",\"tx\":[";
  const uint8_t have = (g_tx.ringCount < TX_RESULT_RING)
                     ? g_tx.ringCount : (uint8_t)TX_RESULT_RING;
  const uint8_t show = have < 4 ? have : 4;
  for (uint8_t k = 0; k < show; k++) {
    const uint8_t slot =
        (uint8_t)((g_tx.ringCount - show + k) % TX_RESULT_RING);
    const TxOutcome &o = g_tx.ring[slot];
    if (k) j += ',';
    char id[16];
    snprintf(id, sizeof(id), o.ext ? "0x%08lX" : "0x%03lX", (unsigned long)o.id);
    j += "{\"t\":";    j += o.ticket;
    j += ",\"s\":";    j += o.status;
    j += ",\"cmd\":";  j += o.cmd;
    j += ",\"bus\":";  j += (uint32_t)(o.bus + 1);
    j += ",\"id\":\""; j += id; j += '"';
    j += ",\"c\":";    j += o.clamped ? 1 : 0;
    j += ",\"tec\":";  j += o.tecDelta;
    j += ",\"m\":\"";  jsonStr(j, txStatusText(o.status)); j += '"';
    j += '}';
  }
  j += "]}";

  s_srv->sendHeader("Cache-Control", "no-store");
  sendJson(j);
}

/* ---- Share logs (v2.1.54) ------------------------------------------------
 * The dashboard's Share logs button zips the current (or latest) recording's
 * .log and .meta files IN THE BROWSER: this end only lists them and serves
 * them in pieces of at most 32 KB, so no request holds the loop task for more
 * than a moment and the board never compresses anything. While recording,
 * a piece is refused (503, the page retries) whenever the frame queue is more
 * than a quarter full, so reading the card can never cost the recording. */
#include <dirent.h>
#include <sys/stat.h>
extern QueueHandle_t g_frameQueue;

static bool logNameOk(const String &f) {
  if (f.length() < 5 || f.length() > 16) return false;
  size_t i = 0;
  while (i < f.length() && isdigit((unsigned char)f[i])) i++;
  if (i == 0) return false;
  const String ext = f.substring(i);
  return ext == ".log" || ext == ".meta";
}

/* Test only: ?dir=recNNNN shares an older recording instead of the current
 * one, so a long share can be tested without recording for hours. The page
 * passes it on when opened as /?sharedir=recNNNN; there is no button for it. */
static bool shareFolder(char *out, size_t cap) {
  const String d = s_srv->arg("dir");
  if (!d.length()) return recorderLogFolder(out, cap);
  if (d.length() < 4 || d.length() > 8 || !d.startsWith("rec")) return false;
  for (size_t i = 3; i < d.length(); i++) if (!isdigit((unsigned char)d[i])) return false;
  snprintf(out, cap, "/%s", d.c_str());
  return SD.exists(out);
}

static void handleLogsList() {
  char dir[16];
  if (!shareFolder(dir, sizeof dir)) { sendJson("{\"dir\":\"\",\"files\":[]}"); return; }
  String &j = s_reply;
  j = "{\"dir\":\""; j += (dir + 1); j += "\",\"rec\":"; j += g_rec.recording ? 1 : 0;
  j += ",\"files\":[";
  char vfs[48];
  snprintf(vfs, sizeof vfs, "/sd%s", dir);
  DIR *d = opendir(vfs);
  bool first = true;
  if (d) {
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
      const String n = e->d_name;
      if (!logNameOk(n)) continue;
      char p[64];
      snprintf(p, sizeof p, "%s/%s", vfs, e->d_name);
      struct stat st;
      if (stat(p, &st) != 0) continue;
      if (!first) j += ',';
      first = false;
      j += "{\"n\":\""; j += n; j += "\",\"s\":"; j += (uint32_t)st.st_size; j += '}';
    }
    closedir(d);
  }
  j += "]}";
  sendJson(j);
}

/* 16 KB, not 32: on the bench 32 KB pieces took ~210 ms each on the loop task
 * (the web server starved) and took the heap low-water to 8.2 KB. */
#ifndef LOGS_PIECE_MAX
#define LOGS_PIECE_MAX 16384u
#endif
#ifndef LOGS_SEND_MIN_FREE
#define LOGS_SEND_MIN_FREE 24576u
#endif

static void handleLogsGet() {
  const String f = s_srv->arg("f");
  if (!logNameOk(f)) { s_srv->send(400, "text/plain", "bad name"); return; }
  /* Same admission rule as the page itself: a piece the heap cannot afford
   * is refused cheaply and the browser asks again shortly. */
  if (heap_caps_get_free_size(MALLOC_CAP_8BIT) < WEB_PAGE_MIN_FREE ||
      (g_rec.recording && g_frameQueue &&
       (uint32_t)uxQueueMessagesWaiting(g_frameQueue) > (uint32_t)(FRAME_QUEUE_LEN / 4))) {
    s_srv->sendHeader("Retry-After", "1");
    s_srv->send(503, "text/plain", "recording busy - retry");
    return;
  }
  char dir[16];
  if (!shareFolder(dir, sizeof dir)) { s_srv->send(404, "text/plain", "no recording"); return; }
  char path[40];
  snprintf(path, sizeof path, "%s/%s", dir, f.c_str());
  File fh = SD.open(path, FILE_READ);
  if (!fh) { s_srv->send(404, "text/plain", "not found"); return; }
  const uint32_t size = (uint32_t)fh.size();
  uint32_t off = (uint32_t)s_srv->arg("off").toInt();
  uint32_t len = s_srv->hasArg("len") ? (uint32_t)s_srv->arg("len").toInt() : LOGS_PIECE_MAX;
  if (len > LOGS_PIECE_MAX) len = LOGS_PIECE_MAX;
  if (off > size) off = size;
  if (len > size - off) len = size - off;
  if (off && !fh.seek(off)) { fh.close(); s_srv->send(500, "text/plain", "seek"); return; }
  /* 2 KB writes, each only once the heap has room again. Written as fast as
   * the card reads, the bytes pile up in lwIP/Wi-Fi TX buffers faster than
   * the radio drains them: on the bench one 8 KB piece cost ~20 KB of heap
   * and the low-water reached 13.2 KB, a step above MEM_PAUSE_FREE. Waiting
   * for LOGS_SEND_MIN_FREE keeps a share no deeper than loading the page. */
  static uint8_t buf[2048];          /* static: the loop task's stack is small */
  WiFiClient cl = s_srv->client();
  boundSendTimeout(cl);
  /* Without this, Nagle holds each write until the browser ACKs the last one,
   * and the browser delays ACKs by up to 200 ms: 22 KB/s on the bench, a 12 MB
   * log would have taken ten minutes. */
  cl.setNoDelay(true);
  s_srv->sendHeader("Cache-Control", "no-store");
  char tot[12];
  snprintf(tot, sizeof tot, "%lu", (unsigned long)size);
  s_srv->sendHeader("X-Total-Size", tot);
  s_srv->setContentLength(len);
  s_srv->send(200, "application/octet-stream", "");
  uint32_t sent = 0;
  const uint32_t started = millis();
  while (sent < len) {
    if (!cl.connected()) break;
    while (heap_caps_get_free_size(MALLOC_CAP_8BIT) < LOGS_SEND_MIN_FREE &&
           millis() - started < WEB_SEND_MAX_MS)
      delay(5);
    if (millis() - started >= WEB_SEND_MAX_MS) break;   /* page retries the piece */
    const size_t want = (len - sent) < sizeof buf ? (len - sent) : sizeof buf;
    const int got = fh.read(buf, want);
    if (got <= 0) break;
    s_srv->sendContent((const char *)buf, (size_t)got);
    sent += (uint32_t)got;
    g_rec.shareAtMs = millis() | 1;
    delay(0);
  }
  fh.close();
}

/* The layout as text - byte for byte what is on the card. Doubles as Export. */
static void handleDashCfgGet() {
  /* In 768-byte windows, not the whole text in a 6 KB heap buffer.
   * The page asks for this right after loading itself, while the page's own
   * bytes are still in the TCP stack: under full bus load those two
   * together left 4.3 KB of heap and the web server paused. */
  static char buf[768];        /* static: the web task has ~2.7 KB of stack spare */
  size_t total = 0;
  dashSerializeWindow(g_dash, nullptr, 0, 0, &total);
  WiFiClient cl = s_srv->client();
  boundSendTimeout(cl);
  s_srv->sendHeader("Cache-Control", "no-store");
  s_srv->setContentLength(total);
  s_srv->send(200, "text/plain", "");
  /* With the length: WebServer has no sendContent(const char *), so the bare
   * pointer was silently turned into a String - a second copy of the whole
   * layout on the heap while the first was still held. Soak 173 hit an 8.2 KB
   * heap low-water inside this handler. */
  for (size_t off = 0; off < total; ) {
    const size_t n = dashSerializeWindow(g_dash, buf, sizeof(buf), off, nullptr);
    if (!n) break;
    s_srv->sendContent(buf, n);
    off += n;
  }
}

/* And the same text back the other way, which is both Save and Import. Going
 * through the identical parser the card uses means the browser cannot produce
 * a layout the file format cannot express. */
static void handleDashCfgPost() {
  const String body = s_srv->arg("plain");
  if (body.length() == 0) {
    s_srv->send(400, "application/json", "{\"ok\":0,\"err\":\"empty\"}");
    return;
  }
  if (body.length() >= DASH_CFG_MAX) {
    s_srv->send(413, "application/json",
                "{\"ok\":0,\"err\":\"the layout is too large\"}");
    return;
  }

  dashReset(g_dash);
  const uint16_t errors  = dashParse(g_dash, body.c_str(), body.length());
  const uint16_t missing = dashResolve(g_dash, g_dbc);

  /* The card first, through the task that owns it - that copy is the one the
   * next boot reads and the one a power cut has to survive. Flash catches up
   * when no recording is running; see dashstore.h. */
  recorderRequestSaveDash();
  const bool saved = dashStoreSave();
  s_dashGen++;

  LOG_LIVE(LVL_INFO, "dashboard layout saved: %ux%u grid, %u bytes",
           (unsigned)g_dash.cols, (unsigned)g_dash.rows,
           (unsigned)body.length());

  String j;
  j.reserve(160);
  j  = "{\"ok\":";      j += saved ? 1 : 0;
  j += ",\"pending\":"; j += dashStorePending() ? 1 : 0;
  j += ",\"errors\":";  j += errors;
  j += ",\"missing\":"; j += missing;
  j += ",\"gen\":";     j += s_dashGen;
  j += '}';
  sendJson(j);
}

/* Uploading a frame map from the browser.
 *
 * Streamed to the card a chunk at a time rather than buffered: a real machine's
 * .dbc runs to ninety kilobytes, which is a third of the free heap on this chip
 * and more than the frame map built from it. The upload lands on a temporary
 * name and is renamed over DBC_PATH only when the whole file has arrived, so a
 * Wi-Fi dropout costs the upload rather than the map already in use.
 *
 * Refused outright while a recording is running. Every CSV opens with a header
 * describing the exact map its rows were decoded through; swapping the map
 * underneath a file in progress would make that header a lie for every row
 * after the swap, and the decoder is being read by the writer task at the
 * time. Stop, load, start. */
/* Which bus a request is about. Absent means CAN1, so every URL the single-bus
 * page used still resolves to the bus it used to mean. Out-of-range is clamped
 * rather than refused: the alternative is a dialog that fails with no signals
 * and no explanation. */
static uint8_t argBus() {
  if (!s_srv->hasArg("bus")) return 0;
  const long v = strtol(s_srv->arg("bus").c_str(), nullptr, 10);
  if (v < 1 || v > (long)CAN_BUSES) return 0;
  return (uint8_t)(v - 1);
}

static File s_dbcUp;
static bool s_dbcUpOk   = false;
static uint32_t s_dbcUpBytes = 0;
static uint8_t  s_dbcUpBus   = 0;    /* captured at UPLOAD_FILE_START */

static const char *const kDbcPath[CAN_BUSES]    = { DBC_PATH,     DBC2_PATH };
static const char *const kDbcTmpPath[CAN_BUSES] = { DBC_TMP_PATH, DBC2_TMP_PATH };

/* GET /api/bundle - the whole setup as one file.
 *
 * Export used to hand back /dash.cfg alone, which is half a setup: the layout
 * names signals as "Message.Signal", so a layout without the maps it was built
 * against is a page full of "unknown". This streams the maps and the layout
 * together in the format tools/make_bundle.py writes and bundle.cpp unpacks,
 * so what comes out of a logger can be copied straight onto another one.
 *
 * Streamed from the card in the same slices the dashboard page uses, and for
 * the same reason: the maps can be 60 KB and this board does not have 60 KB to
 * assemble them in. The declared name_max is this firmware's own - these files
 * are what it is actually running. */
static void handleBundle() {
  static const char *const kNames[] = { "frames.dbc", "frames2.dbc",
                                        "dash.cfg" };
  const char *paths[3] = { DBC_PATH, DBC2_PATH, DASH_PATH };

  char head[64];
  snprintf(head, sizeof(head), "#DCLB1 name_max=%u\n", (unsigned)DBC_NAME_MAX);

  /* Content-Length is worked out first so this is a plain response rather than
   * a chunked one - see the note on handleRoot for what chunked encoding cost
   * here. */
  size_t total = strlen(head) + 5;          /* header + "#END\n" */
  size_t sizes[3] = { 0, 0, 0 };
  bool   have[3]  = { false, false, false };
  for (uint8_t i = 0; i < 3; i++) {
    File f = SD.open(paths[i], FILE_READ);
    if (!f) continue;
    sizes[i] = (size_t)f.size();
    f.close();
    if (!sizes[i]) continue;
    have[i] = true;
    char hdr[80];
    total += snprintf(hdr, sizeof(hdr), "#FILE %s %u\n",
                      kNames[i], (unsigned)sizes[i]);
    total += sizes[i] + 1;                  /* payload + its newline */
  }

  s_srv->sendHeader("Cache-Control", "no-store");
  s_srv->sendHeader("Content-Disposition",
                    "attachment; filename=\"logger.bundle\"");
  WiFiClient cl = s_srv->client();
  boundSendTimeout(cl);
  s_srv->setContentLength(total);
  s_srv->send(200, "application/octet-stream", "");
  s_srv->sendContent(head);

  uint8_t buf[512];
  for (uint8_t i = 0; i < 3; i++) {
    if (!have[i]) continue;
    char hdr[80];
    snprintf(hdr, sizeof(hdr), "#FILE %s %u\n", kNames[i],
             (unsigned)sizes[i]);
    s_srv->sendContent(hdr);
    File f = SD.open(paths[i], FILE_READ);
    if (!f) continue;
    size_t left = sizes[i];
    while (left && cl.connected()) {
      const size_t want = (left < sizeof(buf)) ? left : sizeof(buf);
      const int got = f.read(buf, want);
      if (got <= 0) break;
      s_srv->sendContent((const char *)buf, (size_t)got);
      left -= (size_t)got;
      delay(0);
    }
    f.close();
    s_srv->sendContent("\n");
  }
  s_srv->sendContent("#END\n");
  LOG_FILE(LVL_INFO, "served the setup bundle, %u bytes", (unsigned)total);
}

static void handleDbcUpload() {
  HTTPUpload &up = s_srv->upload();

  if (up.status == UPLOAD_FILE_START) {
    s_dbcUpOk    = false;
    s_dbcUpBytes = 0;
    /* Read once, here, and remembered for the rest of the upload: the argument
     * belongs to the request, and the WRITE and END callbacks must not depend
     * on it still being parseable. */
    s_dbcUpBus   = argBus();
    if (g_rec.recording || !g_rec.sdOk) return;
    SD.remove(kDbcTmpPath[s_dbcUpBus]);
    s_dbcUp = SD.open(kDbcTmpPath[s_dbcUpBus], FILE_WRITE);
    s_dbcUpOk = (bool)s_dbcUp;
    return;
  }

  if (up.status == UPLOAD_FILE_WRITE) {
    if (!s_dbcUpOk) return;
    if (s_dbcUp.write(up.buf, up.currentSize) != up.currentSize) {
      s_dbcUpOk = false;                 /* card full, or gone */
      s_dbcUp.close();
      return;
    }
    s_dbcUpBytes += up.currentSize;
    return;
  }

  if (up.status == UPLOAD_FILE_END) {
    if (s_dbcUpOk) s_dbcUp.close();
    return;
  }

  /* ABORTED */
  if (s_dbcUp) s_dbcUp.close();
  s_dbcUpOk = false;
  SD.remove(kDbcTmpPath[s_dbcUpBus]);
}

/* GET /api/dbc/raw?bus=N - the frame map as it is on the card, so the Sensor
 * tab can rewrite a node's messages in it after a re-configuration and send
 * it straight back through /api/dbc. Streamed, like the bundle. */
static void handleDbcRaw() {
  const uint8_t bus = argBus();
  File f = SD.open(kDbcPath[bus], FILE_READ);
  if (!f) { s_srv->send(404, "text/plain", "no frame map on the card"); return; }
  const size_t size = (size_t)f.size();
  s_srv->sendHeader("Cache-Control", "no-store");
  WiFiClient cl = s_srv->client();
  boundSendTimeout(cl);
  s_srv->setContentLength(size);
  s_srv->send(200, "text/plain", "");
  uint8_t buf[512];
  size_t left = size;
  const uint32_t started = millis();
  while (left && cl.connected() && millis() - started < WEB_SEND_MAX_MS) {
    const int got = f.read(buf, left < sizeof(buf) ? left : sizeof(buf));
    if (got <= 0) break;
    s_srv->sendContent((const char *)buf, (size_t)got);
    left -= (size_t)got;
    delay(0);
  }
  f.close();
}


static void handleDbcDone() {
  String j;
  j.reserve(200);

  const char *err = nullptr;
  if (g_rec.recording)      err = "stop the recording first - the CSV header "
                                  "describes the map its rows were decoded through";
  else if (!g_rec.sdOk)     err = "no SD card";
  else if (!s_dbcUpOk)      err = "the upload did not finish";
  else if (!s_dbcUpBytes)   err = "the file was empty";

  const uint8_t   bus  = s_dbcUpBus;
  const char *const dst = kDbcPath[bus];
  const char *const tmp = kDbcTmpPath[bus];

  if (err) {
    SD.remove(tmp);
    j  = "{\"ok\":0,\"err\":\""; jsonStr(j, err); j += "\"}";
    s_srv->send(409, "application/json", j);
    return;
  }

  SD.remove(dst);
  if (!SD.rename(tmp, dst)) {
    SD.remove(tmp);
    s_srv->send(500, "application/json",
                "{\"ok\":0,\"err\":\"could not put the file in place\"}");
    return;
  }

  LOG_LIVE(LVL_INFO, "CAN%u frame map uploaded: %lu bytes to %s",
           (unsigned)(bus + 1), (unsigned long)s_dbcUpBytes, dst);

  recorderLoadDbc();

  /* A map loaded NOW is sized to the heap that is free with the radio up,
   * which is less than at boot - so a map that loads whole at power-on can
   * come in cut down here. Pruning the dashboard against a cut-down map
   * throws away every cell whose signal merely did not fit, and saves that:
   * it cost a 27-cell layout 19 of its cells the first time it happened.
   * Nothing is pruned while either map is incomplete; a restart loads the
   * whole map, and the layout is still there to resolve against it. */
  const bool partial = g_dbc[0].overflow || g_dbc[1].overflow;
  const uint16_t dropped = partial ? 0 : dashDropUnresolved(g_dash, g_dbc);
  const uint16_t missing = dashResolve(g_dash, g_dbc);
  if (partial) {
    LOG_LIVE(LVL_WARN, "CAN%u frame map only PARTLY loaded - not enough free "
                       "heap with Wi-Fi running. Restart the logger to load "
                       "all of it. The dashboard was left untouched.",
             (unsigned)(bus + 1));
  }
  if (dropped) {
    recorderRequestSaveDash();
    dashStoreSave();
    /* Any OTHER browser still holding the old layout re-reads on a new gen.
     * Without this it would carry on showing cells this map cannot decode,
     * and would write them straight back the next time it saved. */
    s_dashGen++;
    LOG_LIVE(LVL_INFO, "%u item(s) dropped - cells, setpoints and the logger's "
                       "role that the new frame map does not describe",
             (unsigned)dropped);
  }

  const DbcDb &db = g_dbc[bus];
  j  = "{\"ok\":";        j += db.loaded ? 1 : 0;
  j += ",\"bus\":";       j += (uint32_t)(bus + 1);
  j += ",\"bytes\":";     j += (uint32_t)s_dbcUpBytes;
  j += ",\"messages\":";  j += (uint32_t)db.msgCount;
  j += ",\"signals\":";   j += (uint32_t)db.sigCount;
  j += ",\"nodes\":";     j += (uint32_t)db.nodeCount;
  j += ",\"errors\":";    j += (uint32_t)db.lineErrors;
  j += ",\"inexact\":";   j += db.inexact ? 1 : 0;
  j += ",\"missing\":";   j += (uint32_t)missing;
  j += ",\"dropped\":";   j += (uint32_t)dropped;
  j += ",\"clipped\":";   j += (uint32_t)db.nameClipped;
  j += ",\"partial\":";   j += partial ? 1 : 0;
  j += '}';
  sendJson(j);
}

/* Everything the editor needs to offer a signal: its name, unit, the range the
 * DBC annotates it with, what its bits can actually hold, and any value labels.
 * Streamed a message at a time - a full frame map is several times larger than
 * anything else this firmware builds in RAM, and building it as one String
 * would be the largest allocation in the program for the sake of a list that
 * is fetched when somebody opens a dialog. */
/* ---------------------------------------------------------------------------
 *  /api/websurvival - will this page keep answering while the logger records?
 *
 *  The design tools serve this too, and NOT with the same thing. They predict,
 *  from the .dbc files, for all three DBC_NAME_MAX settings, and can therefore
 *  offer to change one. This board can only report what it actually came up
 *  with: the map is loaded, the tables are allocated, and it cannot rebuild
 *  itself to try a different name length.
 *
 *  So can_choose and can_trim are 0 here, and the page renders a verdict with
 *  no controls under it. That asymmetry is the point rather than a limitation:
 *  the choice belongs at design time, and a logger that offered it would be
 *  offering something it cannot do.
 *
 *  Small, fixed-size and built on the stack. It is one short object and must
 *  not become another reason to reserve a kilobyte during a recording - see
 *  UPSTREAM_BUGS.md #18 for what that cost the last time.
 * -------------------------------------------------------------------------*/
static void handleWebSurvival() {
  const uint32_t block = memReadyBlock();
  const bool ok = block >= MEM_WEB_SERVES;

  /* Before setup finished there is no answer yet, and saying "not guaranteed"
   * would be a claim rather than an absence. */
  if (!block) {
    s_srv->sendHeader("Cache-Control", "no-store");
    s_srv->send(200, "application/json",
                "{\"available\":0,\"why\":\"still starting up\"}");
    return;
  }

  const char *why =
      ok ? "the largest free block at start-up cleared the mark every "
           "measured run served every request above."
         : (block > MEM_WEB_DEAD
            ? "this is in the band where the same map served anywhere from "
              "3% to 100% of its requests on repeated runs. The recording is "
              "unaffected and will not lose a frame."
            : "this is at or below the mark where no measured run served even "
              "10% of its requests. Expect this page to stop answering within "
              "the first minute. The recording is unaffected and will not "
              "lose a frame.");

  char j[512];
  snprintf(j, sizeof(j),
           "{\"available\":1,\"guaranteed\":%d,\"block\":%lu,"
           "\"name_max\":%u,\"serves_at\":%lu,\"dead_at\":%lu,"
           "\"can_choose\":0,\"can_trim\":0,\"remedies\":[],"
           "\"options\":[{\"name_max\":%u,\"block\":%lu,"
           "\"guaranteed\":%d,\"chosen\":1}],\"why\":\"%s\"}",
           ok ? 1 : 0, (unsigned long)block, (unsigned)DBC_NAME_MAX,
           (unsigned long)MEM_WEB_SERVES, (unsigned long)MEM_WEB_DEAD,
           (unsigned)DBC_NAME_MAX, (unsigned long)block, ok ? 1 : 0, why);

  s_srv->sendHeader("Cache-Control", "no-store");
  s_srv->send(200, "application/json", j);
}

static void handleSignals() {
  const uint8_t bus = argBus();
  const DbcDb  &db  = g_dbc[bus];

  WiFiClient cl = s_srv->client();
  boundSendTimeout(cl);
  const uint32_t started = millis();

  s_srv->sendHeader("Cache-Control", "no-store");
  s_srv->setContentLength(CONTENT_LENGTH_UNKNOWN);
  s_srv->send(200, "application/json", "");

  /* The BUFFER here is already right and must stay as it is: the response is
   * chunked and flushed every couple of kilobytes (see the sendContent below),
   * so `j` is a working buffer, not the whole payload. Do not "fix" it the way
   * handleDash and handleStatus were fixed - and do not add a 503 here,
   * because the 200 header has already gone out.
   *
   * What it was missing was a YIELD. Each sendContent() on a chunked response
   * is three socket writes (size, body, CRLF), and this loop fired them back
   * to back with nothing in between. On a 33-signal map that is 4 flushes and
   * survives; on a 98-signal map it is 13, the TCP window fills part way
   * through, and the write comes back EAGAIN - so the response is truncated,
   * r.json() throws in the browser, and the page's init chain never reaches
   * startPolls(). The dashboard then sits on "connecting..." forever with
   * every cell showing "--", which looks like the poll failing when in fact
   * the poll never started.
   *
   * Deleting /frames2.dbc from the card "fixed" it for exactly this reason:
   * it took the bus-2 response from 14363 bytes back down to 38. */
  String j;
  j.reserve(1400);
  j = "{\"bus\":";
  j += (uint32_t)(bus + 1);
  j += ",\"loaded\":";
  j += db.loaded ? 1 : 0;

  /* The BU_ node list, and each message's transmitter further down. A .dbc
   * states who sends what but never which of those nodes is this logger, so
   * the page offers the list and the answer is stored as the role. */
  j += ",\"nodes\":[";
  for (uint8_t i = 0; i < db.nodeCount; i++) {
    if (i) j += ',';
    j += '"'; jsonStr(j, db.node[i]); j += '"';
  }
  j += "],\"m\":[";

  char num[40];
  for (uint16_t mi = 0; mi < db.msgCount; mi++) {
    const DbcMessage &m = db.msg[mi];
    if (mi) j += ',';

    snprintf(num, sizeof(num), m.ext ? "0x%08lX" : "0x%03lX", (unsigned long)m.id);
    j += "{\"n\":\""; jsonStr(j, m.name);
    j += "\",\"id\":\""; j += num;
    j += "\",\"tx\":\""; jsonStr(j, dbcTxNode(db, m));
    j += "\",\"mux\":";
    j += (m.muxSignal >= 0) ? 1 : 0;
    j += ",\"s\":[";

    for (uint16_t k = 0; k < m.signalCount; k++) {
      const uint16_t si = (uint16_t)(m.firstSignal + k);
      if (si >= db.sigCount) break;
      const DbcSignal &sg = db.sig[si];
      if (k) j += ',';

      j += "{\"i\":";   j += si;
      j += ",\"n\":\""; jsonStr(j, sg.name);
      j += "\",\"u\":\""; jsonStr(j, sg.unit);
      j += "\",\"b\":";  j += sg.bits;

      /* Both ranges. The annotation is what the bus designer meant and makes
       * the better default; the bit limits are what is actually possible and
       * are what a setpoint has to be clamped to. */
      j += ",\"r\":";   j += sg.hasRange ? 1 : 0;
      snprintf(num, sizeof(num), ",\"lo\":%.6g,\"hi\":%.6g",
               (double)sg.phyMin, (double)sg.phyMax);
      j += num;

      double blo = 0, bhi = 0;
      dbcSignalLimits(sg, &blo, &bhi);
      snprintf(num, sizeof(num), ",\"blo\":%.6g,\"bhi\":%.6g", blo, bhi);
      j += num;

      /* Decimal places the factor actually justifies: showing 12.4000 km/h
       * from a factor of 0.1 is three digits of invention. */
      j += ",\"d\":"; j += sg.exact ? sg.dec : 3;

      /* -1 plain, -2 the multiplexor, >= 0 the mux code that selects it. A
       * signal only reachable under one mux code cannot be written without
       * writing that code as well, which is what makes this worth sending. */
      j += ",\"mx\":"; j += sg.muxValue;

      /* Value labels, which are what makes a signal worth drawing as a state
       * rather than as a number. */
      j += ",\"v\":[";
      for (uint8_t vi = 0; vi < sg.valCount; vi++) {
        const uint16_t vk = (uint16_t)(sg.valFirst + vi);
        if (sg.valFirst < 0 || vk >= db.valCount) break;
        if (vi) j += ',';
        j += '"';
        jsonStr(j, db.val[vk].label);
        j += '"';
      }
      j += "]}";
    }
    j += "]}";

    /* Flush at message boundaries so the buffer never grows with the map, and
     * yield so the TCP task can drain what was just queued. 2 KB rather than
     * 1 KB halves the chunk count for the same buffer ceiling. */
    if (j.length() > 2048) {
      s_srv->sendContent(j); j = ""; delay(0);
      /* Same exits as sendJson(). The browser treats a cut-short reply as a
       * failed fetch and retries; one stuck client must not hold the server. */
      if (!cl.connected() || millis() - started > WEB_SEND_MAX_MS) {
        LOG_FILE(LVL_WARN, "/api/signals abandoned after %lu ms - client gone or not draining",
                 (unsigned long)(millis() - started));
        return;
      }
    }
  }

  j += "]}";
  s_srv->sendContent(j);
  delay(0);
  s_srv->sendContent("");
}

/* ==========================================================================
 *  Transmit
 * ======================================================================== */
static void txReply(uint32_t ticket) {
  String j;
  j.reserve(64);
  j  = "{\"ticket\":"; j += ticket;
  j += ",\"n\":";      j += (uint32_t)g_tx.ringCount;
  j += '}';
  sendJson(j);
}

static void handleTxArm() {
  const bool on = s_srv->hasArg("on") && s_srv->arg("on") == "1";
  txArm(on, "the web dashboard");

  String j;
  j.reserve(64);
  j  = "{\"arm\":";     j += txArmed() ? 1 : 0;
  j += ",\"armLeft\":"; j += (uint32_t)(txArmRemainingMs() / 1000UL);
  j += '}';
  sendJson(j);
}

static uint8_t hexPair(const char *p) {
  uint8_t v = 0;
  for (uint8_t i = 0; i < 2; i++) {
    const char c = p[i];
    v = (uint8_t)(v << 4);
    if      (c >= '0' && c <= '9') v |= (uint8_t)(c - '0');
    else if (c >= 'a' && c <= 'f') v |= (uint8_t)(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') v |= (uint8_t)(c - 'A' + 10);
  }
  return v;
}

static void handleTxSend() {
  uint32_t ticket = 0;

  if (s_srv->hasArg("id")) {
    /* A one-off frame, typed in rather than saved. */
    const uint32_t id  = (uint32_t)strtoul(s_srv->arg("id").c_str(), nullptr, 0);
    const bool     ext = s_srv->hasArg("ext") ? (s_srv->arg("ext") == "1")
                                              : (id > 0x7FF);
    const String   hex = s_srv->arg("data");
    uint8_t data[8] = {0};
    uint8_t len = 0;
    for (size_t i = 0; i + 1 < (size_t)hex.length() && len < 8; i += 2) {
      data[len++] = hexPair(hex.c_str() + i);
    }
    /* A typed-in frame names its own bus - there is no setpoint to take it
     * from - and defaults to CAN1 when the page does not say. */
    ticket = txSendRaw(argBus(), id, ext, data, len);
  } else if (s_srv->hasArg("cmds")) {
    /* A group: several values that only mean anything in the same frame, sent
     * as "cmds=0,2,3&values=32,1,1380". Every member but the last is queued
     * holding, so one frame leaves with all of them in it. Parsed in place -
     * a handful of comma-separated numbers does not justify a tokeniser. */
    const String  ids = s_srv->arg("cmds");
    const String  vs  = s_srv->arg("values");
    const char   *ip  = ids.c_str();
    const char   *vp  = vs.c_str();

    uint8_t idx[TX_MAX_COMMANDS];
    float   val[TX_MAX_COMMANDS];
    uint8_t n = 0;
    while (*ip && n < TX_MAX_COMMANDS) {
      idx[n] = (uint8_t)strtoul(ip, nullptr, 10);
      val[n] = (float)atof(vp);
      n++;
      const char *ic = strchr(ip, ',');
      const char *vc = strchr(vp, ',');
      if (!ic || !vc) break;
      ip = ic + 1;
      vp = vc + 1;
    }
    for (uint8_t i = 0; i < n; i++) {
      ticket = txSendPart(idx[i], val[i], (uint8_t)(i + 1) < n);
    }
  } else {
    const uint8_t cmd = (uint8_t)strtoul(s_srv->arg("cmd").c_str(), nullptr, 10);
    const float   val = (float)atof(s_srv->arg("value").c_str());
    ticket = txSendCommand(cmd, val);
  }
  txReply(ticket);
}

static void handleTxCyclic() {
  const uint8_t cmd = (uint8_t)strtoul(s_srv->arg("cmd").c_str(), nullptr, 10);
  const bool    on  = s_srv->hasArg("on") && s_srv->arg("on") == "1";
  const float   val = (float)atof(s_srv->arg("value").c_str());
  txSetCyclic(cmd, on, val);

  String j;
  j.reserve(48);
  j  = "{\"cyc\":"; j += g_tx.cyclicOn;
  j += ",\"n\":";   j += (uint32_t)g_tx.ringCount;
  j += '}';
  sendJson(j);
}


#if CANOPEN_BOOT_ENABLE && SDO_TOOL_ENABLE
/* ---- the SDO tool ------------------------------------------------------- *
 * Three endpoints and no device knowledge: read an object, write an object,
 * read a node's TPDO mapping. What any particular device needs written is the
 * operator's business and /canopen.txt's, not this firmware's. */
static void sdoAnswer(const char *why) {
  if (why) {
    String j = "{\"ok\":0,\"err\":\"";
    j += why; j += "\"}";
    s_srv->send(409, "application/json", j);
  } else {
    s_srv->send(200, "application/json", "{\"ok\":1}");
  }
}

static uint32_t argNum(const char *name, uint32_t dflt) {
  if (!s_srv->hasArg(name)) return dflt;
  return (uint32_t)strtoul(s_srv->arg(name).c_str(), nullptr, 0);
}

static void handleSdo() {
  static String j;
  j = "";
  sdoJson(j);
  s_srv->sendHeader("Cache-Control", "no-store");
  sendJson(j);
}

static void handleSdoRead() {
  sdoAnswer(sdoStartRead((uint8_t)argNum("node", 0),
                         (uint16_t)argNum("index", 0),
                         (uint8_t)argNum("sub", 0)));
}

static void handleSdoWrite() {
  /* Armed like any other write to the bus. The arm gate exists so a stray tap
   * on a phone cannot change a device, and an SDO write changes one for good -
   * it can be stored in the node's own memory. */
  if (!txArmed()) { sdoAnswer("arm the Send tab first"); return; }
  sdoAnswer(sdoStartWrite((uint8_t)argNum("node", 0),
                          (uint16_t)argNum("index", 0),
                          (uint8_t)argNum("sub", 0),
                          (uint8_t)argNum("len", 0),
                          argNum("value", 0)));
}

static void handleSdoMapping() {
  sdoAnswer(sdoStartMapping((uint8_t)argNum("node", 0),
                            (uint8_t)argNum("count", SDO_TPDO_MAX)));
}
#endif

/* WHEN the heap bottoms out, and doing what. heapMin alone is a lifetime
 * figure with no timestamp: the 8 h run of v2.1.14 ended with 2.5 KB free at
 * a moment nothing could name. Each new low (1 KB steps, below 20 KB) is now a
 * log line with the time and either the handler that was running (every
 * route goes through heapTracked) or "outside any handler" - accepting a
 * connection, reading a request, or Wi-Fi on core 0. */
static uint32_t s_lowSaid = 20480;

static void heapLowCheck(const char *uri, uint32_t ms) {
  const uint32_t low = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
  if (low + 1024 > s_lowSaid) return;
  s_lowSaid = low;
  LOG_LIVE(LVL_WARN, "heap low-water %lu B free (block now %lu, free now %lu) %s%s, %lu ms",
           (unsigned long)low, (unsigned long)memLargestBlock(),
           (unsigned long)heap_caps_get_free_size(MALLOC_CAP_8BIT),
           uri ? "in " : "outside any handler", uri ? uri : "", (unsigned long)ms);
}

static void heapTracked(const char *uri, void (*h)()) {
  const uint32_t t0 = millis();
  g_rec.webUri = uri;
  h();
  g_rec.webUri = nullptr;
  heapLowCheck(uri, millis() - t0);
}

#if MEM_TEST_ENDPOINT
/* Takes the heap away on purpose, from a separate task so the web task stays
 * free to show what the guard does. viaNew: the last grab is a `new` that is
 * bound to fail, on THIS task, to prove a failed `new` does not reboot. */
struct MemTestArg { uint32_t kb, ms; };
static void memTestTask(void *a) {
  MemTestArg t = *(MemTestArg *)a; delete (MemTestArg *)a;
  static void *blk[400];
  uint32_t n = 0;
  while (n < t.kb && n < 400) {
    void *p = heap_caps_malloc(1024, MALLOC_CAP_8BIT);
    if (!p) break;
    blk[n++] = p;
  }
  LOG_LIVE(LVL_WARN, "TEST: holding %lu KB, %lu B left free, for %lu ms",
           (unsigned long)n, (unsigned long)heap_caps_get_free_size(MALLOC_CAP_8BIT),
           (unsigned long)t.ms);
  vTaskDelay(pdMS_TO_TICKS(t.ms));
  while (n) heap_caps_free(blk[--n]);
  LOG_LIVE(LVL_WARN, "TEST: released, %lu B free",
           (unsigned long)heap_caps_get_free_size(MALLOC_CAP_8BIT));
  vTaskDelete(nullptr);
}
static void memTestHold(uint32_t kb, uint32_t ms, bool viaNew) {
  MemTestArg *a = new MemTestArg{kb, ms};
  xTaskCreatePinnedToCore(memTestTask, "memtest", 3072, a, 1, nullptr, 0);
  if (viaNew) {
    vTaskDelay(pdMS_TO_TICKS(500));     /* let it take the heap first */
    char *big = new char[200000];       /* cannot succeed on this chip */
    big[0] = 1;
    delete[] big;
  }
}
#endif

void webBegin() {
  s_srv = new WebServer(g_net.httpPort);

  s_srv->on("/", HTTP_GET, []() { heapTracked("/", handleRoot); });
  s_srv->on("/api/status", HTTP_GET, []() { heapTracked("/api/status", handleStatus); });
  s_srv->on("/api/time", HTTP_GET, handleTime);
  s_srv->on("/api/log", HTTP_GET, []() { heapTracked("/api/log", handleLog); });
  s_srv->on("/api/logs/list", HTTP_GET, []() { heapTracked("/api/logs/list", handleLogsList); });
  s_srv->on("/api/logs/get",  HTTP_GET, []() { heapTracked("/api/logs/get",  handleLogsGet); });
  s_srv->on("/api/start", HTTP_POST, []() { heapTracked("/api/start", handleStart); });
  s_srv->on("/api/start", HTTP_GET, []() { heapTracked("/api/start", handleStart); });   /* convenience */
  s_srv->on("/api/stop", HTTP_POST, []() { heapTracked("/api/stop", handleStop); });
  s_srv->on("/api/stop", HTTP_GET, []() { heapTracked("/api/stop", handleStop); });
  s_srv->on("/api/reboot", HTTP_POST, []() { heapTracked("/api/reboot", handleReboot); });

  s_srv->on("/api/dash", HTTP_GET, []() { heapTracked("/api/dash", handleDash); });
#if CANOPEN_BOOT_ENABLE && SDO_TOOL_ENABLE
  s_srv->on("/api/sdo", HTTP_GET, []() { heapTracked("/api/sdo", handleSdo); });
  s_srv->on("/api/sdo/read", HTTP_POST, []() { heapTracked("/api/sdo/read", handleSdoRead); });
  s_srv->on("/api/sdo/write", HTTP_POST, []() { heapTracked("/api/sdo/write", handleSdoWrite); });
  s_srv->on("/api/sdo/mapping", HTTP_POST, []() { heapTracked("/api/sdo/mapping", handleSdoMapping); });
#endif
  s_srv->on("/api/dash/cfg", HTTP_GET, []() { heapTracked("/api/dash/cfg", handleDashCfgGet); });
  s_srv->on("/api/dash/cfg", HTTP_POST, []() { heapTracked("/api/dash/cfg", handleDashCfgPost); });
  s_srv->on("/api/signals", HTTP_GET, []() { heapTracked("/api/signals", handleSignals); });
  s_srv->on("/api/websurvival", HTTP_GET, []() { heapTracked("/api/websurvival", handleWebSurvival); });
  s_srv->on("/api/dbc",       HTTP_POST, []() { heapTracked("/api/dbc", handleDbcDone); }, handleDbcUpload);
  s_srv->on("/api/bundle", HTTP_GET, []() { heapTracked("/api/bundle", handleBundle); });
  s_srv->on("/api/dbc/raw", HTTP_GET, []() { heapTracked("/api/dbc/raw", handleDbcRaw); });

#if MEM_TEST_ENDPOINT
  s_srv->on("/api/memtest", HTTP_GET, []() {
    const uint32_t kb = (uint32_t)strtoul(s_srv->arg("kb").c_str(), nullptr, 10);
    const uint32_t ms = s_srv->hasArg("ms") ? (uint32_t)strtoul(s_srv->arg("ms").c_str(), nullptr, 10) : 10000UL;
    const bool viaNew = s_srv->hasArg("new");
    if (s_srv->hasArg("probe")) {
      /* Point the Wi-Fi check at an address that never answers, to make it
       * fire on demand; probe=0 goes back to the gateway. */
      extern uint32_t g_probeTestDst;
      IPAddress a;
      g_probeTestDst = a.fromString(s_srv->arg("probe")) ? (uint32_t)a : 0;
      LOG_LIVE(LVL_WARN, "TEST: Wi-Fi check now probes %s", s_srv->arg("probe").c_str());
      s_srv->send(200, "application/json", "{\"ok\":1}");
      return;
    }
    if (s_srv->hasArg("frag")) {
      /* Reproduce the heap the v2.1.50 loopback run was left in - ~29 KB free
       * but no block over ~10 KB - WITHOUT taking memory away: the largest
       * block is cut into pieces by two 128-byte pins (shrunk in place by
       * realloc so they sit inside it). frag=0 removes the pins. */
      static void *pin[2] = { nullptr, nullptr };
      for (int i = 0; i < 2; i++) { free(pin[i]); pin[i] = nullptr; }
      if (strtoul(s_srv->arg("frag").c_str(), nullptr, 10) != 0) {
        const size_t L = memLargestBlock();
        void *a  = malloc(L * 38 / 100);
        void *b  = malloc(memLargestBlock() - 16);
        if (b) pin[0] = realloc(b, 128);
        void *c  = malloc(L * 40 / 100);
        void *d  = malloc(memLargestBlock() - 16);
        if (d) pin[1] = realloc(d, 128);
        free(a); free(c);
      }
      LOG_LIVE(LVL_WARN, "TEST: heap pins %s; free %lu, largest block %lu",
               pin[0] ? "set" : "cleared", (unsigned long)heap_caps_get_free_size(MALLOC_CAP_8BIT),
               (unsigned long)memLargestBlock());
      char j[64];
      snprintf(j, sizeof j, "{\"free\":%lu,\"block\":%lu}",
               (unsigned long)heap_caps_get_free_size(MALLOC_CAP_8BIT), (unsigned long)memLargestBlock());
      s_srv->send(200, "application/json", j);
      return;
    }
    if (s_srv->hasArg("rst")) {
      s_rstOn = (uint8_t)strtoul(s_srv->arg("rst").c_str(), nullptr, 10);
      LOG_LIVE(LVL_WARN, "TEST: reaper mode %u (0 off, 1 under pressure, 2 always)", (unsigned)s_rstOn);
      s_srv->send(200, "application/json", "{\"ok\":1}");
      return;
    }
    s_srv->send(200, "application/json", "{\"ok\":1}");
    s_srv->client().stop();
    memTestHold(kb, ms, viaNew);
  });
#endif

  s_srv->on("/api/tx/arm", HTTP_POST, []() { heapTracked("/api/tx/arm", handleTxArm); });
  s_srv->on("/api/tx/send", HTTP_POST, []() { heapTracked("/api/tx/send", handleTxSend); });
  s_srv->on("/api/tx/cyclic", HTTP_POST, []() { heapTracked("/api/tx/cyclic", handleTxCyclic); });

  /* Every browser asks for this on every page load, and some ask again while
   * the tab is open. Without a handler it fell through to onNotFound, which
   * serves the WHOLE 168 KB dashboard - so the cost of an icon nobody wants was
   * a second full page render, streamed down the same single-client socket the
   * status poll is queued on. 204 ends it in one packet. */
  s_srv->on("/favicon.ico", HTTP_GET, []() { s_srv->send(204); });

  /* Anything else goes to the dashboard, including the captive-portal probes
   * phones fire when they join the hotspot - EXCEPT an unknown /api/ path,
   * which gets a small 404. Serving 168 KB of HTML in answer to a mistyped or
   * newer API call wedges the server for no possible benefit: nothing that
   * calls /api/ can use a page, and the caller is a script that will retry. */
  s_srv->onNotFound([]() {
    if (s_srv->uri().startsWith("/api/")) {
      s_srv->send(404, "application/json", "{\"err\":\"no such endpoint\"}");
      return;
    }
    handleRoot();
  });

  s_srv->begin();

  if (MDNS.begin(g_net.hostname.c_str())) {
    MDNS.addService("http", "tcp", g_net.httpPort);
    LOG_LIVE(LVL_INFO, "dashboard on http://%s  (or http://%s.local)",
             netIp().c_str(), g_net.hostname.c_str());
  } else {
    LOG_LIVE(LVL_INFO, "dashboard on http://%s", netIp().c_str());
  }
}

/* A `new` that finds no memory calls this before it throws. On the web task
 * it is worth waiting: the shortage is nearly always Wi-Fi RX buffers that
 * lwIP hands back within milliseconds, and the recording is on other tasks at
 * higher priority, so a sleeping web task costs it nothing. Anywhere else it
 * throws at once, as it would have without a handler. */
static TaskHandle_t s_webTask = nullptr;
static void webNewHandler() {
  static uint32_t firstMs = 0, lastMs = 0;   /* one episode = calls <50 ms apart */
  if (xTaskGetCurrentTaskHandle() != s_webTask) throw std::bad_alloc();
  const uint32_t now = millis();
  if (lastMs == 0 || now - lastMs > 50) { firstMs = now; g_rec.newWaited++; }
  if (now - firstMs >= MEM_NEW_WAIT_MS) { lastMs = 0; throw std::bad_alloc(); }
  vTaskDelay(pdMS_TO_TICKS(10));
  lastMs = millis() | 1;
}

/* See WEB_RST_BELOW_FREE.
 *
 * The obvious tool, SO_LINGER {1,0} on each socket before close, does nothing
 * here: this framework's lwIP is built without LWIP_SO_LINGER and the call
 * fails every time (measured: 74 of 74). So the stranded connections are
 * removed after the fact instead. Once the server has closed a socket, lwIP
 * detaches it (callback_arg NULL) and the pcb lives on only to deliver the
 * reply and the FIN. On port 80, in FIN_WAIT_1 / CLOSING / LAST_ACK, still
 * holding unsent or unacked data, and orphaned: that is a reply to a browser
 * that is not ACKing it, and tcp_abort() frees it at once with a RST. It runs
 * in the tcpip thread, which owns those lists. */
#if defined(ARDUINO_ARCH_ESP32)
#include <lwip/tcpip.h>
#include <lwip/priv/tcp_priv.h>
static volatile bool s_reapBusy = false;
static void reapFn(void *) {
  struct tcp_pcb *p = tcp_active_pcbs;
  while (p) {
    struct tcp_pcb *next = p->next;
    if (p->local_port == g_net.httpPort && p->callback_arg == nullptr &&
        (p->unsent || p->unacked) &&
        (p->state == FIN_WAIT_1 || p->state == CLOSING || p->state == LAST_ACK)) {
      tcp_abort(p);                         /* unlinks p; next is still valid */
      g_rec.webRstCloses++;
    }
    p = next;
  }
  s_reapBusy = false;
}
static void webReap() {
  static uint32_t last = 0;
  if (!s_rstOn || s_reapBusy || millis() - last < 250) return;
  if (s_rstOn == 1 && heap_caps_get_free_size(MALLOC_CAP_8BIT) >= WEB_RST_BELOW_FREE) return;
  last = millis();
  s_reapBusy = true;
  if (tcpip_try_callback(reapFn, nullptr) != ERR_OK) s_reapBusy = false;
}
#else
static void webReap() {}                    /* host build: no TCP stack */
#endif

static bool     s_paused = false;
static uint32_t s_okSince = 0;

/* Returns false while the server is standing aside. */
static bool webMemGuard() {
  const uint32_t fr = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_8BIT);
  if (!s_paused) {
    if (fr >= MEM_PAUSE_FREE) return true;
    s_srv->client().stop();
    s_srv->close();
    s_paused = true;
    s_okSince = 0;
    g_rec.webPaused = 1;
    g_rec.webPauses++;
    LOG_LIVE(LVL_WARN, "LOW MEMORY: %lu B free - web server paused so the "
                       "recording is not put at risk; it resumes once %lu B "
                       "have been free for %lu s (pause #%lu)",
             (unsigned long)fr, (unsigned long)MEM_RESUME_FREE,
             (unsigned long)(MEM_RESUME_HOLD_MS / 1000UL),
             (unsigned long)g_rec.webPauses);
    return false;
  }
  if (fr < MEM_RESUME_FREE) { s_okSince = 0; return false; }
  if (!s_okSince) { s_okSince = millis() | 1; return false; }
  if (millis() - s_okSince < MEM_RESUME_HOLD_MS) return false;
  s_srv->begin();
  s_paused = false;
  g_rec.webPaused = 0;
  LOG_LIVE(LVL_INFO, "memory back to %lu B free - web server listening again",
           (unsigned long)fr);
  return true;
}

void webService() {
  if (!s_srv) return;
  if (!s_webTask) {
    s_webTask = xTaskGetCurrentTaskHandle();
    std::set_new_handler(webNewHandler);
  }
  webReap();             /* before the guard: it runs even while paused */
  const uint32_t t0 = millis();
  try {
    if (!webMemGuard()) { memSample(); return; }
    s_srv->handleClient();
  } catch (const std::bad_alloc &) {
    g_rec.newDropped++;
    s_srv->client().stop();
    LOG_LIVE(LVL_WARN, "out of memory inside the web server - request dropped "
                       "instead of rebooting (%lu so far, %lu B free now)",
             (unsigned long)g_rec.newDropped,
             (unsigned long)heap_caps_get_free_size(MALLOC_CAP_8BIT));
  }
  heapLowCheck(nullptr, millis() - t0);
  /* Sampled HERE and nowhere cheaper: serving is what spends the heap,
   * so this is the only place that sees the trough. A boot-time reading
   * cannot - by the time anything is wrong the page has been served a
   * hundred times. */
  memSample();
}
