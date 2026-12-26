#include "memtrace.h"

#if defined(MEM_TRACE) && MEM_TRACE && defined(ARDUINO_ARCH_ESP32)
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string.h>
#include "logger.h"

/* ---- the table --------------------------------------------------------
 * Open addressing on the pointer. Only allocations made after
 * memTraceStart() go in, so it holds the transient ones - Wi-Fi and lwIP
 * buffers, request strings - not the frame maps loaded at boot. Static and
 * DRAM: the wrappers run inside the heap's own callers, sometimes from IRAM
 * code with the flash cache off. */
#define MT_SLOTS 512                      /* power of two */
#define MT_TAGS  16
struct MtSlot { void *p; uint32_t sizeTag; };          /* size<<8 | tag */
static DRAM_ATTR MtSlot   s_slot[MT_SLOTS];
static DRAM_ATTR void    *s_tagTask[MT_TAGS];          /* 0 = ISR / unknown */
static DRAM_ATTR char     s_tagName[MT_TAGS][10];
static DRAM_ATTR int32_t  s_held[MT_TAGS];             /* bytes outstanding */
static DRAM_ATTR uint32_t s_count[MT_TAGS];            /* allocations outstanding */
static DRAM_ATTR int32_t  s_snapHeld[MT_TAGS];
static DRAM_ATTR uint32_t s_snapCount[MT_TAGS];
static DRAM_ATTR uint32_t s_snapFree = 0xFFFFFFFFUL, s_snapMs = 0;
static DRAM_ATTR volatile bool s_snapNew = false;
static DRAM_ATTR volatile bool s_on = false;
static DRAM_ATTR uint32_t s_untracked = 0;
static DRAM_ATTR uint32_t s_bigSize = 0;  /* largest single allocation since the last snapshot log */
static DRAM_ATTR uint8_t  s_bigTag = 0;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

extern "C" {
void *__real_heap_caps_malloc(size_t size, uint32_t caps);
void *__real_heap_caps_calloc(size_t n, size_t size, uint32_t caps);
void *__real_heap_caps_realloc(void *p, size_t size, uint32_t caps);
void  __real_heap_caps_free(void *p);
void *__real_heap_caps_malloc_default(size_t size);
void *__real_heap_caps_realloc_default(void *p, size_t size);
}

static inline uint32_t IRAM_ATTR mtHash(void *p) {
  return (((uint32_t)p) >> 3) * 2654435761UL >> (32 - 9);   /* 9 bits = 512 */
}

static uint8_t IRAM_ATTR mtTag() {
  if (xPortInIsrContext()) return 0;
  void *t = (void *)xTaskGetCurrentTaskHandle();
  for (uint8_t i = 1; i < MT_TAGS; i++) {
    if (s_tagTask[i] == t) return i;
    if (!s_tagTask[i]) { s_tagTask[i] = t; s_tagName[i][0] = 0; return i; }
  }
  return 0;
}

static void IRAM_ATTR mtAdd(void *p, size_t size) {
  if (!p || !s_on) return;
  const uint32_t real = (uint32_t)size;
  portENTER_CRITICAL_SAFE(&s_mux);
  const uint8_t tag = mtTag();
  uint32_t h = mtHash(p);
  bool put = false;
  for (uint32_t k = 0; k < 16; k++, h = (h + 1) & (MT_SLOTS - 1)) {
    if (!s_slot[h].p) { s_slot[h].p = p; s_slot[h].sizeTag = (real << 8) | tag; put = true; break; }
  }
  if (put) {
    s_held[tag] += (int32_t)real;
    s_count[tag]++;
    if (real > s_bigSize) { s_bigSize = real; s_bigTag = tag; }
  } else {
    s_untracked++;
  }
  const uint32_t fr = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_8BIT);
  if (fr < s_snapFree) {
    s_snapFree = fr;
    s_snapMs = (uint32_t)(esp_timer_get_time() / 1000ULL);
    memcpy(s_snapHeld, s_held, sizeof(s_held));
    memcpy(s_snapCount, s_count, sizeof(s_count));
    s_snapNew = true;
  }
  portEXIT_CRITICAL_SAFE(&s_mux);
}

