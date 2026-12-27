#include "sddiag.h"
#include "config.h"
#include "logger.h"
#include "sd_diskio.h"

extern "C" {
#include "ff.h"
#include "diskio.h"
#include "diskio_impl.h"
unsigned short CRC16(const char *data, int length);   /* sd_diskio_crc.c */
}

/* The driver's own helpers. They have external linkage in sd_diskio.cpp but
 * no header, so they are declared here exactly as defined there. */
bool    sdWait(uint8_t pdrv, int timeout);
void    sdStop(uint8_t pdrv);
void    sdDeselectCard(uint8_t pdrv);
bool    sdSelectCard(uint8_t pdrv);
char    sdCommand(uint8_t pdrv, char cmd, unsigned int arg, unsigned int *resp);
char    sdTransaction(uint8_t pdrv, char cmd, unsigned int arg, unsigned int *resp);
DSTATUS ff_sd_initialize(uint8_t pdrv);
DSTATUS ff_sd_status(uint8_t pdrv);
DRESULT ff_sd_read(uint8_t pdrv, uint8_t *buffer, DWORD sector, UINT count);
DRESULT ff_sd_ioctl(uint8_t pdrv, uint8_t cmd, void *buff);

/* Test builds only: send a deliberately wrong CRC with every Nth block, so
 * the card refuses it with 0x0B and the whole refusal-and-retry path runs on
 * real hardware. 0 = never. */
#ifndef SD_FAULT_CRC_EVERY
#define SD_FAULT_CRC_EVERY 0
#endif

/* How many refusals are logged line by line before only the counters go on. */
#define SDDIAG_LOG_MAX     50
#define SDDIAG_TRIES       3

SdDiagStats g_sdDiag = {};

static SPIClass *s_spi  = nullptr;
static uint32_t  s_hz   = 0;
static bool      s_sdhc = true;
static uint32_t  s_logged = 0;
#if SD_FAULT_CRC_EVERY
static uint32_t  s_blocks = 0;
#endif

enum Step : uint8_t {
  ST_OK = 0, ST_SELECT, ST_CMD23, ST_CMD24, ST_CMD25, ST_BUSY_BEFORE,
  ST_REFUSED, ST_BUSY_AFTER, ST_STATUS,
};

static const char *stepName(uint8_t s) {
  switch (s) {
    case ST_SELECT:      return "card not ready for select";
    case ST_CMD23:       return "CMD23 (pre-erase count) refused";
    case ST_CMD24:       return "CMD24 (write block) refused";
    case ST_CMD25:       return "CMD25 (write blocks) refused";
    case ST_BUSY_BEFORE: return "card busy >500 ms before a block";
    case ST_REFUSED:     return "block refused";
    case ST_BUSY_AFTER:  return "card busy >500 ms after the data";
    case ST_STATUS:      return "accepted, then card status reported a fault";
    default:             return "ok";
  }
}

static const char *tokenName(uint8_t t) {
  switch (t) {
    case 0x05: return "accepted";
    case 0x0B: return "CRC error - the block was corrupted on the way";
    case 0x0D: return "write error - the card could not program it";
    case 0x00: return "no answer";
    default:   return "not a valid data response";
  }
}

/* One 512-byte data block; returns the card's data response (low 5 bits),
 * 0 if the card never became ready. Same bytes as the driver's sdWriteBytes,
 * except that the answer is returned as it came. */
static uint8_t sendBlock(uint8_t pdrv, const uint8_t *buf, uint8_t token) {
  if (!sdWait(pdrv, 500)) return 0;
  uint16_t crc = CRC16((const char *)buf, 512);
#if SD_FAULT_CRC_EVERY
  if (++s_blocks % SD_FAULT_CRC_EVERY == 0) crc ^= 0xFFFF;
#endif
  s_spi->write(token);
  s_spi->writeBytes(buf, 512);
  s_spi->write16(crc);
  return (uint8_t)(s_spi->transfer(0xFF) & 0x1F);
}

static uint32_t addr(DWORD sector) { return s_sdhc ? sector : sector << 9; }

struct Attempt { uint8_t step; uint8_t token; uint16_t status; };

static void readStatus(uint8_t pdrv, Attempt &a) {
  unsigned int r = 0;
  if (sdTransaction(pdrv, 13 /* SEND_STATUS */, 0, &r) == 0) a.status = (uint16_t)r;
  else a.status = 0xFFFF;               /* could not even read it */
}

/* Single block (CMD24). */
static bool writeOne(uint8_t pdrv, const uint8_t *buf, DWORD sector, Attempt &a) {
  if (!sdSelectCard(pdrv)) { a.step = ST_SELECT; return false; }
  if (sdCommand(pdrv, 24, addr(sector), nullptr)) {
    sdDeselectCard(pdrv); a.step = ST_CMD24; return false;
  }
  a.token = sendBlock(pdrv, buf, 0xFE);
  sdDeselectCard(pdrv);
  if (a.token != 0x05) {
    a.step = a.token ? ST_REFUSED : ST_BUSY_BEFORE;
    readStatus(pdrv, a);
    return false;
  }
  unsigned int r = 0;
  if (sdTransaction(pdrv, 13, 0, &r) || r) {
    a.step = ST_STATUS; a.status = (uint16_t)r; return false;
  }
  return true;
}

/* Several blocks (CMD25). *done counts the blocks the card accepted before a
 * refusal; those need not be sent again. */
