/**
 * @file apps/example/tests/test_sdk_c.c
 * @brief Firmware-linked C SDK integration tests covering SPSC, events, IPC, devices, ioctl, and hooks.
 */

#include <app.h>
#include <device.h>
#include <event.h>
#include <io.h>
#include <ioctl.h>
#include <ipc.h>
#include <spsc.h>
#include <status.h>
#include <stdio.h>
#include <string.h>
#include <sync.h>
#include <task.h>

static int g_failures = 0;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            printf("[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                            \
        }                                                            \
    } while (0)

SPSC_DEFINE(spsc8_u32_t, uint32_t, 8);
SPSC_DEFINE(spsc64k_u8_t, uint8_t, 65536);

_Static_assert(sizeof(spsc8_u32_t) == 4u + 8u * sizeof(uint32_t),
               "Small SPSC should use 16-bit head/tail indices");
_Static_assert(sizeof(spsc64k_u8_t) == 8u + 65536u,
               "Large SPSC (>32768) should use 32-bit head/tail indices");
_Static_assert(sizeof(event_flags_t) == 4u, "event_flags_t must be 4 bytes");

enum {
    DEV_IOCTL_PING = IOCTL_IO('T', 1),
    DEV_IOCTL_SET  = IOCTL_IOW('T', 2, uint32_t),
    DEV_IOCTL_GET  = IOCTL_IOR('T', 3, uint32_t),
    DEV_IOCTL_SWAP = IOCTL_IOWR('T', 4, uint32_t),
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

static uint8_t g_simple_buf[32];
static size_t  g_simple_len = 0u;

static long simple_read(void *ctx, void *buf, size_t count)
{
    (void)ctx;
    size_t n = (count < g_simple_len) ? count : g_simple_len;
    if (n > 0u) {
        memcpy(buf, g_simple_buf, n);
    }
    return (long)n;
}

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

typedef struct {
    uint32_t value;
    uint32_t pings;
    int      opens;
    int      closes;
    uint8_t  data[16];
    size_t   len;
} test_dev_ctx_t;

static test_dev_ctx_t g_dev_ctx = { 0 };

static int dev_open(void *ctx, int flags)
{
    (void)flags;
    test_dev_ctx_t *c = (test_dev_ctx_t *)ctx;
    c->opens++;
    return 0;
}

static int dev_close(void *ctx)
{
    test_dev_ctx_t *c = (test_dev_ctx_t *)ctx;
    c->closes++;
    return 0;
}

static long dev_read(void *ctx, void *buf, size_t count)
{
    test_dev_ctx_t *c = (test_dev_ctx_t *)ctx;
    size_t          n = (count < c->len) ? count : c->len;
    if (n > 0u) {
        memcpy(buf, c->data, n);
    }
    return (long)n;
}

static long dev_write(void *ctx, const void *buf, size_t count)
{
    test_dev_ctx_t *c = (test_dev_ctx_t *)ctx;
    size_t          n = (count < sizeof(c->data)) ? count : sizeof(c->data);
    if (n > 0u) {
        memcpy(c->data, buf, n);
    }
    c->len = n;
    return (long)n;
}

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
        uint32_t prev    = c->value;
        c->value         = *(uint32_t *)arg;
        *(uint32_t *)arg = prev;
        return 0;
    }
    default:
        return -OS_EINVAL;
    }
}

DEVICE_DEFINE_WITH_OPS("test-dev", &g_dev_ctx,
                       .open  = dev_open,
                       .close = dev_close,
                       .read  = dev_read,
                       .write = dev_write,
                       .ioctl = dev_ioctl);

static int      g_init_called    = 0;
static int      g_stopped_called = 0;
static int      g_event_count    = 0;
static uint32_t g_last_event     = 0u;
static void    *g_last_ev_data   = NULL;
static int      g_sleep_called   = 0;
static int      g_wake_called    = 0;
static int      g_cmd_argc       = 0;

static int test_on_init(void)
{
    g_init_called++;
    return 0;
}

static void test_primary_stop(void)
{
}

static void test_stopped_hook(void)
{
    g_stopped_called++;
}

static int test_on_event(uint32_t event, void *data)
{
    g_event_count++;
    g_last_event   = event;
    g_last_ev_data = data;
    return (event == 0x55u) ? 123 : 0;
}

static void test_on_sleep(void)
{
    g_sleep_called++;
}

static void test_on_wake(void)
{
    g_wake_called++;
}

static int test_cmd_entry(int argc, char **argv)
{
    g_cmd_argc = argc;
    if (argc >= 2 && argv && argv[1] && strcmp(argv[1], "ok") == 0) {
        return 7;
    }
    return 1;
}

static int test_stopped_entry(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return 0;
}

