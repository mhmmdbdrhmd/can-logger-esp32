#pragma once
/* Who is holding the heap at its lowest point.
 *
 * Built only with -DMEM_TRACE=1 plus the matching -Wl,--wrap=heap_caps_*
 * linker flags (platformio.ini, env esp32dev). The framework is prebuilt with
 * heap tracing off and no per-task tracking, so this wraps the heap's external
 * entry points instead: every allocation made after memTraceStart() is
 * recorded against the task that made it, every free against the same entry,
 * and at each new low of free heap the per-task totals are frozen. That
 * snapshot answers "the heap went to 6.9 KB - taken by whom?", which the
 * low-water line alone cannot. */
#include <stdint.h>

#if defined(MEM_TRACE) && MEM_TRACE
void memTraceStart();          /* call once setup() is done */
void memTraceService();        /* from loop(): logs a new snapshot, at most 1/s */
uint32_t memTraceUntracked();  /* allocations the table had no room for */
#else
static inline void memTraceStart() {}
static inline void memTraceService() {}
static inline uint32_t memTraceUntracked() { return 0; }
#endif
