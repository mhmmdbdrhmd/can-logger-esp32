# What memory a frame map actually costs, and where the ceiling really is

Written because the same question kept being answered with a guess: *"how big a
DBC can this board hold before the web app stops working?"* Every number below
is either a `sizeof` taken from the real toolchain, a count taken from the real
files, or a figure printed by the firmware itself. Where something is still an
estimate it says so.

---

## 1. The structures, measured

`sizeof` under `xtensa-esp32-elf-g++`, not under the host compiler — the two
disagree, because `double` is 8-byte aligned on x86-64 and 4-byte aligned here:

| structure | bytes | one per |
|---|---:|---|
| `DbcMessage` | **48** | `BO_` line |
| `DbcSignal` | **112** | `SG_` line |
| `DbcValDesc` | **24** | quoted label on a `VAL_` line |
| live slot (`LIVE_TEXT_MAX` + `uint32_t` + `uint8_t`) | **21** | `SG_` line |

So a signal costs **133 bytes**, not 112: `liveAllocate()` sizes the live-value
tables alongside the map, and leaving them out understates a 47-signal map by a
kilobyte and an 8472-signal one by 174 KB. `dbcBytes()` reports only the three
tables — the boot line now prints both halves and their total.

The loader also adds slack before allocating (`+4` messages, `+8` signals, `+8`
labels), so the figures below are what is really allocated, not the raw counts.

## 2. The files, measured

| file | bytes on card | `BO_` | `SG_` | labels | tables | live | **RAM** |
|---|---:|---:|---:|---:|---:|---:|---:|
| a small sensor map (CAN1, hand written) | 6 145 | 11 | 33 | 15 | 5 864 | 861 | **6 725** |
| a pruned vendor map (*works*) | 48 456 | 10 | 47 | 56 | 8 368 | 1 155 | **9 523** |
| the same map, less pruned (*fails*) | 83 329 | 17 | 98 | 104 | 15 568 | 2 226 | **17 794** |
| the full vendor map | 3 232 821 | 1 104 | 8 472 | 2 199 | 1 055 912 | 178 080 | **1 233 992** |

Two things fall straight out of this table.

**File size is a poor proxy for cost.** a small sensor map costs 1.09 bytes of RAM per
byte of file; the pruned maps cost 0.20, because they are mostly
comments and `VAL_` text. A budget stated in kilobytes-of-file is only valid for
one generator's output style. The honest unit is **signals**.

**The full vendor map was never going to fit.** 1 234 KB against an ESP32's
320 KB of DRAM total is not a near miss — no arrangement of internal memory
holds it, and this module has no PSRAM (`PSRAM ID read error: 0xffffffff`).

## 3. The board's budget

```
DRAM total                              327 680
static (.data + .bss, per PlatformIO)   109 508
                                        -------
nominally available as heap             218 172
```

Out of that, before the map is loaded at all:

| claimant | bytes | note |
|---|---:|---|
| `g_dash` | ~6 100 | one `calloc` at static-init; **independent of `dash.cfg`'s size** |
| frame queue | `FRAME_QUEUE_LEN` × `sizeof(CanFrame)` | 512 entries |
| task stacks | 4 096 + 8 192 | CAN reader, writer |
| Wi-Fi + lwIP | tens of KB, in **large contiguous blocks** | see below |

The map is loaded *after* the radio deliberately (see the comment at
`app.cpp:429`), and `loadOneDbc()` then fits its request to what is left:

```
room  = freeHeap - DBC_HEAP_RESERVE        (90 000)
```

Anything over that is scaled down proportionally and reported.

### The number that decides an allocation is the largest free block

Total free heap has now failed twice to predict a failure that the largest block
predicted exactly:

- `esp_wifi_init()` returned `ESP_ERR_NO_MEM` with **80 136 free** — but the
  largest block was **47 092**.
- `handleStatus()` built a 15 KB reply into a 4 KB reservation; Arduino's
  `String` reallocs to the exact size on every append, so the total barely moved
  while the heap stopped having a block big enough to serve the page.

