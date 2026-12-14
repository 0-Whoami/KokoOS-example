/**
 * @file usr/include/sys/device.h
 * @brief Device driver operations table, static registration macros, and lookup API.
 */

#ifndef SYS_DEVICE_H
#define SYS_DEVICE_H

#include <stddef.h>

/**
 * @brief Device driver file operations vtable.
 *
 * Any omitted (`NULL`) operation causes the corresponding VFS syscall
 * (`sys_read`, `sys_write`, `sys_ioctl`) to fail with `-1` and `errno = ENOSYS`
 * (`open` and `close` are simply skipped if `NULL`).
 */
typedef struct file_ops {
    int  (*open)(void *ctx, int flags);                      /**< Open callback; return >= 0 on success or `-errno` on error. */
    int  (*close)(void *ctx);                                /**< Close callback (return value is ignored by sys_close()). */
    long (*read)(void *ctx, void *buf, size_t count);        /**< Read callback; return bytes read (>= 0) or `-errno` on error. */
    long (*write)(void *ctx, const void *buf, size_t count); /**< Write callback; return bytes written (>= 0) or `-errno` on error. */
    int  (*ioctl)(void *ctx, unsigned long request, void *arg); /**< Control callback; return >= 0 on success or `-errno` on error. */
} file_ops_t;

/**
 * @brief Registered device instance stored in the `.devices` linker section.
 */
typedef struct device {
    const char       *name; /**< Device name without `"/dev/"` prefix (e.g., `"tty0"`). */
    const file_ops_t *ops;  /**< Pointer to driver's file operations vtable (must be non-NULL). */
    void             *ctx;  /**< Opaque driver context pointer passed to `ops` callbacks. */
} device_t;

/** @brief Internal token-pasting helper macro. */
#define DEV_CAT_INNER(a, b) a##b
/** @brief Expands `a` and `b` before token-pasting them together. */
#define DEV_CAT(a, b)       DEV_CAT_INNER(a, b)

#ifdef __cplusplus
/** @brief Portable alignment query macro (C++ `alignof`). */
#define DEV_ALIGNOF(t) alignof(t)
#else
/** @brief Portable alignment query macro (C11 `_Alignof`). */
#define DEV_ALIGNOF(t) _Alignof(t)
#endif

/** @brief Linker section placement attribute for `.devices` entries aligned to `device_t`. */
#define DEV_SECTION_ATTR(sec)                                                 \
    __attribute__((section(sec), used, aligned(DEV_ALIGNOF(device_t))))

/**
 * @brief Registers a `device_t` entry in the `.devices` linker section.
 *
 * @param ... Designated field initializers for `device_t` (`.name`, `.ops`, `.ctx`).
 * @note Must be used at file scope; uses `__COUNTER__` for unique symbol naming.
 */
#define DEVICE_DEFINE(...)                                                    \
    static const device_t DEV_CAT(_dev_, __COUNTER__)                         \
        DEV_SECTION_ATTR(".devices") = { __VA_ARGS__ }

/**
 * @brief Builds a `file_ops_t` designated initializer; omitted handlers default to `NULL`.
 *
 * @param ... Designated initializers for `file_ops_t` members.
 */
#define DEVICE_OPS(...) { __VA_ARGS__ }

/**
 * @brief Internal helper defining a `file_ops_t` and `.devices` `device_t` with matching suffix `id`.
 *
 * @param id       Unique token suffix (typically `__COUNTER__`).
 * @param dev_name Device name string without `"/dev/"` prefix.
 * @param dev_ctx  Driver context pointer passed to callbacks.
 * @param ...      Designated initializers for `file_ops_t`.
 */
#define DEV_DEFINE_OPS_INNER(id, dev_name, dev_ctx, ...)                      \
    static const file_ops_t DEV_CAT(_dev_ops_, id) = { __VA_ARGS__ };         \
    static const device_t DEV_CAT(_dev_, id)                                  \
        __attribute__((section(".devices"), used,                            \
                       aligned(DEV_ALIGNOF(device_t)))) = {                   \
        .name = (dev_name),                                                   \
        .ops  = &DEV_CAT(_dev_ops_, id),                                      \
        .ctx  = (dev_ctx),                                                    \
    }

/**
 * @brief Defines a device in `.devices` together with an inline `file_ops_t` table.
 *
 * @param dev_name Device name string without `"/dev/"` prefix.
 * @param dev_ctx  Opaque driver context pointer (`void *`).
 * @param ...      Designated initializers for `file_ops_t` handlers.
 * @note Must be used at file scope.
 */
#define DEVICE_DEFINE_WITH_OPS(dev_name, dev_ctx, ...)                        \
    DEV_DEFINE_OPS_INNER(__COUNTER__, (dev_name), (dev_ctx), __VA_ARGS__)

/**
 * @brief Defines a stateless read/write device with `NULL` `open`, `close`, and `ioctl` handlers.
 *
 * @param dev_name Device name string without `"/dev/"` prefix.
 * @param read_fn  Read callback (`long (*)(void *, void *, size_t)`), or `NULL`.
 * @param write_fn Write callback (`long (*)(void *, const void *, size_t)`), or `NULL`.
 * @note Must be used at file scope; sets `.ctx = NULL`.
 */
#define DEVICE_DEFINE_SIMPLE(dev_name, read_fn, write_fn)                     \
    DEV_DEFINE_OPS_INNER(__COUNTER__, (dev_name), NULL,                       \
                         .open  = NULL,                                       \
                         .close = NULL,                                       \
                         .read  = (read_fn),                                  \
                         .write = (write_fn),                                 \
                         .ioctl = NULL)

/**
 * @brief Looks up a registered device in the `.devices` linker section by exact name.
 *
 * @param name Device name without `"/dev/"` prefix (e.g., `"tty0"`).
 * @return Pointer to matching `device_t`, or `NULL` if `name` is `NULL` or not found.
 */
const device_t *device_find(const char *name);

#endif /* SYS_DEVICE_H */
