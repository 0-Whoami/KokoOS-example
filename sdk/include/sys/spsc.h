/**
 * @file usr/include/sys/spsc.h
 * @brief Lock-free single-producer single-consumer typed queues and byte rings.
 */

#ifndef SYS_SPSC_H
#define SYS_SPSC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
#include <errno.h>
#include <string.h>
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
/** @brief Portable compile-time assertion helper (C++ `static_assert`). */
#define SPSC_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
/**
 * @brief Internal C++ trait selecting 16-bit or 32-bit ring indices from capacity.
 * @tparam Cap Ring capacity (must be a power of 2).
 */
template <size_t Cap> struct spsc_idx_sel_ {
    using type = uint32_t; /**< 32-bit index type for capacities > 32768. */
};
/**
 * @brief Specialization using 16-bit indices when `Cap <= 32768` (4-byte metadata).
 * @tparam Cap Ring capacity `<= 32768`.
 */
template <size_t Cap> requires (Cap <= 32768u) struct spsc_idx_sel_<Cap> {
    using type = uint16_t; /**< Compact 16-bit index type for capacities <= 32768. */
};
/** @brief Internal macro resolving to the compact index type (`uint16_t` or `uint32_t`). */
#define SPSC_IDX_TYPE_(cap) typename spsc_idx_sel_<(cap)>::type
#else
/** @brief Portable compile-time assertion helper (C11 `_Static_assert`). */
#define SPSC_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
/** @brief Internal macro resolving to `uint16_t` if `cap <= 32768`, else `uint32_t`. */
#define SPSC_IDX_TYPE_(cap)                                                   \
    __typeof__(_Generic((char(*)[((cap) <= 32768u) ? 1 : 2])0,                \
                        char(*)[1]: (uint16_t)0,                              \
                        char(*)[2]: (uint32_t)0))
#endif

/**
 * @brief Defines a lock-free single-producer single-consumer typed ring buffer type.
 *
 * Uses 16-bit `head`/`tail` indices (4 B metadata) when `cap_pow2 <= 32768`,
 * or 32-bit indices (8 B metadata) for larger capacities. Enforce single-producer
 * and single-consumer discipline across all operations.
 *
 * @param name      Identifier for the generated `struct` and `typedef`.
 * @param elem_type Element type stored in the ring buffer.
 * @param cap_pow2  Compile-time capacity; must be a power of 2 in `[2, 2^31]`.
 */
#define SPSC_DEFINE(name, elem_type, cap_pow2)                                \
    typedef struct name {                                                     \
        SPSC_STATIC_ASSERT(                                                   \
            (cap_pow2) >= 2u && (cap_pow2) <= 0x80000000u &&                  \
            (((cap_pow2) & ((cap_pow2) - 1u)) == 0u),                         \
            "SPSC capacity must be a power of 2 in [2, 2^31]");               \
        SPSC_IDX_TYPE_(cap_pow2) head;                                        \
        SPSC_IDX_TYPE_(cap_pow2) tail;                                        \
        elem_type buf[(cap_pow2)];                                            \
    } name

/** @brief Zero-initializer for a queue type defined with SPSC_DEFINE(). */
#define SPSC_INIT {}

/**
 * @brief Returns the compile-time element capacity of an SPSC queue pointer.
 *
 * @param q Pointer to an SPSC queue instance (unevaluated inside `sizeof`).
 * @return Element capacity as `size_t`.
 */
#define SPSC_CAPACITY(q) (sizeof((q)->buf) / sizeof((q)->buf[0]))

/**
 * @brief Resets an SPSC queue to empty.
 *
 * @param q Pointer to an SPSC queue instance (evaluated once).
 * @pre Caller must ensure no concurrent producer or consumer access (quiescent state).
 */
#define spsc_reset(q) do {                                                    \
    __typeof__(q) _spsc_q = (q);                                              \
    __atomic_store_n(&_spsc_q->head, (__typeof__(_spsc_q->head))0u,           \
                     __ATOMIC_RELAXED);                                       \
    __atomic_store_n(&_spsc_q->tail, (__typeof__(_spsc_q->tail))0u,           \
                     __ATOMIC_RELAXED);                                       \
} while (0)

/**
 * @brief Returns an acquire-ordered snapshot of elements currently in the queue.
 *
 * @param q Pointer to an SPSC queue instance (evaluated once).
 * @return Number of queued elements as `size_t`.
 */
