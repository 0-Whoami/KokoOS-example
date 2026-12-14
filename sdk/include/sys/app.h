/**
 * @file usr/include/sys/app.h
 * @brief Application entry registration, lifecycle hooks, and task spawning API.
 */

#ifndef SYS_APP_H
#define SYS_APP_H

#include "config_defaults.h"
#include "pthread.h"
#include "sched.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /** @brief Bitmask roles classifying how an entry point is launched or invoked. */
    enum
    {
        APP_ROLE_NONE = 0u,         /**< No role assigned. */
        APP_ROLE_DAEMON = 1u << 0,  /**< Auto-started persistent detached thread at boot. */
        APP_ROLE_ONESHOT = 1u << 1, /**< Auto-started detached thread at boot that runs once and exits. */
        APP_ROLE_COMMAND = 1u << 2, /**< Callable on demand via `/bin/<name>` or app_spawn(). */
        APP_ROLE_SERVICE = 1u << 3, /**< Event / lifecycle-hook driven service. */
        APP_ROLE_APP = 1u << 4,     /**< User-launchable interactive/icon app. */
    };

    /** @brief Optional behavioral flags for registered application entries. */
    enum
    {
        APP_FLAG_NONE = 0u,            /**< No special flags. */
        APP_FLAG_AUTO_RESTART = 1u << 0, /**< Hint requesting automatic restart on exit. */
        APP_FLAG_NEEDS_FPU = 1u << 1,    /**< Entry uses hardware floating-point state. */
    };

    /**
     * @brief Static application/command descriptor placed in the `.apps` linker section.
     */
    typedef struct app_entry
    {
        const char *name;                     /**< Unique entry name (e.g., `"shell"`). */
        int (*entry)(int argc, char **argv);  /**< Entry function invoked when task starts. */
        task_t *tcb;                          /**< Static task control block in `.bss.app_tcbs`. */
        void *stack;                          /**< Static stack buffer in `.bss.app_stacks`. */
        uint32_t stack_size;                  /**< Stack size in bytes (`>= 512`). */
        uint8_t roles;                        /**< Bitwise OR of `APP_ROLE_*` flags. */
        uint8_t flags;                        /**< Bitwise OR of `APP_FLAG_*` flags. */
        uint8_t priority;                     /**< Task priority (`0` = highest, `< MAX_PRIORITIES - 1`). */
        uint8_t reserved;                     /**< Reserved alignment padding (must be `0`). */
    } app_entry_t;

    /**
     * @brief Application boot-time init hook callback (`.app_init`).
     * @return `0` on success (return value is currently ignored by `os_boot()`).
     */
    typedef int (*app_init_fn_t)(void);

    /**
     * @brief Exit hook binding placed in `.app_exit` (gated by `ENABLE_APP_HOOKS`).
     */
    typedef struct
    {
        const app_entry_t *entry; /**< Target entry point whose exit triggers `fn`. */
        void (*fn)(void);         /**< Callback invoked after `entry->entry()` returns. */
    } app_exit_hook_t;

    /**
     * @brief System/IPC event handler callback (`.app_event`).
     * @param event Event identifier.
     * @param data  Optional event payload pointer.
     * @return `0` on success or non-zero status code.
     */
    typedef int (*app_event_fn_t)(uint32_t event, void *data);

    /** @brief Pre-sleep power-management hook callback (`.app_sleep`). */
    typedef void (*app_sleep_fn_t)(void);

    /** @brief Post-wake power-management hook callback (`.app_wake`). */
    typedef void (*app_wake_fn_t)(void);

/** @brief Internal token-pasting helper macro. */
#define APP_CAT_INNER(a, b) a##b
/** @brief Expands `a` and `b` before token-pasting them together. */
#define APP_CAT(a, b) APP_CAT_INNER(a, b)

