/**
 * @file apps/example/sdk/standalone.c
 * @brief Host standalone runtime providing ucontext threads, ABI-matched sync primitives, devices, and lifecycle runner.
 *
 * Provides ucontext-backed cooperative threads, 5-byte mutex / 2-byte condvar ABI,
 * linker-section app/hook/device discovery, syscall shims, and weak host main() runner.
 */
#ifndef _GNU_SOURCE
/** @brief Enable GNU extensions for ucontext and Linux syscall declarations. */
#define _GNU_SOURCE
#endif

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

/* --- KokoOS ABI constants & types (compiled without -Isdk/include) --- */

/** @brief Standalone POSIX-compatible error codes matching KokoOS kernel errno values. */
enum {
    ST_EPERM  = 1,  /**< Operation not permitted. */
    ST_ENOENT = 2,  /**< No such file, device, or entry. */
    ST_EIO    = 5,  /**< I/O error. */
    ST_EAGAIN = 11, /**< Resource temporarily unavailable or thread table full. */
    ST_ENOMEM = 12, /**< Out of memory or descriptor table full. */
    ST_EBUSY  = 16, /**< Device or synchronization primitive busy. */
    ST_EINVAL = 22, /**< Invalid argument. */
    ST_ENOSYS = 38, /**< Operation or device callback not implemented. */
};

/** @brief Bitmask roles controlling how registered application entries are started. */
enum {
    APP_ROLE_NONE    = 0u,      /**< No automatic startup role. */
    APP_ROLE_DAEMON  = 1u << 0, /**< Persistent background thread started at boot. */
    APP_ROLE_ONESHOT = 1u << 1, /**< Single-shot thread started at boot. */
    APP_ROLE_COMMAND = 1u << 2, /**< On-demand entry launched via app_spawn(). */
    APP_ROLE_SERVICE = 1u << 3, /**< Event- or lifecycle-hook-driven service. */
    APP_ROLE_APP     = 1u << 4, /**< User-launchable application entry for app_list_launchable(). */
};

/** @brief Thread attribute detach state for joinable threads. */
#define PTHREAD_CREATE_JOINABLE 0
/** @brief Thread attribute detach state for detached threads. */
#define PTHREAD_CREATE_DETACHED 1

/** @brief Maximum number of concurrent standalone threads including the main thread (slot 0). */
#define ST_MAX_THREADS       64u
/** @brief Number of discrete thread priority levels (0 = highest). */
#define ST_MAX_PRIORITIES    32u
/** @brief Default priority assigned to the main thread and unspecified thread attributes. */
#define ST_DEFAULT_PRIORITY  16u
/** @brief Minimum host stack allocation in bytes for safe ucontext/libc execution. */
#define ST_MIN_HOST_STACK    32768u
/** @brief Default stack size in bytes assigned by pthread_attr_init(). */
#define ST_DEFAULT_STACK     65536u
/** @brief Sentinel thread ID indicating an empty queue link, no owner, or no free slot. */
#define ST_NONE              0xFFu
/** @brief Maximum file descriptor index (exclusive) tracked in the device fd table. */
#define ST_MAX_DEV_FDS       32

/** @brief Standalone cooperative thread identifier indexing st_threads[]. */
typedef uint16_t st_pthread_t;

/** @brief Standalone thread creation attributes matching KokoOS pthread_attr_t ABI. */
typedef struct {
    void    *stack_addr; /**< Caller-supplied stack buffer base, or NULL to allocate. */
    size_t   stack_size; /**< Requested stack size in bytes. */
    uint8_t  priority;   /**< Cooperative scheduler priority (lower value = higher priority). */
    uint8_t  detached;   /**< Detach state (PTHREAD_CREATE_JOINABLE or PTHREAD_CREATE_DETACHED). */
} st_pthread_attr_t;

/** @brief Standalone 5-byte mutex structure matching KokoOS pthread_mutex_t ABI. */
typedef struct {
    uint8_t owner;     /**< Thread ID of current lock holder, or ST_NONE when unlocked. */
    uint8_t wait_head; /**< Head thread ID of FIFO wait queue, or ST_NONE. */
    uint8_t wait_tail; /**< Tail thread ID of FIFO wait queue, or ST_NONE. */
    uint8_t locked;    /**< Lock flag: 1 when held, 0 when free. */
    uint8_t type;      /**< Mutex type attribute saved at initialization. */
} st_pthread_mutex_t;

/** @brief Standalone mutex attributes structure. */
typedef struct {
    uint8_t type; /**< Mutex type value copied into st_pthread_mutex_t::type. */
} st_pthread_mutexattr_t;

/** @brief Standalone 2-byte condition variable structure matching KokoOS pthread_cond_t ABI. */
typedef struct {
    uint8_t wait_head; /**< Head thread ID of blocked waiters list, or ST_NONE. */
    uint8_t wait_tail; /**< Tail thread ID of blocked waiters list, or ST_NONE. */
} st_pthread_cond_t;

/** @brief Standalone condition variable attributes placeholder. */
typedef struct {
    uint8_t unused; /**< Unused padding byte matching ABI size. */
} st_pthread_condattr_t;

_Static_assert(sizeof(st_pthread_mutex_t) == 5, "pthread_mutex_t ABI mismatch");
_Static_assert(sizeof(st_pthread_cond_t) == 2, "pthread_cond_t ABI mismatch");

/** @brief Application entry descriptor emitted into the `.apps` linker section. */
typedef struct app_entry {
    const char *name;                       /**< Unique NUL-terminated application/command name. */
    int       (*entry)(int argc, char **argv); /**< Entry point function pointer. */
    void       *tcb;                        /**< Pointer to static kernel TCB storage (unused on host). */
    void       *stack;                      /**< Pointer to static stack buffer (unused on host). */
    uint32_t    stack_size;                 /**< Configured stack size in bytes. */
    uint8_t     roles;                      /**< Bitmask of APP_ROLE_* flags. */
    uint8_t     flags;                      /**< Bitmask of APP_FLAG_* flags. */
    uint8_t     priority;                   /**< Entry thread priority. */
    uint8_t     reserved;                   /**< Reserved alignment padding byte. */
} app_entry_t;

/** @brief Init-call function pointer type used in `.init_1`, `.init_2`, and `.init_3` sections. */
typedef int (*init_call_t)(void);
/** @brief Application init hook function pointer type placed in `.app_init`. */
typedef int (*app_init_fn_t)(void);
/** @brief Application service event hook function pointer type placed in `.app_event`. */
typedef int (*app_event_fn_t)(uint32_t event, void *data);
/** @brief Application idle-sleep hook function pointer type placed in `.app_sleep`. */
typedef void (*app_sleep_fn_t)(void);
/** @brief Application idle-wake hook function pointer type placed in `.app_wake`. */
typedef void (*app_wake_fn_t)(void);

/** @brief Exit hook binding associating an app_entry_t with a cleanup callback in `.app_exit`. */
typedef struct app_exit_hook {
    const app_entry_t *entry; /**< Target entry descriptor whose completion triggers @ref fn. */
    void             (*fn)(void); /**< Exit callback invoked after @ref entry returns. */
} app_exit_hook_t;

