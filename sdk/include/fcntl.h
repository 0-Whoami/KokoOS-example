/**
 * @file usr/include/fcntl.h
 * @brief File control flags and device open declarations.
 */

#ifndef FCNTL_H
#define FCNTL_H

/** @brief Open for reading only. */
#define O_RDONLY   0x0000
/** @brief Open for writing only. */
#define O_WRONLY   0x0001
/** @brief Open for both reading and writing. */
#define O_RDWR     0x0002
/** @brief Non-blocking I/O mode flag. */
#define O_NONBLOCK 0x0800

/**
 * @brief Opens a registered device node under `/dev/`.
 *
 * Allocates a file descriptor slot in `[3, MAX_FILES - 1]` and invokes the
 * matching device's `open` callback if present. Slots `0..2` are reserved
 * for standard I/O (`tty0`).
 *
 * @param path  Device path starting with `"/dev/"` (e.g., `"/dev/tty0"`).
 * @param flags Bitwise OR of `O_*` access and mode flags (stored truncated to `uint16_t`).
 * @return Non-negative file descriptor on success, or `-1` on error with `errno` set.
 * @retval -1 Failed (`errno = ENOMEM` if `MAX_FILES == 0` or descriptor table is full;
 *            `errno = ENOENT` if `path` is `NULL`, lacks `"/dev/"` prefix, or device is not found;
 *            `errno = -rc` if the device `open` callback returns negative error `rc`).
 * @note Controlled by `MAX_FILES`; when `MAX_FILES == 0`, opening files is disabled.
 */
int sys_open(const char *path, int flags);

/**
 * @brief Inline POSIX wrapper around sys_open().
 *
 * @param path  Device path starting with `"/dev/"`.
 * @param flags Bitwise OR of `O_*` flags.
 * @return Non-negative file descriptor on success, or `-1` with `errno` set on error.
 */
static inline int open(const char *path, int flags)
{
    return sys_open(path, flags);
}

#endif /* FCNTL_H */
