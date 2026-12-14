/**
 * @file usr/include/sys/app.hpp
 * @brief C++23 zero-overhead RAII and lock-free concurrency wrappers for KokoOS.
 */

#ifndef SYS_APP_HPP
#define SYS_APP_HPP

#include <cstddef>
#include <cstdint>

extern "C" {
#ifndef _Static_assert
#define _Static_assert static_assert
#define SYS_APP_UNDEF_STATIC_ASSERT
#endif
#ifndef _Noreturn
#define _Noreturn [[noreturn]]
#define SYS_APP_UNDEF_NORETURN
#endif
#ifndef _Alignof
#define _Alignof alignof
#define SYS_APP_UNDEF_ALIGNOF
#endif
#ifndef restrict
#define restrict __restrict__
#define SYS_APP_UNDEF_RESTRICT
#endif

#include "config_defaults.h"
#include "errno.h"
#include "fcntl.h"
#include "pthread.h"
#include "sys/app.h"
#include "sys/ioctl.h"
#include "unistd.h"

#ifdef SYS_APP_UNDEF_RESTRICT
#undef restrict
#undef SYS_APP_UNDEF_RESTRICT
#endif
#ifdef SYS_APP_UNDEF_ALIGNOF
#undef _Alignof
#undef SYS_APP_UNDEF_ALIGNOF
#endif
#ifdef SYS_APP_UNDEF_NORETURN
#undef _Noreturn
#undef SYS_APP_UNDEF_NORETURN
#endif
#ifdef SYS_APP_UNDEF_STATIC_ASSERT
#undef _Static_assert
#undef SYS_APP_UNDEF_STATIC_ASSERT
#endif
}

/** @brief C++23 wrappers over KokoOS synchronization, file I/O, SPSC queues, and event flags. */
namespace os {

/**
 * @brief Compile-time check that `n` is a non-zero power of two.
 *
 * @param n Candidate integer value.
 * @return `true` if `n` is a power of two, `false` otherwise.
 */
consteval bool is_pow2(std::size_t n) noexcept
{
    return n != 0u && (n & (n - 1u)) == 0u;
}

/**
 * @brief Compile-time check that `bytes` meets KokoOS task stack constraints.
 *
 * @param bytes Candidate stack size in bytes.
 * @return `true` if `bytes >= 512` and 8-byte aligned, `false` otherwise.
 */
consteval bool valid_stack_size(std::size_t bytes) noexcept
{
    return bytes >= 512u && (bytes % 8u) == 0u;
}

/**
 * @brief Non-copyable, non-movable wrapper around `pthread_mutex_t`.
 *
 * Supports priority inheritance when `MUTEX_PRIORITY_INHERIT` is enabled.
 */
class Mutex {
public:
    /** @brief Constructs an unlocked mutex via `PTHREAD_MUTEX_INITIALIZER`. */
    constexpr Mutex() noexcept = default;
    /** @brief Default destructor (caller must ensure the mutex is unlocked). */
    ~Mutex() noexcept = default;

    /** @brief Copy construction is deleted. */
    Mutex(const Mutex &) = delete;
    /** @brief Copy assignment is deleted. */
    Mutex &operator=(const Mutex &) = delete;
    /** @brief Move construction is deleted. */
    Mutex(Mutex &&) = delete;
    /** @brief Move assignment is deleted. */
    Mutex &operator=(Mutex &&) = delete;

    /**
     * @brief Acquires the mutex, blocking until available.
     * @return `0` on success, or positive `errno` (e.g., `EINVAL`).
     */
    int lock() noexcept { return ::pthread_mutex_lock(&m_); }

    /**
     * @brief Attempts to acquire the mutex without blocking.
     * @return `true` if acquired, `false` if already locked or invalid.
     */
    bool try_lock() noexcept { return ::pthread_mutex_trylock(&m_) == 0; }

    /**
     * @brief Releases the mutex held by the calling task.
     * @return `0` on success, or positive `errno` (e.g., `EPERM` if not owner).
     */
    int unlock() noexcept { return ::pthread_mutex_unlock(&m_); }