static void test_spsc(void)
{
    spsc8_u32_t q = SPSC_INIT;
    CHECK(SPSC_CAPACITY(&q) == 8u);
    CHECK(spsc_empty(&q));
    CHECK(!spsc_full(&q));
    CHECK(spsc_count(&q) == 0u);

    uint32_t val = 0u;
    CHECK(spsc_pop(&q, &val) == -OS_EAGAIN);

    for (uint32_t i = 0u; i < 8u; i++) {
        CHECK(spsc_push(&q, i + 100u) == 0);
    }
    CHECK(spsc_full(&q));
    CHECK(spsc_count(&q) == 8u);
    CHECK(spsc_push(&q, 999u) == -OS_EAGAIN);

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

    uint8_t     raw[16];
    spsc_ring_t r;
    CHECK(spsc_ring_init(&r, raw, 3u) == -OS_EINVAL);
    CHECK(spsc_ring_init(&r, raw, 1u) == -OS_EINVAL);
    CHECK(spsc_ring_init(&r, NULL, 16u) == -OS_EINVAL);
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

    CHECK(spsc_ring_write(&r, "ABCDEFGHIJKL", 12u) == 12u);
    CHECK(spsc_ring_avail(&r) == 16u);
    CHECK(spsc_ring_free(&r) == 0u);
    CHECK(spsc_ring_write(&r, "X", 1u) == 0u);

    memset(out, 0, sizeof(out));
    CHECK(spsc_ring_read(&r, out, 16u) == 16u);
    CHECK(memcmp(out, "6789ABCDEFGHIJKL", 16u) == 0);
    CHECK(spsc_ring_avail(&r) == 0u);
}

typedef struct {
    event_flags_t      *ev;
    event_wait_group_t *wg;
} event_worker_arg_t;

static void *event_flags_worker(void *raw)
{
    event_worker_arg_t *a = (event_worker_arg_t *)raw;
    (void)event_flags_set(a->ev, 0x01u);
    task_yield();
    (void)event_flags_set(a->ev, 0x02u);
    return NULL;
}

static void *wait_group_worker(void *raw)
{
    event_worker_arg_t *a = (event_worker_arg_t *)raw;
    event_wait_group_set(a->wg, 0x10u);
    task_yield();
    event_wait_group_set(a->wg, 0x01u);
    task_yield();
    event_wait_group_set(a->wg, 0x02u);
    return NULL;
}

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
    task_id_t          tid = 0u;
    CHECK(task_create(&tid, NULL, 0u, 8u, 0u, event_flags_worker, &arg) == OS_OK);
    CHECK(event_flags_wait_all(&ev, 0x03u) == 0x03u);
    CHECK(event_flags_get(&ev) == 0u);
    CHECK(task_join(tid, NULL) == OS_OK);

    event_wait_group_t wg = EVENT_WAIT_GROUP_INIT;
    CHECK(event_wait_group_init(&wg) == OS_OK);
    event_wait_group_set(&wg, 0x80u);
    CHECK(event_wait_group_get(&wg) == 0x80u);
    event_wait_group_clear(&wg, 0x80u);
    CHECK(event_wait_group_get(&wg) == 0u);

    arg.wg = &wg;
    CHECK(task_create(&tid, NULL, 0u, 12u, 0u, wait_group_worker, &arg) == OS_OK);
    CHECK(event_wait_group_wait_any(&wg, 0x10u) == 0x10u);
    CHECK(event_wait_group_wait_all(&wg, 0x03u) == 0x03u);
    CHECK(task_join(tid, NULL) == OS_OK);
    event_wait_group_destroy(&wg);
}

MSG_CHANNEL_DEFINE(test_msg_chan_t, uint32_t, 4);
MSG_COND_CHANNEL_DEFINE(test_cond_chan_t, uint32_t, 4);

static void *ipc_producer(void *raw)
{
    test_msg_chan_t *ch = (test_msg_chan_t *)raw;
    for (uint32_t i = 1u; i <= 16u; i++) {
        msg_send(ch, i * 10u);
    }
    return NULL;
}