Hence three numbers everywhere now — `free`, `largest block`, and the lowest
that block has ever been. They are on the boot lines, on the once-a-second
status line (`heap 148K blk 72K low 61K`), in `/api/status` and `/api/dash`
(`heap`, `heapMax`, `heapLow`, `heapMin`) and in the dashboard footer.

### What the web server needs from that budget

The largest single reservation any handler makes:

| handler | bytes | formula |
|---|---:|---|
| `handleStatus` | **16 384** | `1024 + 2 × (24 ids × 80 + 48 signals × 120)` |
| `handleDashCfgGet` | 6 144 | `malloc(DASH_CFG_MAX)`, freed on return |
| `handleDash` | 3 328 | `1024 + 48 cells × 48` |
| `handleSignals` | ~2 900 | a 2 KB working buffer; the reply is chunked |

The 168 KB page is **not** on this list: it is streamed from PROGMEM in 2 KB
pieces and never exists in RAM.

## 4. So what is the maximum?

**The memory ceiling.** With the ~175 KB free that this board reports after
Wi-Fi comes up:

```
map budget = 175 000 - 90 000  =  ~85 000 bytes, both buses together
           ≈ 640 signals, or ~85 messages at 6 signals and 7 labels each
```

For files of the density in the table above (0.20 B RAM per B of file) that is
somewhere around **400 KB of `.dbc` across both cards' worth of maps** — and it
is a soft limit, because exceeding it does not break anything: the map is fitted
down, the excess frames are still recorded whole as raw payload, and they decode
offline against the same DBC.

**`dash.cfg` is not part of this budget.** `g_dash` is a fixed ~6 KB allocation
whatever the file contains, and `DASH_CFG_MAX` (6 144) already caps the file. It
costs the same whether it holds one cell or forty-eight.

> ### Correction, after the 20-run STA matrix
>
> The paragraph that stood here said *"memory is not what broke the
> dashboard"*, on the strength of the firmware reporting a 45 KB largest free
> block in every run. **That number was wrong**, and the conclusion built on it
> is withdrawn.
>
> `ESP.getMaxAllocHeap()` asks for `MALLOC_CAP_INTERNAL`, which on the ESP32
> includes leftover IRAM that is **32-bit-access-only** — memory `malloc()` can
> never hand to a `String` or an lwIP pbuf. It reported **47092 bytes in all
> twenty runs**, on every map from none to the full vendor file, while the
> total free moved 95100 → 71228. A gauge that does not move when you consume
> 24 KB is not measuring the pool you are consuming. See `UPSTREAM_BUGS.md`
> **#17**; `mem.cpp` now asks for `MALLOC_CAP_8BIT`.
>
> So the memory story was never actually tested. What the matrix *did* measure
> is below, and it is a memory limit after all — just not a total-bytes one.

## 5. The limit that actually binds: one contiguous 16 KB block

Not total free memory, and not — on the evidence — CPU. `handleStatus()`
reserved its reply buffer as a single contiguous allocation sized for the
theoretical worst case:

```
1024 + CAN_BUSES * (BUS_TRACK_IDS * 80 + WEB_MAX_SIGNALS * 120)
= 1024 + 2 * (24*80 + 48*120) = 16384 bytes
```

The reply is **2111–2126 bytes** in practice. Eight times over-asked, demanded
in one unbroken run of heap, five times a second.

Once the frame maps have fragmented DRAM that allocation stops succeeding, and
every `/api/status` answers **503** for the rest of the run. This is the
cleanest correlation in the whole matrix — it tracks the map exactly, and
nothing else did:

| CAN2 map | tables | `/api/status` | total free |
|---|---:|---|---:|
| none | 0 | **200** | 95 100 |
| v0 | 7.9 KB | **200** | 85 460 |
| v1 | 16.0 KB | 503 | 77 184 |
| v2 | 47.8 KB | 503 | 71 852 |
| v3 | 46.9 KB | 503 | 71 764 |
| v5 | fitted down | 503 | 71 228 |

