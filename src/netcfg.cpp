#include "netcfg.h"
#include <esp_wifi.h>
#include "config.h"
#include "logger.h"
#include "mem.h"
#include "recorder.h"

#include <WiFi.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <lwip/tcpip.h>
#include <lwip/raw.h>
#include <lwip/icmp.h>
#include <lwip/inet_chksum.h>
#include <lwip/prot/ip4.h>
#endif
#include <SD.h>

NetCfg g_net;

static const char *CONFIG_PATH = "/config.txt";

static const char DEFAULT_CONFIG[] PROGMEM =
  "# ============================================================\n"
  "#  CAN logger - network configuration\n"
  "#\n"
  "#  Edit this file on any computer, put the card back, power\n"
  "#  cycle the logger. Lines starting with # are ignored.\n"
  "# ============================================================\n"
  "\n"
  "# Which mode to use:\n"
  "#   ap  = the logger creates its own hotspot (no infrastructure\n"
  "#         needed - connect a phone or laptop directly to it)\n"
  "#   sta = the logger joins an existing Wi-Fi network\n"
  "mode = " DEF_WIFI_MODE "\n"
  "\n"
  "# --- hotspot mode (mode = ap) -------------------------------\n"
  "# ap_pass must be at least 8 characters, or empty for an open network.\n"
  "ap_ssid = " DEF_AP_SSID "\n"
  "ap_pass = " DEF_AP_PASS "\n"
  "\n"
  "# --- join an existing network (mode = sta) ------------------\n"
  "wifi_ssid = " DEF_STA_SSID "\n"
  "wifi_pass = " DEF_STA_PASS "\n"
  "\n"
  "# If the network cannot be joined within this many milliseconds the\n"
  "# logger falls back to hotspot mode, so the dashboard is always\n"
  "# reachable. Set to 0 to keep retrying instead.\n"
  "sta_timeout_ms = 15000\n"
  "\n"
  "# --- both modes ---------------------------------------------\n"
  "# Reachable as http://<hostname>.local on networks with mDNS.\n"
  "hostname = " DEF_HOSTNAME "\n"
  "http_port = 80\n";

static char s_status[128] = "not started";

static void applyDefaults() {
  g_net.apMode     = (strcmp(DEF_WIFI_MODE, "ap") == 0);
  g_net.staSsid    = DEF_STA_SSID;
  g_net.staPass    = DEF_STA_PASS;
  g_net.apSsid     = DEF_AP_SSID;
  g_net.apPass     = DEF_AP_PASS;
  g_net.hostname   = DEF_HOSTNAME;
  g_net.httpPort   = DEF_HTTP_PORT;
  g_net.staTimeout = DEF_STA_TIMEOUT_MS;
}

static String trim(const String &s) {
  String t = s;
  t.trim();
  return t;
}

void netLoadConfig() {
  applyDefaults();

  if (!g_rec.sdOk) {
    LOG_LIVE(LVL_WARN, "no SD card - using the network settings compiled into the firmware");
    return;
  }

  if (!SD.exists(CONFIG_PATH)) {
    File f = SD.open(CONFIG_PATH, FILE_WRITE);
    if (f) {
      f.print((const __FlashStringHelper *)DEFAULT_CONFIG);
      f.close();
      LOG_LIVE(LVL_INFO, "created %s on the SD card - edit it to set your Wi-Fi",
               CONFIG_PATH);
    } else {
      LOG_LIVE(LVL_WARN, "could not create %s", CONFIG_PATH);
    }
    return;
  }

  File f = SD.open(CONFIG_PATH, FILE_READ);
  if (!f) { LOG_LIVE(LVL_WARN, "could not open %s", CONFIG_PATH); return; }

  uint16_t applied = 0;
  while (f.available()) {
    String line = trim(f.readStringUntil('\n'));
    if (!line.length() || line[0] == '#' || line[0] == ';') continue;

    const int eq = line.indexOf('=');
    if (eq < 0) continue;

    const String key = trim(line.substring(0, eq));
    const String val = trim(line.substring(eq + 1));

    if      (key == "mode")           { g_net.apMode = !val.equalsIgnoreCase("sta"); }
    else if (key == "wifi_ssid")      { g_net.staSsid = val; }
    else if (key == "wifi_pass")      { g_net.staPass = val; }
    else if (key == "ap_ssid")        { g_net.apSsid = val; }
    else if (key == "ap_pass")        { g_net.apPass = val; }
    else if (key == "hostname")       { g_net.hostname = val; }
    else if (key == "http_port")      { g_net.httpPort = (uint16_t)val.toInt(); }
    else if (key == "sta_timeout_ms") { g_net.staTimeout = (uint32_t)val.toInt(); }
    else continue;
    applied++;
  }
  f.close();

  g_net.fromFile = true;
  LOG_LIVE(LVL_INFO, "loaded %s (%u settings)", CONFIG_PATH, applied);
  /* Passwords are deliberately not logged. */
  LOG_FILE(LVL_INFO, "config: mode=%s ap_ssid='%s' wifi_ssid='%s' host='%s' port=%u timeout=%lu",
           g_net.apMode ? "ap" : "sta", g_net.apSsid.c_str(), g_net.staSsid.c_str(),
           g_net.hostname.c_str(), g_net.httpPort, (unsigned long)g_net.staTimeout);
}

