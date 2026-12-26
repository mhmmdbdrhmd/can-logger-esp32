/* The CANopen bring-up sequence: the one part of this firmware that talks
 * first. Driven here entirely through its pure half - coBootFrameIn() and
 * coBootStep() - so the retries, the aborts, the node fallback and the watchdog
 * are all exercised with no controller, no SD card and no clock but this one.
 *
 * What these tests are really guarding is the ORDER and the GAPS. A sensor that
 * ignores the first NMT Start is moved by the Pre-Operational/Start re-kick,
 * and only if it is given the 100 ms and 50 ms between them; a sequence that
 * sent the three back to back would look identical in a log and work on nothing.
 */
#include "canopen_boot.h"
#include "SD.h"
#include "recorder.h"

/* NMT frames a complete bring-up emits: Start, Pre-Operational, Start,
 * Start(second node), Start(all) - plus the optional Pre-Operational sent ahead
 * of the SDO writes. */
/* Three from the reference firmware - Start, Pre-Operational, Start - plus
 * whichever optional frames config.h has switched on. Derived, so a config
 * change cannot leave this quietly wrong. */
static const size_t NMT_EXPECTED = 3
  + (CANOPEN_PREOP_BEFORE_SDO ? 1 : 0)
  + (g_coCfg.startAlso        ? 1 : 0)
  + (CANOPEN_START_ALL        ? 1 : 0);
#include <string>
#include <vector>
#include <stdio.h>

/* The node the fixture below configures. */
static const uint8_t kTestNode = 1;

/* The bring-up reads its sequence off the card, so the test needs one. */
FakeSD SD;

uint32_t   g_fakeMs = 0;
FakeSerial Serial;
FakeEsp    ESP;

/* canopen_boot.cpp's firmware half puts every frame it sends into the
 * recording. Nothing here runs that path, but the symbol has to resolve. */
QueueHandle_t g_frameQueue = nullptr;
RecStatus     g_rec;           /* the bring-up glue reads .recording / .sdOk */

static int failures = 0;

static void ck(const char *what, bool ok, const std::string &d = "") {
  if (ok) printf("  ok   %-40s %s\n", what, d.c_str());
  else  { printf("  FAIL %-40s %s\n", what, d.c_str()); failures++; }
}
static void eq(const char *what, const std::string &got, const std::string &want) {
  if (got == want) printf("  ok   %-40s %s\n", what, got.c_str());
  else { printf("  FAIL %-40s\n       got  %s\n       want %s\n",
                what, got.c_str(), want.c_str()); failures++; }
}

/* ------------------------------------------------------------------------ *
 *  A bus, simulated one millisecond at a time.
 *
 *  `sdoReply`: 0 = answer every request with an acknowledgement, 1 = abort the
 *  object named by `abortAt`, 2 = never answer anything.
 * ---------------------------------------------------------------------- */
struct Sim {
  CoBoot   b;
  uint32_t t = 0;

  std::vector<std::string> sent;   /* "id:bytes" in the order they went out  */
  std::vector<uint32_t>    sentAt;
  std::vector<std::string> notes;

  uint8_t  answer   = 0;           /* 0 ack, 1 abort, 2 silence              */
  int      abortAt  = -1;          /* object index to abort, -1 = all        */
  uint32_t replyMs  = 5;           /* how long the node takes to answer      */
  uint8_t  node     = kTestNode;

  /* A reply owed to a request already sent. */
  bool     replyDue = false;
  uint32_t replyAt  = 0;
  bool     replyAbort = false;

  uint32_t hbAt   = 0;             /* 0 = never                              */
  uint8_t  hbNode = 0;
  uint32_t pdoEvery = 0;           /* 0 = the node never produces a PDO      */

  void begin() { coBootReset(b, 0); t = 0; }

  static std::string hex(const CoBootFrame &f) {
    char s[64];
    int n = snprintf(s, sizeof(s), "%03lX:", (unsigned long)f.id);
    for (uint8_t i = 0; i < f.len; i++)
      n += snprintf(s + n, sizeof(s) - (size_t)n, "%02X", f.data[i]);
    return s;
  }

