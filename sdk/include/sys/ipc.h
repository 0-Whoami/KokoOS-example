/**
 * @file usr/include/sys/ipc.h
 * @brief Typed SPSC inter-task message channels (lock-free yield-based and condvar-backed).
 */

#ifndef SYS_IPC_H
#define SYS_IPC_H

#include "spsc.h"
#include "event.h"

/** @brief Internal notification flag bits used by IPC message channels. */
enum {
    MSG_EVENT_DATA  = 1u << 0, /**< Data available notification set by producer. */
    MSG_EVENT_SPACE = 1u << 1, /**< Free space notification set by condvar consumer. */
};

/**
 * @brief Defines a zero-copy, zero-heap inter-task typed message channel.
 *
 * Combines a compile-time checked SPSC ring buffer (`<name>_ring_`) and a
 * 4-byte atomic `event_flags_t`. Strictly single-producer, single-consumer.
 *
 * @param name     Identifier for the generated channel `struct` and `typedef`.
 * @param msg_type Message element type stored in the channel.
 * @param cap_pow2 Channel capacity; must be a power of 2 in `[2, 2^31]`.
 */
#define MSG_CHANNEL_DEFINE(name, msg_type, cap_pow2)                          \
    SPSC_DEFINE(name##_ring_, msg_type, (cap_pow2));                          \
    typedef struct name {                                                     \
        name##_ring_  ring;                                                   \
        event_flags_t events;                                                 \
    } name

/** @brief Static zero-initializer for a channel defined with MSG_CHANNEL_DEFINE(). */
#define MSG_CHANNEL_INIT { SPSC_INIT, EVENT_FLAGS_INIT }

/**
 * @brief Returns the compile-time message capacity of a channel.
 *
 * @param ch Pointer to a message channel (unevaluated inside `sizeof`).
 * @return Capacity in messages as `size_t`.
 */
#define MSG_CHANNEL_CAPACITY(ch) SPSC_CAPACITY(&(ch)->ring)

/**
 * @brief Resets the channel ring and clears notification flags.
 *
 * @param ch Pointer to a message channel (evaluated once).
 * @pre Caller must ensure no concurrent producer or consumer access (quiescent channel).
 */
#define msg_reset(ch) do {                                                    \
    __typeof__(ch) _msg_ch = (ch);                                            \
    spsc_reset(&_msg_ch->ring);                                               \
    event_flags_init(&_msg_ch->events);                                       \
} while (0)

/**
 * @brief Returns an acquire-ordered snapshot of queued messages.
 *
 * @param ch Pointer to a message channel (evaluated once).
 * @return Number of messages currently in the channel as `size_t`.
 */
#define msg_count(ch) spsc_count(&(ch)->ring)

/**
 * @brief Tests whether the channel appears empty.
 *
 * @param ch Pointer to a message channel (evaluated once).
 * @return `true` if empty at the sampled instant, `false` otherwise.
 */
#define msg_empty(ch) spsc_empty(&(ch)->ring)

/**
 * @brief Tests whether the channel appears full.
 *
 * @param ch Pointer to a message channel (evaluated once at runtime).
 * @return `true` if full at the sampled instant, `false` otherwise.
 */
#define msg_full(ch)  spsc_full(&(ch)->ring)

/**
 * @brief Non-blocking typed send (producer only).
 *
 * Pushes `msg` into the ring and, on success, sets `MSG_EVENT_DATA`.
 *
 * @param ch  Pointer to a message channel (evaluated once).
 * @param msg Message value to send (evaluated at most once, only if space exists).
 * @return `0` on success, or `-EAGAIN` if the channel is full.
 * @pre Must be called exclusively by the single producer context.
 */
#define msg_try_send(ch, msg) ({                                              \
    __typeof__(ch) _msg_ch = (ch);                                            \
    int _msg_rc = spsc_push(&_msg_ch->ring, (msg));                           \
    if (_msg_rc == 0) {                                                       \
        (void)event_flags_set(&_msg_ch->events, MSG_EVENT_DATA);              \
    }                                                                         \
    _msg_rc;                                                                  \
})

/**
 * @brief Non-blocking typed receive (consumer only).
 *
 * @param ch      Pointer to a message channel (evaluated once).
 * @param out_ptr Destination pointer for received message, or `NULL` to discard (evaluated once).
 * @return `0` on success, or `-EAGAIN` if the channel is empty.
 * @pre Must be called exclusively by the single consumer context.
 */
#define msg_try_recv(ch, out_ptr) spsc_pop(&(ch)->ring, (out_ptr))