    /**
     * @brief Returns a pointer to the underlying `pthread_mutex_t`.
     * @return Pointer to `m_`.
     */
    pthread_mutex_t *native_handle() noexcept { return &m_; }

private:
    pthread_mutex_t m_ = PTHREAD_MUTEX_INITIALIZER; /**< Underlying kernel mutex state. */
};

static_assert(sizeof(Mutex) == sizeof(pthread_mutex_t));
static_assert(sizeof(Mutex) == 5u);
static_assert(!__is_polymorphic(Mutex));

/**
 * @brief Scoped RAII lock guard for `os::Mutex`.
 */
class MutexGuard {
public:
    /**
     * @brief Locks `m` on entry.
     * @param m Mutex to lock and hold for the lifetime of this guard.
     */
    explicit MutexGuard(Mutex &m) noexcept : m_(m) { m_.lock(); }

    /** @brief Unlocks the guarded mutex on scope exit. */
    ~MutexGuard() noexcept { m_.unlock(); }

    /** @brief Copy construction is deleted. */
    MutexGuard(const MutexGuard &) = delete;
    /** @brief Copy assignment is deleted. */
    MutexGuard &operator=(const MutexGuard &) = delete;
    /** @brief Move construction is deleted. */
    MutexGuard(MutexGuard &&) = delete;
    /** @brief Move assignment is deleted. */
    MutexGuard &operator=(MutexGuard &&) = delete;

private:
    Mutex &m_; /**< Reference to the guarded mutex. */
};

static_assert(!__is_polymorphic(MutexGuard));

#if ENABLE_CONDVAR
/**
 * @brief Non-copyable, non-movable wrapper around `pthread_cond_t` (gated by `ENABLE_CONDVAR`).
 */
class CondVar {
public:
    /** @brief Constructs a condition variable via `PTHREAD_COND_INITIALIZER`. */
    constexpr CondVar() noexcept = default;
    /** @brief Default destructor (caller must ensure no threads are waiting). */
    ~CondVar() noexcept = default;

    /** @brief Copy construction is deleted. */
    CondVar(const CondVar &) = delete;
    /** @brief Copy assignment is deleted. */
    CondVar &operator=(const CondVar &) = delete;
    /** @brief Move construction is deleted. */
    CondVar(CondVar &&) = delete;
    /** @brief Move assignment is deleted. */
    CondVar &operator=(CondVar &&) = delete;

    /**
     * @brief Atomically unlocks `m` and blocks until signaled, then re-locks `m`.
     * @param m Locked `Mutex` associated with the condition predicate.
     * @return `0` on success, or positive `errno` (e.g., `EPERM`, `EINVAL`).
     */
    int wait(Mutex &m) noexcept { return ::pthread_cond_wait(&c_, m.native_handle()); }

    /**
     * @brief Wakes one task waiting on this condition variable.
     * @return `0` on success, or positive `errno`.
     */
    int signal() noexcept { return ::pthread_cond_signal(&c_); }

    /**
     * @brief Wakes all tasks waiting on this condition variable.
     * @return `0` on success, or positive `errno`.
     */
    int broadcast() noexcept { return ::pthread_cond_broadcast(&c_); }

    /**
     * @brief Returns a pointer to the underlying `pthread_cond_t`.
     * @return Pointer to `c_`.
     */
    pthread_cond_t *native_handle() noexcept { return &c_; }

private:
    pthread_cond_t c_ = PTHREAD_COND_INITIALIZER; /**< Underlying kernel condition variable. */
};

static_assert(sizeof(CondVar) == sizeof(pthread_cond_t));
static_assert(!__is_polymorphic(CondVar));
#endif /* ENABLE_CONDVAR */

/**
 * @brief Move-only zero-overhead RAII wrapper for a KokoOS file descriptor.
 */
class File {
public:
    /** @brief Constructs a closed `File` handle (`fd_ == -1`). */
    constexpr File() noexcept = default;

    /**
     * @brief Takes ownership of an existing file descriptor.
     * @param fd File descriptor (negative values represent closed state).
     */
    explicit constexpr File(int fd) noexcept : fd_(fd) {}

