/**
 * @file apps/example/tests/test_sdk_c.c
 * @brief Standalone C SDK integration tests covering SPSC, events, IPC, devices, ioctl, and app hooks.
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/app.h>
#include <sys/device.h>
#include <sys/event.h>
#include <sys/ioctl.h>
#include <sys/ipc.h>
#include <sys/spsc.h>
#include <unistd.h>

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

/* --- Compile-time layout & macro verification --- */

/** @brief Small 8-slot uint32_t SPSC queue type exercising 16-bit index layout. */
SPSC_DEFINE(spsc8_u32_t, uint32_t, 8);
/** @brief Large 65536-byte SPSC queue type exercising 32-bit index layout. */
SPSC_DEFINE(spsc64k_u8_t, uint8_t, 65536);

_Static_assert(sizeof(spsc8_u32_t) == 4u + 8u * sizeof(uint32_t),
               "Small SPSC should use 16-bit head/tail indices");
_Static_assert(sizeof(spsc64k_u8_t) == 8u + 65536u,
               "Large SPSC (>32768) should use 32-bit head/tail indices");
_Static_assert(sizeof(event_flags_t) == 4u, "event_flags_t must be 4 bytes");
_Static_assert(sizeof(event_wait_group_t) == 12u, "event_wait_group_t must be 12 bytes");

/** @brief Test ioctl command numbers validating IOCTL_IO/IOW/IOR/IOWR bit encodings. */
enum {
    DEV_IOCTL_PING = IOCTL_IO('T', 1),            /**< Argument-less ping command. */
    DEV_IOCTL_SET  = IOCTL_IOW('T', 2, uint32_t), /**< Write uint32_t value into device state. */
    DEV_IOCTL_GET  = IOCTL_IOR('T', 3, uint32_t), /**< Read uint32_t value from device state. */
    DEV_IOCTL_SWAP = IOCTL_IOWR('T', 4, uint32_t),/**< Swap uint32_t value with device state. */
};

_Static_assert(IOCTL_DIR(DEV_IOCTL_PING) == IOCTL_DIR_NONE &&
               IOCTL_SIZE(DEV_IOCTL_PING) == 0u &&
               IOCTL_GROUP(DEV_IOCTL_PING) == 'T' &&
               IOCTL_NUM(DEV_IOCTL_PING) == 1u,
               "IOCTL_IO encoding mismatch");
_Static_assert(IOCTL_DIR(DEV_IOCTL_SET) == IOCTL_DIR_WRITE &&
               IOCTL_SIZE(DEV_IOCTL_SET) == sizeof(uint32_t),
               "IOCTL_IOW encoding mismatch");
_Static_assert(IOCTL_DIR(DEV_IOCTL_GET) == IOCTL_DIR_READ &&
               IOCTL_SIZE(DEV_IOCTL_GET) == sizeof(uint32_t),
               "IOCTL_IOR encoding mismatch");
_Static_assert(IOCTL_DIR(DEV_IOCTL_SWAP) == IOCTL_DIR_RW &&
               IOCTL_SIZE(DEV_IOCTL_SWAP) == sizeof(uint32_t),
               "IOCTL_IOWR encoding mismatch");

/* --- Test devices --- */

/** @brief Backing byte buffer for the simple test device. */
static uint8_t g_simple_buf[32];
/** @brief Number of valid bytes stored in g_simple_buf. */
static size_t  g_simple_len = 0u;

/**
 * @brief Read bytes from the simple test device buffer.
 * @param ctx Unused device context pointer.
 * @param buf Destination caller buffer.
 * @param count Maximum number of bytes to copy.
 * @return Number of bytes copied into @p buf.
 */
static long simple_read(void *ctx, void *buf, size_t count)
{
    (void)ctx;
    size_t n = (count < g_simple_len) ? count : g_simple_len;
    if (n > 0u) {
        memcpy(buf, g_simple_buf, n);
    }
    return (long)n;
}

/**
 * @brief Write bytes into the simple test device buffer, replacing prior contents.
 * @param ctx Unused device context pointer.
 * @param buf Source data buffer.
 * @param count Number of bytes requested to write (clamped to buffer capacity).
 * @return Number of bytes stored in g_simple_buf.
 */