#ifdef __cplusplus
/** @brief Portable alignment query macro (C++ `alignof`). */
#define APP_ALIGNOF(t) alignof(t)
/** @brief Portable compile-time assertion macro (C++ `static_assert`). */
#define APP_STATIC_ASSERT(c, msg) static_assert((c), msg)
#else
/** @brief Portable alignment query macro (C11 `_Alignof`). */
#define APP_ALIGNOF(t) _Alignof(t)
/** @brief Portable compile-time assertion macro (C11 `_Static_assert`). */
#define APP_STATIC_ASSERT(c, msg) _Static_assert((c), msg)
#endif

/** @brief Linker section placement attribute with `used` and explicit alignment. */
#define APP_SECTION_ATTR(sec, align_bytes) \
    __attribute__((section(sec), used, aligned(align_bytes)))

#if HAS_MPU
/** @brief Stack alignment in bytes for `.bss.app_stacks` (32-byte MPU guard aligned). */
#define APP_STACK_ALIGN 32
#else
/** @brief Stack alignment in bytes for `.bss.app_stacks`. */
#define APP_STACK_ALIGN 16
#endif

/**
 * @brief Registers an entry point with static TCB/stack storage and explicit flags.
 *
 * Places `_app_tcb_<ident>` in `.bss.app_tcbs` (8-byte aligned), `_app_stk_<ident>`
 * in `.bss.app_stacks` (16-byte aligned, or 32-byte aligned when `HAS_MPU == 1`),
 * and `_app_entry_<ident>` in `.apps`.
 * Enforces `stack_bytes >= 512u`, 8-byte alignment (32-byte alignment when `HAS_MPU == 1`),
 * and `prio_val < MAX_PRIORITIES - 1` at compile time via `APP_STATIC_ASSERT`.
 *
 * @param ident       Unique C identifier suffix for generated static symbols.
 * @param name_str    Unique string name used by app_find() and app_spawn().
 * @param fn          Entry function `int (*)(int argc, char **argv)`.
 * @param roles_val   Bitwise OR of `APP_ROLE_*` values.
 * @param flags_val   Bitwise OR of `APP_FLAG_*` values.
 * @param prio_val    Task priority (`0` = highest, `< MAX_PRIORITIES - 1`).
 * @param stack_bytes Stack buffer size in bytes (`>= 512`, 8-byte aligned, or 32-byte aligned when `HAS_MPU == 1`).
 * @note Must be invoked at file scope.
 */
#define ENTRY_DEFINE_EX(ident, name_str, fn, roles_val, flags_val, prio_val, stack_bytes)              \
    APP_STATIC_ASSERT((stack_bytes) >= 512u, "Entry stack must be >= 512 bytes");                      \
    APP_STATIC_ASSERT(((stack_bytes) % 8u) == 0u, "Entry stack must be 8-byte aligned");               \
    APP_STATIC_ASSERT(!HAS_MPU || (((stack_bytes) % 32u) == 0u),                                       \
                      "Entry stack must be 32-byte aligned when HAS_MPU=1");                           \
    APP_STATIC_ASSERT((uint32_t)(prio_val) < (uint32_t)(MAX_PRIORITIES - 1u),                          \
                      "Entry priority must be < MAX_PRIORITIES - 1");                                  \
    static task_t _app_tcb_##ident                                                                     \
        APP_SECTION_ATTR(".bss.app_tcbs", 8);                                                          \
    static uint8_t _app_stk_##ident[(stack_bytes)] APP_SECTION_ATTR(".bss.app_stacks", APP_STACK_ALIGN); \
    static const app_entry_t _app_entry_##ident                                                        \
        APP_SECTION_ATTR(".apps", APP_ALIGNOF(app_entry_t)) = {                                        \
            .name = (name_str),                                                                        \
            .entry = (fn),                                                                             \
            .tcb = &_app_tcb_##ident,                                                                  \
            .stack = _app_stk_##ident,                                                                 \
            .stack_size = (uint32_t)(stack_bytes),                                                     \
            .roles = (uint8_t)(roles_val),                                                             \
            .flags = (uint8_t)(flags_val),                                                             \
            .priority = (uint8_t)(prio_val),                                                           \
            .reserved = 0u,                                                                            \
    }