    /**
     * @brief Opens a device path via `::sys_open()`.
     * @param path  Device path starting with `"/dev/"`.
     * @param flags Bitwise OR of `O_*` flags from `fcntl.h`.
     * @note Check is_open() or `operator bool()` to verify open succeeded (`errno` set on error).
     */
    File(const char *path, int flags) noexcept : fd_(::sys_open(path, flags)) {}

    /** @brief Closes the managed descriptor if open. */
    ~File() noexcept { close(); }

    /** @brief Copy construction is deleted (unique descriptor ownership). */
    File(const File &) = delete;
    /** @brief Copy assignment is deleted (unique descriptor ownership). */
    File &operator=(const File &) = delete;

    /**
     * @brief Move constructor transferring ownership from `other`.
     * @param other Source `File`, left closed (`fd_ == -1`).
     */
    File(File &&other) noexcept : fd_(other.fd_) { other.fd_ = -1; }

    /**
     * @brief Move assignment closing any owned descriptor and taking ownership from `other`.
     * @param other Source `File`, left closed (`fd_ == -1`).
     * @return Reference to `*this`.
     */
    File &operator=(File &&other) noexcept
    {
        if (this != &other) {
            close();
            fd_ = other.fd_;
            other.fd_ = -1;
        }
        return *this;
    }

    /**
     * @brief Factory helper opening a device path via `::sys_open()`.
     * @param path  Device path starting with `"/dev/"`.
     * @param flags Bitwise OR of `O_*` flags.
     * @return `File` owning the opened descriptor (or closed `File` on error with `errno` set).
     */
    static File open(const char *path, int flags) noexcept
    {
        return File(path, flags);
    }

    /**
     * @brief Closes the descriptor via `::sys_close()` if open.
     * @return `0` if already closed or on success, or `-1` with `errno` set on error.
     */
    int close() noexcept
    {
        if (fd_ < 0) {
            return 0;
        }
        int rc = ::sys_close(fd_);
        fd_ = -1;
        return rc;
    }

    /**
     * @brief Reads up to `count` bytes via `::sys_read()`.
     * @param buf   Destination buffer.
     * @param count Maximum bytes to read.
     * @return Bytes read (`>= 0`) on success, or `-1` with `errno` set on error.
     */
    long read(void *buf, std::size_t count) const noexcept
    {
        return ::sys_read(fd_, buf, count);
    }

    /**
     * @brief Writes up to `count` bytes via `::sys_write()`.
     * @param buf   Source buffer.
     * @param count Bytes to write.
     * @return Bytes written (`>= 0`) on success, or `-1` with `errno` set on error.
     */
    long write(const void *buf, std::size_t count) const noexcept
    {
        return ::sys_write(fd_, buf, count);
    }

    /**
     * @brief Sends a device I/O control request via `::sys_ioctl()`.
     * @param request Encoded ioctl command (`IOCTL_IO*`).
     * @param arg     Optional argument pointer.
     * @return Non-negative driver result on success, or `-1` with `errno` set on error.
     */
    int ioctl(unsigned long request, void *arg = nullptr) const noexcept
    {
        return ::sys_ioctl(fd_, request, arg);
    }

    /**
     * @brief Returns the raw underlying file descriptor.
     * @return File descriptor integer (`-1` if closed).
     */
    int fd() const noexcept { return fd_; }

    /**
     * @brief Checks whether the handle currently owns an open descriptor.
     * @return `true` if `fd_ >= 0`, `false` otherwise.
     */
    bool is_open() const noexcept { return fd_ >= 0; }

    /**
     * @brief Explicit boolean conversion equivalent to is_open().
     * @return `true` if `fd_ >= 0`, `false` otherwise.
     */
    explicit operator bool() const noexcept { return fd_ >= 0; }