static long simple_write(void *ctx, const void *buf, size_t count)
{
    (void)ctx;
    size_t n = (count < sizeof(g_simple_buf)) ? count : sizeof(g_simple_buf);
    if (n > 0u) {
        memcpy(g_simple_buf, buf, n);
    }
    g_simple_len = n;
    return (long)n;
}

DEVICE_DEFINE_SIMPLE("test-simple", simple_read, simple_write);

/** @brief Per-instance context state for the stateful test-dev device. */
typedef struct {
    uint32_t value;    /**< Register value modified by SET/GET/SWAP ioctls. */
    uint32_t pings;    /**< Count of DEV_IOCTL_PING requests handled. */
    int      opens;    /**< Number of dev_open() calls. */
    int      closes;   /**< Number of dev_close() calls. */
    uint8_t  data[16]; /**< Backing buffer for read/write operations. */
    size_t   len;      /**< Current valid byte count in @ref data. */
} test_dev_ctx_t;

/** @brief Global context instance bound to /dev/test-dev. */
static test_dev_ctx_t g_dev_ctx = { 0 };

/**
 * @brief Open handler for /dev/test-dev; increments open counter.
 * @param ctx Pointer to test_dev_ctx_t instance.
 * @param flags Unused open flags.
 * @return 0 on success.
 */
static int dev_open(void *ctx, int flags)
{
    (void)flags;
    test_dev_ctx_t *c = (test_dev_ctx_t *)ctx;
    c->opens++;
    return 0;
}

/**
 * @brief Close handler for /dev/test-dev; increments close counter.
 * @param ctx Pointer to test_dev_ctx_t instance.
 * @return 0 on success.
 */
static int dev_close(void *ctx)
{
    test_dev_ctx_t *c = (test_dev_ctx_t *)ctx;
    c->closes++;
    return 0;
}

/**
 * @brief Read handler for /dev/test-dev.
 * @param ctx Pointer to test_dev_ctx_t instance.
 * @param buf Destination buffer.
 * @param count Maximum bytes to copy.
 * @return Number of bytes copied.
 */
static long dev_read(void *ctx, void *buf, size_t count)
{
    test_dev_ctx_t *c = (test_dev_ctx_t *)ctx;
    size_t n = (count < c->len) ? count : c->len;
    if (n > 0u) {
        memcpy(buf, c->data, n);
    }
    return (long)n;
}

/**
 * @brief Write handler for /dev/test-dev.
 * @param ctx Pointer to test_dev_ctx_t instance.
 * @param buf Source data buffer.
 * @param count Number of bytes to write (clamped to 16 bytes).
 * @return Number of bytes written.
 */
static long dev_write(void *ctx, const void *buf, size_t count)
{
    test_dev_ctx_t *c = (test_dev_ctx_t *)ctx;
    size_t n = (count < sizeof(c->data)) ? count : sizeof(c->data);
    if (n > 0u) {
        memcpy(c->data, buf, n);
    }
    c->len = n;
    return (long)n;
}

/**
 * @brief Ioctl handler for /dev/test-dev supporting PING, SET, GET, and SWAP.
 * @param ctx Pointer to test_dev_ctx_t instance.
 * @param req Encoded ioctl request code.
 * @param arg Optional pointer to uint32_t argument depending on @p req.
 * @retval 0 Command executed successfully.
 * @retval -EINVAL Unsupported @p req command.
 */
static int dev_ioctl(void *ctx, unsigned long req, void *arg)
{
    test_dev_ctx_t *c = (test_dev_ctx_t *)ctx;
    switch (req) {
    case DEV_IOCTL_PING:
        c->pings++;
        return 0;
    case DEV_IOCTL_SET:
        c->value = *(const uint32_t *)arg;
        return 0;
    case DEV_IOCTL_GET:
        *(uint32_t *)arg = c->value;
        return 0;
    case DEV_IOCTL_SWAP: {
        uint32_t prev = c->value;
        c->value = *(uint32_t *)arg;
        *(uint32_t *)arg = prev;
        return 0;
    }
    default:
        return -EINVAL;
    }
}

