#pragma once
/* Host shim: only what recorder.cpp's sdSpiBegin() uses. */
typedef int gpio_num_t;
static inline int gpio_pullup_en(gpio_num_t) { return 0; }