    /**
     * @brief Releases ownership of the file descriptor without closing it.
     * @return Previous file descriptor (`-1` if already closed).
     */
    int release() noexcept
    {
        int fd = fd_;
        fd_ = -1;
        return fd;
    }

private:
    int fd_ = -1; /**< Managed file descriptor, or `-1` when closed. */
};

static_assert(sizeof(File) == sizeof(int));
static_assert(!__is_polymorphic(File));

/**
 * @brief Fixed-capacity lock-free single-producer single-consumer ring queue.
 *
 * Strictly single-producer (push()) and single-consumer (pop()) without locks.
 *
 * @tparam T Element type stored in the ring (must be default-constructible and copy-assignable).
 * @tparam N Ring capacity in elements; must be a power of 2 in `[2, 2^31]`.
 */
template <typename T, std::size_t N>
class SpscQueue {
    static_assert(N >= 2u && (N & (N - 1u)) == 0u && N <= 0x80000000u,
                  "SpscQueue capacity N must be a power of two in [2, 2^31]");

public:
    /** @brief Constructs an empty SPSC queue. */
    constexpr SpscQueue() noexcept = default;
    /** @brief Default destructor. */
    ~SpscQueue() noexcept = default;

    /** @brief Copy construction is deleted. */
    SpscQueue(const SpscQueue &) = delete;
    /** @brief Copy assignment is deleted. */
    SpscQueue &operator=(const SpscQueue &) = delete;
    /** @brief Move construction is deleted. */
    SpscQueue(SpscQueue &&) = delete;
    /** @brief Move assignment is deleted. */
    SpscQueue &operator=(SpscQueue &&) = delete;

    /**
     * @brief Pushes `item` into the queue (producer only).
     * @param item Element to copy into the next free slot.
     * @return `true` if pushed, `false` if the queue is full.
     * @pre Must be called exclusively by the single producer context.
     */
    bool push(const T &item) noexcept
    {
        const std::uint32_t h = __atomic_load_n(&head_, __ATOMIC_RELAXED);
        const std::uint32_t t = __atomic_load_n(&tail_, __ATOMIC_ACQUIRE);
        if ((h - t) >= static_cast<std::uint32_t>(N)) {
            return false;
        }
        buf_[h & mask_] = item;
        __atomic_store_n(&head_, h + 1u, __ATOMIC_RELEASE);
        return true;
    }

    /**
     * @brief Pops the oldest element into `out` (consumer only).
     * @param[out] out Destination updated with the popped element on success.
     * @return `true` if an element was popped, `false` if the queue is empty.
     * @pre Must be called exclusively by the single consumer context.
     */
    bool pop(T &out) noexcept
    {
        const std::uint32_t t = __atomic_load_n(&tail_, __ATOMIC_RELAXED);
        const std::uint32_t h = __atomic_load_n(&head_, __ATOMIC_ACQUIRE);
        if (h == t) {
            return false;
        }
        out = buf_[t & mask_];
        __atomic_store_n(&tail_, t + 1u, __ATOMIC_RELEASE);
        return true;
    }

    /**
     * @brief Returns an acquire-ordered snapshot checking whether the queue is empty.
     * @return `true` if `head == tail` at the sampled instant, `false` otherwise.
     */
    bool empty() const noexcept
    {
        return __atomic_load_n(&head_, __ATOMIC_ACQUIRE) ==
               __atomic_load_n(&tail_, __ATOMIC_ACQUIRE);
    }

    /**
     * @brief Returns an acquire-ordered snapshot checking whether the queue is full.
     * @return `true` if `size() >= N` at the sampled instant, `false` otherwise.
     */
    bool full() const noexcept
    {
        const std::uint32_t h = __atomic_load_n(&head_, __ATOMIC_ACQUIRE);
        const std::uint32_t t = __atomic_load_n(&tail_, __ATOMIC_ACQUIRE);
        return (h - t) >= static_cast<std::uint32_t>(N);
    }

    /**
     * @brief Returns an acquire-ordered snapshot of queued element count.
     * @return Number of elements currently in the queue (`0..N`).
     */
    std::size_t size() const noexcept
    {
        const std::uint32_t h = __atomic_load_n(&head_, __ATOMIC_ACQUIRE);
        const std::uint32_t t = __atomic_load_n(&tail_, __ATOMIC_ACQUIRE);
        return static_cast<std::size_t>(h - t);
    }

