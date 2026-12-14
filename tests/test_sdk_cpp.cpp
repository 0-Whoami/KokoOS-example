/**
 * @file apps/example/tests/test_sdk_cpp.cpp
 * @brief Standalone C++23 SDK integration tests covering RAII wrappers, SpscQueue, and EventFlags.
 */

#include <cstddef>
#include <cstdint>
#include <sys/app.hpp>

extern "C" {
#include <stdio.h>
#include <string.h>
#include <sys/device.h>
}

/* --- Compile-time checks --- */

static_assert(os::is_pow2(2u));
static_assert(os::is_pow2(1024u));
static_assert(!os::is_pow2(0u));
static_assert(!os::is_pow2(3u));
static_assert(!os::is_pow2(6u));

static_assert(os::valid_stack_size(512u));
static_assert(os::valid_stack_size(2048u));
static_assert(!os::valid_stack_size(504u));
static_assert(!os::valid_stack_size(513u));

static_assert(sizeof(os::Mutex) == sizeof(pthread_mutex_t));
static_assert(sizeof(os::Mutex) == 5u);
static_assert(!__is_polymorphic(os::Mutex));

static_assert(sizeof(os::MutexGuard) == sizeof(void *));
static_assert(!__is_polymorphic(os::MutexGuard));

static_assert(sizeof(os::CondVar) == sizeof(pthread_cond_t));
static_assert(sizeof(os::CondVar) == 2u);
static_assert(!__is_polymorphic(os::CondVar));

static_assert(sizeof(os::File) == sizeof(int));
static_assert(!__is_polymorphic(os::File));

static_assert(sizeof(os::EventFlags) == sizeof(std::uint32_t));
static_assert(!__is_polymorphic(os::EventFlags));

static_assert(os::SpscQueue<std::uint32_t, 8u>::capacity() == 8u);
static_assert(!__is_polymorphic(os::SpscQueue<std::uint32_t, 8u>));

/** @brief Total number of failed CHECK() assertions recorded during test execution. */
static int g_failures = 0;

