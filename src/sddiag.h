#pragma once
/* ============================================================================
 *  sddiag - the SD card write path, with the card's own answer kept
 *
 *  The Arduino SD driver (libraries/SD/src/sd_diskio.cpp, core 2.0.x) writes
 *  sectors itself and, when the card refuses one, returns "failed" and nothing
 *  else. The card's data response says exactly why - 0x0B: the block arrived
 *  with a bad CRC (corrupted on the wire), 0x0D: the card could not program it
 *  - and so does its status register afterwards. The driver throws both away,
 *  logs nothing on that path, and its retry checks for 0x0A / 0x0C, which no
 *  card sends, so the first refused block fails the whole write.
 *
 *  sddiagInstall() re-registers the FatFs disk driver for the mounted card
 *  with a write function that keeps every byte of that answer, logs it, and
 *  retries the refused block. Read, status, init and ioctl stay the driver's.
 *  Call it after every successful SD.begin(): SD.begin() registers the
 *  original driver again.
 * ==========================================================================*/
#include <Arduino.h>
#include <SPI.h>

struct SdDiagStats {
  uint32_t writes;        /* disk writes through this path                     */
  uint32_t refusals;      /* attempts that failed, any reason                  */
  uint32_t crcErrors;     /* data response 0x0B                                */
  uint32_t writeErrors;   /* data response 0x0D                                */
  uint32_t busy;          /* card never became ready (no data response)        */
  uint32_t statusErrors;  /* write accepted, then SEND_STATUS reported a fault */
  uint32_t cmdErrors;     /* CMD23/CMD24/CMD25 or select refused               */
  uint32_t recovered;     /* writes that failed once and then succeeded        */
  uint32_t failed;        /* writes given up after the retries                 */
};

extern SdDiagStats g_sdDiag;

/* true when the mounted card's write path now runs through here. */
bool sddiagInstall(SPIClass &spi, uint32_t hz);

/* The clock the card was actually mounted at (0 before the first mount). */
uint32_t sddiagClockHz();