    /**
     * @brief Returns the compile-time capacity `N`.
     * @return Queue capacity in elements.
     */
    static consteval std::size_t capacity() noexcept { return N; }

private:
    static constexpr std::uint32_t mask_ = static_cast<std::uint32_t>(N - 1u); /**< Index wrap bitmask (`N - 1`). */
    std::uint32_t head_ = 0u; /**< Monotonic producer write cursor. */
    std::uint32_t tail_ = 0u; /**< Monotonic consumer read cursor. */
    T buf_[N]{};              /**< Fixed-size ring element storage. */
};

/**
 * @brief Lock-free 32-bit atomic event-flag bitmask wrapper (`sizeof == 4`).
 */
class EventFlags {
public:
    /** @brief Constructs an `EventFlags` with all bits cleared (`0`). */
    constexpr EventFlags() noexcept = default;

    /**
     * @brief Constructs an `EventFlags` initialized to `initial`.
     * @param initial Initial 32-bit flag mask.
     */
    explicit constexpr EventFlags(std::uint32_t initial) noexcept : bits_(initial) {}

    /** @brief Default destructor. */
    ~EventFlags() noexcept = default;

    /** @brief Copy construction is deleted. */
    EventFlags(const EventFlags &) = delete;
    /** @brief Copy assignment is deleted. */
    EventFlags &operator=(const EventFlags &) = delete;
    /** @brief Move construction is deleted. */
    EventFlags(EventFlags &&) = delete;
    /** @brief Move assignment is deleted. */
    EventFlags &operator=(EventFlags &&) = delete;

    /**
     * @brief Atomically sets bits in `mask` using release ordering.
     * @param mask Bitmask of flags to set.
     * @return Updated bitmask value after setting `mask` (`prev | mask`).
     */
    std::uint32_t set(std::uint32_t mask) noexcept
    {
        return __atomic_fetch_or(&bits_, mask, __ATOMIC_RELEASE) | mask;
    }

    /**
     * @brief Atomically clears bits in `mask` using release ordering.
     * @param mask Bitmask of flags to clear.
     * @return Updated bitmask value after clearing `mask` (`prev & ~mask`).
     */
    std::uint32_t clear(std::uint32_t mask) noexcept
    {
        return __atomic_fetch_and(&bits_, ~mask, __ATOMIC_RELEASE) & ~mask;
    }

    /**
     * @brief Atomically reads the current 32-bit flag mask with acquire ordering.
     * @return Current event flags bitmask.
     */
    std::uint32_t get() const noexcept
    {
        return __atomic_load_n(&bits_, __ATOMIC_ACQUIRE);
    }

    /**
     * @brief Atomically tests and consumes flags matching `mask`.
     *
     * When `all` is `false`, succeeds if any bit in `mask` is set and clears only
     * the matched bits. When `all` is `true`, succeeds iff `mask != 0` and all
     * bits in `mask` are simultaneously set, clearing `mask`.
     *
     * @param mask     Bitmask of flags to test and consume.
     * @param all      If `true`, require all bits in `mask`; if `false`, require any bit.
     * @param out_bits Optional pointer receiving the consumed bitmask on success.
     * @return `true` if matching flags were present and consumed, `false` otherwise.
     */
    bool try_take(std::uint32_t mask, bool all = false,
                  std::uint32_t *out_bits = nullptr) noexcept
    {
        std::uint32_t cur = __atomic_load_n(&bits_, __ATOMIC_ACQUIRE);
        for (;;) {
            const std::uint32_t matched = cur & mask;
            const bool ready = all ? (mask != 0u && matched == mask) : (matched != 0u);
            if (!ready) {
                return false;
            }
            if (__atomic_compare_exchange_n(&bits_, &cur, cur & ~matched, true,
                                            __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                if (out_bits) {
                    *out_bits = matched;
                }
                return true;
            }
        }
    }

private:
    std::uint32_t bits_ = 0u; /**< Atomic 32-bit event-flag word. */
};

static_assert(sizeof(EventFlags) == sizeof(std::uint32_t));
static_assert(!__is_polymorphic(EventFlags));

} /* namespace os */

#endif /* SYS_APP_HPP */
