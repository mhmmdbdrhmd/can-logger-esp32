/* ============================================================================
 *  fmt.h - integer-only number formatting for the CSV hot path
 *
 *  A busy bus hands the logger several thousand numbers per second.
 *  printf-style conversion with %f drags in the soft-float formatter and costs
 *  tens of microseconds per call; worse, it rounds, so a value that left a node
 *  as the exact integer 12345 can come back as "12.344".
 *
 *  Almost every quantity on a CAN bus is a scaled integer to begin with - the
 *  DBC factor says so - and this file never converts one to floating point. It
 *  places a decimal point instead, so the CSV is bit-exact with respect to the
 *  wire. Only signals whose factor is genuinely not decimal go through
 *  fmtDouble, and the CSV header says when that happened.
 *
 *  All helpers append at *p and return the new end pointer; none write a
 *  terminating NUL (the caller adds the separator).
 * ==========================================================================*/
#pragma once

#include <Arduino.h>
#include <stdio.h>

/* Unsigned 32-bit -> decimal. 32-bit division is one hardware instruction on
 * the ESP32; 64-bit division is a software routine (__udivdi3/__umoddi3).
 * Every number in every row used to go through the 64-bit loop - two library
 * calls per digit, about 20 per timestamp, on all ~3500 rows/s a busy pair
 * of buses produces. Same digits, now from 32-bit arithmetic. */
inline char *fmtU32(char *p, uint32_t v) {
  char tmp[10];
  uint8_t n = 0;
  do { const uint32_t q = v / 10u; tmp[n++] = char('0' + (v - q * 10u)); v = q; } while (v);
  while (n) *p++ = tmp[--n];
  return p;
}

/* Exactly 9 digits, zero-padded (the low part of a split 64-bit value). */
inline char *fmtU32Pad9(char *p, uint32_t v) {
  for (int8_t i = 8; i >= 0; i--) { const uint32_t q = v / 10u; p[i] = char('0' + (v - q * 10u)); v = q; }
  return p + 9;
}

/* Unsigned 64-bit -> decimal: one 64-bit division per 9 digits instead of
 * two per digit. Values below 2^32 (t_us for the first 71 minutes, every
 * scaled signal) never touch 64-bit division at all. */
inline char *fmtU64(char *p, uint64_t v) {
  if (v <= 0xFFFFFFFFull) return fmtU32(p, (uint32_t)v);
  const uint64_t hi = v / 1000000000ull;
  const uint32_t lo = (uint32_t)(v - hi * 1000000000ull);
  p = fmtU64(p, hi);
  return fmtU32Pad9(p, lo);
}

/* Signed 64-bit -> decimal. */
inline char *fmtI64(char *p, int64_t v) {
  uint64_t u;
  if (v < 0) { *p++ = '-'; u = (uint64_t)(-(v + 1)) + 1u; }  /* INT64_MIN safe */
  else       { u = (uint64_t)v; }
  return fmtU64(p, u);
}

/* Fixed point: `scaled` / 10^decimals, fractional part zero-padded.
 *   fmtFixed(p, 12345, 3) -> "12.345"      fmtFixed(p,  7, 3) -> "0.007"
 *   fmtFixed(p,    -3, 4) -> "-0.0003"     fmtFixed(p, 42, 0) -> "42"
 *
 * The sign is emitted before the magnitude is split, so a value between -1 and
 * 0 keeps its minus sign instead of collapsing through integer division. */
inline char *fmtFixed(char *p, int64_t scaled, uint8_t decimals) {
  uint64_t mag;
  if (scaled < 0) { *p++ = '-'; mag = (uint64_t)(-(scaled + 1)) + 1u; }
  else            { mag = (uint64_t)scaled; }

  if (!decimals) return fmtU64(p, mag);

  uint64_t d = 1;
  for (uint8_t i = 0; i < decimals; i++) d *= 10u;

  const uint64_t ip = (mag <= 0xFFFFFFFFull && d <= 0xFFFFFFFFull)
                    ? (uint64_t)((uint32_t)mag / (uint32_t)d) : mag / d;
  p = fmtU64(p, ip);
  *p++ = '.';
  /* The fraction is below d <= 10^decimals; with up to 9 decimals it fits in
   * 32 bits, so the digits come from hardware division (v2.1.54). */
  if (decimals <= 9) {
    uint32_t frac = (uint32_t)(mag - ip * d);
    char *const end = p + decimals;
    for (char *q = end - 1; q >= p; q--) { const uint32_t t = frac / 10u; *q = char('0' + (frac - t * 10u)); frac = t; }
    return end;
  }
  uint64_t frac = mag % d;
  for (uint64_t scale = d / 10u; scale; scale /= 10u) {
    *p++ = char('0' + ((frac / scale) % 10u));
  }
  return p;
}

/* The escape hatch, for the rare signal whose factor is not a decimal literal.
 * %.10g keeps every digit a double can justify without printing noise. */
inline char *fmtDouble(char *p, double v) {
  const int n = snprintf(p, 32, "%.10g", v);
  return (n > 0) ? p + n : p;
}

/* Two uppercase hex nibbles. */
inline char *fmtHex8(char *p, uint8_t v) {
  static const char kDigits[] = "0123456789ABCDEF";
  *p++ = kDigits[v >> 4];
  *p++ = kDigits[v & 0x0Fu];
  return p;
}

/* "0x" followed by the identifier.
 *
 * An 11-bit id prints with its leading zeros suppressed, a 29-bit id always
 * prints all eight digits. That is not cosmetic: 0x100 standard and 0x100
 * extended are different frames on the wire, and the CSV has one column for
 * both, so the width has to carry the distinction. "0x100" is always standard,
 * "0x00000100" is always extended. */
inline char *fmtCanId(char *p, uint32_t id, bool ext) {
  /* Not named HEX: the Arduino core's Print.h defines HEX as the integer 16
   * for print(x, HEX), and that macro would rewrite any such declaration. */
  static const char kDigits[] = "0123456789ABCDEF";
  *p++ = '0'; *p++ = 'x';
  int8_t sh = ext ? 28 : 8;
  if (!ext) while (sh > 0 && ((id >> sh) & 0xFu) == 0) sh -= 4;
  for (; sh >= 0; sh -= 4) *p++ = kDigits[(id >> sh) & 0xFu];
  return p;
}

/* "0x" followed by `v`, at least `minDigits` wide. */
inline char *fmtHexValue(char *p, uint32_t v, uint8_t minDigits) {
  static const char kDigits[] = "0123456789ABCDEF";
  *p++ = '0'; *p++ = 'x';
  int8_t sh = 28;
  while (sh > 0 && ((v >> sh) & 0xFu) == 0 && (sh / 4) >= minDigits) sh -= 4;
  for (; sh >= 0; sh -= 4) *p++ = kDigits[(v >> sh) & 0xFu];
  return p;
}