static void startAp(const char *why) {
  WiFi.mode(WIFI_AP);
  WiFi.softAPsetHostname(g_net.hostname.c_str());

  const bool open = g_net.apPass.length() < 8;
  if (open && g_net.apPass.length() > 0) {
    LOG_LIVE(LVL_WARN, "ap_pass is shorter than 8 characters - starting an OPEN hotspot");
  }
  WiFi.softAP(g_net.apSsid.c_str(), open ? nullptr : g_net.apPass.c_str());

  snprintf(s_status, sizeof(s_status), "AP '%s' %s ip=%s",
           g_net.apSsid.c_str(), open ? "(open)" : "(protected)",
           WiFi.softAPIP().toString().c_str());
  LOG_LIVE(LVL_INFO, "HOTSPOT '%s' is up%s - open http://%s in a browser",
           g_net.apSsid.c_str(), why, WiFi.softAPIP().toString().c_str());
}

/* Set when the driver itself could not be brought up. Retrying that is not a
 * recovery strategy - the memory it wanted is not going to appear while the
 * logger is recording - and each attempt reprints four lines of ESP-IDF
 * errors, which is how the one message that explains the fault scrolls off
 * the top of somebody's serial monitor. */
static bool s_wifiDead = false;

/* Take the radio's buffers out of the shared heap.
 *
 * WHY THIS IS ONE LINE AND NOT A RE-INITIALISATION
 * ------------------------------------------------
 * The first version of this stopped the radio, deinitialised it, and called
 * esp_wifi_init() again with sixteen static receive buffers. It compiled, it
 * passed the host tests, and on the bench it HUNG THE BOARD: mDNS reported
 * "Failed starting MDNS" twice, setup() never finished, loop() never ran, and
 * because logService() only drains the log queue from loop() the serial
 * capture contained nothing but ESP-IDF error lines - 575 bytes for a ten
 * minute run. Two experiment runs were lost to it before the pattern showed.
 *
 * The reason is that wifiLowLevelInit() creates the default netifs and
 * registers the event handlers around its esp_wifi_init(), and tracks all of
 * that in a private `lowLevelInitDone`. Tearing the driver down from outside
 * leaves the core believing it is still up, holding netif pointers into a
 * driver that no longer exists.
 *
 * The core already has the switch, and it is public:
 *
 *     if (!WiFiGenericClass::useStaticBuffers()) {   // WiFiGeneric.cpp
 *         cfg.static_rx_buf_num  = 4;
 *         cfg.dynamic_rx_buf_num = 32;
 *         cfg.tx_buf_type        = 1;
 *         cfg.static_tx_buf_num  = 0;
 *         cfg.cache_tx_buf_num   = 4;
 *     }
 *
 * Those five lines are the whole problem. Set the flag and they are skipped,
 * so the config stays as WIFI_INIT_CONFIG_DEFAULT() built it from sdkconfig:
 *
 *               core's override      sdkconfig default
 *     static rx        4                    8
 *     dynamic rx      32                   32
 *     tx type          1 (dynamic)          0 (STATIC)
 *     static tx        0                    8
 *     cache tx         4                   16
 *
 * So it doubles the static receive buffers and moves the entire transmit path
 * off the shared heap. It does NOT reduce dynamic_rx_buf_num - that number
 * lives in sdkconfig, and sdkconfig belongs to the precompiled framework. Be
 * clear about that: this is a partial measure against the mechanism in
 * UPSTREAM_BUGS.md #28, not a cure for it, and it is the largest one available
 * without building the framework from source.
 *
 * It must be called BEFORE anything touches the radio, because the flag is
 * only read inside wifiLowLevelInit() and that runs once. The core warns if it
 * is set too late; netBegin() calls this first for that reason. */
static void useStaticWifiBuffers() {
#if WIFI_STATIC_BUFFERS
  /* No WiFi.mode() here, and none above it. Calling one would run
   * wifiLowLevelInit() with the core's 4/32 already baked in, and the flag
   * would then change nothing at all. */
  WiFi.useStaticBuffers(true);
#endif
}

