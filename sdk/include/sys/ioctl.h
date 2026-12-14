/**
 * @file usr/include/sys/ioctl.h
 * @brief Device I/O control command encoding macros and ioctl wrappers.
 */

#ifndef SYS_IOCTL_H
#define SYS_IOCTL_H

/** @brief Direction code: no data transfer. */
#define IOCTL_DIR_NONE  0u
/** @brief Direction code: caller writes data to device. */
#define IOCTL_DIR_WRITE 1u
/** @brief Direction code: caller reads data from device. */
#define IOCTL_DIR_READ  2u
/** @brief Direction code: bidirectional read/write transfer. */
#define IOCTL_DIR_RW    3u

/**
 * @brief Encodes an ioctl request code with explicit transfer direction and payload size.
 *
 * Bit layout (32-bit): `[31:30]` direction (2 bits), `[29:16]` size (14 bits, max 16383),
 * `[15:8]` group (8 bits), `[7:0]` command number (8 bits).
 *
 * @param dir   Transfer direction (`IOCTL_DIR_*`, masked to 2 bits).
 * @param group Driver/subsystem group identifier (`0..255`).
 * @param num   Command number within `group` (`0..255`).
 * @param size  Payload size in bytes (`0..16383`).
 * @return Encoded `unsigned long` ioctl request code.
 * @note Evaluates each argument once.
 */
#define IOCTL_CMD_SIZE(dir, group, num, size)                                 \
    ((((unsigned long)(dir)   & 0x03ul) << 30) |                              \
     (((unsigned long)(size)  & 0x3FFFul) << 16) |                            \
     (((unsigned long)(group) & 0xFFul) << 8) |                               \
     ((unsigned long)(num)    & 0xFFul))

/**
 * @brief Encodes an ioctl request code with payload size `0`.
 *
 * @param dir   Transfer direction (`IOCTL_DIR_*`).
 * @param group Driver/subsystem group identifier (`0..255`).
 * @param num   Command number within `group` (`0..255`).
 * @return Encoded `unsigned long` ioctl request code.
 */
#define IOCTL_CMD(dir, group, num) \
    IOCTL_CMD_SIZE((dir), (group), (num), 0u)

/**
 * @brief Encodes a no-argument ioctl command (`IOCTL_DIR_NONE`, size 0).
 *
 * @param group Driver/subsystem group identifier (`0..255`).
 * @param num   Command number (`0..255`).
 * @return Encoded `unsigned long` ioctl request code.
 */
#define IOCTL_IO(group, num)         IOCTL_CMD(IOCTL_DIR_NONE, (group), (num))

/**
 * @brief Encodes a write-direction ioctl command sized to `sizeof(type)`.
 *
 * @param group Driver/subsystem group identifier (`0..255`).
 * @param num   Command number (`0..255`).
 * @param type  Argument payload type (unevaluated inside `sizeof`).
 * @return Encoded `unsigned long` ioctl request code.
 */
#define IOCTL_IOW(group, num, type)  IOCTL_CMD_SIZE(IOCTL_DIR_WRITE, (group), (num), sizeof(type))

/**
 * @brief Encodes a read-direction ioctl command sized to `sizeof(type)`.
 *
 * @param group Driver/subsystem group identifier (`0..255`).
 * @param num   Command number (`0..255`).
 * @param type  Argument payload type (unevaluated inside `sizeof`).
 * @return Encoded `unsigned long` ioctl request code.
 */
#define IOCTL_IOR(group, num, type)  IOCTL_CMD_SIZE(IOCTL_DIR_READ, (group), (num), sizeof(type))

/**
 * @brief Encodes a read/write ioctl command sized to `sizeof(type)`.
 *
 * @param group Driver/subsystem group identifier (`0..255`).
 * @param num   Command number (`0..255`).
 * @param type  Argument payload type (unevaluated inside `sizeof`).
 * @return Encoded `unsigned long` ioctl request code.
 */
#define IOCTL_IOWR(group, num, type) IOCTL_CMD_SIZE(IOCTL_DIR_RW, (group), (num), sizeof(type))

/**
 * @brief Extracts the 2-bit transfer direction from an encoded ioctl command.
 *
 * @param cmd Encoded ioctl request code (evaluated once).
 * @return Direction code (`IOCTL_DIR_*`).
 */
#define IOCTL_DIR(cmd)   (((unsigned long)(cmd) >> 30) & 0x03ul)

/**
 * @brief Extracts the 14-bit payload size from an encoded ioctl command.
 *
 * @param cmd Encoded ioctl request code (evaluated once).
 * @return Payload size in bytes (`0..16383`).
 */
#define IOCTL_SIZE(cmd)  (((unsigned long)(cmd) >> 16) & 0x3FFFul)

/**
 * @brief Extracts the 8-bit group identifier from an encoded ioctl command.
 *
 * @param cmd Encoded ioctl request code (evaluated once).
 * @return Group identifier (`0..255`).
 */
#define IOCTL_GROUP(cmd) (((unsigned long)(cmd) >> 8) & 0xFFul)

/**
 * @brief Extracts the 8-bit command number from an encoded ioctl command.
 *
 * @param cmd Encoded ioctl request code (evaluated once).
 * @return Command number (`0..255`).
 */
#define IOCTL_NUM(cmd)   ((unsigned long)(cmd) & 0xFFul)

/**
 * @brief Performs a device-specific I/O control operation on an open descriptor.
 *
 * @param fd      Open file descriptor.
 * @param request Encoded ioctl command (typically via `IOCTL_IO*`).
 * @param arg     Optional command-specific argument pointer.
 * @return Non-negative driver return value on success, or `-1` with `errno` set.
 * @retval -1 Failed (`errno = EINVAL` for invalid `fd`; `errno = ENOSYS` if device
 *            has no `ioctl` handler; `errno = -rc` if driver returns negative `rc`).
 */
int sys_ioctl(int fd, unsigned long request, void *arg);

/**
 * @brief Inline POSIX wrapper around sys_ioctl().
 *
 * @param fd      Open file descriptor.
 * @param request Encoded ioctl command.
 * @param arg     Optional command-specific argument pointer.
 * @return Non-negative driver result on success, or `-1` with `errno` set on error.
 */
static inline int ioctl(int fd, unsigned long request, void *arg)
{
    return sys_ioctl(fd, request, arg);
}

/**
 * @brief Invokes sys_ioctl() with explicit cast of `cmd` to `unsigned long`.
 *
 * @param fd  Open file descriptor (evaluated once).
 * @param cmd Encoded ioctl command (evaluated once).
 * @param arg Optional argument pointer (evaluated once).
 * @return Non-negative driver result on success, or `-1` with `errno` set on error.
 */
#define ioctl_call(fd, cmd, arg) sys_ioctl((fd), (unsigned long)(cmd), (arg))

#endif /* SYS_IOCTL_H */
