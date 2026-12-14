/**
 * @file usr/include/sys/event.h
 * @brief Atomic 32-bit event-flag bitmasks and condvar-backed event wait groups.
 */

#ifndef SYS_EVENT_H
#define SYS_EVENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#ifndef _Static_assert
#define _Static_assert static_assert
#define SYS_EVENT_UNDEF_SA_
#endif
#ifndef restrict
#define restrict __restrict__
#define SYS_EVENT_UNDEF_RESTRICT_
#endif
#ifndef _Noreturn
#define _Noreturn [[noreturn]]
#define SYS_EVENT_UNDEF_NORETURN_
#endif
#endif

#include "config_defaults.h"
#include "pthread.h"

#ifdef __cplusplus
#ifdef SYS_EVENT_UNDEF_NORETURN_
#undef _Noreturn
#undef SYS_EVENT_UNDEF_NORETURN_
#endif
#ifdef SYS_EVENT_UNDEF_RESTRICT_
#undef restrict
#undef SYS_EVENT_UNDEF_RESTRICT_
#endif
#ifdef SYS_EVENT_UNDEF_SA_
#undef _Static_assert
#undef SYS_EVENT_UNDEF_SA_
#endif
}
#endif

#ifdef __cplusplus
/** @brief Internal compile-time assertion helper (C++ `static_assert`). */
#define EVENT_STATIC_ASSERT_(cond, msg) static_assert(cond, msg)
#else
/** @brief Internal compile-time assertion helper (C11 `_Static_assert`). */
#define EVENT_STATIC_ASSERT_(cond, msg) _Static_assert(cond, msg)
#endif

/**
 * @brief Minimal lock-free 32-bit atomic event-flag bitmask (4 bytes).
 */
typedef struct event_flags {
    volatile uint32_t bits; /**< Atomic 32-bit event-flag word. */
} event_flags_t;

EVENT_STATIC_ASSERT_(sizeof(event_flags_t) == 4u, "event_flags_t must be 4 bytes");

/** @brief Static zero-initializer for an `event_flags_t`. */
#define EVENT_FLAGS_INIT { 0u }

/**
 * @brief Resets all event flags in `ev` to `0`.
 *
 * @param ev Pointer to event flags object.
 */
static inline void event_flags_init(event_flags_t *ev)
{
    __atomic_store_n(&ev->bits, 0u, __ATOMIC_RELAXED);
}

/**
 * @brief Atomically sets bits in `mask` using release ordering.
 *
 * @param ev   Pointer to event flags object.
 * @param mask Bitmask of flags to set.
 * @return Previous bitmask value prior to setting `mask`.
 */
static inline uint32_t event_flags_set(event_flags_t *ev, uint32_t mask)
{
    return __atomic_fetch_or(&ev->bits, mask, __ATOMIC_RELEASE);
}

/**
 * @brief Atomically clears bits in `mask` using acquire-release ordering.
 *
 * @param ev   Pointer to event flags object.
 * @param mask Bitmask of flags to clear.
 * @return Previous bitmask value prior to clearing `mask`.
 */
static inline uint32_t event_flags_clear(event_flags_t *ev, uint32_t mask)
{
    return __atomic_fetch_and(&ev->bits, ~mask, __ATOMIC_ACQ_REL);
}

/**
 * @brief Atomically reads the current event-flag bitmask with acquire ordering.
 *
 * @param ev Pointer to event flags object.
 * @return Current 32-bit flag snapshot.
 */
static inline uint32_t event_flags_get(const event_flags_t *ev)
{
    return __atomic_load_n(&ev->bits, __ATOMIC_ACQUIRE);
}

/**
 * @brief Atomically consumes any set bits matching `mask`.
 *
 * @param ev   Pointer to event flags object.
 * @param mask Bitmask of flags to test and consume.
 * @return Matched bitmask (non-zero) that was cleared, or `0` if none matched.
 */
