/**
 * @file usr/include/string.h
 * @brief Memory and NUL-terminated string manipulation routines.
 */

#ifndef STRING_H
#define STRING_H

#include <stddef.h>

/**
 * @brief Copies `n` bytes from `src` to `dst`.
 *
 * @param dst Destination memory buffer.
 * @param src Source memory buffer.
 * @param n   Number of bytes to copy.
 * @return Original `dst` pointer.
 * @pre Source and destination regions must not overlap; use os_memmove() otherwise.
 */
void  *os_memcpy(void *dst, const void *src, size_t n);

/**
 * @brief Fills `n` bytes of memory at `dst` with `(uint8_t)c`.
 *
 * @param dst Destination memory buffer.
 * @param c   Fill byte value (converted to `uint8_t`).
 * @param n   Number of bytes to write.
 * @return Original `dst` pointer.
 */
void  *os_memset(void *dst, int c, size_t n);

/**
 * @brief Copies `n` bytes from `src` to `dst`, safely handling overlapping regions.
 *
 * @param dst Destination memory buffer.
 * @param src Source memory buffer.
 * @param n   Number of bytes to copy.
 * @return Original `dst` pointer.
 */
void  *os_memmove(void *dst, const void *src, size_t n);

/**
 * @brief Compares the first `n` bytes of two memory blocks as unsigned bytes.
 *
 * @param a First memory block.
 * @param b Second memory block.
 * @param n Number of bytes to compare.
 * @return `< 0`, `0`, or `> 0` if `a` is less than, equal to, or greater than `b`.
 */
int    os_memcmp(const void *a, const void *b, size_t n);

/**
 * @brief Computes the length of a NUL-terminated string.
 *
 * @param s NUL-terminated string.
 * @return Number of bytes preceding the terminating `'\0'`.
 */
size_t os_strlen(const char *s);

/**
 * @brief Lexicographically compares two NUL-terminated strings as unsigned bytes.
 *
 * @param a First NUL-terminated string.
 * @param b Second NUL-terminated string.
 * @return `< 0`, `0`, or `> 0` if `a` is less than, equal to, or greater than `b`.
 */
int    os_strcmp(const char *a, const char *b);

/**
 * @brief Lexicographically compares up to `n` bytes of two NUL-terminated strings.
 *
 * @param a First NUL-terminated string.
 * @param b Second NUL-terminated string.
 * @param n Maximum number of bytes to compare.
 * @return `< 0`, `0`, or `> 0` if the compared prefix of `a` is less than,
 *         equal to, or greater than `b`.
 */
int    os_strncmp(const char *a, const char *b, size_t n);

/**
 * @brief Locates the first occurrence of `(char)c` in `s`.
 *
 * Searches up to and including the terminating `'\0'`, so `c == '\0'` returns
 * a pointer to the string terminator.
 *
 * @param s NUL-terminated string to search.
 * @param c Character value to locate (converted to `char`).
 * @return Pointer to the matched character in `s`, or `NULL` if not found.
 */
char  *os_strchr(const char *s, int c);

/** @brief Standard alias for os_memcpy(). */
#define memcpy  os_memcpy
/** @brief Standard alias for os_memset(). */
#define memset  os_memset
/** @brief Standard alias for os_memmove(). */
#define memmove os_memmove
/** @brief Standard alias for os_memcmp(). */
#define memcmp  os_memcmp
/** @brief Standard alias for os_strlen(). */
#define strlen  os_strlen
/** @brief Standard alias for os_strcmp(). */
#define strcmp  os_strcmp
/** @brief Standard alias for os_strncmp(). */
#define strncmp os_strncmp
/** @brief Standard alias for os_strchr(). */
#define strchr  os_strchr

#endif /* STRING_H */