/** @brief Device driver operations table referenced by device_t. */
typedef struct file_ops {
    int  (*open)(void *ctx, int flags);                       /**< Optional open callback. */
    int  (*close)(void *ctx);                                 /**< Optional close callback. */
    long (*read)(void *ctx, void *buf, size_t count);         /**< Optional read callback. */
    long (*write)(void *ctx, const void *buf, size_t count);  /**< Optional write callback. */
    int  (*ioctl)(void *ctx, unsigned long request, void *arg); /**< Optional ioctl callback. */
} file_ops_t;

/** @brief Device descriptor emitted into the `.devices` linker section. */
typedef struct device {
    const char       *name; /**< Device name registered under `/dev/<name>`. */
    const file_ops_t *ops;  /**< Operations table implementing device I/O. */
    void             *ctx;  /**< Opaque driver context passed to callbacks. */
} device_t;

/* --- Weak linker-section boundaries (degrade to NULL if linked without standalone.ld) --- */

/** @brief Start boundary of `.init_1` linker section. */
__attribute__((weak)) extern const init_call_t     __start_init_1[];
/** @brief End boundary of `.init_1` linker section. */
__attribute__((weak)) extern const init_call_t     __stop_init_1[];
/** @brief Start boundary of `.init_2` linker section. */
__attribute__((weak)) extern const init_call_t     __start_init_2[];
/** @brief End boundary of `.init_2` linker section. */
__attribute__((weak)) extern const init_call_t     __stop_init_2[];
/** @brief Start boundary of `.init_3` linker section. */
__attribute__((weak)) extern const init_call_t     __start_init_3[];
/** @brief End boundary of `.init_3` linker section. */
__attribute__((weak)) extern const init_call_t     __stop_init_3[];
/** @brief Start boundary of `.devices` linker section. */
__attribute__((weak)) extern const device_t        __start_devices[];
/** @brief End boundary of `.devices` linker section. */
__attribute__((weak)) extern const device_t        __stop_devices[];
/** @brief Start boundary of `.apps` linker section. */
__attribute__((weak)) extern const app_entry_t     __start_apps[];
/** @brief End boundary of `.apps` linker section. */
__attribute__((weak)) extern const app_entry_t     __stop_apps[];
/** @brief Start boundary of `.app_init` linker section. */
__attribute__((weak)) extern const app_init_fn_t   __start_app_init[];
/** @brief End boundary of `.app_init` linker section. */
__attribute__((weak)) extern const app_init_fn_t   __stop_app_init[];
/** @brief Start boundary of `.app_exit` linker section. */
__attribute__((weak)) extern const app_exit_hook_t __start_app_exit[];
/** @brief End boundary of `.app_exit` linker section. */
__attribute__((weak)) extern const app_exit_hook_t __stop_app_exit[];
/** @brief Start boundary of `.app_event` linker section. */
__attribute__((weak)) extern const app_event_fn_t  __start_app_event[];
/** @brief End boundary of `.app_event` linker section. */
__attribute__((weak)) extern const app_event_fn_t  __stop_app_event[];
/** @brief Start boundary of `.app_sleep` linker section. */
__attribute__((weak)) extern const app_sleep_fn_t  __start_app_sleep[];
/** @brief End boundary of `.app_sleep` linker section. */
__attribute__((weak)) extern const app_sleep_fn_t  __stop_app_sleep[];
/** @brief Start boundary of `.app_wake` linker section. */
__attribute__((weak)) extern const app_wake_fn_t   __start_app_wake[];
/** @brief End boundary of `.app_wake` linker section. */
__attribute__((weak)) extern const app_wake_fn_t   __stop_app_wake[];

/* --- Section-backed discovery & lifecycle hooks --- */

/**
 * @brief Look up a registered device descriptor by name in `.devices`.
 * @param name Device name without the `/dev/` prefix.
 * @return Pointer to matching device_t, or NULL if not found or invalid.
 */
const device_t *device_find(const char *name)
{
    if (!name || !__start_devices || !__stop_devices) {
        return NULL;
    }
    for (const device_t *d = __start_devices; d < __stop_devices; d++) {
        if (d->name && strcmp(d->name, name) == 0) {
            return d;
        }
    }
    return NULL;
}

/**
 * @brief Look up a registered application entry descriptor by name in `.apps`.
 * @param name NUL-terminated entry name to search for.
 * @return Pointer to matching app_entry_t, or NULL if not found or invalid.
 */
const app_entry_t *app_find(const char *name)
{
    if (!name || !__start_apps || !__stop_apps) {
        return NULL;
    }
    for (const app_entry_t *e = __start_apps; e < __stop_apps; e++) {
        if (e->name && strcmp(e->name, name) == 0) {
            return e;
        }
    }
    return NULL;
}

/**
 * @brief Filter and enumerate application descriptors registered in `.apps`.
 * @param out Optional destination array receiving up to @p max_count entry pointers.
 * @param max_count Capacity of @p out in elements.
 * @param launchable_only Non-zero to select only APP_ROLE_APP entries with non-NULL entry.
 * @return Total number of matching entries in `.apps` (may exceed @p max_count).
 */
static size_t st_app_list_filtered(const app_entry_t **out, size_t max_count, uint8_t launchable_only)
{
    if (!__start_apps || !__stop_apps) {
        return 0u;
    }
    size_t total = 0u;
    for (const app_entry_t *e = __start_apps; e < __stop_apps; e++) {
        if (launchable_only && ((e->roles & APP_ROLE_APP) == 0u || !e->entry)) {
            continue;
        }
        if (out && total < max_count) {
            out[total] = e;
        }
        total++;
    }
    return total;
}

/**
 * @brief Enumerate application descriptors registered in `.apps`.
 * @param out Optional destination array receiving up to @p max_count entry pointers.
 * @param max_count Capacity of @p out in elements.
 * @return Total number of registered entries in `.apps` (may exceed @p max_count).
 */
size_t app_list(const app_entry_t **out, size_t max_count)
{
    return st_app_list_filtered(out, max_count, 0u);
}

/**
 * @brief Enumerate user-launchable application descriptors registered in `.apps`.
 * @param out Optional destination array receiving up to @p max_count entry pointers.
 * @param max_count Capacity of @p out in elements.
 * @return Total number of entries with APP_ROLE_APP and a non-NULL entry (may exceed @p max_count).
 */
size_t app_list_launchable(const app_entry_t **out, size_t max_count)
{
    return st_app_list_filtered(out, max_count, 1u);
}

/**
 * @brief Dispatch an event to every handler registered in `.app_event`.
 * @param event Application-defined event identifier.
 * @param data Optional event payload pointer forwarded to handlers.
 * @return Last non-zero return code from any handler, or 0 if all returned 0.
 */
int app_broadcast_event(uint32_t event, void *data)
{
    int last_rc = 0;
    if (__start_app_event && __stop_app_event) {
        for (const app_event_fn_t *fn = __start_app_event; fn < __stop_app_event; fn++) {
            if (*fn) {
                int rc = (*fn)(event, data);
                if (rc != 0) {
                    last_rc = rc;
                }
            }
        }
    }
    return last_rc;
}

/**
 * @brief Invoke all idle-sleep callbacks registered in `.app_sleep`.
 */