static inline uint32_t event_flags_try_take_any(event_flags_t *ev, uint32_t mask)
{
    uint32_t cur = __atomic_load_n(&ev->bits, __ATOMIC_RELAXED);
    for (;;) {
        uint32_t matched = cur & mask;
        if (matched == 0u) {
            return 0u;
        }
        if (__atomic_compare_exchange_n(&ev->bits, &cur, cur & ~matched,
                                        true, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            return matched;
        }
    }
}

/**
 * @brief Atomically consumes all bits in `mask` iff every bit in `mask` is set.
 *
 * @param ev   Pointer to event flags object.
 * @param mask Bitmask of flags required simultaneously.
 * @return `mask` on success, or `0` if `mask == 0` or any requested bit is unset.
 */
static inline uint32_t event_flags_try_take_all(event_flags_t *ev, uint32_t mask)
{
    if (mask == 0u) {
        return 0u;
    }
    uint32_t cur = __atomic_load_n(&ev->bits, __ATOMIC_RELAXED);
    for (;;) {
        if ((cur & mask) != mask) {
            return 0u;
        }
        if (__atomic_compare_exchange_n(&ev->bits, &cur, cur & ~mask,
                                        true, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            return mask;
        }
    }
}

/**
 * @brief Waits until at least one bit in `mask` is set, then consumes and returns it.
 *
 * Polls via event_flags_try_take_any() and calls `pthread_yield()` between retries.
 *
 * @param ev   Pointer to event flags object.
 * @param mask Bitmask of flags to wait for.
 * @return Non-zero matched bits that were consumed, or `0` immediately if `mask == 0`.
 * @note Uses yield-based polling rather than scheduler wait-queue blocking; prefer
 *       `event_wait_group_wait_any()` when `ENABLE_CONDVAR` is enabled to sleep cleanly.
 */
static inline uint32_t event_flags_wait_any(event_flags_t *ev, uint32_t mask)
{
    if (mask == 0u) {
        return 0u;
    }
    for (;;) {
        uint32_t got = event_flags_try_take_any(ev, mask);
        if (got != 0u) {
            return got;
        }
        (void)pthread_yield();
    }
}

/**
 * @brief Waits until all bits in `mask` are set, then consumes and returns `mask`.
 *
 * Polls via event_flags_try_take_all() and calls `pthread_yield()` between retries.
 *
 * @param ev   Pointer to event flags object.
 * @param mask Bitmask of flags required simultaneously.
 * @return `mask` once all bits were consumed, or `0` immediately if `mask == 0`.
 * @note Uses yield-based polling rather than scheduler wait-queue blocking.
 */
static inline uint32_t event_flags_wait_all(event_flags_t *ev, uint32_t mask)
{
    if (mask == 0u) {
        return 0u;
    }
    for (;;) {
        uint32_t got = event_flags_try_take_all(ev, mask);
        if (got != 0u) {
            return got;
        }
        (void)pthread_yield();
    }
}

#if ENABLE_CONDVAR

/**
 * @brief Condvar-backed blocking event-flag group (12 bytes with KokoOS pthread types).
 *
 * Available only when `ENABLE_CONDVAR` is non-zero.
 */
typedef struct event_wait_group {
    uint32_t        bits; /**< Current 32-bit flag mask protected by `lock`. */
    pthread_mutex_t lock; /**< Mutex protecting `bits` and paired with `cond`. */
    pthread_cond_t  cond; /**< Condition variable signaled on event_wait_group_set(). */
} event_wait_group_t;

EVENT_STATIC_ASSERT_(
    sizeof(pthread_mutex_t) != 5u || sizeof(pthread_cond_t) != 2u ||
    sizeof(event_wait_group_t) == 12u,
    "event_wait_group_t must be 12 bytes");

/** @brief Static initializer for an `event_wait_group_t` (gated by `ENABLE_CONDVAR`). */
#define EVENT_WAIT_GROUP_INIT                                                 \
    { 0u, PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER }

/**
 * @brief Initializes an event wait group (gated by `ENABLE_CONDVAR`).
 *
 * @param wg Wait group to initialize.
 * @return `0` on success, or positive `errno` (`EINVAL`) on failure.
 */
static inline int event_wait_group_init(event_wait_group_t *wg)
{
    wg->bits = 0u;
    int rc = pthread_mutex_init(&wg->lock, NULL);
    if (rc != 0) {
        return rc;
    }
    rc = pthread_cond_init(&wg->cond, NULL);
    if (rc != 0) {
        (void)pthread_mutex_destroy(&wg->lock);
    }
    return rc;
}

/**
 * @brief Destroys an event wait group's condition variable and mutex.
 *
 * @param wg Wait group to destroy (must have no waiters and unlocked mutex).
 * @note Gated by `ENABLE_CONDVAR`.
 */
static inline void event_wait_group_destroy(event_wait_group_t *wg)
{
    (void)pthread_cond_destroy(&wg->cond);
    (void)pthread_mutex_destroy(&wg->lock);
}

/**
 * @brief Sets bits in `mask` and broadcasts to all tasks waiting on `wg`.
 *
 * @param wg   Wait group pointer.
 * @param mask Bitmask of flags to set.
 * @note Gated by `ENABLE_CONDVAR`.
 */
static inline void event_wait_group_set(event_wait_group_t *wg, uint32_t mask)
{
    (void)pthread_mutex_lock(&wg->lock);
    wg->bits |= mask;
    (void)pthread_cond_broadcast(&wg->cond);
    (void)pthread_mutex_unlock(&wg->lock);
}

/**
 * @brief Clears bits in `mask` under the wait group mutex.
 *
 * @param wg   Wait group pointer.
 * @param mask Bitmask of flags to clear.
 * @note Gated by `ENABLE_CONDVAR`.
 */
static inline void event_wait_group_clear(event_wait_group_t *wg, uint32_t mask)
{
    (void)pthread_mutex_lock(&wg->lock);
    wg->bits &= ~mask;
    (void)pthread_mutex_unlock(&wg->lock);
}

/**
 * @brief Returns a mutex-synchronized snapshot of the wait group's bitmask.
 *
 * @param wg Wait group pointer.
 * @return Current 32-bit flag value.
 * @note Gated by `ENABLE_CONDVAR`.
 */
static inline uint32_t event_wait_group_get(event_wait_group_t *wg)
{
    (void)pthread_mutex_lock(&wg->lock);
    uint32_t bits = wg->bits;
    (void)pthread_mutex_unlock(&wg->lock);
    return bits;
}

/**
 * @brief Blocks via condition variable until any bit in `mask` is set, then consumes it.
 *
 * @param wg   Wait group pointer.
 * @param mask Bitmask of flags to await.
 * @return Matched bitmask that was consumed, or `0` immediately if `mask == 0`.
 * @note Gated by `ENABLE_CONDVAR`.
 */
static inline uint32_t event_wait_group_wait_any(event_wait_group_t *wg, uint32_t mask)
{
    if (mask == 0u) {
        return 0u;
    }
    (void)pthread_mutex_lock(&wg->lock);
    while ((wg->bits & mask) == 0u) {
        (void)pthread_cond_wait(&wg->cond, &wg->lock);
    }
    uint32_t matched = wg->bits & mask;
    wg->bits &= ~matched;
    (void)pthread_mutex_unlock(&wg->lock);
    return matched;
}

/**
 * @brief Blocks via condition variable until all bits in `mask` are set, then consumes them.
 *
 * @param wg   Wait group pointer.
 * @param mask Bitmask of flags required simultaneously.
 * @return `mask` once consumed, or `0` immediately if `mask == 0`.
 * @note Gated by `ENABLE_CONDVAR`.
 */
static inline uint32_t event_wait_group_wait_all(event_wait_group_t *wg, uint32_t mask)
{
    if (mask == 0u) {
        return 0u;
    }
    (void)pthread_mutex_lock(&wg->lock);
    while ((wg->bits & mask) != mask) {
        (void)pthread_cond_wait(&wg->cond, &wg->lock);
    }
    wg->bits &= ~mask;
    (void)pthread_mutex_unlock(&wg->lock);
    return mask;
}

#endif /* ENABLE_CONDVAR */

#endif /* SYS_EVENT_H */
