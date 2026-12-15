/**
 * @file apps/example/tests/test_sdk_cpp.cpp
 * @brief Firmware-linked C++23 SDK integration tests covering RAII wrappers, SpscQueue, and EventFlags.
 */

#include <app.hpp>
#include <cstddef>
#include <cstdint>

extern "C" {
#include <device.h>
#include <stdio.h>
#include <string.h>
}

static_assert(os::is_pow2(2u));
static_assert(os::is_pow2(1024u));
static_assert(!os::is_pow2(0u));
static_assert(!os::is_pow2(3u));
static_assert(!os::is_pow2(6u));

static_assert(os::valid_stack_size(512u));
static_assert(os::valid_stack_size(2048u));
static_assert(!os::valid_stack_size(504u));
static_assert(!os::valid_stack_size(513u));

static_assert(sizeof(os::Mutex) == sizeof(os_mutex_t));
static_assert(!__is_polymorphic(os::Mutex));

static_assert(sizeof(os::MutexGuard) == sizeof(void *));
static_assert(!__is_polymorphic(os::MutexGuard));

static_assert(sizeof(os::CondVar) == sizeof(os_cond_t));
static_assert(!__is_polymorphic(os::CondVar));

static_assert(sizeof(os::File) == sizeof(int));
static_assert(!__is_polymorphic(os::File));

static_assert(sizeof(os::EventFlags) == sizeof(std::uint32_t));
static_assert(!__is_polymorphic(os::EventFlags));

static_assert(os::SpscQueue<std::uint32_t, 8u>::capacity() == 8u);
static_assert(!__is_polymorphic(os::SpscQueue<std::uint32_t, 8u>));

static int g_failures = 0;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            printf("[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                            \
        }                                                            \
    } while (0)

namespace {

constexpr unsigned long CPP_IOCTL_SET = IOCTL_IOW('C', 1, std::uint32_t);
constexpr unsigned long CPP_IOCTL_GET = IOCTL_IOR('C', 2, std::uint32_t);

struct CppDevState {
    std::uint32_t reg = 0u;
    std::uint8_t  buf[16]{};
    std::size_t   len = 0u;
};

CppDevState g_cpp_dev{};

long cpp_dev_read(void *ctx, void *buf, std::size_t count)
{
    auto       *s = static_cast<CppDevState *>(ctx);
    std::size_t n = (count < s->len) ? count : s->len;
    if (n > 0u) {
        memcpy(buf, s->buf, n);
    }
    return static_cast<long>(n);
}

long cpp_dev_write(void *ctx, const void *buf, std::size_t count)
{
    auto       *s = static_cast<CppDevState *>(ctx);
    std::size_t n = (count < sizeof(s->buf)) ? count : sizeof(s->buf);
    if (n > 0u) {
        memcpy(s->buf, buf, n);
    }
    s->len = n;
    return static_cast<long>(n);
}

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
    return -OS_EINVAL;
}

DEVICE_DEFINE_WITH_OPS("cpp-dev", &g_cpp_dev,
                       .open  = nullptr,
                       .close = nullptr,
                       .read  = cpp_dev_read,
                       .write = cpp_dev_write,
                       .ioctl = cpp_dev_ioctl);

struct SyncState {
    os::Mutex   mtx;
    os::CondVar cv;
    int         stage = 0;
};

void *condvar_worker(void *raw)
{
    auto *st = static_cast<SyncState *>(raw);
    {
        os::MutexGuard guard(st->mtx);
        while (st->stage < 1) {
            (void)st->cv.wait(st->mtx);
        }
        st->stage = 2;
        (void)st->cv.broadcast();
    }
    return nullptr;
}

void test_mutex_and_condvar()
{
    os::Mutex mtx;
    CHECK(mtx.try_lock());
    CHECK(!mtx.try_lock());
    CHECK(mtx.unlock() == OS_OK);

    {
        os::MutexGuard guard(mtx);
        CHECK(!mtx.try_lock());
    }
    CHECK(mtx.try_lock());
    CHECK(mtx.unlock() == OS_OK);

    SyncState st;
    task_id_t tid = 0u;
    CHECK(task_create(&tid, nullptr, 0u, 12u, 0u, condvar_worker, &st) == OS_OK);
    task_yield();

    {
        os::MutexGuard guard(st.mtx);
        st.stage = 1;
        CHECK(st.cv.signal() == OS_OK);
        while (st.stage < 2) {
            CHECK(st.cv.wait(st.mtx) == OS_OK);
        }
    }
    CHECK(task_join(tid, nullptr) == OS_OK);
    CHECK(st.stage == 2);
}

void test_file()
{
    os::File missing = os::File::open("/dev/no-such-cpp-dev", IO_RDONLY);
    CHECK(!missing.is_open());
    CHECK(!static_cast<bool>(missing));
    CHECK(missing.fd() < 0);

    os::File f1 = os::File::open("/dev/cpp-dev", IO_RDWR);
    CHECK(f1.is_open());
    CHECK(static_cast<bool>(f1));

    std::uint32_t val = 0xA5A55A5Au;
    CHECK(f1.ioctl(CPP_IOCTL_SET, &val) == 0);
    std::uint32_t out = 0u;
    CHECK(f1.ioctl(CPP_IOCTL_GET, &out) == 0);
    CHECK(out == 0xA5A55A5Au);

    CHECK(f1.write("cpp23", 5u) == 5);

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
    CHECK(f4.close() == OS_OK);
    CHECK(!f4.is_open());
}

using Queue8 = os::SpscQueue<std::uint32_t, 8u>;

void *spsc_producer(void *raw)
{
    auto *q = static_cast<Queue8 *>(raw);
    for (std::uint32_t i = 1u; i <= 32u; i++) {
        while (!q->push(i * 3u)) {
            task_yield();
        }
    }
    return nullptr;
}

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

    task_id_t tid = 0u;
    CHECK(task_create(&tid, nullptr, 0u, 8u, 0u, spsc_producer, &q) == OS_OK);
    for (std::uint32_t i = 1u; i <= 32u; i++) {
        while (!q.pop(v)) {
            task_yield();
        }
        CHECK(v == i * 3u);
    }
    CHECK(task_join(tid, nullptr) == OS_OK);
    CHECK(q.empty());
}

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

int test_cpp_main(int argc, char **argv)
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

} /* namespace */

ENTRY_DEFINE(cpp_test, "test-cpp", test_cpp_main, APP_ROLE_ONESHOT | APP_ROLE_APP, 8, DEFAULT_STACK_SIZE);