**This is why the boundary sat between 47 and 98 signals** rather than between
640 and 641 — and it is a far better explanation than the priority story in the
previous §5, which the same matrix disproved (see the correction at
`UPSTREAM_BUGS.md` #15: run 15 had the loop at 251/s and served nothing; run 6
had it at 40/s and was the healthiest run of the twenty).

`handleStatus()` now reserves **4096** — double the measured reply — instead of
the theoretical ceiling, so the largest contiguous demand drops by a factor of
four. That moves the ceiling up; it does not by itself tell us where the new
one is.

## 6. The mechanism, measured

Sections 1-5 were written while the rule was "keep `largest` at the boot line
above 35 KB". That rule is **withdrawn**. It was a correlation, it was drawn
from twenty runs, and twenty-three further runs broke it twice (UPSTREAM_BUGS
#27). What follows replaces it, and it is a mechanism rather than a line.

### What actually happens

`heap_caps_register_failed_alloc_callback()` reports every allocation the heap
refuses, with the size asked for. Installed before `netBegin()`, it caught the
refusals on a board whose dashboard had died, and every one of them wanted the
same thing:

```
W allocFail 4 so far, last 2308 B, largest 2308 B
```

An inbound TCP connection needs that 2308-byte buffer. When the heap cannot
produce it the packet is **dropped, not refused** — so the client retransmits
its SYN at 1 s, 2 s and 4 s and gives up. Three things that looked unrelated
all follow from that one fact:

* every failure in every log is an ~8000 ms timeout and never an error, while
  the requests beside it answer in **30-44 ms**. The distribution is bimodal
  with essentially nothing in between, because a connection is either made and
  served at once or never made at all;
* the host probe reports `[board REFUSED tcp/80]` while the board is healthy —
  core 1 at 38-44 % idle and `appLoop()` at 241-271/s in the runs serving 5 %
  of requests, *indistinguishable* from the ones serving 100 %. It was never
  CPU starvation, and the firmware's own `WEB STARVED` verdict is unreliable:
  one run served 231 of 231 requests and still printed it;
* the endpoints fail in order of how **rarely** they are polled, because each
  one needs a fresh connection and the hot one keeps getting lucky.

The chain is confirmed at the event level, not just in aggregate: in one run
**13 of 13 web failures had a refused allocation within 10 seconds**.

### The rule that replaces the 35 KB line

```
the dashboard survives  <=>  the largest free block never falls below 2308 B

    lowBlock = block_at_ready - peak transient working set
```

and the low-water mark separates the outcome completely across 15 runs:

| | smallest block ever |
|---|---|
| survived (3 runs) | 14 KB, 11 KB, 7 KB |
| died (12 runs) | 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0 KB |

**It is one-way.** The board serves perfectly, dies at a definite moment, and
stays dead: 24 s, 30 s, 50 s, 70 s, 90 s, or never. "Percent of requests
served" was never a quality measure — it was *time-to-death* in disguise, and
every table in this document built on it was measuring the wrong thing.

### The part that is genuinely hard

The peak transient is **not a constant**. It is the deepest dip *seen*, and a
longer run sees deeper ones:

| observation window | deepest transient |
|---|---|
| 3 minutes | 29.7 - 33.8 KB |
| 10 minutes | 38.9 KB |
| 40 minutes | ≥ 42.7 KB (2 failures in 3065 requests, at block 45044) |

So "will the dashboard survive" has no yes/no answer independent of how long
the recording runs. A single refused allocation is not death either: a run at
block 40948 logged 44 of them and served 770 of 770 requests, because a refusal
only costs a request when a connection attempt coincides with it.

What is predictable is the **block at boot**, and it is predictable exactly.

### The block is a staircase, not a line

Every block ever measured on this board — all 15 — is

```
block = k * 1024 + 1012
```

The allocator hands out the big free region in whole kilobytes, less a 12-byte
header. Fitting a straight line through that staircase is what produced the
"±500 byte" errors in earlier attempts. The underlying cost is

| | name_max 32 | name_max 64 |
|---|---|---|
| per signal | 130 B | 162 B |
| per message | 48 B | 80 B |
| a second map | a flat ~3.6 KB on top of its own signals | |

which predicts the block to **±1 kilobyte** — one step of the staircase, and
the floor of what is knowable.

`tools/predict_web.py` implements this and answers from the `.dbc` files before
anything is compiled; `customize.py` prints it while the dashboard is being
laid out.

## 7. Who the memory is actually for

The section above was written while the answer was still "the web server runs
short". It does not. The full evidence is in UPSTREAM_BUGS.md #28; the part that
belongs in a memory budget is this:

**A large frame map does not starve the web server. It starves the radio.**

The Arduino core asks for 4 static and 32 dynamic WiFi receive buffers. The
static four are allocated once and belong to the driver. The other thirty-two
come out of the same heap this document has been budgeting — one per arriving
packet, 2308 bytes each, returned when the packet is consumed. So the heap left
over after the map is loaded is not spare capacity; it is the pool the radio
buffers *inbound packets* from, and a map that leaves too little of it means a
packet cannot be received at all.

An inbound SYN that cannot be buffered is dropped rather than refused. The
browser sees no answer, retransmits at 1, 2 and 4 seconds, and gives up at 8 —
with the board 40 % idle throughout, which is why every measurement of CPU and
of send-path cost came back saying nothing was wrong.

That reframes the budget. The number to protect is not "enough heap for the web
server to build a reply"; it is **enough heap that the radio can still buffer a
packet**, and the quantity is one 2308-byte contiguous allocation, available at
an arbitrary moment during a recording.

`WIFI_STATIC_RX_BUFFERS 16` moves that reservation to boot, before the map is
read. The map is then sized against what remains, which is a fixed number rather
than a race. That is the difference between the three zones in §6 and a rule
`customize.py` can state before anything is compiled.

## 8. The block is deterministic. The survival is not.

`tools/ladder_stats.py` reads the four heap marks out of every serial capture
this project has produced - 180 complete ladders - and the result changes which
question is open.

Every boot prints:

| mark | largest block | what it cost |
|---|---|---|
| before Wi-Fi | 86004 in 179 of 180 runs | — |
| after Wi-Fi, before the maps | 73716 | the radio, 12288 |
| after the maps and the layout | varies with the map | **the map** |
| at ready, with the server up | varies with the map | the server, 17408 |

Across all 180 the figures look wide, because those runs span every
experimental build ever flashed here and those builds differ in buffer sizes,
page size and web options. Group them by build and map instead and the width
disappears: **21 of the 29 map-and-build combinations that were run more than
once produced the same block at ready every single time, to the byte**, and the
eight that did not are directories holding both arms of an A/B, so they are
comparing different builds rather than repeats of one.

Every block ever measured is also exactly `k x 1024 + 1012` — 27636, 34804,
36852, 21492 — because the allocator hands out the big region in whole
kilobytes less a twelve-byte header. There is no distribution here to sample.

So the block a recording starts with is a **function** of the firmware build
and the frame map, both of which exist as files on a laptop before anything is
compiled. That is what makes a design-time answer possible at all, and it is
what `tools/predict_web.py` computes.

### Which means the open question is the other one

If the block is fixed, then two runs of the identical build and map that serve
100 % and 3.2 % of their requests are not disagreeing about memory at ready.
They are disagreeing about the **transient**: what gets taken out of that block
while the recording runs, and when.

And the transient has a known author. The radio takes a 2308-byte receive
buffer out of the shared heap for every packet that arrives, returns it when
the packet is consumed, and does so on the traffic's schedule rather than
ours. At a block with room to spare that is invisible. Near the edge it is the
whole of the variance — the same configuration, the same map, the same block,
failing or not according to how two arrivals happened to overlap.

That is why the marginal band resisted five interventions aimed at the send
path: none of them touched who allocates during the run.

Two ways to stop that allocation were tried on the board. Re-initialising the
driver with our own buffer counts hangs it. The core's own
`WiFi.useStaticBuffers(true)` works, and costs 44032 bytes of contiguous block
against an eight-kilobyte problem. `dynamic_rx_buf_num` itself lives in the
precompiled framework's sdkconfig and cannot be reached without building the
framework from source. Both measurements are in UPSTREAM_BUGS.md #28.

So the transient stays. Which means the answer cannot come from making the
failure less likely — six attempts at that have now failed — and has to come
from keeping the block far enough above the threshold that the transient never
reaches it. That is a budgeting problem, and it is the subject of the next
section.

## 9. The answer you get before you compile

The question this document was opened to answer was whether the dashboard will
survive a recording, known at the time the dashboard is laid out rather than
discovered on a bench. It is answerable, and `customize.py` answers it now.

For any frame map, at any `DBC_NAME_MAX`, `decide()` in `tools/predict_web.py`
returns one of exactly two things:

```
  web UI      largest free block at boot, by DBC_NAME_MAX:
                name_max 64    25588 bytes   NOT GUARANTEED   <- chosen
                name_max 32    35828 bytes   NOT GUARANTEED
                name_max 16    42996 bytes   GUARANTEED

              this lands at 25588, at or below 28660, where none of the 13 runs
              on record served even 10% of its requests. ...

              Any ONE of these makes it guaranteed:
                - drop to name_max 16 and keep every signal - the same map
                  then lands at 42996
```

### Why two answers and not three

`verdict()` still has three, and it is right to: 20 of 20 runs at or above
36852 served everything, 0 of 13 at or below 28660 did, and the 29 runs between
came out anywhere from 3.2 % to 100 %. MARGINAL is a true description of the
board's behaviour in that band.

It is a useless answer to someone *choosing* a configuration, and worse than
useless because it gets read as "probably fine". The band is not a probability
you can plan around — five consecutive runs of the identical build and map at
block 34804 served 46.4 %, 3.2 %, 94.8 %, 3.2 % and 99.9 %. Whether it works is
not a property of the configuration, so the configuration cannot be called
safe, and `decide()` says so plainly even where the odds are good.

So at design time there are two states: the configuration is one the dashboard
is guaranteed to survive, or it is not and here is what to change. Every
remedy offered is checked before it is printed — a sweep of 840 configurations
found 122 cases where the obvious one ("cut to N signals") did not actually fix
anything, because `budget()` returns zero when the *messages* alone exceed the
room and the message cost does not go away with the signals.

`test/test_decide.py` holds that as a property rather than a set of examples:
every configuration answered, no hedges, every remedy verified to reach
GUARANTEED, and the answer monotonic in the number of signals.

### What this costs, stated plainly

Guaranteed is a smaller map than the board will physically load. The firmware
will happily fit a map that leaves the block at 27636 and record every frame
perfectly while the dashboard is unreachable — that is a legitimate
configuration if the dashboard is not wanted during the run, and nothing here
prevents it. What changed is that you now know which one you have chosen before
the recording rather than after.

### Still open

The threshold itself is a measurement on **one board**, at `SERVES_AT 36852`,
from 62 runs. Another ESP32 module, a different flash layout or a second bus
running heavier traffic would move it, and nothing here detects that
automatically. `tools/predict_web.py --calibrate` re-derives the constants from
a serial capture; `tools/ladder_stats.py` and `tools/server_cost.py` show
whether a new board's ladder has the same shape as this one's.

The other loose end is the frame map that gets *truncated* rather than loaded.
When `DBC_HEAP_RESERVE` bites, the block is set by the reserve rather than by
the map and this model does not apply; `predict()` flags it, and the one run on
record where it happened is the only measurement the model gets wrong, by 4 KB.