void app_notify_sleep(void)
{
    if (__start_app_sleep && __stop_app_sleep) {
        for (const app_sleep_fn_t *fn = __start_app_sleep; fn < __stop_app_sleep; fn++) {
            if (*fn) {
                (*fn)();
            }
        }
    }
}

/**
 * @brief Invoke all idle-wake callbacks registered in `.app_wake`.
 */
void app_notify_wake(void)
{
    if (__start_app_wake && __stop_app_wake) {
        for (const app_wake_fn_t *fn = __start_app_wake; fn < __stop_app_wake; fn++) {
            if (*fn) {
                (*fn)();
            }
        }
    }
}

/* --- Cooperative ucontext thread scheduler --- */

/** @brief Lifecycle states for cooperative standalone thread slots. */
typedef enum {
    ST_UNUSED = 0, /**< Free thread slot available for allocation. */
    ST_READY,      /**< Runnable thread waiting for CPU selection. */
    ST_RUNNING,    /**< Currently executing thread. */
    ST_BLOCKED,    /**< Blocked on pthread_join(), mutex, or condvar. */
    ST_SLEEPING,   /**< Suspended until wake_us monotonic deadline. */
    ST_DEAD,       /**< Terminated joinable thread awaiting pthread_join() or pthread_detach(). */
} st_state_t;

/** @brief Thread control block for a single cooperative ucontext thread. */
typedef struct {
    ucontext_t  ctx;         /**< Saved CPU/signal ucontext state. */
    void     *(*entry)(void *); /**< Thread start routine. */
    void       *arg;         /**< Argument passed to @ref entry. */
    void       *exit_val;    /**< Return value stored for pthread_join(). */
    void       *alloc_stack; /**< Heap-allocated stack pointer to free on reap, or NULL. */
    uint64_t    wake_us;     /**< Monotonic wake-up timestamp in microseconds for ST_SLEEPING. */
    int         err;         /**< Per-thread errno storage returned by errno_location(). */
    uint8_t     state;       /**< Current @ref st_state_t lifecycle state. */
    uint8_t     priority;    /**< Scheduling priority (0 = highest). */
    uint8_t     detached;    /**< Non-zero if thread is detached. */
    uint8_t     joiner;      /**< Thread ID blocked in pthread_join() on this thread, or ST_NONE. */
    uint8_t     wait_next;   /**< Intrusive singly-linked wait-queue next thread ID, or ST_NONE. */
} st_thread_t;

/** @brief Global cooperative thread control block table (slot 0 is the main thread). */
static st_thread_t st_threads[ST_MAX_THREADS];
/** @brief Index in st_threads[] of the currently executing thread. */
static uint8_t     st_current_id;
/** @brief Initialization guard set to 1 once st_init_once() has run. */
static uint8_t     st_initialized;
/** @brief Deferred heap stack pointer queued by a detached exiting thread for freeing after context switch. */
static void       *st_pending_free;
/** @brief Fallback errno storage used before st_init_once() runs. */
static int         st_fallback_errno;

/**
 * @brief Query the monotonic clock in microseconds.
 * @return Current monotonic timestamp in microseconds.
 */
static uint64_t st_now_us(void)
{
    struct timespec ts;
    syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)ts.tv_nsec / 1000ull;
}

/**
 * @brief Lazily initialize the cooperative scheduler table and slot 0 main thread.
 */
static void st_init_once(void)
{
    if (st_initialized) {
        return;
    }
    memset(st_threads, 0, sizeof(st_threads));
    for (uint8_t i = 0; i < ST_MAX_THREADS; i++) {
        st_threads[i].joiner    = ST_NONE;
        st_threads[i].wait_next = ST_NONE;
    }
    st_threads[0].state    = ST_RUNNING;
    st_threads[0].priority = ST_DEFAULT_PRIORITY;
    st_current_id          = 0u;
    st_initialized         = 1u;
}

/**
 * @brief Return a pointer to the current cooperative thread's errno storage.
 * @return Pointer to st_threads[st_current_id].err, or st_fallback_errno before initialization.
 */
int *errno_location(void)
{
    if (!st_initialized) {
        return &st_fallback_errno;
    }
    return &st_threads[st_current_id].err;
}

/**
 * @brief Free any deferred stack buffer left by a detached exiting thread.
 */
static void st_reap_pending(void)
{
    if (st_pending_free) {
        free(st_pending_free);
        st_pending_free = NULL;
    }
}

/**
 * @brief Append a thread ID to the tail of an intrusive FIFO wait queue.
 * @param head In/out pointer to queue head thread ID (ST_NONE if empty).
 * @param tail In/out pointer to queue tail thread ID (ST_NONE if empty).
 * @param id Thread slot index to enqueue.
 */
static void st_wait_enqueue(uint8_t *head, uint8_t *tail, uint8_t id)
{
    st_threads[id].wait_next = ST_NONE;
    if (*tail == ST_NONE) {
        *head = id;
        *tail = id;
    } else {
        st_threads[*tail].wait_next = id;
        *tail = id;
    }
}

/**
 * @brief Wake the head waiter from an intrusive FIFO wait queue and mark it ST_READY.
 * @param head In/out pointer to queue head thread ID.
 * @param tail In/out pointer to queue tail thread ID.
 * @retval 1 A waiting thread was dequeued and marked ST_READY.
 * @retval 0 The wait queue was empty.
 */
static int st_wait_wake_one(uint8_t *head, uint8_t *tail)
{
    uint8_t id = *head;
    if (id == ST_NONE) {
        return 0;
    }
    *head = st_threads[id].wait_next;
    if (*head == ST_NONE) {
        *tail = ST_NONE;
    }
    st_threads[id].wait_next = ST_NONE;
    st_threads[id].state     = ST_READY;
    return 1;
}

/**
 * @brief Wake all threads queued on an intrusive FIFO wait queue.
 * @param head In/out pointer to queue head thread ID.
 * @param tail In/out pointer to queue tail thread ID.
 * @return Total number of threads woken.
 */
static int st_wait_wake_all(uint8_t *head, uint8_t *tail)
{
    int woken = 0;
    while (st_wait_wake_one(head, tail)) {
        woken++;
    }
    return woken;
}

/**
 * @brief Wake expired sleeping threads and select the highest-priority runnable thread.
 * @param now_us Current monotonic timestamp in microseconds.
 * @return Slot index of the next runnable thread, or ST_NONE if none are runnable.
 * @note Scans round-robin starting after st_current_id so equal-priority peers rotate fairly.
 */
static uint8_t st_pick_next(uint64_t now_us)
{
    for (uint8_t i = 0; i < ST_MAX_THREADS; i++) {
        if (st_threads[i].state == ST_SLEEPING && st_threads[i].wake_us <= now_us) {
            st_threads[i].state = ST_READY;
        }
    }

    uint8_t best      = ST_NONE;
    uint8_t best_prio = ST_MAX_PRIORITIES;
    for (uint8_t offset = 1; offset <= ST_MAX_THREADS; offset++) {
        uint8_t idx = (uint8_t)((st_current_id + offset) % ST_MAX_THREADS);
        uint8_t s   = st_threads[idx].state;
        if (s == ST_READY || s == ST_RUNNING) {
            if (st_threads[idx].priority < best_prio) {
                best_prio = st_threads[idx].priority;
                best      = idx;
            }
        }
    }
    return best;
}