/**
 * @brief Registers an entry point with `APP_FLAG_NONE` default flags.
 *
 * @param ident       Unique C identifier suffix.
 * @param name_str    Unique string name.
 * @param fn          Entry function `int (*)(int argc, char **argv)`.
 * @param roles_val   Bitwise OR of `APP_ROLE_*` values.
 * @param prio_val    Task priority (`< MAX_PRIORITIES - 1`).
 * @param stack_bytes Stack size in bytes (`>= 512`).
 */
#define ENTRY_DEFINE(ident, name_str, fn, roles_val, prio_val, stack_bytes) \
    ENTRY_DEFINE_EX(ident, name_str, fn, roles_val, APP_FLAG_NONE, prio_val, stack_bytes)

/**
 * @brief Registers the application's primary entry point (`ident = main`) with explicit flags.
 *
 * @param name_str    Unique string name.
 * @param fn          Entry function `int (*)(int argc, char **argv)`.
 * @param roles_val   Bitwise OR of `APP_ROLE_*` values.
 * @param flags_val   Bitwise OR of `APP_FLAG_*` values.
 * @param prio_val    Task priority (`< MAX_PRIORITIES - 1`).
 * @param stack_bytes Stack size in bytes (`>= 512`).
 */
#define APP_DEFINE_EX(name_str, fn, roles_val, flags_val, prio_val, stack_bytes) \
    ENTRY_DEFINE_EX(main, name_str, fn, roles_val, flags_val, prio_val, stack_bytes)

/**
 * @brief Registers the application's primary entry point (`ident = main`) with `APP_FLAG_NONE`.
 *
 * @param name_str    Unique string name.
 * @param fn          Entry function `int (*)(int argc, char **argv)`.
 * @param roles_val   Bitwise OR of `APP_ROLE_*` values.
 * @param prio_val    Task priority (`< MAX_PRIORITIES - 1`).
 * @param stack_bytes Stack size in bytes (`>= 512`).
 */
#define APP_DEFINE(name_str, fn, roles_val, prio_val, stack_bytes) \
    APP_DEFINE_EX(name_str, fn, roles_val, APP_FLAG_NONE, prio_val, stack_bytes)

/**
 * @brief Convenience shorthand registering a primary application entry with default settings.
 *
 * Expands to APP_DEFINE() with `APP_ROLE_ONESHOT | APP_ROLE_APP`, default mid-range
 * priority (`16` when `MAX_PRIORITIES == 32`, `MAX_PRIORITIES / 2` or `0` if `MAX_PRIORITIES == 2`),
 * and `DEFAULT_STACK_SIZE` bytes of stack.
 *
 * @param name_str Unique string name.
 * @param fn       Entry function `int (*)(int argc, char **argv)`.
 * @note Must be invoked at file scope.
 */
#define APP_MAIN(name_str, fn)                                 \
    APP_DEFINE(name_str, fn, APP_ROLE_ONESHOT | APP_ROLE_APP,  \
               ((MAX_PRIORITIES > 2u) ? (MAX_PRIORITIES / 2u) : 0u), DEFAULT_STACK_SIZE)

/**
 * @brief Registers a zero-stack service/manifest descriptor in `.apps` with explicit flags.
 *
 * Emits only `_app_entry_<ident>` in `.apps` with `0` bytes in `.bss.app_tcbs`
 * and `.bss.app_stacks`. Suitable for hook/event-only services (`entry == NULL`).
 *
 * @param ident     Unique C identifier suffix for the generated static descriptor.
 * @param name_str  Unique string name used by app_find() and app_list().
 * @param roles_val Bitwise OR of `APP_ROLE_*` values.
 * @param flags_val Bitwise OR of `APP_FLAG_*` values.
 * @note Must be invoked at file scope.
 */