/**
 * @brief Zero-copy send step 1: acquires a writable message slot (producer only).
 *
 * @param ch Pointer to a message channel (evaluated once).
 * @return Pointer to next writable slot, or `NULL` if the channel is full.
 * @pre Must be called exclusively by the single producer context.
 */
#define msg_begin_send(ch) spsc_write_slot(&(ch)->ring)

/**
 * @brief Zero-copy send step 2: publishes the written slot and notifies consumer.
 *
 * @param ch Pointer to a message channel (evaluated once).
 * @pre Must be called exclusively by the single producer after msg_begin_send(ch)
 *      returned non-NULL and slot writes completed.
 */
#define msg_end_send(ch) do {                                                 \
    __typeof__(ch) _msg_ch = (ch);                                            \
    spsc_write_commit(&_msg_ch->ring);                                        \
    (void)event_flags_set(&_msg_ch->events, MSG_EVENT_DATA);                  \
} while (0)

/**
 * @brief Zero-copy receive step 1: acquires a readable message slot (consumer only).
 *
 * @param ch Pointer to a message channel (evaluated once).
 * @return Pointer to oldest readable slot, or `NULL` if the channel is empty.
 * @pre Must be called exclusively by the single consumer context.
 */
#define msg_begin_recv(ch) spsc_read_slot(&(ch)->ring)

/**
 * @brief Zero-copy receive step 2: releases the consumed slot back to the producer.
 *
 * @param ch Pointer to a message channel (evaluated once).
 * @pre Must be called exclusively by the single consumer after msg_begin_recv(ch)
 *      returned non-NULL and slot reads completed.
 */
#define msg_end_recv(ch) spsc_read_commit(&(ch)->ring)

/**
 * @brief Blocking receive (consumer only); yields while waiting for data.
 *
 * Loops calling `spsc_pop()` and `event_flags_wait_any()` (`pthread_yield()`)
 * until a message is received.
 *
 * @param ch      Pointer to a message channel (evaluated once).
 * @param out_ptr Destination pointer for received message, or `NULL` to discard (evaluated once).
 * @return Always `0`.
 * @pre Must be called exclusively by the single consumer context.
 * @note Uses yield-based waiting rather than condvar blocking; prefer
 *       msg_cond_recv() when `ENABLE_CONDVAR` is enabled.
 */
#define msg_recv(ch, out_ptr) ({                                              \
    __typeof__(ch) _msg_rch = (ch);                                           \
    __typeof__(_msg_rch->ring.buf[0]) *_msg_rout = (out_ptr);                 \
    while (spsc_pop(&_msg_rch->ring, _msg_rout) != 0) {                       \
        (void)event_flags_wait_any(&_msg_rch->events, MSG_EVENT_DATA);        \
    }                                                                         \
    0;                                                                        \
})

/**
 * @brief Blocking send (producer only); yields while the ring is full.
 *
 * @param ch  Pointer to a message channel (evaluated once).
 * @param msg Message value to send (evaluated once).
 * @return Always `0`.
 * @pre Must be called exclusively by the single producer context.
 * @note Uses `pthread_yield()` polling while full; prefer msg_cond_send()
 *       when `ENABLE_CONDVAR` is enabled.
 */
#define msg_send(ch, msg) ({                                                  \
    __typeof__(ch) _msg_sch = (ch);                                           \
    __typeof__(_msg_sch->ring.buf[0]) _msg_sval = (msg);                      \
    while (msg_try_send(_msg_sch, _msg_sval) != 0) {                          \
        (void)pthread_yield();                                                \
    }                                                                         \
    0;                                                                        \
})

#if ENABLE_CONDVAR

/**
 * @brief Defines a condvar-backed typed SPSC message channel (gated by `ENABLE_CONDVAR`).
 *
 * Combines an SPSC ring buffer (`<name>_ring_`) with a 12-byte `event_wait_group_t`
 * so blocked senders and receivers sleep on condition variables instead of yielding.
 *
 * @param name     Identifier for the generated channel `struct` and `typedef`.
 * @param msg_type Message element type stored in the channel.
 * @param cap_pow2 Channel capacity; must be a power of 2 in `[2, 2^31]`.
 */
#define MSG_COND_CHANNEL_DEFINE(name, msg_type, cap_pow2)                     \
    SPSC_DEFINE(name##_ring_, msg_type, (cap_pow2));                          \
    typedef struct name {                                                     \
        name##_ring_       ring;                                              \
        event_wait_group_t wg;                                                \
    } name

/** @brief Static initializer for a channel defined with MSG_COND_CHANNEL_DEFINE(). */
#define MSG_COND_CHANNEL_INIT { SPSC_INIT, EVENT_WAIT_GROUP_INIT }

/**
 * @brief Initializes a condvar-backed message channel (gated by `ENABLE_CONDVAR`).
 *
 * @param ch Pointer to a condvar message channel (evaluated once).
 * @return `0` on success, or positive `errno` (`EINVAL`) from `event_wait_group_init()`.
 * @pre Caller must ensure no concurrent access during initialization.
 */
#define msg_cond_init(ch) ({                                                  \
    __typeof__(ch) _msg_ch = (ch);                                            \
    spsc_reset(&_msg_ch->ring);                                               \
    event_wait_group_init(&_msg_ch->wg);                                      \
})