DEVICE_DEFINE_WITH_OPS("test-dev", &g_dev_ctx,
                       .open  = dev_open,
                       .close = dev_close,
                       .read  = dev_read,
                       .write = dev_write,
                       .ioctl = dev_ioctl);

/* --- Lifecycle hooks & secondary app entries --- */

/** @brief Invocation count for test_on_init(). */
static int      g_init_called    = 0;
/** @brief Invocation count for test_stopped_hook(). */
static int      g_stopped_called = 0;
/** @brief Invocation count for test_on_event(). */
static int      g_event_count    = 0;
/** @brief Most recent event code observed by test_on_event(). */
static uint32_t g_last_event     = 0u;
/** @brief Most recent payload pointer observed by test_on_event(). */
static void    *g_last_ev_data   = NULL;
/** @brief Invocation count for test_on_sleep(). */
static int      g_sleep_called   = 0;
/** @brief Invocation count for test_on_wake(). */
static int      g_wake_called    = 0;
/** @brief Argument count observed by test_cmd_entry(). */
static int      g_cmd_argc       = 0;

/**
 * @brief Application init hook under test; increments g_init_called.
 * @return 0 on success.
 */
static int test_on_init(void)
{
    g_init_called++;
    return 0;
}

/**
 * @brief Primary entry exit hook exercised when test_c_main() returns.
 */
static void test_primary_stop(void)
{
    /* Executed after main returns via __wrap_main */
}

/**
 * @brief Exit hook bound to the "test-stopped" entry; increments g_stopped_called.
 */
static void test_stopped_hook(void)
{
    g_stopped_called++;
}

/**
 * @brief Event hook under test; records event metadata and returns 123 for event 0x55.
 * @param event Broadcast event identifier.
 * @param data Broadcast event payload pointer.
 * @return 123 when @p event == 0x55u, otherwise 0.
 */
static int test_on_event(uint32_t event, void *data)
{
    g_event_count++;
    g_last_event = event;
    g_last_ev_data = data;
    return (event == 0x55u) ? 123 : 0;
}

/**
 * @brief Idle-sleep hook under test; increments g_sleep_called.
 */
static void test_on_sleep(void)
{
    g_sleep_called++;
}

/**
 * @brief Idle-wake hook under test; increments g_wake_called.
 */
static void test_on_wake(void)
{
    g_wake_called++;
}

/**
 * @brief Secondary command entry point used to test app_spawn() argument passing and return codes.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @retval 7 When @p argc >= 2 and @p argv[1] equals "ok".
 * @retval 1 Otherwise.
 */
static int test_cmd_entry(int argc, char **argv)
{
    g_cmd_argc = argc;
    if (argc >= 2 && argv && argv[1] && strcmp(argv[1], "ok") == 0) {
        return 7;
    }
    return 1;
}

/**
 * @brief Secondary command entry point used to verify ENTRY_ON_EXIT hook invocation.
 * @param argc Unused argument count.
 * @param argv Unused argument vector.
 * @return 0 always.
 */
static int test_stopped_entry(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return 0;
}

/* --- SPSC tests --- */

/**
 * @brief Test typed SPSC queue operations, zero-copy slots, reset, and byte-ring wraparound.
 */