static void *ipc_cond_producer(void *raw)
{
    test_cond_chan_t *ch = (test_cond_chan_t *)raw;
    for (uint32_t i = 1u; i <= 12u; i++) {
        msg_cond_send(ch, i + 100u);
    }
    return NULL;
}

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

    task_id_t tid = 0u;
    CHECK(task_create(&tid, NULL, 0u, 8u, 0u, ipc_producer, &ch) == OS_OK);
    for (uint32_t i = 1u; i <= 16u; i++) {
        uint32_t v = 0u;
        CHECK(msg_recv(&ch, &v) == 0);
        CHECK(v == i * 10u);
    }
    CHECK(task_join(tid, NULL) == OS_OK);

    test_cond_chan_t cch = MSG_COND_CHANNEL_INIT;
    CHECK(msg_cond_init(&cch) == OS_OK);
    CHECK(task_create(&tid, NULL, 0u, 12u, 0u, ipc_cond_producer, &cch) == OS_OK);
    for (uint32_t i = 1u; i <= 12u; i++) {
        uint32_t v = 0u;
        CHECK(msg_cond_recv(&cch, &v) == 0);
        CHECK(v == i + 100u);
    }
    CHECK(task_join(tid, NULL) == OS_OK);
    msg_cond_destroy(&cch);
}

static void test_devices(void)
{
    CHECK(device_find("test-simple") != NULL);
    CHECK(device_find("test-dev") != NULL);
    CHECK(device_find("missing-dev") == NULL);

    CHECK(io_open("/dev/missing-dev", IO_RDONLY) == -OS_ENOENT);
    CHECK(io_read(99, NULL, 0u) == -OS_EBADF);

    int sfd = io_open("/dev/test-simple", IO_RDWR);
    CHECK(sfd >= 3);
    CHECK(io_write(sfd, "hello", 5u) == 5);
    char buf[16];
    memset(buf, 0, sizeof(buf));
    CHECK(io_read(sfd, buf, sizeof(buf)) == 5);
    CHECK(memcmp(buf, "hello", 5u) == 0);
    CHECK(io_ioctl(sfd, DEV_IOCTL_PING, NULL) == -OS_ENOSYS);
    CHECK(io_close(sfd) == OS_OK);

    int dfd = io_open("/dev/test-dev", IO_RDWR);
    CHECK(dfd >= 3);
    CHECK(g_dev_ctx.opens == 1);

    uint32_t v = 0x12345678u;
    CHECK(io_ioctl(dfd, DEV_IOCTL_SET, &v) == 0);
    uint32_t out = 0u;
    CHECK(io_ioctl(dfd, DEV_IOCTL_GET, &out) == 0);
    CHECK(out == 0x12345678u);

    uint32_t swap_v = 0xCAFEBABEu;
    CHECK(io_ioctl(dfd, DEV_IOCTL_SWAP, &swap_v) == 0);
    CHECK(swap_v == 0x12345678u);
    CHECK(io_ioctl(dfd, DEV_IOCTL_GET, &out) == 0);
    CHECK(out == 0xCAFEBABEu);

    CHECK(io_ioctl(dfd, DEV_IOCTL_PING, NULL) == 0);
    CHECK(g_dev_ctx.pings == 1u);

    CHECK(io_write(dfd, "test", 4u) == 4);
    memset(buf, 0, sizeof(buf));
    CHECK(io_read(dfd, buf, sizeof(buf)) == 4);
    CHECK(memcmp(buf, "test", 4u) == 0);
    CHECK(io_close(dfd) == OS_OK);
    CHECK(g_dev_ctx.closes == 1);
}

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
    CHECK(app_spawn("test-service-meta", 0, NULL, NULL) == -OS_ENOENT);

    const app_entry_t *entries[8];
    CHECK(app_list(entries, 8u) >= 4u);

    const app_entry_t *launchable[8];
    size_t launch_total = app_list_launchable(launchable, 8u);
    CHECK(launch_total >= 1u);
    CHECK(app_list_launchable(NULL, 0u) == launch_total);
    int    found_test_c   = 0;
    int    found_excluded = 0;
    size_t n_check        = (launch_total < 8u) ? launch_total : 8u;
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

    task_id_t tid        = 0u;
    char     *cmd_argv[] = { "test-cmd", "ok", NULL };
    CHECK(app_spawn("test-cmd", 2, cmd_argv, &tid) == OS_OK);
    void *ret = NULL;
    CHECK(task_join(tid, &ret) == OS_OK);
    CHECK((int)(uintptr_t)ret == 7);
    CHECK(g_cmd_argc == 2);

    CHECK(app_spawn("test-stopped", 0, NULL, &tid) == OS_OK);
    CHECK(task_join(tid, NULL) == OS_OK);
    CHECK(g_stopped_called == 1);

    int ev_payload = 99;
    CHECK(app_broadcast_event(0x55u, &ev_payload) == 123);
    CHECK(g_event_count == 1 && g_last_event == 0x55u && g_last_ev_data == &ev_payload);

    CHECK(task_sleep_ms(20u) == OS_OK);
    CHECK(g_sleep_called >= 1 && g_wake_called >= 1);
}