/**
 * @brief Destroys a condvar-backed message channel's wait group (gated by `ENABLE_CONDVAR`).
 *
 * @param ch Pointer to a condvar message channel (evaluated once).
 */
#define msg_cond_destroy(ch) event_wait_group_destroy(&(ch)->wg)

/**
 * @brief Non-blocking condvar-channel send (producer only, gated by `ENABLE_CONDVAR`).
 *
 * Pushes `msg` and, on success, wakes any waiting consumer via `MSG_EVENT_DATA`.
 *
 * @param ch  Pointer to a condvar message channel (evaluated once).
 * @param msg Message value to send (evaluated at most once, only if space exists).
 * @return `0` on success, or `-EAGAIN` if full.
 * @pre Must be called exclusively by the single producer context.
 */
#define msg_cond_try_send(ch, msg) ({                                         \
    __typeof__(ch) _msg_ch = (ch);                                            \
    int _msg_rc = spsc_push(&_msg_ch->ring, (msg));                           \
    if (_msg_rc == 0) {                                                       \
        event_wait_group_set(&_msg_ch->wg, MSG_EVENT_DATA);                   \
    }                                                                         \
    _msg_rc;                                                                  \
})

/**
 * @brief Non-blocking condvar-channel receive (consumer only, gated by `ENABLE_CONDVAR`).
 *
 * Pops a message and, on success, wakes any waiting producer via `MSG_EVENT_SPACE`.
 *
 * @param ch      Pointer to a condvar message channel (evaluated once).
 * @param out_ptr Destination pointer for received message, or `NULL` to discard (evaluated once).
 * @return `0` on success, or `-EAGAIN` if empty.
 * @pre Must be called exclusively by the single consumer context.
 */
#define msg_cond_try_recv(ch, out_ptr) ({                                     \
    __typeof__(ch) _msg_ch = (ch);                                            \
    int _msg_rc = spsc_pop(&_msg_ch->ring, (out_ptr));                        \
    if (_msg_rc == 0) {                                                       \
        event_wait_group_set(&_msg_ch->wg, MSG_EVENT_SPACE);                  \
    }                                                                         \
    _msg_rc;                                                                  \
})

/**
 * @brief Blocking condvar-channel receive (consumer only, gated by `ENABLE_CONDVAR`).
 *
 * Sleeps on `MSG_EVENT_DATA` via `event_wait_group_wait_any()` while empty.
 *
 * @param ch      Pointer to a condvar message channel (evaluated once).
 * @param out_ptr Destination pointer for received message, or `NULL` to discard (evaluated once).
 * @return Always `0`.
 * @pre Must be called exclusively by the single consumer context.
 */
#define msg_cond_recv(ch, out_ptr) ({                                         \
    __typeof__(ch) _msg_crch = (ch);                                          \
    __typeof__(_msg_crch->ring.buf[0]) *_msg_crout = (out_ptr);               \
    while (msg_cond_try_recv(_msg_crch, _msg_crout) != 0) {                   \
        (void)event_wait_group_wait_any(&_msg_crch->wg, MSG_EVENT_DATA);      \
    }                                                                         \
    0;                                                                        \
})

/**
 * @brief Blocking condvar-channel send (producer only, gated by `ENABLE_CONDVAR`).
 *
 * Sleeps on `MSG_EVENT_SPACE` via `event_wait_group_wait_any()` while full.
 *
 * @param ch  Pointer to a condvar message channel (evaluated once).
 * @param msg Message value to send (evaluated once).
 * @return Always `0`.
 * @pre Must be called exclusively by the single producer context.
 */
#define msg_cond_send(ch, msg) ({                                             \
    __typeof__(ch) _msg_csch = (ch);                                          \
    __typeof__(_msg_csch->ring.buf[0]) _msg_csval = (msg);                    \
    while (msg_cond_try_send(_msg_csch, _msg_csval) != 0) {                   \
        (void)event_wait_group_wait_any(&_msg_csch->wg, MSG_EVENT_SPACE);     \
    }                                                                         \
    0;                                                                        \
})

#endif /* ENABLE_CONDVAR */

#endif /* SYS_IPC_H */