/**
 * @brief Run one cooperative scheduling step, switching ucontexts or sleeping until the next timer.
 * @note Invokes app_notify_sleep() and app_notify_wake() around clock_nanosleep when all threads sleep.
 */
static void st_schedule(void)
{
    st_init_once();
    st_reap_pending();

    for (;;) {
        uint64_t now = st_now_us();
        uint8_t next = st_pick_next(now);
        if (next != ST_NONE) {
            if (next == st_current_id) {
                st_threads[next].state = ST_RUNNING;
                return;
            }
            if (st_threads[st_current_id].state == ST_RUNNING) {
                st_threads[st_current_id].state = ST_READY;
            }
            st_threads[next].state = ST_RUNNING;
            uint8_t prev = st_current_id;
            st_current_id = next;
            swapcontext(&st_threads[prev].ctx, &st_threads[next].ctx);
            st_reap_pending();
            return;
        }

        uint64_t earliest = UINT64_MAX;
        for (uint8_t i = 0; i < ST_MAX_THREADS; i++) {
            if (st_threads[i].state == ST_SLEEPING && st_threads[i].wake_us < earliest) {
                earliest = st_threads[i].wake_us;
            }
        }
        if (earliest == UINT64_MAX) {
            return;
        }

        uint64_t delta = (earliest > now) ? (earliest - now) : 0ull;
        struct timespec req = {
            .tv_sec  = (time_t)(delta / 1000000ull),
            .tv_nsec = (long)((delta % 1000000ull) * 1000ull),
        };
        app_notify_sleep();
        syscall(SYS_clock_nanosleep, CLOCK_MONOTONIC, 0, &req, NULL);
        app_notify_wake();
    }
}

/**
 * @brief Terminate the calling cooperative thread and pass @p retval to any joiner.
 * @param retval Exit value pointer returned to pthread_join() (or process exit code on slot 0).
 * @note Never returns; schedules the next runnable thread or exits the host process if called on slot 0.
 */
_Noreturn void pthread_exit(void *retval)
{
    st_init_once();
    uint8_t self = st_current_id;
    st_thread_t *t = &st_threads[self];

    if (self == 0u) {
        exit((int)(uintptr_t)retval);
    }

    t->exit_val = retval;
    if (t->joiner != ST_NONE) {
        st_threads[t->joiner].state = ST_READY;
        t->joiner = ST_NONE;
    }

    if (t->detached) {
        st_reap_pending();
        st_pending_free = t->alloc_stack;
        t->alloc_stack  = NULL;
        t->state        = ST_UNUSED;
    } else {
        t->state = ST_DEAD;
    }

    st_schedule();
    __builtin_unreachable();
}

/**
 * @brief makecontext() entry trampoline unpacking a 64-bit st_thread_t pointer from two 32-bit words.
 * @param hi Upper 32 bits of the st_thread_t pointer.
 * @param lo Lower 32 bits of the st_thread_t pointer.
 */
static void st_trampoline(uint32_t hi, uint32_t lo)
{
    uintptr_t raw = ((uintptr_t)hi << 32) | (uintptr_t)lo;
    st_thread_t *t = (st_thread_t *)raw;
    void *ret = t->entry(t->arg);
    pthread_exit(ret);
}

/* --- POSIX threads API --- */

/**
 * @brief Initialize thread attributes to standalone defaults.
 * @param attr Pointer to st_pthread_attr_t structure to initialize.
 * @retval 0 Success.
 * @retval ST_EINVAL @p attr is NULL.
 */
int pthread_attr_init(st_pthread_attr_t *attr)
{
    if (!attr) {
        return ST_EINVAL;
    }
    attr->stack_addr = NULL;
    attr->stack_size = ST_DEFAULT_STACK;
    attr->priority   = ST_DEFAULT_PRIORITY;
    attr->detached   = PTHREAD_CREATE_JOINABLE;
    return 0;
}

/**
 * @brief Destroy a thread attributes object (no-op on standalone).
 * @param attr Pointer to st_pthread_attr_t structure.
 * @retval 0 @p attr is non-NULL.
 * @retval ST_EINVAL @p attr is NULL.
 */
int pthread_attr_destroy(st_pthread_attr_t *attr)
{
    return attr ? 0 : ST_EINVAL;
}

/**
 * @brief Set explicit stack base address and size on thread attributes.
 * @param attr Target st_pthread_attr_t structure.
 * @param stack_addr Non-NULL stack buffer base address.
 * @param stack_size Stack buffer size in bytes (must be >= 512).
 * @retval 0 Success.
 * @retval ST_EINVAL Null @p attr or @p stack_addr, or @p stack_size < 512.
 */
int pthread_attr_setstack(st_pthread_attr_t *attr, void *stack_addr, size_t stack_size)
{
    if (!attr || !stack_addr || stack_size < 512u) {
        return ST_EINVAL;
    }
    attr->stack_addr = stack_addr;
    attr->stack_size = stack_size;
    return 0;
}

/**
 * @brief Set stack size on thread attributes.
 * @param attr Target st_pthread_attr_t structure.
 * @param stack_size Desired stack size in bytes (must be >= 512).
 * @retval 0 Success.
 * @retval ST_EINVAL Null @p attr or @p stack_size < 512.
 */
int pthread_attr_setstacksize(st_pthread_attr_t *attr, size_t stack_size)
{
    if (!attr || stack_size < 512u) {
        return ST_EINVAL;
    }
    attr->stack_size = stack_size;
    return 0;
}

/**
 * @brief Set detach state on thread attributes.
 * @param attr Target st_pthread_attr_t structure.
 * @param detachstate Either PTHREAD_CREATE_JOINABLE or PTHREAD_CREATE_DETACHED.
 * @retval 0 Success.
 * @retval ST_EINVAL Null @p attr or unsupported @p detachstate.
 */
int pthread_attr_setdetachstate(st_pthread_attr_t *attr, int detachstate)
{
    if (!attr || (detachstate != PTHREAD_CREATE_JOINABLE && detachstate != PTHREAD_CREATE_DETACHED)) {
        return ST_EINVAL;
    }
    attr->detached = (uint8_t)detachstate;
    return 0;
}

/**
 * @brief Set cooperative scheduling priority on thread attributes.
 * @param attr Target st_pthread_attr_t structure.
 * @param priority Priority value in range [0, ST_MAX_PRIORITIES - 2].
 * @retval 0 Success.
 * @retval ST_EINVAL Null @p attr or out-of-range @p priority.
 */
int pthread_attr_setpriority(st_pthread_attr_t *attr, uint8_t priority)
{
    if (!attr || priority >= (uint8_t)(ST_MAX_PRIORITIES - 1u)) {
        return ST_EINVAL;
    }
    attr->priority = priority;
    return 0;
}

/**
 * @brief Find the first unused worker slot in st_threads[].
 * @return Free slot index in [1, ST_MAX_THREADS - 1], or ST_NONE if full.
 */
static uint8_t st_alloc_slot(void)
{
    for (uint8_t i = 1; i < ST_MAX_THREADS; i++) {
        if (st_threads[i].state == ST_UNUSED) {
            return i;
        }
    }
    return ST_NONE;
}

