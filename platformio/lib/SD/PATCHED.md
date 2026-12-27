# SD library - project copy, patched

Copied from framework-arduinoespressif32 3.20017 (Arduino core 2.0.17) so the
build uses it instead of the stock one. Only `src/sd_diskio.cpp` differs:

- **CRC-rejected blocks are resent.** The data response for a block the card
  rejected for a bad CRC is 0x0B; the stock code tested 0x0A (never sent), so
  one block damaged on the wire failed the whole write, silently.
- **The status check after a write is asked up to three times.** R1 has no
  CRC; one damaged byte ("token error [13] 0x23") failed a good write.
- **`sdStop` clocks the Nbr byte and waits out busy** before deselecting, as
  the SD spec requires.
- **Every failure path logs a line** (`log_w`), which `src/drvlog.cpp` routes
  into the logger's own log.

Found on a field logger: 1-3 recovered write failures per
20 minutes. CRC was on throughout, so no wrong data ever reached the card.
The Arduino IDE build (arduino/) still uses the stock library.

**Upstream:** fixed in arduino-esp32 3.3.13 / 4.0.0 by PR #12979 ("Wait for
busy after Stop Tran before CMD13", merged 2026-10-14; issue #12970 describes
the same failure). Delete this copy when the project moves to core >= 3.3.13.