static void IRAM_ATTR mtDel(void *p) {
  if (!p || !s_on) return;
  portENTER_CRITICAL_SAFE(&s_mux);
  uint32_t h = mtHash(p);
  for (uint32_t k = 0; k < 16; k++, h = (h + 1) & (MT_SLOTS - 1)) {
    if (s_slot[h].p == p) {
      const uint8_t tag = (uint8_t)(s_slot[h].sizeTag & 0xFF);
      s_held[tag] -= (int32_t)(s_slot[h].sizeTag >> 8);
      if (s_count[tag]) s_count[tag]--;
      /* Backward-shift deletion keeps every remaining probe chain intact. */
      uint32_t hole = h;
      uint32_t j = (h + 1) & (MT_SLOTS - 1);
      s_slot[hole].p = nullptr;
      for (uint32_t n = 0; n < 16 && s_slot[j].p; n++, j = (j + 1) & (MT_SLOTS - 1)) {
        const uint32_t home = mtHash(s_slot[j].p);
        const uint32_t dHole = (hole - home) & (MT_SLOTS - 1);
        const uint32_t dJ    = (j - home) & (MT_SLOTS - 1);
        if (dHole < dJ) { s_slot[hole] = s_slot[j]; s_slot[j].p = nullptr; hole = j; }
      }
      break;
    }
  }
  portEXIT_CRITICAL_SAFE(&s_mux);
}

extern "C" {
void *IRAM_ATTR __wrap_heap_caps_malloc(size_t size, uint32_t caps) {
  void *p = __real_heap_caps_malloc(size, caps); mtAdd(p, size); return p;
}
void *IRAM_ATTR __wrap_heap_caps_calloc(size_t n, size_t size, uint32_t caps) {
  void *p = __real_heap_caps_calloc(n, size, caps); mtAdd(p, n * size); return p;
}
void *IRAM_ATTR __wrap_heap_caps_malloc_default(size_t size) {
  void *p = __real_heap_caps_malloc_default(size); mtAdd(p, size); return p;
}
void *IRAM_ATTR __wrap_heap_caps_realloc(void *o, size_t size, uint32_t caps) {
  mtDel(o);
  void *p = __real_heap_caps_realloc(o, size, caps);
  if (p) mtAdd(p, size); else if (o && size) mtAdd(o, heap_caps_get_allocated_size(o));
  return p;
}
void *IRAM_ATTR __wrap_heap_caps_realloc_default(void *o, size_t size) {
  mtDel(o);
  void *p = __real_heap_caps_realloc_default(o, size);
  if (p) mtAdd(p, size); else if (o && size) mtAdd(o, heap_caps_get_allocated_size(o));
  return p;
}
void IRAM_ATTR __wrap_heap_caps_free(void *p) { mtDel(p); __real_heap_caps_free(p); }
}

void memTraceStart() {
  memset(s_slot, 0, sizeof(s_slot));
  memset(s_held, 0, sizeof(s_held));
  memset(s_count, 0, sizeof(s_count));
  s_snapFree = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_8BIT);
  s_on = true;
  LOG_FILE(LVL_INFO, "memtrace: on, %u slots, baseline free %lu B - every "
                     "allocation from here on is counted against its task",
           (unsigned)MT_SLOTS, (unsigned long)s_snapFree);
}

uint32_t memTraceUntracked() { return s_untracked; }

/* Stack headroom of every task worth sizing, once a minute: the smallest
 * free stack each has ever had, in bytes. */
static void memTraceStacks() {
  static uint32_t last = 0;
  if (millis() - last < 60000UL) return;
  last = millis();
  static const char *const names[] = {"can", "writer", "loopTask", "web", "memwalk",
                                      "tiT", "wifi", "async_tcp", "arduino_events", "esp_timer"};
  char line[150]; size_t o = snprintf(line, sizeof(line), "memtrace stacks free:");
  for (const char *n : names) {
    TaskHandle_t h = xTaskGetHandle(n);
    if (!h || o >= sizeof(line)) continue;
    o += snprintf(line + o, sizeof(line) - o, " %s=%u", n,
                  (unsigned)uxTaskGetStackHighWaterMark(h));
  }
  LOG_LIVE(LVL_INFO, "%s", line);
}

/* Who holds the heap NOW, once a minute - the lows alone cannot explain a
 * steady level that sits lower than it should. Top six holders. */