/**
 * @brief Create a new cooperative ucontext thread in st_threads[].
 * @param thread Output pointer receiving the allocated st_pthread_t slot ID.
 * @param attr Optional thread attributes, or NULL for defaults.
 * @param start_routine Entry function executed by the new thread.
 * @param arg Opaque pointer passed to @p start_routine.
 * @retval 0 Thread created and marked ST_READY.
 * @retval ST_EINVAL Null @p thread or @p start_routine.
 * @retval ST_EAGAIN All ST_MAX_THREADS - 1 worker slots are occupied.
 * @retval ST_ENOMEM Host heap allocation for the thread stack failed.
 * @note Stacks smaller than ST_MIN_HOST_STACK are replaced by a heap-allocated host stack.
 */
int pthread_create(st_pthread_t *restrict thread, const st_pthread_attr_t *restrict attr,
                   void *(*start_routine)(void *), void *restrict arg)
{
    if (!thread || !start_routine) {
        return ST_EINVAL;
    }
    st_init_once();

    volatile uint8_t slot = st_alloc_slot();
    if (slot == ST_NONE) {
        return ST_EAGAIN;
    }

    size_t req_size = attr ? attr->stack_size : ST_DEFAULT_STACK;
    void  *stack    = (attr && attr->stack_addr && req_size >= ST_MIN_HOST_STACK)
                        ? attr->stack_addr
                        : NULL;
    size_t real_size = req_size < ST_MIN_HOST_STACK ? ST_MIN_HOST_STACK : req_size;
    void  *alloc_buf = NULL;
    if (!stack) {
        alloc_buf = malloc(real_size);
        if (!alloc_buf) {
            return ST_ENOMEM;
        }
        stack = alloc_buf;
    }

    st_thread_t *t = &st_threads[slot];
    memset(t, 0, sizeof(*t));
    t->entry       = start_routine;
    t->arg         = arg;
    t->alloc_stack = alloc_buf;
    t->priority    = attr ? attr->priority : ST_DEFAULT_PRIORITY;
    t->detached    = attr ? attr->detached : PTHREAD_CREATE_JOINABLE;
    t->joiner      = ST_NONE;
    t->wait_next   = ST_NONE;
    t->state       = ST_READY;

    /* Set output before getcontext() (GCC treats getcontext like setjmp/returns_twice). */
    *thread = slot;

    void *volatile       ctx_sp   = stack;
    volatile size_t      ctx_size = real_size;
    st_thread_t *volatile ctx_t   = t;

    getcontext(&ctx_t->ctx);
    ctx_t->ctx.uc_stack.ss_sp   = ctx_sp;
    ctx_t->ctx.uc_stack.ss_size = ctx_size;
    ctx_t->ctx.uc_link          = NULL;

    uint64_t ptr = (uint64_t)(uintptr_t)ctx_t;
    makecontext(&ctx_t->ctx, (void (*)(void))st_trampoline, 2,
                (uint32_t)(ptr >> 32), (uint32_t)(ptr & 0xFFFFFFFFu));

    return 0;
}

/**
 * @brief Block until @p thread exits, collect its return value, and reclaim its slot.
 * @param thread Target thread ID to join (cannot be 0 or the calling thread).
 * @param retval Optional output pointer receiving the thread's exit value.
 * @retval 0 Success.
 * @retval ST_EINVAL Invalid @p thread ID, unused slot, already detached, or already being joined.
 */
int pthread_join(st_pthread_t thread, void **retval)
{
    st_init_once();
    if (thread == 0u || thread >= ST_MAX_THREADS || thread == st_current_id) {
        return ST_EINVAL;
    }
    st_thread_t *t = &st_threads[thread];
    if (t->state == ST_UNUSED || t->detached || t->joiner != ST_NONE) {
        return ST_EINVAL;
    }
    if (t->state != ST_DEAD) {
        t->joiner = st_current_id;
        st_threads[st_current_id].state = ST_BLOCKED;
        st_schedule();
    }
    if (retval) {
        *retval = t->exit_val;
    }
    free(t->alloc_stack);
    t->alloc_stack = NULL;
    t->state       = ST_UNUSED;
    return 0;
}

/**
 * @brief Mark @p thread detached or immediately reap it if already terminated.
 * @param thread Target thread ID (cannot be 0 or >= ST_MAX_THREADS).
 * @retval 0 Success.
 * @retval ST_EINVAL Invalid @p thread ID, unused slot, already detached, or has a pending joiner.
 */
int pthread_detach(st_pthread_t thread)
{
    st_init_once();
    if (thread == 0u || thread >= ST_MAX_THREADS) {
        return ST_EINVAL;
    }
    st_thread_t *t = &st_threads[thread];
    if (t->state == ST_UNUSED || t->detached || t->joiner != ST_NONE) {
        return ST_EINVAL;
    }
    if (t->state == ST_DEAD) {
        free(t->alloc_stack);
        t->alloc_stack = NULL;
        t->state       = ST_UNUSED;
        return 0;
    }
    t->detached = PTHREAD_CREATE_DETACHED;
    return 0;
}

/**
 * @brief Return the cooperative thread ID of the caller.
 * @return Current st_pthread_t slot index.
 */
st_pthread_t pthread_self(void)
{
    st_init_once();
    return st_current_id;
}

/**
 * @brief Voluntarily yield execution to the cooperative scheduler.
 * @return 0 always.
 */
int pthread_yield(void)
{
    st_schedule();
    return 0;
}

/* --- Mutex & CondVar matching KokoOS 5-byte / 2-byte ABI --- */

/**
 * @brief Release a locked mutex owned by the current thread and wake one waiter.
 * @param mutex Mutex structure to release.
 * @retval 0 Mutex released.
 * @retval ST_EPERM Mutex is not locked or not owned by the calling thread.
 */
static int st_mutex_release(st_pthread_mutex_t *mutex)
{
    if (!mutex->locked || mutex->owner != st_current_id) {
        return ST_EPERM;
    }
    mutex->locked = 0u;
    mutex->owner  = ST_NONE;
    st_wait_wake_one(&mutex->wait_head, &mutex->wait_tail);
    return 0;
}

/**
 * @brief Initialize a 5-byte standalone mutex matching KokoOS pthread_mutex_t ABI.
 * @param mutex Mutex object to initialize.
 * @param attr Optional attributes providing mutex type, or NULL for default type 0.
 * @retval 0 Success.
 * @retval ST_EINVAL @p mutex is NULL.
 */
int pthread_mutex_init(st_pthread_mutex_t *restrict mutex,
                       const st_pthread_mutexattr_t *restrict attr)
{
    if (!mutex) {
        return ST_EINVAL;
    }
    mutex->owner     = ST_NONE;
    mutex->wait_head = ST_NONE;
    mutex->wait_tail = ST_NONE;
    mutex->locked    = 0u;
    mutex->type      = attr ? attr->type : 0u;
    return 0;
}

/**
 * @brief Destroy a standalone mutex if unlocked.
 * @param mutex Mutex object to destroy.
 * @retval 0 Mutex is unlocked and ready for disposal.
 * @retval ST_EINVAL @p mutex is NULL.
 * @retval ST_EBUSY @p mutex is currently locked.
 */
int pthread_mutex_destroy(st_pthread_mutex_t *mutex)
{
    if (!mutex) {
        return ST_EINVAL;
    }
    return mutex->locked ? ST_EBUSY : 0;
}