  void feed(uint32_t id, std::initializer_list<uint8_t> bytes) {
    uint8_t d[8] = {0};
    uint8_t n = 0;
    for (uint8_t v : bytes) d[n++] = v;
    coBootFrameIn(b, t, id, false, d, n);
  }

  void run(uint32_t untilMs) {
    for (; t <= untilMs; t++) {
      if (hbAt && t == hbAt) feed((uint32_t)0x700u + hbNode, {0x7F});
      if (pdoEvery && t && (t % pdoEvery) == 0)
        feed((uint32_t)0x180u + node, {0, 0, 0, 0, 0, 0});

      if (replyDue && t >= replyAt) {
        replyDue = false;
        if (replyAbort) feed((uint32_t)0x580u + node, {0x80, 0, 0, 0, 0x00, 0x00, 0x01, 0x06});
        else            feed((uint32_t)0x580u + node, {0x60, 0, 0, 0, 0, 0, 0, 0});
      }

      const CoBootOut o = coBootStep(b, t);
      if (o.note) notes.push_back(coBootNoteText(o.note));
      if (!o.send) continue;

      sent.push_back(hex(o.frame));
      sentAt.push_back(t);

      if ((o.frame.id & 0x780u) == 0x600u && answer != 2) {
        const int idx = (int)b.sdoIndex;
        replyDue   = true;
        replyAt    = t + replyMs;
        replyAbort = (answer == 1) && (abortAt < 0 || abortAt == idx);
      }
    }
  }

  std::string joined() const {
    std::string s;
    for (size_t i = 0; i < sent.size(); i++) { if (i) s += " "; s += sent[i]; }
    return s;
  }
  std::string noteList() const {
    std::string s;
    for (size_t i = 0; i < notes.size(); i++) { if (i) s += ","; s += notes[i]; }
    return s;
  }
  int count(const char *needle) const {
    int n = 0;
    for (const auto &s : sent) if (s.rfind(needle, 0) == 0) n++;
    return n;
  }
};

/* The nine frames a clean bring-up puts on the wire, in order. Built from the
 * table in canopen_boot.cpp rather than typed out, so a change to the objects
 * updates the expectation and a change to the ORDER does not. */
static std::string expectedSequence(uint8_t node) {
  std::string s;
  char buf[64];
  if (CANOPEN_PREOP_BEFORE_SDO) {
    /* Configuration happens in pre-operational, so this goes out FIRST -
     * before any SDO. A node left OPERATIONAL by a previous session (the
     * usual state after reflashing over USB, which does not power-cycle the
     * sensor) aborts every write without it. */
    snprintf(buf, sizeof(buf), "000:80%02X", node);
    s += buf;
  }
  for (uint8_t i = 0; i < g_coCfg.sdoCount; i++) {
    const CoSdoObject &o = g_coCfg.sdo[i];
    const uint8_t cs = o.len == 1 ? 0x2F : o.len == 2 ? 0x2B : o.len == 3 ? 0x27 : 0x23;
    int n = snprintf(buf, sizeof(buf), "%03X:%02X%02X%02X%02X",
                     0x600 + node, cs, o.index & 0xFF, o.index >> 8, o.sub);
    for (uint8_t k = 0; k < 4; k++)
      n += snprintf(buf + n, sizeof(buf) - (size_t)n, "%02X",
                    k < o.len ? (uint8_t)(o.value >> (8 * k)) : 0);
    if (!s.empty()) s += " ";
    s += buf;
  }
  snprintf(buf, sizeof(buf), " 000:01%02X 000:80%02X 000:01%02X", node, node, node);
  s += buf;
  if (g_coCfg.startAlso && g_coCfg.startAlso != node) {
    snprintf(buf, sizeof(buf), " 000:01%02X", (unsigned)g_coCfg.startAlso);
    s += buf;
  }
  if (CANOPEN_START_ALL) s += " 000:0100";
  return s;
}

