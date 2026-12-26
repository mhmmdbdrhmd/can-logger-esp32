#pragma once
/* Host shim: the flash guard is hardware-only; nothing to wrap on the host. */
typedef void (*spi_flash_guard_start_func_t)(void);
typedef void (*spi_flash_guard_end_func_t)(void);
typedef struct {
  spi_flash_guard_start_func_t start;
  spi_flash_guard_end_func_t   end;
} spi_flash_guard_funcs_t;
static inline const spi_flash_guard_funcs_t *spi_flash_guard_get(void) { return nullptr; }
static inline void spi_flash_guard_set(const spi_flash_guard_funcs_t *) {}