static void test_spsc(void)
{
    spsc8_u32_t q = SPSC_INIT;
    CHECK(SPSC_CAPACITY(&q) == 8u);
    CHECK(spsc_empty(&q));
    CHECK(!spsc_full(&q));
    CHECK(spsc_count(&q) == 0u);

    uint32_t val = 0u;
    CHECK(spsc_pop(&q, &val) == -EAGAIN);

    for (uint32_t i = 0u; i < 8u; i++) {
        CHECK(spsc_push(&q, i + 100u) == 0);
    }
    CHECK(spsc_full(&q));
    CHECK(spsc_count(&q) == 8u);
    CHECK(spsc_push(&q, 999u) == -EAGAIN);

    for (uint32_t i = 0u; i < 4u; i++) {
        CHECK(spsc_pop(&q, &val) == 0);
        CHECK(val == i + 100u);
    }
    CHECK(spsc_count(&q) == 4u);

    for (uint32_t i = 0u; i < 4u; i++) {
        CHECK(spsc_push(&q, i + 200u) == 0);
    }
    CHECK(spsc_full(&q));

    for (uint32_t i = 0u; i < 4u; i++) {
        CHECK(spsc_pop(&q, &val) == 0);
        CHECK(val == i + 104u);
    }
    for (uint32_t i = 0u; i < 4u; i++) {
        CHECK(spsc_pop(&q, &val) == 0);
        CHECK(val == i + 200u);
    }
    CHECK(spsc_empty(&q));

    /* Zero-copy write/read slots */
    uint32_t *wp = spsc_write_slot(&q);
    CHECK(wp != NULL);
    *wp = 0xDEADBEEFu;
    spsc_write_commit(&q);
    CHECK(spsc_count(&q) == 1u);

    uint32_t *rp = spsc_read_slot(&q);
    CHECK(rp != NULL && *rp == 0xDEADBEEFu);
    spsc_read_commit(&q);
    CHECK(spsc_read_slot(&q) == NULL);

    CHECK(spsc_push(&q, 1u) == 0);
    spsc_reset(&q);
    CHECK(spsc_empty(&q) && spsc_count(&q) == 0u);

    /* Byte ring spsc_ring_t */
    uint8_t raw[16];
    spsc_ring_t r;
    CHECK(spsc_ring_init(&r, raw, 3u) == -EINVAL);
    CHECK(spsc_ring_init(&r, raw, 1u) == -EINVAL);
    CHECK(spsc_ring_init(&r, NULL, 16u) == -EINVAL);
    CHECK(spsc_ring_init(&r, raw, sizeof(raw)) == 0);
    CHECK(spsc_ring_avail(&r) == 0u);
    CHECK(spsc_ring_free(&r) == 16u);

    CHECK(spsc_ring_write(&r, "0123456789", 10u) == 10u);
    CHECK(spsc_ring_avail(&r) == 10u);
    CHECK(spsc_ring_free(&r) == 6u);

    char out[17];
    memset(out, 0, sizeof(out));
    CHECK(spsc_ring_read(&r, out, 6u) == 6u);
    CHECK(memcmp(out, "012345", 6u) == 0);

    /* Wraparound write (12 bytes across boundary) */
    CHECK(spsc_ring_write(&r, "ABCDEFGHIJKL", 12u) == 12u);
    CHECK(spsc_ring_avail(&r) == 16u);
    CHECK(spsc_ring_free(&r) == 0u);
    CHECK(spsc_ring_write(&r, "X", 1u) == 0u);

    memset(out, 0, sizeof(out));
    CHECK(spsc_ring_read(&r, out, 16u) == 16u);
    CHECK(memcmp(out, "6789ABCDEFGHIJKL", 16u) == 0);
    CHECK(spsc_ring_avail(&r) == 0u);
}

/* --- Event flags & wait group tests --- */

/** @brief Shared argument passed to event_flags_worker() and wait_group_worker(). */
typedef struct {
    event_flags_t      *ev; /**< Target event flags object. */
    event_wait_group_t *wg; /**< Target event wait group object. */
} event_worker_arg_t;

/**
 * @brief Worker thread setting event flags 0x01 and 0x02 across a cooperative yield.
 * @param raw Pointer to event_worker_arg_t.
 * @return NULL always.
 */
static void *event_flags_worker(void *raw)
{
    event_worker_arg_t *a = (event_worker_arg_t *)raw;
    (void)event_flags_set(a->ev, 0x01u);
    pthread_yield();
    (void)event_flags_set(a->ev, 0x02u);
    return NULL;
}

/**
 * @brief Worker thread setting wait-group flags 0x10, 0x01, and 0x02 across yields.
 * @param raw Pointer to event_worker_arg_t.
 * @return NULL always.
 */