/* A neutral fixture. These are ordinary CiA 301 objects - producer heartbeat
 * time and a TPDO transmission type - chosen because they are the same on
 * every CANopen device, so the test exercises the sequence and not a vendor.
 * The firmware reads the real table off the card; the test writes it here. */

static void loadTestConfig() {
  memset(&g_coCfg, 0, sizeof(g_coCfg));
  g_coCfg.node      = kTestNode;
  g_coCfg.startAlso = 0;
  const CoSdoObject objs[] = {
    { 0x1017, 0x00, 2, 1000 },   /* producer heartbeat time, ms  */
    { 0x1800, 0x02, 1, 0xFF },   /* TPDO1 transmission type      */
    { 0x1801, 0x02, 1, 0xFF },   /* TPDO2 transmission type      */
  };
  for (uint8_t i = 0; i < (uint8_t)(sizeof(objs)/sizeof(objs[0])); i++)
    g_coCfg.sdo[g_coCfg.sdoCount++] = objs[i];
  g_coCfg.loaded = 1;
}

int main() {
  loadTestConfig();

  printf("\n== /canopen.txt ==\n");
  {
    SDFiles::all()["/canopen.txt"] =
      "# a comment\n"
      "node = 3\n"
      "start_also = 0x05\n"
      "sdo = 0x1017:00:2:1000\n"
      "sdo = 0x1800:02:1:255\n"
      "sdo = nonsense\n"            /* counted and skipped, not fatal */
      "unknown_key = 1\n";
    ck("a file with a node is accepted", coBootLoad("/canopen.txt"));
    ck("the node is read", g_coCfg.node == 3, std::to_string(g_coCfg.node));
    ck("so is a second node to start", g_coCfg.startAlso == 5,
       std::to_string(g_coCfg.startAlso));
    ck("the readable objects are kept, in order", g_coCfg.sdoCount == 2 &&
       g_coCfg.sdo[0].index == 0x1017 && g_coCfg.sdo[0].len == 2 &&
       g_coCfg.sdo[0].value == 1000 && g_coCfg.sdo[1].index == 0x1800 &&
       g_coCfg.sdo[1].value == 255, std::to_string(g_coCfg.sdoCount));

    /* A file that names no node cannot address anything, so nothing is sent -
       which is the only safe answer for a transmitter nobody armed. */
    SDFiles::all()["/nonode.txt"] = "sdo = 0x1017:00:2:1000\n";
    ck("a file with no node is refused", !coBootLoad("/nonode.txt"));
    ck("and leaves the bring-up disarmed", g_coCfg.loaded == 0);

    ck("a missing file is refused too", !coBootLoad("/not-there.txt"));
    loadTestConfig();          /* back to the fixture for the rest */
  }
  printf("CANopen bring-up\n");

  /* ---- the whole sequence, node answering ---------------------------- */
  {
    Sim s;
    s.begin();
    s.hbAt = 600; s.hbNode = kTestNode;
    s.run(4000);

    eq("clean run puts out exactly this", s.joined(),
       expectedSequence(kTestNode));
    ck("and ends up running", s.b.state == CO_RUNNING, coBootStateText(s.b.state));
    ck("with every object acknowledged",
       s.b.sdoOk == g_coCfg.sdoCount,
       std::to_string(s.b.sdoOk) + "/" + std::to_string(g_coCfg.sdoCount));
  }

  /* ---- nothing leaves before the recording file is open --------------- */
  {
    Sim s;
    s.begin();
    s.hbAt = 10; s.hbNode = kTestNode;
    s.run(CANOPEN_BOOT_DELAY_MS - 1);
    ck("silent until CANOPEN_BOOT_DELAY_MS", s.sent.empty(),
       std::to_string(s.sent.size()) + " frames");
  }

  /* ---- the gaps between the three NMT frames are the whole point ------ */
  {
    Sim s;
    s.begin();
    s.hbAt = 600; s.hbNode = kTestNode;
    s.run(4000);

    std::vector<uint32_t> nmt;
    for (size_t i = 0; i < s.sent.size(); i++)
      if (s.sent[i].rfind("000:", 0) == 0) nmt.push_back(s.sentAt[i]);

    /* Five, plus the pre-operational that CANOPEN_PREOP_BEFORE_SDO puts in
     * front of the SDO writes. Derived from the flag, not written out, so
     * flipping the flag does not leave this assertion quietly wrong - which is
     * exactly what happened when the flag was introduced. */
    ck("the expected NMT frames go out", nmt.size() == NMT_EXPECTED,
       std::to_string(nmt.size()) + " of " + std::to_string(NMT_EXPECTED));
    if (nmt.size() == NMT_EXPECTED) {
      /* The re-kick sequence starts AFTER the configuration pre-operational,
       * so index from it rather than from zero. Without this the gaps being
       * measured are the settle time and the SDO exchange, which are not the
       * thing under test and would pass or fail for unrelated reasons. */
      const size_t k = CANOPEN_PREOP_BEFORE_SDO ? 1 : 0;
      ck("Start -> Pre-Operational waits 100 ms", nmt[k + 1] - nmt[k] == 100,
         std::to_string(nmt[k + 1] - nmt[k]) + " ms");
      ck("Pre-Operational -> Start waits 50 ms", nmt[k + 2] - nmt[k + 1] == 50,
         std::to_string(nmt[k + 2] - nmt[k + 1]) + " ms");
    }
  }

  /* ---- an object the node refuses must not cost it its Start ---------- */
  {
    Sim s;
    s.begin();
    s.hbAt = 600; s.hbNode = kTestNode;
    s.answer = 1; s.abortAt = 2;
    s.run(4000);

    ck("an abort still sends every object", s.count("601:") == g_coCfg.sdoCount,
       std::to_string(s.count("601:")));
    ck("an abort still reaches the NMT Start", s.b.state == CO_RUNNING,
       coBootStateText(s.b.state));
    ck("and the abort is reported",
       s.noteList().find("sdo abort") != std::string::npos, s.noteList());
    ck("with one object short",
       s.b.sdoOk == g_coCfg.sdoCount - 1, std::to_string(s.b.sdoOk));
  }

  /* ---- silence: retried once per object, then moved past -------------- */
  {
    Sim s;
    s.begin();
    s.hbAt = 600; s.hbNode = kTestNode;
    s.answer = 2;
    /* Every object costs (retries + 1) timeouts. */
    s.run(600 + (uint32_t)g_coCfg.sdoCount * (CANOPEN_SDO_RETRIES + 1)
                * CANOPEN_SDO_TIMEOUT_MS + 1000);

    ck("a silent node is retried, not abandoned",
       s.count("601:") == g_coCfg.sdoCount * (CANOPEN_SDO_RETRIES + 1),
       std::to_string(s.count("601:")) + " requests for "
         + std::to_string((int)g_coCfg.sdoCount) + " objects");
    ck("and is still told to start", s.count("000:") == NMT_EXPECTED,
       std::to_string(s.count("000:")) + " of "
         + std::to_string(NMT_EXPECTED));
    ck("with nothing acknowledged", s.b.sdoOk == 0,
       std::to_string(s.b.sdoOk));
  }

  /* ---- the node fallback ---------------------------------------------- */
  {
    Sim s;
    s.begin();
    s.hbAt = 600; s.hbNode = 0x0C;          /* somebody else entirely */
    s.node = 0x0C;
    /* The pinned node has to be given the whole window to answer before
     * anything else is considered. */
    s.run(CANOPEN_BOOT_DELAY_MS + CANOPEN_HB_WINDOW_MS + 4000);

    if (CANOPEN_NODE_FALLBACK) {
      ck("a different node is adopted when the pinned one is silent",
         s.b.node == 0x0C, std::to_string(s.b.node));
      ck("and the sequence is addressed to it",
         s.count("60C:") == g_coCfg.sdoCount, s.joined().substr(0, 20));
      ck("loudly", s.noteList().find("node fallback") != std::string::npos,
         s.noteList());
    } else {
      ck("the pinned node is used regardless",
         s.b.node == kTestNode, std::to_string(s.b.node));
    }
  }

  /* ---- nobody at all --------------------------------------------------- */
  {
    Sim s;
    s.begin();
    s.answer = 2;
    s.run(CANOPEN_BOOT_DELAY_MS + CANOPEN_HB_WINDOW_MS - 1);
    ck("no heartbeat means no frames until the window closes",
       s.sent.empty(), std::to_string(s.sent.size()) + " frames");

    s.run(CANOPEN_BOOT_DELAY_MS + CANOPEN_HB_WINDOW_MS
          + (uint32_t)g_coCfg.sdoCount * (CANOPEN_SDO_RETRIES + 1)
            * CANOPEN_SDO_TIMEOUT_MS + 1000);
    ck("then the pinned node is configured anyway",
       s.b.node == kTestNode && s.count("000:") == NMT_EXPECTED,
       s.noteList());
  }

  /* ---- a node that goes quiet is brought up again --------------------- */
  {
    Sim s;
    s.begin();
    s.hbAt = 600; s.hbNode = kTestNode;
    s.pdoEvery = 100;
    s.run(4000);
    const int before = s.count("601:");
    ck("a talking node is left alone", s.b.state == CO_RUNNING,
       coBootStateText(s.b.state));
    ck("and its PDOs are noticed",
       s.noteList().find("operational") != std::string::npos, s.noteList());

    s.pdoEvery = 0;                                   /* it stops talking */
    s.run(4000 + CANOPEN_TPDO_TIMEOUT_MS + 3000);
    ck("a node that goes quiet is configured again",
       s.count("601:") > before,
       std::to_string(before) + " -> " + std::to_string(s.count("601:")));
    ck("and the watchdog says so",
       s.noteList().find("pdo lost") != std::string::npos, "");
    ck("and it runs more than once", s.b.runs >= 2,
       std::to_string(s.b.runs) + " runs");
    /* The re-run must put the node into pre-operational before writing, like
     * the first pass: a node that went quiet may still be OPERATIONAL, and an
     * operational node refuses the safety objects. Located by position, not
     * by count, because the re-kick itself also sends a pre-operational. */
    if (CANOPEN_PREOP_BEFORE_SDO) {
      size_t lost = 0;
      for (size_t i = 0; i < s.sentAt.size(); i++)
        if (s.sentAt[i] >= 4000 + CANOPEN_TPDO_TIMEOUT_MS) { lost = i; break; }
      char pre[16];
      snprintf(pre, sizeof(pre), "000:80%02X", (unsigned)kTestNode);
      ck("and the re-run starts with pre-operational",
         lost && lost < s.sent.size() && s.sent[lost] == pre,
         lost < s.sent.size() ? s.sent[lost] : std::string("nothing sent"));
    }
  }

  /* ---- an SDO reply from another node is not ours --------------------- */
  {
    Sim s;
    s.begin();
    s.hbAt = 600; s.hbNode = kTestNode;
    s.answer = 2;                       /* our node never answers          */
    s.run(700);
    const uint8_t idx = s.b.sdoIndex;
    /* Another node answering its own master on the same bus. A sequence
     * that matched on the function code alone would take this for its own
     * reply and step forward on somebody else's conversation. */
    s.feed(0x587, {0x60, 0x25, 0x10, 0x01, 0, 0, 0, 0});
    s.run(750);
    ck("another node's SDO reply is ignored", s.b.sdoIndex == idx,
       "object " + std::to_string(s.b.sdoIndex));
  }

  printf(failures ? "  %d failure(s)\n" : "  all good\n", failures);
  return failures ? 1 : 0;
}
