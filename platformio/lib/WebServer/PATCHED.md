# Patched copy of the Arduino-ESP32 WebServer library

Copied from framework-arduinoespressif32 3.20017 (core 2.0.17). Only
`src/WebServer.h` differs from the original:

| setting | stock | here | why |
|---|---|---|---|
| `HTTP_MAX_DATA_WAIT` | 5000 ms | 2000 ms (1000 in v2.1.22 dropped slow remote requests) | one idle client blocked all others for 5 s |
| `HTTP_MAX_SEND_WAIT` | 5000 ms | 2000 ms | a dead client blocked all others for 5 s per write |

The server serves one client at a time. On 2026-12-19 (soak 169, v2.1.21) the
logger accepted no connection for 20 s after the monitoring link dropped:
pings answered throughout, TCP connects to port 80 timed out, and Chrome got
an empty response after 21 s. Several idle or orphaned sockets in a row, each
held for the full wait, add up to exactly that.

PlatformIO picks this copy over the framework's because it is in `lib/`.
The Arduino IDE build still uses the stock library.