void netBegin() {
  /* First, before WiFi.persistent() and before any mode is set: the core reads
   * this flag once, inside its own lazy init, and ignores it afterwards. */
  useStaticWifiBuffers();
  WiFi.persistent(false);

  if (g_net.apMode) { startAp(""); return; }

  WiFi.mode(WIFI_STA);
  WiFi.setHostname(g_net.hostname.c_str());
  WiFi.setSleep(false);                 /* keeps the dashboard responsive */

  /* begin() returns a wl_status_t, NOT a bool - and WL_CONNECT_FAILED is 4, so
   * testing it with ! would never fire. It is the code the core returns when
   * wifiLowLevelInit() could not bring the driver up at all, which on this
   * firmware means one thing in practice: esp_wifi_init could not get its
   * memory, and the core printed "STA enable failed!" without ever mentioning
   * memory. Said plainly here, with the numbers that fix it, because the
   * alternative is reading ESP-IDF error codes off a serial log.
   *
   * This is NOT the same as failing to join: a wrong password or an absent
   * access point still starts the driver and shows up as a timeout below. */
  if (WiFi.begin(g_net.staSsid.c_str(), g_net.staPass.c_str())
        == WL_CONNECT_FAILED) {
    LOG_LIVE(LVL_ERROR, "the Wi-Fi driver would not start - almost always out "
                        "of memory (esp_wifi_init -> ESP_ERR_NO_MEM), not a "
                        "wrong SSID. %lu bytes free, largest block %lu. Lower "
                        "FRAME_QUEUE_LEN or SD_BLOCK_BYTES in config.h and "
                        "reflash; recording is unaffected and continues.",
             (unsigned long)memStat().freeNow,
             (unsigned long)memLargestBlock());
    snprintf(s_status, sizeof(s_status), "Wi-Fi driver failed to start");
    s_wifiDead = true;
    /* No AP fallback: it would need the same allocation and fail the same way,
     * and a second identical failure in the log helps nobody. */
    g_net.apMode = false;
    return;
  }

  LOG_LIVE(LVL_INFO, "joining Wi-Fi '%s' ...", g_net.staSsid.c_str());

  const uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (g_net.staTimeout && (millis() - t0) > g_net.staTimeout) {
      LOG_LIVE(LVL_WARN, "could not join '%s' in %lu ms", g_net.staSsid.c_str(),
               (unsigned long)g_net.staTimeout);
      startAp(" as a fallback");
      g_net.apMode = true;
      return;
    }
    delay(200);
  }

  snprintf(s_status, sizeof(s_status), "STA '%s' ip=%s rssi=%d dBm",
           g_net.staSsid.c_str(), WiFi.localIP().toString().c_str(), WiFi.RSSI());
  LOG_LIVE(LVL_INFO, "connected to '%s' - open http://%s in a browser",
           g_net.staSsid.c_str(), WiFi.localIP().toString().c_str());
}

/* ---- Is the link really up? ------------------------------------------------
 * WiFi.status() only says the radio is associated. In recording 200 it said
 * "connected" for 30 minutes while nothing got through, and since the only
 * recovery was "reconnect when status says disconnected", the board never
 * came back on its own. So: one ICMP echo to the gateway every
 * WIFI_PROBE_EVERY_MS, sent with a raw lwIP pcb inside the tcpip thread - no
 * socket, no task, ~100 bytes. WIFI_PROBE_MISSES unanswered in a row force a
 * reconnect. Armed only once the gateway HAS answered: a router that ignores
 * pings must not cause a reconnect every 90 s. Recording is not affected
 * either way - Wi-Fi lives on the other core. */
#if defined(ARDUINO_ARCH_ESP32)
#define PROBE_ID 0x4C44
static struct raw_pcb   *s_pingPcb  = nullptr;
static ip_addr_t         s_pingDst;
static volatile uint16_t s_pingSeq  = 0;
static volatile bool     s_pingGot  = false;
static bool     s_probeArmed = false;   /* gateway has answered at least once */
static bool     s_probeOut   = false;   /* a probe is waiting for its answer  */
static uint8_t  s_probeMiss  = 0;
static uint32_t s_probeMs    = 0;
uint32_t g_wifiKicks = 0;               /* forced reconnects since boot       */
#if MEM_TEST_ENDPOINT
uint32_t g_probeTestDst = 0;            /* test only: probe this address instead */
#endif