#define SERVICE_DEFINE_EX(ident, name_str, roles_val, flags_val) \
    static const app_entry_t _app_entry_##ident                  \
        APP_SECTION_ATTR(".apps", APP_ALIGNOF(app_entry_t)) = {  \
            .name = (name_str), .entry = NULL, .tcb = NULL,      \
            .stack = NULL, .stack_size = 0u,                     \
            .roles = (uint8_t)(roles_val),                       \
            .flags = (uint8_t)(flags_val),                       \
            .priority = 0u, .reserved = 0u,                      \
        }

/**
 * @brief Registers a zero-stack service/manifest descriptor with `APP_FLAG_NONE`.
 *
 * @param ident     Unique C identifier suffix for the generated static descriptor.
 * @param name_str  Unique string name used by app_find() and app_list().
 * @param roles_val Bitwise OR of `APP_ROLE_*` values.
 * @note Must be invoked at file scope.
 */
#define SERVICE_DEFINE(ident, name_str, roles_val) \
    SERVICE_DEFINE_EX(ident, name_str, roles_val, APP_FLAG_NONE)

/** @brief Internal no-op stub consuming 1 hook argument when a hook config flag is `0`. */
#define APP_HOOK_NOOP_1(a)                                       \
    static inline void APP_CAT(_app_noop_fn_, __COUNTER__)(void) \
    {                                                            \
        (void)(a);                                               \
    }                                                            \
    typedef char APP_CAT(_app_noop_t_, __COUNTER__)

/** @brief Internal no-op stub consuming 2 hook arguments when a hook config flag is `0`. */
#define APP_HOOK_NOOP_2(a, b)                                    \
    static inline void APP_CAT(_app_noop_fn_, __COUNTER__)(void) \
    {                                                            \
        (void)(a);                                               \
        (void)(b);                                               \
    }                                                            \
    typedef char APP_CAT(_app_noop_t_, __COUNTER__)

#if ENABLE_APP_HOOKS
/**
 * @brief Registers a boot-time initialization hook in `.app_init` (gated by `ENABLE_APP_HOOKS`).
 *
 * Invoked during `os_boot()` after `.init_1`..`.init_3` and before auto-started apps.
 * Expands to a compile-checked no-op when `ENABLE_APP_HOOKS == 0`.
 *
 * @param fn Function pointer of type `app_init_fn_t`.
 * @note Must be used at file scope.
 */
#define APP_ON_INIT(fn)                                         \
    static const app_init_fn_t APP_CAT(_app_init_, __COUNTER__) \
        APP_SECTION_ATTR(".app_init", APP_ALIGNOF(app_init_fn_t)) = (fn)

/**
 * @brief Registers an exit hook in `.app_exit` for entry `ident` (gated by `ENABLE_APP_HOOKS`).
 *
 * Invoked when the task created for `ENTRY_DEFINE*(ident, ...)` returns from its
 * entry function. Expands to a compile-checked no-op when `ENABLE_APP_HOOKS == 0`.
 *
 * @param ident  Identifier matching `ENTRY_DEFINE*(ident, ...)` in the same translation unit.
 * @param fn_ptr Function pointer `void (*)(void)`.
 * @note Must be used at file scope after `ENTRY_DEFINE*(ident, ...)`.
 */
#define ENTRY_ON_EXIT(ident, fn_ptr)                                    \
    static const app_exit_hook_t APP_CAT(_app_exit_, __COUNTER__)       \
        APP_SECTION_ATTR(".app_exit", APP_ALIGNOF(app_exit_hook_t)) = { \
            .entry = &_app_entry_##ident,                               \
            .fn = (fn_ptr),                                             \
    }
#else
/** @brief No-op stub for APP_ON_INIT() when `ENABLE_APP_HOOKS == 0`. */
#define APP_ON_INIT(fn) \
    APP_HOOK_NOOP_1(fn)