static void *wait_group_worker(void *raw)
{
    event_worker_arg_t *a = (event_worker_arg_t *)raw;
    event_wait_group_set(a->wg, 0x10u);
    pthread_yield();
    event_wait_group_set(a->wg, 0x01u);
    pthread_yield();
    event_wait_group_set(a->wg, 0x02u);
    return NULL;
}

/**
 * @brief Test atomic event_flags_t and blocking event_wait_group_t operations.
 */
static void test_events(void)
{
    event_flags_t ev = EVENT_FLAGS_INIT;
    CHECK(event_flags_get(&ev) == 0u);
    CHECK(event_flags_set(&ev, 0x05u) == 0u);
    CHECK(event_flags_get(&ev) == 0x05u);
    CHECK(event_flags_try_take_all(&ev, 0x07u) == 0u);
    CHECK(event_flags_get(&ev) == 0x05u);
    CHECK(event_flags_try_take_any(&ev, 0x03u) == 0x01u);
    CHECK(event_flags_get(&ev) == 0x04u);
    CHECK(event_flags_clear(&ev, 0x04u) == 0x04u);
    CHECK(event_flags_get(&ev) == 0u);

    event_flags_init(&ev);
    event_worker_arg_t arg = { .ev = &ev, .wg = NULL };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setpriority(&attr, 8u);
    pthread_t tid = 0;
    CHECK(pthread_create(&tid, &attr, event_flags_worker, &arg) == 0);
    CHECK(event_flags_wait_all(&ev, 0x03u) == 0x03u);
    CHECK(event_flags_get(&ev) == 0u);
    CHECK(pthread_join(tid, NULL) == 0);

    event_wait_group_t wg = EVENT_WAIT_GROUP_INIT;
    CHECK(event_wait_group_init(&wg) == 0);
    event_wait_group_set(&wg, 0x80u);
    CHECK(event_wait_group_get(&wg) == 0x80u);
    event_wait_group_clear(&wg, 0x80u);
    CHECK(event_wait_group_get(&wg) == 0u);

    arg.wg = &wg;
    CHECK(pthread_create(&tid, NULL, wait_group_worker, &arg) == 0);
    CHECK(event_wait_group_wait_any(&wg, 0x10u) == 0x10u);
    CHECK(event_wait_group_wait_all(&wg, 0x03u) == 0x03u);
    CHECK(pthread_join(tid, NULL) == 0);
    event_wait_group_destroy(&wg);
}

/* --- IPC message channel tests --- */

/** @brief Four-slot lock-free message channel type carrying uint32_t payloads. */
MSG_CHANNEL_DEFINE(test_msg_chan_t, uint32_t, 4);
/** @brief Four-slot condvar-synchronized message channel type carrying uint32_t payloads. */
MSG_COND_CHANNEL_DEFINE(test_cond_chan_t, uint32_t, 4);

/**
 * @brief Producer thread sending 16 sequential multiples of 10 over test_msg_chan_t.
 * @param raw Pointer to test_msg_chan_t.
 * @return NULL always.
 */
static void *ipc_producer(void *raw)
{
    test_msg_chan_t *ch = (test_msg_chan_t *)raw;
    for (uint32_t i = 1u; i <= 16u; i++) {
        msg_send(ch, i * 10u);
    }
    return NULL;
}

/**
 * @brief Producer thread sending 12 sequential messages over test_cond_chan_t.
 * @param raw Pointer to test_cond_chan_t.
 * @return NULL always.
 */
static void *ipc_cond_producer(void *raw)
{
    test_cond_chan_t *ch = (test_cond_chan_t *)raw;
    for (uint32_t i = 1u; i <= 12u; i++) {
        msg_cond_send(ch, i + 100u);
    }
    return NULL;
}

/**
 * @brief Test zero-copy and blocking IPC message channels (lock-free and condvar variants).
 */
