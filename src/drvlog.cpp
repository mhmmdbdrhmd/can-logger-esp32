#include "drvlog.h"
#include <Arduino.h>
#include "logger.h"
#include "rom/ets_sys.h"
#include "hal/uart_ll.h"
#include "soc/uart_struct.h"
#include <string.h>

/* Characters from any task (the SD writer on core 1, Wi-Fi on core 0), so a
 * spinlock, and nothing in the putc that can block or allocate. */
static char      s_ring[1024];
static uint16_t  s_head = 0, s_tail = 0;      /* head: next write, tail: next read */
static uint32_t  s_dropped = 0;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static void IRAM_ATTR drvPutc(char c) {
  /* Still on the wire when there is room - never waits for it. */
  if (uart_ll_get_txfifo_len(&UART0) > 0) uart_ll_write_txfifo(&UART0, (const uint8_t *)&c, 1);

  portENTER_CRITICAL_SAFE(&s_mux);
  const uint16_t next = (uint16_t)((s_head + 1) % sizeof(s_ring));
  if (next == s_tail) s_dropped++;
  else { s_ring[s_head] = c; s_head = next; }
  portEXIT_CRITICAL_SAFE(&s_mux);
}

void drvLogBegin() {
  ets_install_putc1(drvPutc);
}

void drvLogService() {
  /* A few lines per call: this is the loop task, and a flood (a library
   * repeating a warning) must not starve the web server behind it. */
  static char line[150];
  static uint8_t used = 0;
  for (uint8_t lines = 0; lines < 4; ) {
    char c;
    portENTER_CRITICAL(&s_mux);
    const bool have = s_tail != s_head;
    if (have) { c = s_ring[s_tail]; s_tail = (uint16_t)((s_tail + 1) % sizeof(s_ring)); }
    portEXIT_CRITICAL(&s_mux);
    if (!have) break;
    if (c == '\r') continue;
    if (c != '\n' && used < sizeof(line) - 1) { line[used++] = c; continue; }
    if (c != '\n') continue;                  /* over-long: keep the head of it */
    line[used] = 0;
    /* Only the storage path. Everything else at warning level is noise here,
     * and costly noise: WebServer alone says "content length is zero" on
     * every empty reply, ~2.5 times a second, and each line is also written
     * to the .log on the same card whose faults this is here to explain. */
    const bool storage = strstr(line, "sd_diskio") || strstr(line, "[SD.cpp") ||
                         strstr(line, "vfs_api") || strstr(line, "[FS.cpp") ||
                         strstr(line, "spi");
    if (used && storage) { LOG_LIVE(LVL_WARN, "driver: %s", line); lines++; }
    used = 0;
  }
  if (s_dropped) {
    LOG_LIVE(LVL_WARN, "driver: %lu characters of driver messages dropped",
             (unsigned long)s_dropped);
    s_dropped = 0;
  }
}