static os_mutex_t g_bss_mutex;
static os_cond_t  g_bss_cond;
static os_mutex_t g_public_sync_mutex = OS_MUTEX_INITIALIZER;
static os_cond_t  g_public_sync_cond = OS_COND_INITIALIZER;
static int         g_public_sync_ready;
static int         g_public_sync_wait_result;
static int         g_public_sync_timeout_result;

/** @brief Tests contended public mutex acquisition and condition-variable signaling. */
static void *public_sync_waiter(void *arg)
{
    (void)arg;
    CHECK(os_mutex_lock(&g_public_sync_mutex) == OS_OK);
    while (!g_public_sync_ready) {
        g_public_sync_wait_result = os_cond_wait_timeout_us(&g_public_sync_cond,
                                                            &g_public_sync_mutex, 100000u);
        if (g_public_sync_wait_result != OS_OK) {
            break;
        }
    }
    CHECK(os_mutex_unlock(&g_public_sync_mutex) == OS_OK);
    return NULL;
}

/** @brief Tests public condition-variable timeout and mutex reacquisition. */
static void *public_sync_timeout_waiter(void *arg)
{
    (void)arg;
    CHECK(os_mutex_lock(&g_public_sync_mutex) == OS_OK);
    g_public_sync_timeout_result = os_cond_wait_timeout_us(&g_public_sync_cond,
                                                          &g_public_sync_mutex, 5000u);
    CHECK(os_mutex_unlock(&g_public_sync_mutex) == OS_OK);
    return NULL;
}

static void test_sync_and_guards(void)
{
    static os_mutex_t macro_mtx = OS_MUTEX_INITIALIZER;
    static os_cond_t  macro_cnd = OS_COND_INITIALIZER;

    /* Both .bss zero-init and OS_*_INITIALIZER work without explicit *_init(). */
    CHECK(os_mutex_unlock(&g_bss_mutex) == OS_EPERM);
    CHECK(os_mutex_trylock(&g_bss_mutex) == OS_OK);
    CHECK(os_mutex_trylock(&g_bss_mutex) == OS_EBUSY);
    CHECK(os_mutex_unlock(&g_bss_mutex) == OS_OK);
    CHECK(os_mutex_destroy(&g_bss_mutex) == OS_OK);

    CHECK(os_mutex_lock(&macro_mtx) == OS_OK);
    CHECK(os_mutex_unlock(&macro_mtx) == OS_OK);
    CHECK(os_cond_signal(&g_bss_cond) == OS_OK);
    CHECK(os_cond_broadcast(&macro_cnd) == OS_OK);
    CHECK(os_cond_destroy(&g_bss_cond) == OS_OK);
    CHECK(os_cond_destroy(&macro_cnd) == OS_OK);

    task_id_t sync_tid = 0u;
    g_public_sync_ready = 0;
    g_public_sync_wait_result = -1;
    CHECK(task_create(&sync_tid, NULL, 0u, 4u, 0u, public_sync_waiter, NULL) == OS_OK);
    CHECK(os_mutex_lock(&g_public_sync_mutex) == OS_OK);
    g_public_sync_ready = 1;
    CHECK(os_cond_signal(&g_public_sync_cond) == OS_OK);
    CHECK(os_mutex_unlock(&g_public_sync_mutex) == OS_OK);
    CHECK(task_join(sync_tid, NULL) == OS_OK);
    CHECK(g_public_sync_wait_result == OS_OK);

    g_public_sync_timeout_result = -1;
    CHECK(task_create(&sync_tid, NULL, 0u, 4u, 0u,
                      public_sync_timeout_waiter, NULL) == OS_OK);
    CHECK(task_join(sync_tid, NULL) == OS_OK);
    CHECK(g_public_sync_timeout_result == OS_ETIMEDOUT);

    /* Public Category A boundary checks remain enforced in release builds. */
    CHECK(os_mutex_init(NULL) == OS_EINVAL);
    CHECK(os_mutex_destroy(NULL) == OS_EINVAL);
    CHECK(os_mutex_lock(NULL) == OS_EINVAL);
    CHECK(os_mutex_trylock(NULL) == OS_EINVAL);
    CHECK(os_mutex_unlock(NULL) == OS_EINVAL);
    CHECK(os_cond_init(NULL) == OS_EINVAL);
    CHECK(os_cond_destroy(NULL) == OS_EINVAL);
    CHECK(os_cond_wait(NULL, &macro_mtx) == OS_EINVAL);
    CHECK(os_cond_wait(&macro_cnd, NULL) == OS_EINVAL);
    CHECK(os_cond_wait_timeout_us(NULL, &macro_mtx, 1u) == OS_EINVAL);
    CHECK(os_cond_signal(NULL) == OS_EINVAL);
    CHECK(os_cond_broadcast(NULL) == OS_EINVAL);
}

static int test_c_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    test_spsc();
    test_sync_and_guards();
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