static void test_ipc(void)
{
    test_msg_chan_t ch = MSG_CHANNEL_INIT;
    CHECK(MSG_CHANNEL_CAPACITY(&ch) == 4u);
    CHECK(msg_empty(&ch) && !msg_full(&ch) && msg_count(&ch) == 0u);

    uint32_t *slot = msg_begin_send(&ch);
    CHECK(slot != NULL);
    *slot = 77u;
    msg_end_send(&ch);
    CHECK(msg_count(&ch) == 1u);

    uint32_t *rslot = msg_begin_recv(&ch);
    CHECK(rslot != NULL && *rslot == 77u);
    msg_end_recv(&ch);
    CHECK(msg_empty(&ch));

    CHECK(msg_try_send(&ch, 1u) == 0);
    msg_reset(&ch);
    CHECK(msg_empty(&ch) && event_flags_get(&ch.events) == 0u);

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setpriority(&attr, 8u);
    pthread_t tid = 0;
    CHECK(pthread_create(&tid, &attr, ipc_producer, &ch) == 0);
    for (uint32_t i = 1u; i <= 16u; i++) {
        uint32_t v = 0u;
        CHECK(msg_recv(&ch, &v) == 0);
        CHECK(v == i * 10u);
    }
    CHECK(pthread_join(tid, NULL) == 0);

    test_cond_chan_t cch = MSG_COND_CHANNEL_INIT;
    CHECK(msg_cond_init(&cch) == 0);
    CHECK(pthread_create(&tid, NULL, ipc_cond_producer, &cch) == 0);
    for (uint32_t i = 1u; i <= 12u; i++) {
        uint32_t v = 0u;
        CHECK(msg_cond_recv(&cch, &v) == 0);
        CHECK(v == i + 100u);
    }
    CHECK(pthread_join(tid, NULL) == 0);
    msg_cond_destroy(&cch);
}

/* --- Device & ioctl tests --- */

/**
 * @brief Test device discovery, open/read/write/close, and ioctl dispatch on test devices.
 */
static void test_devices(void)
{
    CHECK(device_find("test-simple") != NULL);
    CHECK(device_find("test-dev") != NULL);
    CHECK(device_find("missing-dev") == NULL);

    CHECK(open("/dev/missing-dev", O_RDONLY) == -1);
    CHECK(errno == ENOENT);

    int sfd = open("/dev/test-simple", O_RDWR);
    CHECK(sfd >= 3);
    CHECK(write(sfd, "hello", 5u) == 5);
    char buf[16];
    memset(buf, 0, sizeof(buf));
    CHECK(read(sfd, buf, sizeof(buf)) == 5);
    CHECK(memcmp(buf, "hello", 5u) == 0);
    CHECK(ioctl(sfd, DEV_IOCTL_PING, NULL) == -1);
    CHECK(errno == ENOSYS);
    CHECK(close(sfd) == 0);

    int dfd = open("/dev/test-dev", O_RDWR);
    CHECK(dfd >= 3);
    CHECK(g_dev_ctx.opens == 1);

    uint32_t v = 0x12345678u;
    CHECK(ioctl_call(dfd, DEV_IOCTL_SET, &v) == 0);
    uint32_t out = 0u;
    CHECK(ioctl(dfd, DEV_IOCTL_GET, &out) == 0);
    CHECK(out == 0x12345678u);

    uint32_t swap_v = 0xCAFEBABEu;
    CHECK(ioctl(dfd, DEV_IOCTL_SWAP, &swap_v) == 0);
    CHECK(swap_v == 0x12345678u);
    CHECK(ioctl(dfd, DEV_IOCTL_GET, &out) == 0);
    CHECK(out == 0xCAFEBABEu);

    CHECK(ioctl(dfd, DEV_IOCTL_PING, NULL) == 0);
    CHECK(g_dev_ctx.pings == 1u);

    CHECK(write(dfd, "test", 4u) == 4);
    memset(buf, 0, sizeof(buf));
    CHECK(read(dfd, buf, sizeof(buf)) == 4);
    CHECK(memcmp(buf, "test", 4u) == 0);
    CHECK(close(dfd) == 0);
    CHECK(g_dev_ctx.closes == 1);
}

/* --- App lifecycle, spawn, event, and sleep/wake hook tests --- */

/**
 * @brief Test app discovery, app_spawn(), exit hooks, event broadcast, and sleep/wake hooks.
 */