/**
 * @brief Acquire a mutex, blocking cooperatively on its wait queue until available.
 * @param mutex Mutex object to lock.
 * @retval 0 Mutex acquired by the calling thread.
 * @retval ST_EINVAL @p mutex is NULL.
 */
int pthread_mutex_lock(st_pthread_mutex_t *mutex)
{
    if (!mutex) {
        return ST_EINVAL;
    }
    st_init_once();
    while (mutex->locked) {
        st_wait_enqueue(&mutex->wait_head, &mutex->wait_tail, st_current_id);
        st_threads[st_current_id].state = ST_BLOCKED;
        st_schedule();
    }
    mutex->locked = 1u;
    mutex->owner  = st_current_id;
    return 0;
}

/**
 * @brief Attempt to acquire a mutex without blocking.
 * @param mutex Mutex object to try locking.
 * @retval 0 Mutex acquired.
 * @retval ST_EINVAL @p mutex is NULL.
 * @retval ST_EBUSY @p mutex is already locked.
 */
int pthread_mutex_trylock(st_pthread_mutex_t *mutex)
{
    if (!mutex) {
        return ST_EINVAL;
    }
    st_init_once();
    if (mutex->locked) {
        return ST_EBUSY;
    }
    mutex->locked = 1u;
    mutex->owner  = st_current_id;
    return 0;
}

/**
 * @brief Unlock a mutex held by the calling thread.
 * @param mutex Mutex object to unlock.
 * @retval 0 Mutex unlocked and at most one waiter woken.
 * @retval ST_EINVAL @p mutex is NULL.
 * @retval ST_EPERM Calling thread does not own the locked mutex.
 */
int pthread_mutex_unlock(st_pthread_mutex_t *mutex)
{
    if (!mutex) {
        return ST_EINVAL;
    }
    st_init_once();
    return st_mutex_release(mutex);
}

/**
 * @brief Initialize a 2-byte standalone condition variable matching KokoOS pthread_cond_t ABI.
 * @param cond Condition variable to initialize.
 * @param attr Unused condition variable attributes pointer.
 * @retval 0 Success.
 * @retval ST_EINVAL @p cond is NULL.
 */
int pthread_cond_init(st_pthread_cond_t *restrict cond,
                      const st_pthread_condattr_t *restrict attr)
{
    (void)attr;
    if (!cond) {
        return ST_EINVAL;
    }
    cond->wait_head = ST_NONE;
    cond->wait_tail = ST_NONE;
    return 0;
}

/**
 * @brief Destroy a standalone condition variable if no waiters remain.
 * @param cond Condition variable to destroy.
 * @retval 0 No threads are waiting on @p cond.
 * @retval ST_EINVAL @p cond is NULL.
 * @retval ST_EBUSY One or more threads are currently blocked on @p cond.
 */
int pthread_cond_destroy(st_pthread_cond_t *cond)
{
    if (!cond) {
        return ST_EINVAL;
    }
    return (cond->wait_head != ST_NONE) ? ST_EBUSY : 0;
}

/**
 * @brief Atomically release @p mutex, wait on @p cond, and re-acquire @p mutex upon wakeup.
 * @param cond Condition variable to wait on.
 * @param mutex Mutex currently locked by the calling thread.
 * @retval 0 Woken and @p mutex re-acquired.
 * @retval ST_EINVAL Null @p cond or @p mutex.
 * @retval ST_EPERM Calling thread does not own @p mutex.
 */
int pthread_cond_wait(st_pthread_cond_t *restrict cond,
                      st_pthread_mutex_t *restrict mutex)
{
    if (!cond || !mutex) {
        return ST_EINVAL;
    }
    st_init_once();
    int rc = st_mutex_release(mutex);
    if (rc != 0) {
        return rc;
    }
    st_wait_enqueue(&cond->wait_head, &cond->wait_tail, st_current_id);
    st_threads[st_current_id].state = ST_BLOCKED;
    st_schedule();
    return pthread_mutex_lock(mutex);
}

/**
 * @brief Wake at most one thread waiting on @p cond.
 * @param cond Condition variable to signal.
 * @retval 0 Success.
 * @retval ST_EINVAL @p cond is NULL.
 */
int pthread_cond_signal(st_pthread_cond_t *cond)
{
    if (!cond) {
        return ST_EINVAL;
    }
    st_init_once();
    st_wait_wake_one(&cond->wait_head, &cond->wait_tail);
    return 0;
}

/**
 * @brief Wake all threads currently waiting on @p cond.
 * @param cond Condition variable to broadcast.
 * @retval 0 Success.
 * @retval ST_EINVAL @p cond is NULL.
 */
int pthread_cond_broadcast(st_pthread_cond_t *cond)
{
    if (!cond) {
        return ST_EINVAL;
    }
    st_init_once();
    st_wait_wake_all(&cond->wait_head, &cond->wait_tail);
    return 0;
}

/* --- Sleep & File/Device syscalls --- */

/**
 * @brief Cooperatively sleep the calling thread for at least @p usec microseconds.
 * @param usec Delay duration in microseconds (0 yields immediately).
 * @return 0 always.
 */
int sys_usleep(uint32_t usec)
{
    st_init_once();
    if (usec == 0u) {
        st_schedule();
        return 0;
    }
    st_threads[st_current_id].wake_us = st_now_us() + (uint64_t)usec;
    st_threads[st_current_id].state   = ST_SLEEPING;
    st_schedule();
    return 0;
}

/**
 * @brief Cooperatively sleep the calling thread for @p seconds seconds.
 * @param seconds Delay duration in seconds (0 yields immediately).
 * @return 0 always.
 */
unsigned int sys_sleep(unsigned int seconds)
{
    st_init_once();
    if (seconds == 0u) {
        st_schedule();
        return 0u;
    }
    st_threads[st_current_id].wake_us = st_now_us() + (uint64_t)seconds * 1000000ull;
    st_threads[st_current_id].state   = ST_SLEEPING;
    st_schedule();
    return 0u;
}

/** @brief Open device descriptor table indexed by file descriptor (slots 3..ST_MAX_DEV_FDS-1). */
static const device_t *st_dev_fds[ST_MAX_DEV_FDS];

/**
 * @brief Open a registered `/dev/<name>` device and return a host standalone file descriptor.
 * @param path Device path beginning with `/dev/`.
 * @param flags Open flags forwarded to the device's open() callback if present.
 * @return Non-negative file descriptor (>= 3) on success, or -1 with errno set via errno_location().
 * @note Falls back to returning fd 3 for `/dev/tty0` when no driver is linked in standalone mode.
 */
int sys_open(const char *path, int flags)
{
    if (!path) {
        *errno_location() = ST_EINVAL;
        return -1;
    }
    if (strncmp(path, "/dev/", 5u) == 0) {
        const device_t *dev = device_find(path + 5);
        if (dev) {
            for (int fd = 3; fd < ST_MAX_DEV_FDS; fd++) {
                if (!st_dev_fds[fd]) {
                    if (dev->ops && dev->ops->open) {
                        int rc = dev->ops->open(dev->ctx, flags);
                        if (rc < 0) {
                            *errno_location() = -rc;
                            return -1;
                        }
                    }
                    st_dev_fds[fd] = dev;
                    return fd;
                }
            }
            *errno_location() = ST_ENOMEM;
            return -1;
        }
        /* Fallback for /dev/tty0 when drivers aren't linked into standalone */
        if (strcmp(path + 5, "tty0") == 0) {
            return 3;
        }
        *errno_location() = ST_ENOENT;
        return -1;
    }
    *errno_location() = ST_ENOENT;
    return -1;
}