#define spsc_count(q) ({                                                      \
    const __typeof__(*(q)) *_spsc_q = (q);                                    \
    uint32_t _spsc_h =                                                        \
        (uint32_t)__atomic_load_n(&_spsc_q->head, __ATOMIC_ACQUIRE);          \
    uint32_t _spsc_t =                                                        \
        (uint32_t)__atomic_load_n(&_spsc_q->tail, __ATOMIC_ACQUIRE);          \
    (size_t)((sizeof(_spsc_q->head) == 2u)                                    \
                 ? (uint32_t)(uint16_t)(_spsc_h - _spsc_t)                    \
                 : (uint32_t)(_spsc_h - _spsc_t));                            \
})

/**
 * @brief Tests whether the SPSC queue appears empty.
 *
 * @param q Pointer to an SPSC queue instance (evaluated once).
 * @return `true` if `head == tail` at the sampled instant, `false` otherwise.
 */
#define spsc_empty(q) ({                                                      \
    const __typeof__(*(q)) *_spsc_q = (q);                                    \
    __atomic_load_n(&_spsc_q->head, __ATOMIC_ACQUIRE) ==                      \
        __atomic_load_n(&_spsc_q->tail, __ATOMIC_ACQUIRE);                    \
})

/**
 * @brief Tests whether the SPSC queue appears full.
 *
 * @param q Pointer to an SPSC queue instance (evaluated once at runtime).
 * @return `true` if `spsc_count(q) >= SPSC_CAPACITY(q)`, `false` otherwise.
 */
#define spsc_full(q) (spsc_count(q) >= SPSC_CAPACITY(q))

/**
 * @brief Pushes one element into the SPSC queue (producer only).
 *
 * @param q   Pointer to an SPSC queue instance (evaluated once).
 * @param val Value to copy into the ring (evaluated at most once, only if space exists).
 * @return `0` on success, or `-EAGAIN` if the queue is full.
 * @pre Must be called exclusively by the single producer context.
 */
#define spsc_push(q, val) ({                                                  \
    __typeof__(q) _spsc_q = (q);                                              \
    __typeof__(_spsc_q->head) _spsc_h =                                       \
        __atomic_load_n(&_spsc_q->head, __ATOMIC_RELAXED);                    \
    __typeof__(_spsc_q->tail) _spsc_t =                                       \
        __atomic_load_n(&_spsc_q->tail, __ATOMIC_ACQUIRE);                    \
    int _spsc_rc = -EAGAIN;                                                   \
    if ((size_t)((__typeof__(_spsc_q->head))(_spsc_h - _spsc_t)) <            \
        SPSC_CAPACITY(_spsc_q)) {                                             \
        _spsc_q->buf[(size_t)_spsc_h & (SPSC_CAPACITY(_spsc_q) - 1u)] = (val);\
        __atomic_store_n(&_spsc_q->head,                                      \
                         (__typeof__(_spsc_q->head))(_spsc_h + 1u),           \
                         __ATOMIC_RELEASE);                                   \
        _spsc_rc = 0;                                                         \
    }                                                                         \
    _spsc_rc;                                                                 \
})

/**
 * @brief Pops the oldest element from the SPSC queue (consumer only).
 *
 * @param q       Pointer to an SPSC queue instance (evaluated once).
 * @param out_ptr Destination pointer for the popped element, or `NULL` to discard (evaluated once).
 * @return `0` on success, or `-EAGAIN` if the queue is empty.
 * @pre Must be called exclusively by the single consumer context.
 */
#define spsc_pop(q, out_ptr) ({                                               \
    __typeof__(q) _spsc_q = (q);                                              \
    __typeof__(_spsc_q->buf[0]) *_spsc_out = (out_ptr);                       \
    __typeof__(_spsc_q->tail) _spsc_t =                                       \
        __atomic_load_n(&_spsc_q->tail, __ATOMIC_RELAXED);                    \
    __typeof__(_spsc_q->head) _spsc_h =                                       \
        __atomic_load_n(&_spsc_q->head, __ATOMIC_ACQUIRE);                    \
    int _spsc_rc = -EAGAIN;                                                   \
    if (_spsc_h != _spsc_t) {                                                 \
        if (_spsc_out) {                                                      \
            *_spsc_out =                                                      \
                _spsc_q->buf[(size_t)_spsc_t & (SPSC_CAPACITY(_spsc_q) - 1u)];\
        }                                                                     \
        __atomic_store_n(&_spsc_q->tail,                                      \
                         (__typeof__(_spsc_q->tail))(_spsc_t + 1u),           \
                         __ATOMIC_RELEASE);                                   \
        _spsc_rc = 0;                                                         \
    }                                                                         \
    _spsc_rc;                                                                 \
})

