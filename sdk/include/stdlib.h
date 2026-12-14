/**
 * @file usr/include/stdlib.h
 * @brief Standard numeric string conversion helpers.
 */

#ifndef STDLIB_H
#define STDLIB_H

#include <stddef.h>

/**
 * @brief Converts the initial portion of a string to a `long` integer.
 *
 * Skips leading ASCII whitespace (`' '`, `'\t'`, `'\n'`, `'\r'`), consumes an
 * optional `'+'` or `'-'` sign, handles `"0x"`/`"0X"` prefixes when `base` is
 * `0` or `16`, and auto-detects octal (`'0'` prefix) or decimal when `base == 0`.
 *
 * @param str    NUL-terminated input string to parse (must not be `NULL`).
 * @param endptr Optional out-pointer updated to the first unparsed character, or `NULL`.
 * @param base   Radix in `[2, 16]`, or `0` to auto-detect decimal, octal, or hex.
 * @return Converted `long` value (`0` if no valid digits are present).
 * @note Does not validate out-of-range `base` values and does not clamp or set
 *       `errno` (`ERANGE`) on integer overflow.
 */
long os_strtol(const char *str, char **endptr, int base);

/** @brief Standard alias for os_strtol(). */
#define strtol os_strtol

#endif /* STDLIB_H */