/**
 * @brief Verify a test condition and record a failure if it evaluates to false.
 * @param cond Boolean expression to evaluate.
 */
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            printf("[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            g_failures++;                                                    \
        }                                                                    \
    } while (0)

/* --- Test device for os::File --- */

namespace {

/** @brief Ioctl request code to write a uint32_t register value on /dev/cpp-dev. */
constexpr unsigned long CPP_IOCTL_SET = IOCTL_IOW('C', 1, std::uint32_t);
/** @brief Ioctl request code to read the uint32_t register value from /dev/cpp-dev. */
constexpr unsigned long CPP_IOCTL_GET = IOCTL_IOR('C', 2, std::uint32_t);

/** @brief Backing state for the C++ test device /dev/cpp-dev. */
struct CppDevState {
    std::uint32_t reg = 0u;    /**< Register value accessed via CPP_IOCTL_SET/GET. */
    std::uint8_t  buf[16]{};   /**< Backing buffer for read/write operations. */
    std::size_t   len = 0u;    /**< Number of valid bytes stored in @ref buf. */
};

/** @brief Global state instance bound to /dev/cpp-dev. */
CppDevState g_cpp_dev{};

/**
 * @brief Read handler for /dev/cpp-dev.
 * @param ctx Pointer to CppDevState instance.
 * @param buf Destination buffer.
 * @param count Maximum number of bytes to copy.
 * @return Number of bytes copied into @p buf.
 */
long cpp_dev_read(void *ctx, void *buf, std::size_t count)
{
    auto *s = static_cast<CppDevState *>(ctx);
    std::size_t n = (count < s->len) ? count : s->len;
    if (n > 0u) {
        memcpy(buf, s->buf, n);
    }
    return static_cast<long>(n);
}

/**
 * @brief Write handler for /dev/cpp-dev.
 * @param ctx Pointer to CppDevState instance.
 * @param buf Source data buffer.
 * @param count Number of bytes requested to write (clamped to 16 bytes).
 * @return Number of bytes written into @ref CppDevState::buf.
 */
long cpp_dev_write(void *ctx, const void *buf, std::size_t count)
{
    auto *s = static_cast<CppDevState *>(ctx);
    std::size_t n = (count < sizeof(s->buf)) ? count : sizeof(s->buf);
    if (n > 0u) {
        memcpy(s->buf, buf, n);
    }
    s->len = n;
    return static_cast<long>(n);
}

/**
 * @brief Ioctl handler for /dev/cpp-dev supporting CPP_IOCTL_SET and CPP_IOCTL_GET.
 * @param ctx Pointer to CppDevState instance.
 * @param req Encoded ioctl request code.
 * @param arg Non-null pointer to uint32_t value for set/get transfer.
 * @retval 0 Command handled successfully.
 * @retval -EINVAL Unknown request code or null @p arg pointer.
 */
int cpp_dev_ioctl(void *ctx, unsigned long req, void *arg)
{
    auto *s = static_cast<CppDevState *>(ctx);
    if (req == CPP_IOCTL_SET && arg != nullptr) {
        s->reg = *static_cast<const std::uint32_t *>(arg);
        return 0;
    }
    if (req == CPP_IOCTL_GET && arg != nullptr) {
        *static_cast<std::uint32_t *>(arg) = s->reg;
        return 0;
    }
    return -EINVAL;
}

DEVICE_DEFINE_WITH_OPS("cpp-dev", &g_cpp_dev,
                       .open  = nullptr,
                       .close = nullptr,
                       .read  = cpp_dev_read,
                       .write = cpp_dev_write,
                       .ioctl = cpp_dev_ioctl);

/** @brief Shared synchronization state used to test os::Mutex, os::MutexGuard, and os::CondVar. */
struct SyncState {
    os::Mutex   mtx;       /**< Mutex protecting @ref stage. */
    os::CondVar cv;        /**< Condition variable signaling @ref stage transitions. */
    int         stage = 0; /**< Handshake stage counter (0 -> 1 -> 2). */
};

/**
 * @brief Worker thread waiting for stage >= 1, advancing stage to 2, and broadcasting.
 * @param raw Pointer to SyncState instance.
 * @return nullptr always.
 */
void *condvar_worker(void *raw)
{
    auto *st = static_cast<SyncState *>(raw);
    {
        os::MutexGuard guard(st->mtx);
        while (st->stage < 1) {
            st->cv.wait(st->mtx);
        }
        st->stage = 2;
        st->cv.broadcast();
    }
    return nullptr;
}

/**
 * @brief Test os::Mutex, RAII os::MutexGuard, and os::CondVar wait/signal/broadcast.
 */
void test_mutex_and_condvar()
{
    os::Mutex mtx;
    CHECK(mtx.try_lock());
    CHECK(!mtx.try_lock());
    CHECK(mtx.unlock() == 0);

    {
        os::MutexGuard guard(mtx);
        CHECK(!mtx.try_lock());
    }
    CHECK(mtx.try_lock());
    CHECK(mtx.unlock() == 0);

    SyncState st;
    pthread_t tid = 0;
    CHECK(pthread_create(&tid, nullptr, condvar_worker, &st) == 0);
    pthread_yield();

    {
        os::MutexGuard guard(st.mtx);
        st.stage = 1;
        CHECK(st.cv.signal() == 0);
        while (st.stage < 2) {
            CHECK(st.cv.wait(st.mtx) == 0);
        }
    }
    CHECK(pthread_join(tid, nullptr) == 0);
    CHECK(st.stage == 2);
}

/**
 * @brief Test os::File open, ioctl, read/write, move semantics, release(), and close().
 */
void test_file()
{
    os::File missing = os::File::open("/dev/no-such-cpp-dev", O_RDONLY);
    CHECK(!missing.is_open());
    CHECK(!static_cast<bool>(missing));
    CHECK(missing.fd() == -1);

    os::File f1 = os::File::open("/dev/cpp-dev", O_RDWR);
    CHECK(f1.is_open());
    CHECK(static_cast<bool>(f1));

    std::uint32_t val = 0xA5A55A5Au;
    CHECK(f1.ioctl(CPP_IOCTL_SET, &val) == 0);
    std::uint32_t out = 0u;
    CHECK(f1.ioctl(CPP_IOCTL_GET, &out) == 0);
    CHECK(out == 0xA5A55A5Au);

    CHECK(f1.write("cpp23", 5u) == 5);

    /* Move construction & move assignment */
    os::File f2(static_cast<os::File &&>(f1));
    CHECK(!f1.is_open());
    CHECK(f2.is_open());

    os::File f3;
    f3 = static_cast<os::File &&>(f2);
    CHECK(!f2.is_open());
    CHECK(f3.is_open());

    char rbuf[16]{};
    CHECK(f3.read(rbuf, sizeof(rbuf)) == 5);
    CHECK(memcmp(rbuf, "cpp23", 5u) == 0);

    int raw_fd = f3.release();
    CHECK(!f3.is_open());
    CHECK(raw_fd >= 3);

    os::File f4(raw_fd);
    CHECK(f4.is_open());
    CHECK(f4.close() == 0);
    CHECK(!f4.is_open());
}

/** @brief Eight-slot uint32_t SPSC queue specialization under test. */
using Queue8 = os::SpscQueue<std::uint32_t, 8u>;

/**
 * @brief Producer thread pushing 32 multiples of 3 into Queue8, yielding while full.
 * @param raw Pointer to Queue8 instance.
 * @return nullptr always.
 */
void *spsc_producer(void *raw)
{
    auto *q = static_cast<Queue8 *>(raw);
    for (std::uint32_t i = 1u; i <= 32u; i++) {
        while (!q->push(i * 3u)) {
            pthread_yield();
        }
    }
    return nullptr;
}

/**
 * @brief Test single-threaded and producer-consumer os::SpscQueue operations.
 */
void test_spsc_queue()
{
    Queue8 q;
    CHECK(q.empty());
    CHECK(!q.full());
    CHECK(q.size() == 0u);

    std::uint32_t v = 0u;
    CHECK(!q.pop(v));

    for (std::uint32_t i = 0u; i < 8u; i++) {
        CHECK(q.push(i));
    }
    CHECK(q.full());
    CHECK(q.size() == 8u);
    CHECK(!q.push(99u));

    for (std::uint32_t i = 0u; i < 8u; i++) {
        CHECK(q.pop(v));
        CHECK(v == i);
    }
    CHECK(q.empty());

    pthread_t tid = 0;
    CHECK(pthread_create(&tid, nullptr, spsc_producer, &q) == 0);
    for (std::uint32_t i = 1u; i <= 32u; i++) {
        while (!q.pop(v)) {
            pthread_yield();
        }
        CHECK(v == i * 3u);
    }
    CHECK(pthread_join(tid, nullptr) == 0);
    CHECK(q.empty());
}

/**
 * @brief Test os::EventFlags construction, set, try_take (all/any), and clear operations.
 */
void test_event_flags()
{
    os::EventFlags ev(0x01u);
    CHECK(ev.get() == 0x01u);
    CHECK(ev.set(0x04u) == 0x05u);
    CHECK(ev.get() == 0x05u);

    std::uint32_t matched = 0u;
    CHECK(!ev.try_take(0x07u, true, &matched));
    CHECK(ev.get() == 0x05u);

    CHECK(ev.try_take(0x03u, false, &matched));
    CHECK(matched == 0x01u);
    CHECK(ev.get() == 0x04u);

    CHECK(ev.set(0x02u) == 0x06u);
    CHECK(ev.try_take(0x06u, true, &matched));
    CHECK(matched == 0x06u);
    CHECK(ev.get() == 0u);

    (void)ev.set(0xF0u);
    CHECK(ev.clear(0x50u) == 0xA0u);
    CHECK(ev.get() == 0xA0u);
}

} /* namespace */

/**
 * @brief Entry point executing all C++23 SDK integration tests.
 * @param argc Unused argument count.
 * @param argv Unused argument vector.
 * @retval 0 All tests passed.
 * @retval 1 One or more CHECK() assertions failed.
 */
int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    test_mutex_and_condvar();
    test_file();
    test_spsc_queue();
    test_event_flags();

    if (g_failures != 0) {
        printf("[test_sdk_cpp] FAILED (%d failure(s))\n", g_failures);
        return 1;
    }
    printf("[test_sdk_cpp] ALL TESTS PASSED\n");
    return 0;
}