/**
 * @brief Acquires a writable slot pointer for zero-copy push (producer only).
 *
 * @param q Pointer to an SPSC queue instance (evaluated once).
 * @return Pointer to the next writable slot in `buf`, or `NULL` if full.
 * @pre Must be called exclusively by the single producer context.
 */
#define spsc_write_slot(q) ({                                                 \
    __typeof__(q) _spsc_q = (q);                                              \
    __typeof__(_spsc_q->head) _spsc_h =                                       \
        __atomic_load_n(&_spsc_q->head, __ATOMIC_RELAXED);                    \
    __typeof__(_spsc_q->tail) _spsc_t =                                       \
        __atomic_load_n(&_spsc_q->tail, __ATOMIC_ACQUIRE);                    \
    (__typeof__(_spsc_q->buf[0]) *)                                           \
        (((size_t)((__typeof__(_spsc_q->head))(_spsc_h - _spsc_t)) <          \
          SPSC_CAPACITY(_spsc_q))                                             \
             ? &_spsc_q->buf[(size_t)_spsc_h & (SPSC_CAPACITY(_spsc_q) - 1u)] \
             : NULL);                                                         \
})

/**
 * @brief Publishes the slot previously acquired via spsc_write_slot() (producer only).
 *
 * @param q Pointer to an SPSC queue instance (evaluated once).
 * @pre Must be called exclusively by the single producer after spsc_write_slot(q)
 *      returned non-NULL and writes to the slot are complete.
 */
#define spsc_write_commit(q) do {                                             \
    __typeof__(q) _spsc_q = (q);                                              \
    __typeof__(_spsc_q->head) _spsc_h =                                       \
        __atomic_load_n(&_spsc_q->head, __ATOMIC_RELAXED);                    \
    __atomic_store_n(&_spsc_q->head,                                          \
                     (__typeof__(_spsc_q->head))(_spsc_h + 1u),               \
                     __ATOMIC_RELEASE);                                       \
} while (0)

/**
 * @brief Acquires a readable slot pointer for zero-copy pop (consumer only).
 *
 * @param q Pointer to an SPSC queue instance (evaluated once).
 * @return Pointer to the oldest readable slot in `buf`, or `NULL` if empty.
 * @pre Must be called exclusively by the single consumer context.
 */
#define spsc_read_slot(q) ({                                                  \
    __typeof__(q) _spsc_q = (q);                                              \
    __typeof__(_spsc_q->tail) _spsc_t =                                       \
        __atomic_load_n(&_spsc_q->tail, __ATOMIC_RELAXED);                    \
    __typeof__(_spsc_q->head) _spsc_h =                                       \
        __atomic_load_n(&_spsc_q->head, __ATOMIC_ACQUIRE);                    \
    (__typeof__(_spsc_q->buf[0]) *)                                           \
        ((_spsc_h != _spsc_t)                                                 \
             ? &_spsc_q->buf[(size_t)_spsc_t & (SPSC_CAPACITY(_spsc_q) - 1u)] \
             : NULL);                                                         \
})

/**
 * @brief Releases the slot previously acquired via spsc_read_slot() (consumer only).
 *
 * @param q Pointer to an SPSC queue instance (evaluated once).
 * @pre Must be called exclusively by the single consumer after spsc_read_slot(q)
 *      returned non-NULL and reads from the slot are complete.
 */
#define spsc_read_commit(q) do {                                              \
    __typeof__(q) _spsc_q = (q);                                              \
    __typeof__(_spsc_q->tail) _spsc_t =                                       \
        __atomic_load_n(&_spsc_q->tail, __ATOMIC_RELAXED);                    \
    __atomic_store_n(&_spsc_q->tail,                                          \
                     (__typeof__(_spsc_q->tail))(_spsc_t + 1u),               \
                     __ATOMIC_RELEASE);                                       \
} while (0)

/**
 * @brief Byte-oriented lock-free SPSC ring over a caller-supplied power-of-2 buffer.
 */
typedef struct spsc_ring {
    uint8_t *buf;  /**< Caller-supplied backing byte buffer of size `mask + 1`. */
    uint32_t mask; /**< Index wrap bitmask equal to `cap_pow2 - 1`. */
    uint32_t head; /**< Monotonic producer byte write cursor. */
    uint32_t tail; /**< Monotonic consumer byte read cursor. */
} spsc_ring_t;