static void test_apps_and_hooks(void)
{
    CHECK(g_init_called == 1);
    CHECK(app_find("test-c") != NULL);
    CHECK(app_find("test-cmd") != NULL);
    CHECK(app_find("test-stopped") != NULL);

    const app_entry_t *svc = app_find("test-service-meta");
    CHECK(svc != NULL);
    if (svc) {
        CHECK(svc->entry == NULL);
        CHECK(svc->tcb == NULL);
        CHECK(svc->stack == NULL);
        CHECK(svc->stack_size == 0u);
        CHECK((svc->roles & APP_ROLE_SERVICE) != 0u);
    }
    CHECK(app_spawn("test-service-meta", 0, NULL, NULL) == -1);

    const app_entry_t *entries[8];
    CHECK(app_list(entries, 8u) >= 4u);

    const app_entry_t *launchable[8];
    size_t launch_total = app_list_launchable(launchable, 8u);
    CHECK(launch_total >= 1u);
    CHECK(app_list_launchable(NULL, 0u) == launch_total);
    int found_test_c = 0;
    int found_excluded = 0;
    size_t n_check = (launch_total < 8u) ? launch_total : 8u;
    for (size_t i = 0u; i < n_check; i++) {
        if (strcmp(launchable[i]->name, "test-c") == 0) {
            found_test_c = 1;
        }
        if (strcmp(launchable[i]->name, "test-cmd") == 0 ||
            strcmp(launchable[i]->name, "test-stopped") == 0 ||
            strcmp(launchable[i]->name, "test-service-meta") == 0) {
            found_excluded = 1;
        }
    }
    CHECK(found_test_c == 1);
    CHECK(found_excluded == 0);

    pthread_t tid = 0;
    char *cmd_argv[] = { "test-cmd", "ok", NULL };
    CHECK(app_spawn("test-cmd", 2, cmd_argv, &tid) == 0);
    void *ret = NULL;
    CHECK(pthread_join(tid, &ret) == 0);
    CHECK((int)(uintptr_t)ret == 7);
    CHECK(g_cmd_argc == 2);

    CHECK(app_spawn("test-stopped", 0, NULL, &tid) == 0);
    CHECK(pthread_join(tid, NULL) == 0);
    CHECK(g_stopped_called == 1);

    int ev_payload = 99;
    CHECK(app_broadcast_event(0x55u, &ev_payload) == 123);
    CHECK(g_event_count == 1 && g_last_event == 0x55u && g_last_ev_data == &ev_payload);

    usleep(1000u);
    CHECK(g_sleep_called >= 1 && g_wake_called >= 1);
}

/**
 * @brief Primary entry point running all C SDK integration test suites.
 * @param argc Unused argument count.
 * @param argv Unused argument vector.
 * @retval 0 All tests passed.
 * @retval 1 One or more CHECK() assertions failed.
 */
static int test_c_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    test_spsc();
    test_events();
    test_ipc();
    test_devices();
    test_apps_and_hooks();

    if (g_failures != 0) {
        printf("[test_sdk_c] FAILED (%d failure(s))\n", g_failures);
        return 1;
    }
    printf("[test_sdk_c] ALL TESTS PASSED\n");
    return 0;
}

APP_DEFINE("test-c", test_c_main, APP_ROLE_ONESHOT | APP_ROLE_SERVICE | APP_ROLE_APP, 8, DEFAULT_STACK_SIZE);
ENTRY_DEFINE(cmd, "test-cmd", test_cmd_entry, APP_ROLE_COMMAND, 12, DEFAULT_STACK_SIZE);
ENTRY_DEFINE(stopped, "test-stopped", test_stopped_entry, APP_ROLE_COMMAND, 12, DEFAULT_STACK_SIZE);
SERVICE_DEFINE(svc_meta, "test-service-meta", APP_ROLE_SERVICE);

APP_ON_INIT(test_on_init);
APP_ON_EXIT(test_primary_stop);
ENTRY_ON_EXIT(stopped, test_stopped_hook);
APP_ON_EVENT(test_on_event);
APP_ON_SLEEP(test_on_sleep);
APP_ON_WAKE(test_on_wake);