/**
 * @brief Read from an open device descriptor or fall back to host POSIX read().
 * @param fd File descriptor returned by sys_open() or standard stream fd.
 * @param buf Destination caller buffer.
 * @param count Maximum number of bytes to read.
 * @return Bytes read on success, or -1 with errno set (ST_ENOSYS if device lacks read()).
 */
long sys_read(int fd, void *buf, size_t count)
{
    if (fd >= 3 && fd < ST_MAX_DEV_FDS && st_dev_fds[fd]) {
        const device_t *dev = st_dev_fds[fd];
        if (!dev->ops || !dev->ops->read) {
            *errno_location() = ST_ENOSYS;
            return -1;
        }
        return dev->ops->read(dev->ctx, buf, count);
    }
    return (long)read(fd, buf, count);
}

/**
 * @brief Write to an open device descriptor or fall back to host POSIX write().
 * @param fd File descriptor returned by sys_open() or standard stream fd.
 * @param buf Source data buffer.
 * @param count Number of bytes to write.
 * @return Bytes written on success, or -1 with errno set (ST_ENOSYS if device lacks write()).
 * @note Unregistered fds > 2 (such as fallback `/dev/tty0` fd 3) are redirected to stdout (fd 1).
 */
long sys_write(int fd, const void *buf, size_t count)
{
    if (fd >= 3 && fd < ST_MAX_DEV_FDS && st_dev_fds[fd]) {
        const device_t *dev = st_dev_fds[fd];
        if (!dev->ops || !dev->ops->write) {
            *errno_location() = ST_ENOSYS;
            return -1;
        }
        return dev->ops->write(dev->ctx, buf, count);
    }
    if (fd > 2) {
        fd = 1;
    }
    return (long)write(fd, buf, count);
}

/**
 * @brief Close an open device file descriptor and invoke its close() callback if present.
 * @param fd File descriptor to close.
 * @return Return value of device close() callback, or 0 for fallback/untracked descriptors.
 */
int sys_close(int fd)
{
    if (fd >= 3 && fd < ST_MAX_DEV_FDS && st_dev_fds[fd]) {
        const device_t *dev = st_dev_fds[fd];
        st_dev_fds[fd] = NULL;
        if (dev->ops && dev->ops->close) {
            return dev->ops->close(dev->ctx);
        }
        return 0;
    }
    return 0;
}

/**
 * @brief Dispatch an ioctl request to an open device descriptor.
 * @param fd File descriptor returned by sys_open().
 * @param request Encoded ioctl request code.
 * @param arg Optional request-specific argument pointer.
 * @return Device ioctl() return value, 0 for untracked fds, or -1 with ST_ENOSYS if unsupported.
 */
int sys_ioctl(int fd, unsigned long request, void *arg)
{
    if (fd >= 3 && fd < ST_MAX_DEV_FDS && st_dev_fds[fd]) {
        const device_t *dev = st_dev_fds[fd];
        if (!dev->ops || !dev->ops->ioctl) {
            *errno_location() = ST_ENOSYS;
            return -1;
        }
        return dev->ops->ioctl(dev->ctx, request, arg);
    }
    (void)request;
    (void)arg;
    return 0;
}

/* --- os_* libc wrappers --- */

/**
 * @brief Standalone wrapper around vsnprintf() for os_vsnprintf symbol compatibility.
 * @param buf Destination buffer.
 * @param size Maximum bytes to write including NUL terminator.
 * @param fmt printf-style format string.
 * @param args Variable argument list.
 * @return Number of characters formatted (excluding NUL), or negative on error.
 */
int os_vsnprintf(char *buf, size_t size, const char *fmt, va_list args)
{
    return vsnprintf(buf, size, fmt, args);
}

/**
 * @brief Standalone wrapper around snprintf() for os_snprintf symbol compatibility.
 * @param buf Destination buffer.
 * @param size Maximum bytes to write including NUL terminator.
 * @param fmt printf-style format string.
 * @return Number of characters formatted (excluding NUL), or negative on error.
 */
int os_snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int rc = vsnprintf(buf, size, fmt, args);
    va_end(args);
    return rc;
}

/**
 * @brief Standalone wrapper around printf() for os_printf symbol compatibility.
 * @param fmt printf-style format string.
 * @return Number of characters printed, or negative on error.
 */
int os_printf(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int rc = vprintf(fmt, args);
    va_end(args);
    return rc;
}

/**
 * @brief Standalone wrapper around puts().
 * @param s NUL-terminated string to print with trailing newline.
 * @return Non-negative on success, or EOF on error.
 */
int os_puts(const char *s)
{
    return puts(s);
}

/**
 * @brief Standalone wrapper around strtol().
 * @param str Input string to parse.
 * @param endptr Optional output pointer to the first unparsed character.
 * @param base Numeric base (0 or 2..36).
 * @return Parsed long integer value.
 */
long os_strtol(const char *str, char **endptr, int base)
{
    return strtol(str, endptr, base);
}

/** @brief Standalone wrapper around memcpy(). @param dst Destination buffer. @param src Source buffer. @param n Byte count. @return @p dst. */
void *os_memcpy(void *dst, const void *src, size_t n) { return memcpy(dst, src, n); }
/** @brief Standalone wrapper around memset(). @param dst Destination buffer. @param c Fill byte value. @param n Byte count. @return @p dst. */
void *os_memset(void *dst, int c, size_t n) { return memset(dst, c, n); }
/** @brief Standalone wrapper around memmove(). @param dst Destination buffer. @param src Source buffer. @param n Byte count. @return @p dst. */
void *os_memmove(void *dst, const void *src, size_t n) { return memmove(dst, src, n); }
/** @brief Standalone wrapper around memcmp(). @param a First buffer. @param b Second buffer. @param n Byte count. @return <0, 0, or >0 comparison result. */
int   os_memcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
/** @brief Standalone wrapper around strlen(). @param s NUL-terminated string. @return String length in bytes. */
size_t os_strlen(const char *s) { return strlen(s); }
/** @brief Standalone wrapper around strcmp(). @param a First string. @param b Second string. @return <0, 0, or >0 lexicographical difference. */
int   os_strcmp(const char *a, const char *b) { return strcmp(a, b); }
/** @brief Standalone wrapper around strncmp(). @param a First string. @param b Second string. @param n Maximum characters to compare. @return <0, 0, or >0 comparison result. */
int   os_strncmp(const char *a, const char *b, size_t n) { return strncmp(a, b, n); }
/** @brief Standalone wrapper around strchr(). @param s NUL-terminated string. @param c Character to locate. @return Pointer to first match, or NULL. */
char *os_strchr(const char *s, int c) { return __builtin_strchr(s, c); }

/* --- App spawning & standalone __wrap_main lifecycle --- */