static u8_t probeRecv(void *, struct raw_pcb *, struct pbuf *p, const ip_addr_t *) {
  if (p->len < IP_HLEN) return 0;
  const struct ip_hdr *iph = (const struct ip_hdr *)p->payload;
  const uint16_t hl = (uint16_t)(IPH_HL(iph) * 4);
  if (p->len < hl + sizeof(struct icmp_echo_hdr)) return 0;
  const struct icmp_echo_hdr *e =
      (const struct icmp_echo_hdr *)((const uint8_t *)p->payload + hl);
  if (ICMPH_TYPE(e) != ICMP_ER || e->id != PROBE_ID ||
      e->seqno != lwip_htons(s_pingSeq)) return 0;   /* not ours: lwIP carries on */
  s_pingGot = true;
  pbuf_free(p);
  return 1;
}

static void probeSendFn(void *) {
  if (!s_pingPcb) {
    s_pingPcb = raw_new(IP_PROTO_ICMP);
    if (!s_pingPcb) return;
    raw_recv(s_pingPcb, probeRecv, nullptr);
    raw_bind(s_pingPcb, IP_ADDR_ANY);
  }
  struct pbuf *p = pbuf_alloc(PBUF_IP, sizeof(struct icmp_echo_hdr) + 8, PBUF_RAM);
  if (!p) return;
  struct icmp_echo_hdr *e = (struct icmp_echo_hdr *)p->payload;
  ICMPH_TYPE_SET(e, ICMP_ECHO);
  ICMPH_CODE_SET(e, 0);
  e->id     = PROBE_ID;
  e->seqno  = lwip_htons(s_pingSeq);
  memset((uint8_t *)e + sizeof(*e), 0, 8);
  e->chksum = 0;
  e->chksum = inet_chksum(e, p->len);
  raw_sendto(s_pingPcb, p, &s_pingDst);
  pbuf_free(p);
}

static void probeService() {
  if (millis() - s_probeMs < (uint32_t)WIFI_PROBE_EVERY_MS) return;
  s_probeMs = millis();

  if (s_probeOut) {
    if (s_pingGot) {
      if (!s_probeArmed)
        LOG_LIVE(LVL_INFO, "Wi-Fi check armed: the gateway answers pings");
      else if (s_probeMiss)
        LOG_LIVE(LVL_INFO, "Wi-Fi check: gateway answering again after %u miss(es)",
                 (unsigned)s_probeMiss);
      s_probeArmed = true;
      s_probeMiss  = 0;
    } else if (s_probeArmed && ++s_probeMiss >= WIFI_PROBE_MISSES) {
      LOG_LIVE(LVL_WARN, "Wi-Fi says connected (rssi %d dBm) but the gateway has "
               "not answered for %lu s - forcing a reconnect",
               WiFi.RSSI(), (unsigned long)((uint32_t)s_probeMiss * WIFI_PROBE_EVERY_MS / 1000));
      g_wifiKicks++;
      s_probeMiss = 0;
      s_probeOut  = false;
      WiFi.reconnect();
      return;
    }
  }

  uint32_t dst = (uint32_t)WiFi.gatewayIP();
#if MEM_TEST_ENDPOINT
  if (g_probeTestDst) dst = g_probeTestDst;
#endif
  if (!dst) return;
  ip_addr_set_ip4_u32(&s_pingDst, dst);
  s_pingSeq  = (uint16_t)(s_pingSeq + 1);
  s_pingGot  = false;
  s_probeOut = (tcpip_try_callback(probeSendFn, nullptr) == ERR_OK);
}

#else
uint32_t g_wifiKicks = 0;
static void probeService() {}
static bool s_probeOut = false;
#endif

void netService() {
  if (s_wifiDead) return;
  if (!g_net.apMode && WiFi.status() == WL_CONNECTED) probeService();
  else s_probeOut = false;

  static uint32_t last = 0;
  if (millis() - last < 5000) return;
  last = millis();

  if (g_net.apMode) {
    snprintf(s_status, sizeof(s_status), "AP '%s' ip=%s clients=%d",
             g_net.apSsid.c_str(), WiFi.softAPIP().toString().c_str(),
             WiFi.softAPgetStationNum());
  } else if (WiFi.status() == WL_CONNECTED) {
    snprintf(s_status, sizeof(s_status), "STA '%s' ip=%s rssi=%d dBm",
             g_net.staSsid.c_str(), WiFi.localIP().toString().c_str(), WiFi.RSSI());
  } else {
    snprintf(s_status, sizeof(s_status), "STA '%s' DISCONNECTED", g_net.staSsid.c_str());
    /* Reconnect quietly; recording is unaffected either way. */
    WiFi.reconnect();
  }
}

bool   netIsAp() { return g_net.apMode; }
String netIp()   { return g_net.apMode ? WiFi.softAPIP().toString()
                                       : WiFi.localIP().toString(); }
const char *netStatusLine() { return s_status; }