static bool writeMany(uint8_t pdrv, const uint8_t *buf, DWORD sector, UINT n,
                      UINT *done, Attempt &a) {
  *done = 0;
  if (sdTransaction(pdrv, 23, n, nullptr)) { a.step = ST_CMD23; return false; }
  if (!sdSelectCard(pdrv)) { a.step = ST_SELECT; return false; }
  if (sdCommand(pdrv, 25, addr(sector), nullptr)) {
    sdDeselectCard(pdrv); a.step = ST_CMD25; return false;
  }
  while (*done < n) {
    a.token = sendBlock(pdrv, buf + (size_t)*done * 512, 0xFC);
    if (a.token != 0x05) break;
    (*done)++;
  }
  if (*done == n) {
    if (!sdWait(pdrv, 500)) {
      sdDeselectCard(pdrv); a.step = ST_BUSY_AFTER; *done = 0; return false;
    }
    sdStop(pdrv);
    sdDeselectCard(pdrv);
    unsigned int r = 0;
    if (sdTransaction(pdrv, 13, 0, &r) || r) {
      /* Programming failed somewhere: none of it can be trusted. */
      a.step = ST_STATUS; a.status = (uint16_t)r; *done = 0; return false;
    }
    return true;
  }
  a.step = a.token ? ST_REFUSED : ST_BUSY_BEFORE;
  sdWait(pdrv, 500);
  sdCommand(pdrv, 12 /* STOP_TRANSMISSION */, 0, nullptr);
  sdDeselectCard(pdrv);
  readStatus(pdrv, a);
  if (a.status && a.status != 0xFFFF) *done = 0;   /* earlier blocks suspect too */
  return false;
}

static void count(const Attempt &a) {
  g_sdDiag.refusals++;
  switch (a.step) {
    case ST_REFUSED:
      if (a.token == 0x0B) g_sdDiag.crcErrors++;
      else if (a.token == 0x0D) g_sdDiag.writeErrors++;
      break;
    case ST_BUSY_BEFORE: case ST_BUSY_AFTER: case ST_SELECT: g_sdDiag.busy++; break;
    case ST_STATUS: g_sdDiag.statusErrors++; break;
    default: g_sdDiag.cmdErrors++; break;
  }
}

static DRESULT diagWrite(uint8_t pdrv, const uint8_t *buf, DWORD sector, UINT count_) {
  const DSTATUS st = ff_sd_status(pdrv);
  if (st & STA_NOINIT)  return RES_NOTRDY;
  if (st & STA_PROTECT) return RES_WRPRT;
  g_sdDiag.writes++;

  s_spi->beginTransaction(SPISettings(s_hz, MSBFIRST, SPI_MODE0));
  const uint8_t *p = buf;
  DWORD sec = sector;
  UINT left = count_;
  uint8_t fails = 0;
  bool ok = true;
  while (left) {
    Attempt a = { ST_OK, 0, 0 };
    UINT done = 0;
    const bool r = (left == 1) ? writeOne(pdrv, p, sec, a)
                               : writeMany(pdrv, p, sec, left, &done, a);
    if (r) { done = left; }
    p += (size_t)done * 512; sec += done; left -= done;
    if (r) break;

    count(a);
    fails++;
    if (s_logged < SDDIAG_LOG_MAX) {
      s_logged++;
      LOG_LIVE(LVL_WARN, "SD card: %s at sector %lu (block %u of %u in this "
               "write), data response 0x%02X = %s, card status 0x%04X - try "
               "%u of %u%s", stepName(a.step), (unsigned long)(sec),
               (unsigned)(count_ - left + 1), (unsigned)count_, a.token,
               tokenName(a.token), a.status, (unsigned)fails,
               (unsigned)SDDIAG_TRIES,
               s_logged == SDDIAG_LOG_MAX ? " (further refusals are only "
               "counted)" : "");
    }
    if (fails >= SDDIAG_TRIES) { ok = false; break; }
  }
  s_spi->endTransaction();

  if (!ok)       g_sdDiag.failed++;
  else if (fails) {
    g_sdDiag.recovered++;
    if (s_logged < SDDIAG_LOG_MAX)
      LOG_LIVE(LVL_WARN, "SD card: write of %u block(s) at sector %lu "
               "succeeded on try %u - nothing lost", (unsigned)count_,
               (unsigned long)sector, (unsigned)(fails + 1));
  }
  return ok ? RES_OK : RES_ERROR;
}

bool sddiagInstall(SPIClass &spi, uint32_t hz) {
  /* The card SD.begin() just registered: the first drive with a card on it. */
  uint8_t pdrv = 0xFF;
  for (uint8_t d = 0; d < FF_VOLUMES; d++) {
    if (sdcard_type(d) != CARD_NONE) { pdrv = d; break; }
  }
  if (pdrv == 0xFF) return false;

  s_spi  = &spi;
  s_hz   = hz;
  s_sdhc = sdcard_type(pdrv) == CARD_SDHC;

  static const ff_diskio_impl_t impl = {
    .init   = &ff_sd_initialize,
    .status = &ff_sd_status,
    .read   = &ff_sd_read,
    .write  = &diagWrite,
    .ioctl  = &ff_sd_ioctl,
  };
  ff_diskio_register(pdrv, &impl);
  LOG_LIVE(LVL_INFO, "SD write path: the card's own answer is logged on any "
           "refusal (drive %u, %s, %lu kHz)%s", (unsigned)pdrv,
           s_sdhc ? "SDHC" : "SDSC", (unsigned long)(hz / 1000UL),
           SD_FAULT_CRC_EVERY ? " - TEST BUILD: bad CRC injected on purpose"
                              : "");
  return true;
}

uint32_t sddiagClockHz() { return s_hz; }