static void memTraceNow() {
  static uint32_t last = 0;
  /* every second through the first 15 s (the boot dip), then once a minute */
  if (millis() - last < (millis() < 15000UL ? 1000UL : 60000UL)) return;
  last = millis();
  int32_t held[MT_TAGS]; uint32_t cnt[MT_TAGS];
  portENTER_CRITICAL(&s_mux);
  memcpy(held, s_held, sizeof(held));
  memcpy(cnt, s_count, sizeof(cnt));
  portEXIT_CRITICAL(&s_mux);
  for (uint8_t i = 1; i < MT_TAGS; i++) {
    if (s_tagTask[i] && !s_tagName[i][0]) {
      const char *n = pcTaskGetName((TaskHandle_t)s_tagTask[i]);
      snprintf(s_tagName[i], sizeof(s_tagName[i]), "%s", n ? n : "?");
    }
  }
  uint8_t order[MT_TAGS];
  for (uint8_t i = 0; i < MT_TAGS; i++) order[i] = i;
  for (uint8_t i = 0; i < MT_TAGS; i++)
    for (uint8_t j = i + 1; j < MT_TAGS; j++)
      if (held[order[j]] > held[order[i]]) { uint8_t t = order[i]; order[i] = order[j]; order[j] = t; }
  char line[150]; size_t o = snprintf(line, sizeof(line), "memtrace now free=%lu:",
                                      (unsigned long)heap_caps_get_free_size(MALLOC_CAP_8BIT));
  for (uint8_t k = 0; k < 6 && o < sizeof(line); k++) {
    const uint8_t t = order[k];
    if (held[t] <= 0) break;
    o += snprintf(line + o, sizeof(line) - o, " %s=%ldB/%lu",
                  t ? s_tagName[t] : "isr", (long)held[t], (unsigned long)cnt[t]);
  }
  LOG_LIVE(LVL_INFO, "%s", line);

  /* What the two largest holders hold: their live blocks as size x count. */
  for (uint8_t k = 0; k < 2; k++) {
    const uint8_t t = order[k];
    if (held[t] <= 0) break;
    static uint32_t sz[64], n[64];
    uint8_t u = 0;
    portENTER_CRITICAL(&s_mux);
    for (uint32_t i = 0; i < MT_SLOTS; i++) {
      if (!s_slot[i].p || (uint8_t)(s_slot[i].sizeTag & 0xFF) != t) continue;
      const uint32_t s = s_slot[i].sizeTag >> 8;
      uint8_t j = 0;
      while (j < u && sz[j] != s) j++;
      if (j == u && u < 64) { sz[u] = s; n[u] = 0; u++; }
      if (j < u) n[j]++;
    }
    portEXIT_CRITICAL(&s_mux);
    for (uint8_t a = 0; a < u; a++)
      for (uint8_t b = a + 1; b < u; b++)
        if (sz[b] * n[b] > sz[a] * n[a]) { uint32_t x = sz[a]; sz[a] = sz[b]; sz[b] = x; x = n[a]; n[a] = n[b]; n[b] = x; }
    char l2[150];
    size_t q = snprintf(l2, sizeof(l2), "memtrace %s blocks:", t ? s_tagName[t] : "isr");
    for (uint8_t a = 0; a < u && q < sizeof(l2) - 12; a++)
      q += snprintf(l2 + q, sizeof(l2) - q, " %lux%lu", (unsigned long)sz[a], (unsigned long)n[a]);
    LOG_LIVE(LVL_INFO, "%s", l2);
  }
}

void memTraceService() {
  memTraceStacks();
  memTraceNow();
  static uint32_t lastLog = 0;
  if (!s_snapNew || millis() - lastLog < 1000) return;
  lastLog = millis();

  int32_t held[MT_TAGS]; uint32_t cnt[MT_TAGS]; uint32_t fr, at, big; uint8_t bigTag;
  portENTER_CRITICAL(&s_mux);
  memcpy(held, s_snapHeld, sizeof(held));
  memcpy(cnt, s_snapCount, sizeof(cnt));
  fr = s_snapFree; at = s_snapMs; big = s_bigSize; bigTag = s_bigTag;
  s_snapNew = false; s_bigSize = 0;
  portEXIT_CRITICAL(&s_mux);

  /* names are looked up here, outside the wrappers */
  for (uint8_t i = 1; i < MT_TAGS; i++) {
    if (s_tagTask[i] && !s_tagName[i][0]) {
      const char *n = pcTaskGetName((TaskHandle_t)s_tagTask[i]);
      snprintf(s_tagName[i], sizeof(s_tagName[i]), "%s", n ? n : "?");
    }
  }
  /* top four holders, in one line that fits LOG_LINE_CHARS */
  uint8_t order[MT_TAGS];
  for (uint8_t i = 0; i < MT_TAGS; i++) order[i] = i;
  for (uint8_t i = 0; i < MT_TAGS; i++)
    for (uint8_t j = i + 1; j < MT_TAGS; j++)
      if (held[order[j]] > held[order[i]]) { uint8_t t = order[i]; order[i] = order[j]; order[j] = t; }
  char line[150]; size_t o = 0;
  o += snprintf(line + o, sizeof(line) - o, "memtrace low %lu B @%lus:",
                (unsigned long)fr, (unsigned long)(at / 1000));
  for (uint8_t k = 0; k < 4 && o < sizeof(line); k++) {
    const uint8_t t = order[k];
    if (held[t] <= 0) break;
    o += snprintf(line + o, sizeof(line) - o, " %s=%ldB/%lu",
                  t ? s_tagName[t] : "isr", (long)held[t], (unsigned long)cnt[t]);
  }
  if (o < sizeof(line))
    snprintf(line + o, sizeof(line) - o, " big=%lu(%s) untr=%lu", (unsigned long)big,
             bigTag ? s_tagName[bigTag] : "isr", (unsigned long)s_untracked);
  LOG_LIVE(LVL_WARN, "%s", line);
}
#endif