/** @brief Launch context slot passed from st_spawn_entry() to st_app_runner(). */
typedef struct {
    const app_entry_t *entry;          /**< Application entry descriptor to invoke. */
    int                argc;           /**< Argument count for entry(). */
    char             **argv;           /**< Argument vector for entry(). */
    char              *default_argv[2];/**< Fallback `{ entry->name, NULL }` vector when caller passes none. */
    uint8_t            in_use;         /**< Allocation flag: 1 while pending handoff to st_app_runner(). */
} st_launch_t;

/** @brief Fixed pool of launch slots avoiding heap allocation during app_spawn(). */
static st_launch_t st_launch_pool[ST_MAX_THREADS];

/**
 * @brief Invoke all `.app_exit` hooks registered for application entry @p e.
 * @param e Descriptor of the entry that just returned.
 */
static void st_run_exit_hooks(const app_entry_t *e)
{
    if (!__start_app_exit || !__stop_app_exit) {
        return;
    }
    for (const app_exit_hook_t *h = __start_app_exit; h < __stop_app_exit; h++) {
        if (h->fn && h->entry == e) {
            h->fn();
        }
    }
}

/**
 * @brief Thread wrapper that copies launch arguments, executes entry(), and runs exit hooks.
 * @param raw Pointer to an allocated st_launch_t slot in st_launch_pool[].
 * @return Entry return code cast to `(void *)(uintptr_t)(unsigned int)`.
 */
static void *st_app_runner(void *raw)
{
    st_launch_t *slot = (st_launch_t *)raw;
    const app_entry_t *entry = slot->entry;
    int argc                 = slot->argc;
    char *local_argv[2]      = { slot->default_argv[0], slot->default_argv[1] };
    char **argv              = (slot->argv == slot->default_argv) ? local_argv : slot->argv;
    slot->in_use             = 0u;

    int rc = 0;
    if (entry && entry->entry) {
        rc = entry->entry(argc, argv);
    }
    st_run_exit_hooks(entry);
    return (void *)(uintptr_t)(unsigned int)rc;
}

/**
 * @brief Spawn a cooperative thread for @p e using its configured priority and stack size.
 * @param e Application entry descriptor to run.
 * @param argc Argument count (if <= 0 or @p argv is NULL, defaults to `{ e->name, NULL }`).
 * @param argv Argument vector, or NULL.
 * @param out_thread Optional output thread ID; if NULL, the spawned thread is created detached.
 * @retval 0 Thread spawned successfully.
 * @retval -1 Invalid @p e, no free launch slot, or pthread_create() failure.
 */
static int st_spawn_entry(const app_entry_t *e, int argc, char **argv, st_pthread_t *out_thread)
{
    if (!e || !e->entry) {
        return -1;
    }

    st_launch_t *slot = NULL;
    for (size_t i = 0; i < ST_MAX_THREADS; i++) {
        if (!st_launch_pool[i].in_use) {
            slot = &st_launch_pool[i];
            slot->in_use = 1u;
            break;
        }
    }
    if (!slot) {
        return -1;
    }

    slot->entry = e;
    if (argc <= 0 || !argv) {
        slot->default_argv[0] = (char *)e->name;
        slot->default_argv[1] = NULL;
        slot->argc            = 1;
        slot->argv            = slot->default_argv;
    } else {
        slot->argc = argc;
        slot->argv = argv;
    }

    st_pthread_attr_t attr;
    pthread_attr_init(&attr);
    if (e->priority > 0u && e->priority < (uint8_t)(ST_MAX_PRIORITIES - 1u)) {
        pthread_attr_setpriority(&attr, e->priority);
    }
    if (e->stack_size >= 512u) {
        pthread_attr_setstacksize(&attr, e->stack_size);
    }
    if (!out_thread) {
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    }

    st_pthread_t tid = 0;
    int rc = pthread_create(&tid, &attr, st_app_runner, slot);
    if (rc != 0) {
        slot->in_use = 0u;
        return -1;
    }
    if (out_thread) {
        *out_thread = tid;
    }
    return 0;
}

/**
 * @brief Look up an application entry by @p name in `.apps` and spawn it as a cooperative thread.
 * @param name Registered entry name.
 * @param argc Argument count forwarded to the entry.
 * @param argv Argument vector forwarded to the entry.
 * @param out_thread Optional output pthread ID; if NULL, the spawned thread is detached.
 * @retval 0 Entry found and spawned.
 * @retval -1 Entry not found or thread creation failed.
 */
int app_spawn(const char *name, int argc, char **argv, st_pthread_t *out_thread)
{
    const app_entry_t *e = app_find(name);
    return st_spawn_entry(e, argc, argv, out_thread);
}

/**
 * @brief Execute all non-NULL init-call pointers within `[begin, end)`.
 * @param begin Start of linker section init-call array.
 * @param end End (one-past-last) of linker section init-call array.
 */
static void st_run_init_range(const init_call_t *begin, const init_call_t *end)
{
    if (!begin || !end) {
        return;
    }
    for (const init_call_t *fn = begin; fn < end; fn++) {
        if (*fn) {
            (*fn)();
        }
    }
}

/**
 * @brief Weak standalone host entry point driving init hooks, app boot entries, and scheduling.
 * @param argc Host process argument count forwarded to the first booted app entry.
 * @param argv Host process argument vector forwarded to the first booted app entry.
 * @return Exit status returned by the first spawned boot entry, or 0 if none were spawned.
 * @note Marked weak so standalone tests defining their own main() (e.g. C++ tests) override it.
 */
__attribute__((weak)) int main(int argc, char **argv)
{
    st_init_once();

    st_run_init_range(__start_init_1, __stop_init_1);
    st_run_init_range(__start_init_2, __stop_init_2);
    st_run_init_range(__start_init_3, __stop_init_3);

    if (__start_app_init && __stop_app_init) {
        for (const app_init_fn_t *fn = __start_app_init; fn < __stop_app_init; fn++) {
            if (*fn) {
                (*fn)();
            }
        }
    }

    st_pthread_t boot_tids[ST_MAX_THREADS];
    size_t       boot_count = 0u;

    if (__start_apps && __stop_apps) {
        for (const app_entry_t *e = __start_apps; e < __stop_apps; e++) {
            if ((e->roles & (APP_ROLE_DAEMON | APP_ROLE_ONESHOT)) != 0u && e->entry) {
                if (boot_count >= ST_MAX_THREADS) {
                    break;
                }
                st_pthread_t tid = 0;
                int use_cli = (boot_count == 0u && argc > 0 && argv);
                if (st_spawn_entry(e, use_cli ? argc : 0, use_cli ? argv : NULL, &tid) == 0) {
                    boot_tids[boot_count++] = tid;
                }
            }
        }
    }

    int exit_rc = 0;
    for (size_t i = 0; i < boot_count; i++) {
        void *ret = NULL;
        pthread_join(boot_tids[i], &ret);
        if (i == 0u) {
            exit_rc = (int)(uintptr_t)ret;
        }
    }

    for (;;) {
        int active = 0;
        for (uint8_t i = 1; i < ST_MAX_THREADS; i++) {
            uint8_t s = st_threads[i].state;
            if (s == ST_READY || s == ST_SLEEPING) {
                active = 1;
                break;
            }
        }
        if (!active) {
            break;
        }
        st_schedule();
    }

    return exit_rc;
}