/**
 * @brief Initializes a byte-oriented SPSC ring over a caller-provided buffer.
 *
 * @param r        Ring control structure to initialize.
 * @param buf      Backing buffer of at least `cap_pow2` bytes.
 * @param cap_pow2 Buffer capacity in bytes; must be a power of 2 in `[2, 2^31]`.
 * @return `0` on success, or `-EINVAL` if `r`/`buf` is `NULL` or `cap_pow2` is invalid.
 * @pre Must not be called concurrently with spsc_ring_write() or spsc_ring_read().
 */
static inline int spsc_ring_init(spsc_ring_t *r, void *buf, size_t cap_pow2)
{
    if (!r || !buf || cap_pow2 < 2u || cap_pow2 > 0x80000000u ||
        (cap_pow2 & (cap_pow2 - 1u)) != 0u) {
        return -EINVAL;
    }
    r->buf  = (uint8_t *)buf;
    r->mask = (uint32_t)(cap_pow2 - 1u);
    __atomic_store_n(&r->head, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&r->tail, 0u, __ATOMIC_RELAXED);
    return 0;
}

/**
 * @brief Returns an acquire-ordered snapshot of bytes available to read.
 *
 * @param r Initialized byte ring pointer.
 * @return Number of unread bytes currently in the ring.
 */
static inline size_t spsc_ring_avail(const spsc_ring_t *r)
{
    uint32_t h = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
    uint32_t t = __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);
    return (size_t)(h - t);
}

/**
 * @brief Returns an estimate of free writable bytes remaining in the ring.
 *
 * @param r Initialized byte ring pointer.
 * @return Number of free bytes available for writing.
 */
static inline size_t spsc_ring_free(const spsc_ring_t *r)
{
    return ((size_t)r->mask + 1u) - spsc_ring_avail(r);
}

/**
 * @brief Writes up to `len` bytes into the byte ring (producer only).
 *
 * @param r    Initialized byte ring pointer.
 * @param data Source byte buffer (must be valid if `len > 0` and ring has space).
 * @param len  Maximum number of bytes to write.
 * @return Actual number of bytes written (`0..len`).
 * @pre Must be called exclusively by the single producer context.
 */
static inline size_t spsc_ring_write(spsc_ring_t *r, const void *data, size_t len)
{
    uint32_t h = __atomic_load_n(&r->head, __ATOMIC_RELAXED);
    uint32_t t = __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);
    size_t cap = (size_t)r->mask + 1u;
    size_t space = cap - (size_t)(h - t);
    size_t n = (len < space) ? len : space;
    if (n == 0u) {
        return 0u;
    }
    size_t idx = (size_t)(h & r->mask);
    size_t first = cap - idx;
    if (first > n) {
        first = n;
    }
    const uint8_t *src = (const uint8_t *)data;
    os_memcpy(r->buf + idx, src, first);
    if (n > first) {
        os_memcpy(r->buf, src + first, n - first);
    }
    __atomic_store_n(&r->head, (uint32_t)(h + (uint32_t)n), __ATOMIC_RELEASE);
    return n;
}

/**
 * @brief Reads up to `len` bytes from the byte ring (consumer only).
 *
 * @param r   Initialized byte ring pointer.
 * @param out Destination buffer (must be valid if `len > 0` and data is available).
 * @param len Maximum number of bytes to read.
 * @return Actual number of bytes read (`0..len`).
 * @pre Must be called exclusively by the single consumer context.
 */
static inline size_t spsc_ring_read(spsc_ring_t *r, void *out, size_t len)
{
    uint32_t t = __atomic_load_n(&r->tail, __ATOMIC_RELAXED);
    uint32_t h = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
    size_t avail = (size_t)(h - t);
    size_t n = (len < avail) ? len : avail;
    if (n == 0u) {
        return 0u;
    }
    size_t cap = (size_t)r->mask + 1u;
    size_t idx = (size_t)(t & r->mask);
    size_t first = cap - idx;
    if (first > n) {
        first = n;
    }
    uint8_t *dst = (uint8_t *)out;
    os_memcpy(dst, r->buf + idx, first);
    if (n > first) {
        os_memcpy(dst + first, r->buf, n - first);
    }
    __atomic_store_n(&r->tail, (uint32_t)(t + (uint32_t)n), __ATOMIC_RELEASE);
    return n;
}

#endif /* SYS_SPSC_H */
