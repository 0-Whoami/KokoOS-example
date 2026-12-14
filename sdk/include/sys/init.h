/**
 * @file usr/include/sys/init.h
 * @brief Boot-time initcall registration macros and linker sections.
 */

#ifndef SYS_INIT_H
#define SYS_INIT_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Boot-time initialization callback signature.
 *
 * @return `0` on success, or a non-zero error code (currently ignored by `os_boot()`).
 */
typedef int (*init_call_t)(void);

/** @brief Internal token-pasting helper macro. */
#define INIT_CAT_INNER(a, b) a##b
/** @brief Expands `a` and `b` before token-pasting them together. */
#define INIT_CAT(a, b)       INIT_CAT_INNER(a, b)

#ifdef __cplusplus
/** @brief Portable alignment query macro (C++ `alignof`). */
#define INIT_ALIGNOF(t) alignof(t)
#else
/** @brief Portable alignment query macro (C11 `_Alignof`). */
#define INIT_ALIGNOF(t) _Alignof(t)
#endif

#if defined(__has_attribute)
/** @brief Linker section placement attribute for initcall function pointers. */
#define INIT_SECTION_ATTR(sec)                                                \
    __attribute__((section(sec), used, aligned(INIT_ALIGNOF(init_call_t))))
#else
/** @brief Linker section placement attribute for initcall function pointers. */
#define INIT_SECTION_ATTR(sec)                                                \
    __attribute__((section(sec), used, aligned(INIT_ALIGNOF(init_call_t))))
#endif

/**
 * @brief Registers an architecture-level initcall in the `.init_1` linker section.
 *
 * Executed first during `os_boot()` after `sched_init()`, before drivers and filesystems.
 *
 * @param fn Function pointer of type `init_call_t` (`int (*)(void)`).
 * @note Must be used at file scope; uses `__COUNTER__` for unique symbol generation.
 */
#define INIT_ARCH(fn)                                                         \
    static const init_call_t INIT_CAT(_init1_, __COUNTER__)                   \
        INIT_SECTION_ATTR(".init_1") = (fn)

/**
 * @brief Registers a driver-level initcall in the `.init_2` linker section.
 *
 * Executed during `os_boot()` after `.init_1` and before `.init_3`.
 *
 * @param fn Function pointer of type `init_call_t` (`int (*)(void)`).
 * @note Must be used at file scope; uses `__COUNTER__` for unique symbol generation.
 */
#define INIT_DRIVER(fn)                                                       \
    static const init_call_t INIT_CAT(_init2_, __COUNTER__)                   \
        INIT_SECTION_ATTR(".init_2") = (fn)

/**
 * @brief Registers a filesystem-level initcall in the `.init_3` linker section.
 *
 * Executed during `os_boot()` after `.init_2` and before `.app_init` hooks and
 * auto-started app threads.
 *
 * @param fn Function pointer of type `init_call_t` (`int (*)(void)`).
 * @note Must be used at file scope; uses `__COUNTER__` for unique symbol generation.
 */
#define INIT_FS(fn)                                                           \
    static const init_call_t INIT_CAT(_init3_, __COUNTER__)                   \
        INIT_SECTION_ATTR(".init_3") = (fn)

#ifdef __cplusplus
}
#endif

#endif /* SYS_INIT_H */
