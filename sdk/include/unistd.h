/**
 * @file usr/include/unistd.h
 * @brief POSIX-style file descriptor I/O and task sleep primitives.
 */

#ifndef UNISTD_H
#define UNISTD_H

#include <stddef.h>
#include <stdint.h>

/** @brief Standard input file descriptor (bound to `tty0` at boot). */
#define STDIN_FILENO  0
/** @brief Standard output file descriptor (bound to `tty0` at boot). */
#define STDOUT_FILENO 1
/** @brief Standard error file descriptor (bound to `tty0` at boot). */
#define STDERR_FILENO 2

/**
 * @brief Reads up to `count` bytes from an open file descriptor.
 *
 * Dispatches to the backing device's `read` handler. Blocking behavior depends
 * on the device driver and open flags.
 *
 * @param fd    Open file descriptor (when `MAX_FILES == 0`, only `0..2` on `tty0` are valid).
 * @param buf   Destination buffer for read bytes.
 * @param count Maximum number of bytes to read.
 * @return Non-negative number of bytes read on success, or `-1` with `errno` set.
 * @retval -1 Failed (`errno = EINVAL` for invalid/unopened `fd`;
 *            `errno = ENOSYS` if device has no `read` handler;
 *            `errno = -n` if the driver returns negative error `n`).
 */
long sys_read(int fd, void *buf, size_t count);

/**
 * @brief Writes up to `count` bytes to an open file descriptor.
 *
 * Dispatches to the backing device's `write` handler. Blocking behavior depends
 * on the device driver and open flags.
 *
 * @param fd    Open file descriptor (when `MAX_FILES == 0`, only `0..2` on `tty0` are valid).
 * @param buf   Source buffer of bytes to write.
 * @param count Number of bytes to write.
 * @return Non-negative number of bytes written on success, or `-1` with `errno` set.
 * @retval -1 Failed (`errno = EINVAL` for invalid/unopened `fd`;
 *            `errno = ENOSYS` if device has no `write` handler;
 *            `errno = -n` if the driver returns negative error `n`).
 */
long sys_write(int fd, const void *buf, size_t count);

/**
 * @brief Closes an open file descriptor.
 *
 * Invokes the device's `close` handler if non-NULL (ignoring its return value)
 * and releases the slot in the descriptor table when `MAX_FILES > 0`.
 *
 * @param fd Open file descriptor to close.
 * @return `0` on success, or `-1` with `errno = EINVAL` if `fd` is invalid or not open.
 */
int  sys_close(int fd);

/**
 * @brief Suspends the calling task for `seconds` seconds.
 *
 * Converts `seconds` to `(uint32_t)seconds * (uint32_t)TICK_HZ` OS ticks—clamping
 * to `UINT32_MAX` ticks when `seconds > UINT32_MAX / (uint32_t)TICK_HZ`—and
 * blocks the calling task via `sched_sleep_ticks()`.
 *
 * @param seconds Duration to sleep in whole seconds.
 * @return Always `0`.
 */
unsigned int sys_sleep(unsigned int seconds);

/**
 * @brief Suspends the calling task for at least `usec` microseconds.
 *
 * Splits `usec` into whole seconds (`sec = usec / 1000000u`) and remainder
 * microseconds (`rem = usec % 1000000u`) to avoid 32-bit overflow and 64-bit
 * division, converts each to `TICK_HZ`-scaled OS ticks with saturation at
 * `UINT32_MAX`, clamps any non-zero `usec > 0` converting to `0` ticks up to
 * `1` tick, and blocks via `sched_sleep_ticks()`.
 *
 * @param usec Duration to sleep in microseconds.
 * @return Always `0`.
 * @note Actual sleep granularity is limited by `TICK_HZ`.
 */
int  sys_usleep(uint32_t usec);

/**
 * @brief Inline POSIX wrapper around sys_read().
 *
 * @param fd    Open file descriptor.
 * @param buf   Destination buffer.
 * @param count Maximum bytes to read.
 * @return Bytes read on success, or `-1` with `errno` set on error.
 */
static inline long read(int fd, void *buf, size_t count)
{
    return sys_read(fd, buf, count);
}

/**
 * @brief Inline POSIX wrapper around sys_write().
 *
 * @param fd    Open file descriptor.
 * @param buf   Source buffer.
 * @param count Bytes to write.
 * @return Bytes written on success, or `-1` with `errno` set on error.
 */
static inline long write(int fd, const void *buf, size_t count)
{
    return sys_write(fd, buf, count);
}

/**
 * @brief Inline POSIX wrapper around sys_close().
 *
 * @param fd Open file descriptor.
 * @return `0` on success, or `-1` with `errno` set on error.
 */
static inline int close(int fd)
{
    return sys_close(fd);
}

/**
 * @brief Inline POSIX wrapper around sys_sleep().
 *
 * @param seconds Duration to sleep in whole seconds.
 * @return Always `0`.
 */
static inline unsigned int sleep(unsigned int seconds)
{
    return sys_sleep(seconds);
}

/**
 * @brief Inline POSIX wrapper around sys_usleep().
 *
 * @param usec Duration to sleep in microseconds.
 * @return Always `0`.
 */
static inline int usleep(uint32_t usec)
{
    return sys_usleep(usec);
}

#endif /* UNISTD_H */
