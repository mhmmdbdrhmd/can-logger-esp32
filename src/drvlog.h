#pragma once
/* ---------------------------------------------------------------------------
 *  drvlog - the Arduino libraries' own warnings, into the logger's log.
 *
 *  The SD driver says exactly why a write failed ("crc error", "no token
 *  received", "token error", "Card Failed!") - but through log_w/log_e, which
 *  print on UART0, and on the trailer the USB cable to UART0 is broken. The
 *  .csv/.log then only ever say THAT a write failed, never why.
 *
 *  drvLogBegin() takes over the ROM putc those messages go through and keeps
 *  them in a small ring (and still sends them to UART0 while its FIFO has
 *  room, so a working cable sees them too). drvLogService() moves whole lines
 *  into LOG_LIVE from the loop task, so they reach the Log tab and the .log
 *  file. Needs CORE_DEBUG_LEVEL >= 2 for the warnings to be compiled in.
 * -------------------------------------------------------------------------*/
void drvLogBegin();
void drvLogService();