/** @brief No-op stub for ENTRY_ON_EXIT() when `ENABLE_APP_HOOKS == 0`. */
#define ENTRY_ON_EXIT(ident, fn_ptr) \
    APP_HOOK_NOOP_2(&_app_entry_##ident, fn_ptr)
#endif

/**
 * @brief Registers an exit hook for the primary APP_DEFINE() entry point (`ident = main`).
 *
 * @param fn_ptr Function pointer `void (*)(void)`.
 * @note Gated by `ENABLE_APP_HOOKS`.
 */
#define APP_ON_EXIT(fn_ptr) ENTRY_ON_EXIT(main, fn_ptr)

#if ENABLE_APP_HOOKS && ENABLE_EVENTS
/**
 * @brief Registers a system event listener in `.app_event` (gated by `ENABLE_APP_HOOKS && ENABLE_EVENTS`).
 *
 * Expands to a compile-checked no-op when either flag is `0`.
 *
 * @param fn Function pointer of type `app_event_fn_t`.
 * @note Must be used at file scope.
 */
#define APP_ON_EVENT(fn)                                          \
    static const app_event_fn_t APP_CAT(_app_event_, __COUNTER__) \
        APP_SECTION_ATTR(".app_event", APP_ALIGNOF(app_event_fn_t)) = (fn)
#else
/** @brief No-op stub for APP_ON_EVENT() when `ENABLE_APP_HOOKS == 0` or `ENABLE_EVENTS == 0`. */
#define APP_ON_EVENT(fn) \
    APP_HOOK_NOOP_1(fn)
#endif

#if ENABLE_SLEEP_HOOKS
/**
 * @brief Registers a pre-sleep hook in `.app_sleep` (gated by `ENABLE_SLEEP_HOOKS`).
 *
 * Called from the idle loop before entering low-power sleep. Expands to a no-op
 * when `ENABLE_SLEEP_HOOKS == 0`.
 *
 * @param fn Function pointer of type `app_sleep_fn_t`.
 * @note Must be used at file scope.
 */
#define APP_ON_SLEEP(fn)                                          \
    static const app_sleep_fn_t APP_CAT(_app_sleep_, __COUNTER__) \
        APP_SECTION_ATTR(".app_sleep", APP_ALIGNOF(app_sleep_fn_t)) = (fn)

/**
 * @brief Registers a post-wake hook in `.app_wake` (gated by `ENABLE_SLEEP_HOOKS`).
 *
 * Called from the idle loop after waking from low-power sleep. Expands to a no-op
 * when `ENABLE_SLEEP_HOOKS == 0`.
 *
 * @param fn Function pointer of type `app_wake_fn_t`.
 * @note Must be used at file scope.
 */
#define APP_ON_WAKE(fn)                                         \
    static const app_wake_fn_t APP_CAT(_app_wake_, __COUNTER__) \
        APP_SECTION_ATTR(".app_wake", APP_ALIGNOF(app_wake_fn_t)) = (fn)
#else
/** @brief No-op stub for APP_ON_SLEEP() when `ENABLE_SLEEP_HOOKS == 0`. */
#define APP_ON_SLEEP(fn) \
    APP_HOOK_NOOP_1(fn)

/** @brief No-op stub for APP_ON_WAKE() when `ENABLE_SLEEP_HOOKS == 0`. */
#define APP_ON_WAKE(fn) \
    APP_HOOK_NOOP_1(fn)
#endif

    /**
     * @brief Finds a registered application entry in `.apps` by exact name.
     *
     * @param name Unique entry name string.
     * @return Matching `const app_entry_t *`, or `NULL` if `name` is `NULL` or not found.
     */
    const app_entry_t *app_find(const char *name);

    /**
     * @brief Enumerates registered application entries in `.apps`.
     *
     * Copies up to `max_count` pointers into `out` (if `out != NULL`) and returns
     * the total number of entries present in `.apps`.
     *
     * @param out       Optional destination array for `const app_entry_t *` pointers, or `NULL`.
     * @param max_count Maximum number of pointers to write to `out`.
     * @return Total number of registered entries in `.apps` (may exceed `max_count`).
     */
    size_t app_list(const app_entry_t **out, size_t max_count);

    /**
     * @brief Enumerates user-launchable application entries in `.apps`.
     *
     * Matches entries with `(e->roles & APP_ROLE_APP) != 0u && e->entry != NULL`,
     * copies up to `max_count` pointers into `out` (if `out != NULL`), and returns
     * the total number of matching entries.
     *
     * @param out       Optional destination array for `const app_entry_t *` pointers, or `NULL`.
     * @param max_count Maximum number of pointers to write to `out`.
     * @return Total number of launchable `APP_ROLE_APP` entries with non-NULL `entry`.
     */
    size_t app_list_launchable(const app_entry_t **out, size_t max_count);

    /**
     * @brief Spawns a registered application entry as a new task.
     *
     * Uses the entry's static TCB/stack when `e->tcb->state == TASK_UNUSED`, or
     * falls back to dynamic `pthread_create()` when `MAX_DYNAMIC_TASKS > 0`.
     * Passing `argc > 0 && argv != NULL` uses one of `MAX_SPAWN_SLOTS` internal
     * spawn argument slots (`0` disables custom arguments and returns `-EAGAIN`);
     * otherwise the entry is invoked with `{ name, NULL }`.
     *
     * @param name       Registered entry name.
     * @param argc       Argument count passed to `entry(argc, argv)`.
     * @param argv       Argument vector passed to `entry(argc, argv)` (caller must keep alive until task reads it).
     * @param out_thread Optional output `pthread_t` handle; if `NULL`, the task is created detached.
     * @return `0` on success, `-1` if `name` is not found or has a `NULL` entry,
     *         `-EAGAIN` if all spawn argument slots are busy or `MAX_SPAWN_SLOTS == 0`,
     *         `-EBUSY` if the static TCB is active and `MAX_DYNAMIC_TASKS == 0`,
     *         or positive `errno` (`EINVAL`, `EAGAIN`) from `sched_task_create_static()` / `pthread_create()`.
     */
    int app_spawn(const char *name, int argc, char **argv, pthread_t *out_thread);

#if ENABLE_APP_HOOKS && ENABLE_EVENTS
    /**
     * @brief Broadcasts an event to all registered `.app_event` handlers.
     *
     * Gated by `ENABLE_APP_HOOKS && ENABLE_EVENTS`.
     *
     * @param event Event identifier.
     * @param data  Optional event payload pointer.
     * @return `0` if all handlers returned `0` (or none are registered), otherwise
     *         the return code of the last handler that returned non-zero.
     */
    int app_broadcast_event(uint32_t event, void *data);
#else
/**
 * @brief No-op stub for app_broadcast_event() when hooks or events are disabled.
 *
 * @param event Unused event identifier.
 * @param data  Unused payload pointer.
 * @return Always `0`.
 */
static inline int app_broadcast_event(uint32_t event, void *data)
{
    (void)event;
    (void)data;
    return 0;
}
#endif

#if ENABLE_SLEEP_HOOKS
    /**
     * @brief Invokes all registered `.app_sleep` callbacks before low-power sleep.
     * @note Gated by `ENABLE_SLEEP_HOOKS`.
     */
    void app_notify_sleep(void);

    /**
     * @brief Invokes all registered `.app_wake` callbacks after waking from sleep.
     * @note Gated by `ENABLE_SLEEP_HOOKS`.
     */
    void app_notify_wake(void);
#else
/** @brief No-op stub for app_notify_sleep() when `ENABLE_SLEEP_HOOKS == 0`. */
static inline void app_notify_sleep(void) {}
/** @brief No-op stub for app_notify_wake() when `ENABLE_SLEEP_HOOKS == 0`. */
static inline void app_notify_wake(void) {}
#endif

#ifdef __cplusplus
}
#endif

#endif /* SYS_APP_H */
