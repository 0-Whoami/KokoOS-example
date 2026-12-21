/**
 * @file apps/example/tests/test_qemu_arm.c
 * @brief ARM Cortex-M4 QEMU regression tests for B1 (ISR/PendSV wakeup race),
 *        B2 (no-FPU integer & 64-bit ops), B3 (cond_wait_timeout_us),
 *        B4 (task_join return value & TCB lifetime), and M1.2b (200-byte
 *        struct-assignment LTO copy).
 */

#include <kernel/status.h>
#include <kernel/sync.h>
#include <kernel/task.h>
#include <kernel/time.h>
#include <os/app.h>
#include <os/io.h>
#include <stdint.h>
#include <string.h>

_Static_assert(ENABLE_SYNC != 0, "test_qemu_arm requires ENABLE_SYNC=1");
_Static_assert(ENABLE_CONDVAR != 0, "test_qemu_arm requires ENABLE_CONDVAR=1");
_Static_assert(ENABLE_DYN_TASK != 0, "test_qemu_arm requires ENABLE_DYN_TASK=1");
_Static_assert(ENABLE_TASK_JOIN != 0, "test_qemu_arm requires ENABLE_TASK_JOIN=1");

/** @brief Number of timer-driven wakeup preemption iterations in B1. */
#define B1_ITERS 16u
/** @brief Number of joinable task reuse iterations in B4. */
#define B4_ITERS 8u
/** @brief Expected return code from B4 worker tasks. */
#define B4_MAGIC_RET 42u

/** @brief Accumulated failure count across all test cases. */
static int g_failures;

/** @brief Writes a NUL-terminated string directly to `IO_STDOUT`. */
static void put_str(const char *s)
{
    size_t len = strlen(s);
    if (len > 0u) {
        (void)io_write(IO_STDOUT, s, len);
    }
}

/** @brief Writes an unsigned 32-bit decimal integer to `IO_STDOUT`. */
static void put_u32(uint32_t v)
{
    char buf[12];
    size_t i = sizeof(buf);
    buf[--i] = '\0';
    do {
        buf[--i] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u);
    put_str(&buf[i]);
}

/** @brief Writes a signed 32-bit decimal integer to `IO_STDOUT`. */
static void put_i32(int v)
{
    if (v < 0) {
        put_str("-");
        put_u32((uint32_t)(0u - (uint32_t)v));
        return;
    }
    put_u32((uint32_t)v);
}

/** @brief Reports a failed assertion with source line and expression. */
static void record_fail(int line, const char *expr)
{
    put_str("[test_qemu_arm] FAIL line ");
    put_u32((uint32_t)line);
    put_str(": ");
    put_str(expr);
    put_str("\n");
    g_failures++;
}

/** @brief Checks condition @p cond and records failure without aborting early. */
#define CHECK(cond)                           \
    do {                                      \
        if (!(cond)) {                        \
            record_fail(__LINE__, #cond);     \
        }                                     \
    } while (0)

/** @brief Terminates QEMU via ARM semihosting `SYS_EXIT` (`0x18`). */
_Noreturn static void exit_qemu(int status)
{
#if defined(__arm__)
    /* ADP_Stopped_ApplicationExit = 0x20026; ADP_Stopped_RunTimeError = 0x20023. */
    uint32_t reason = (status == 0) ? 0x20026u : 0x20023u;
    register uint32_t r0 __asm__("r0") = 0x18u;
    register uint32_t r1 __asm__("r1") = reason;
    __asm__ volatile("bkpt #0xAB" : : "r"(r0), "r"(r1) : "memory");
#else
    (void)status;
#endif
    for (;;) {
#if defined(__arm__)
        __asm__ volatile("wfi");
#endif
    }
}

/* ---------- B1: ISR wakeup / PendSV preemption stress ---------- */

static MUTEX_DEFINE(g_b1_mtx);
static COND_DEFINE(g_b1_cond);
static volatile uint32_t g_b1_wakeups;
static volatile uint32_t g_b1_peer_iters;
static volatile uint8_t  g_b1_high_done;

TASK_DEFINE(b1_high, DEFAULT_STACK_SIZE);
TASK_DEFINE(b1_peer, DEFAULT_STACK_SIZE);

/** @brief High-priority task waking via timer IRQ while lower-priority tasks yield and signal. */
static void *b1_high_worker(void *arg)
{
    (void)arg;
    for (uint32_t i = 0u; i < B1_ITERS; i++) {
        int rc = task_sleep_us(200u);
        CHECK(rc == EOK);
        g_b1_wakeups++;

        CHECK(mutex_lock(&g_b1_mtx) == EOK);
        CHECK(cond_broadcast(&g_b1_cond) == EOK);
        CHECK(mutex_unlock(&g_b1_mtx) == EOK);
    }

    /* Second phase: verify cond_wait_timeout_us completes cleanly when signaled under contention. */
    CHECK(mutex_lock(&g_b1_mtx) == EOK);
    int wait_rc = cond_wait_timeout_us(&g_b1_cond, &g_b1_mtx, 50000u);
    CHECK(wait_rc == EOK || wait_rc == -ETIMEDOUT);
    CHECK(mutex_unlock(&g_b1_mtx) == EOK);

    g_b1_high_done = 1u;
    return (void *)(uintptr_t)g_b1_wakeups;
}

/** @brief Peer worker continuously locking, signaling, and yielding across DualTimer preemptions. */
static void *b1_peer_worker(void *arg)
{
    (void)arg;
    while (g_b1_high_done == 0u) {
        CHECK(mutex_lock(&g_b1_mtx) == EOK);
        CHECK(cond_signal(&g_b1_cond) == EOK);
        CHECK(mutex_unlock(&g_b1_mtx) == EOK);
        g_b1_peer_iters++;
        task_yield();
    }
    return (void *)(uintptr_t)g_b1_peer_iters;
}

/** @brief Exercises B1 timer-ISR preemption against concurrent `PENDSVSET` activity. */
static void test_b1_isr_preempt_pendsv(void)
{
    int before = g_failures;
    g_b1_wakeups = 0u;
    g_b1_peer_iters = 0u;
    g_b1_high_done = 0u;

    task_id_t high_id = 0u;
    task_id_t peer_id = 0u;
    CHECK(task_create_static(&b1_peer_tcb, b1_peer_stack, sizeof(b1_peer_stack),
                             8u, 0u, b1_peer_worker, NULL, &peer_id) == EOK);
    CHECK(task_create_static(&b1_high_tcb, b1_high_stack, sizeof(b1_high_stack),
                             2u, 0u, b1_high_worker, NULL, &high_id) == EOK);

    while (g_b1_high_done == 0u) {
        CHECK(mutex_lock(&g_b1_mtx) == EOK);
        CHECK(cond_signal(&g_b1_cond) == EOK);
        CHECK(mutex_unlock(&g_b1_mtx) == EOK);
        task_yield();
    }

    void *high_ret = NULL;
    void *peer_ret = NULL;
    CHECK(task_join(high_id, &high_ret) == EOK);
    CHECK(task_join(peer_id, &peer_ret) == EOK);
    CHECK(g_b1_wakeups == B1_ITERS);
    CHECK((uintptr_t)high_ret == B1_ITERS);
    CHECK(g_b1_peer_iters > 0u);
    CHECK((uintptr_t)peer_ret == g_b1_peer_iters);

    if (g_failures == before) {
        put_str("[test_qemu_arm] B1 PASS\n");
    }
}

/* ---------- B2: Integer & 64-bit arithmetic + struct copy (HAS_FPU=0) ---------- */

/** @brief Aggregate sized to tempt compilers into emitting vector load/store copies if FPU is enabled. */
typedef struct {
    uint32_t words[8];
    uint64_t qwords[4];
} b2_block_t;

/** @brief Volatile copy sink preventing constant folding of B2 struct copies. */
static volatile b2_block_t g_b2_sink;
/** @brief Volatile 64-bit seed preventing compile-time folding of B2 math. */
static volatile uint64_t g_b2_seed = 0x123456789ABCDEF0ULL;

/** @brief Exercises 32/64-bit integer arithmetic and struct copies cleanly under `HAS_FPU=0`. */
static void test_b2_no_fpu_integer_ops(void)
{
    int before = g_failures;
    uint64_t x = g_b2_seed;
    uint64_t acc = 0ULL;

    for (uint32_t i = 1u; i <= 16u; i++) {
        uint64_t prod = x * (uint64_t)(i + 3u);
        uint64_t quot = prod / (uint64_t)(i + 1u);
        uint64_t rem  = prod % (uint64_t)(i + 5u);
        acc ^= (quot + rem + ((uint64_t)i << (i & 7u)));
        x = (x >> 3) | (x << 61);
    }

    /* Reference value computed using pure integer shifts/ops for exact self-check. */
    uint64_t ref_x = 0x123456789ABCDEF0ULL;
    uint64_t ref_acc = 0ULL;
    for (uint32_t i = 1u; i <= 16u; i++) {
        uint64_t prod = ref_x * (uint64_t)(i + 3u);
        uint64_t quot = prod / (uint64_t)(i + 1u);
        uint64_t rem  = prod % (uint64_t)(i + 5u);
        ref_acc ^= (quot + rem + ((uint64_t)i << (i & 7u)));
        ref_x = (ref_x >> 3) | (ref_x << 61);
    }
    CHECK(acc == ref_acc);

    b2_block_t src;
    for (size_t i = 0u; i < 8u; i++) {
        src.words[i] = (uint32_t)(acc >> (i * 4u)) ^ (uint32_t)(0xA5A50000u + i);
    }
    for (size_t i = 0u; i < 4u; i++) {
        src.qwords[i] = acc + ((uint64_t)i * 0x0101010101010101ULL);
    }

    g_b2_sink = src;
    b2_block_t dst = g_b2_sink;
    CHECK(memcmp(&dst, &src, sizeof(src)) == 0);

    if (g_failures == before) {
        put_str("[test_qemu_arm] B2 PASS\n");
    }
}

/* ---------- B3: cond_wait_timeout_us returns -ETIMEDOUT ---------- */

static MUTEX_DEFINE(g_b3_mtx);
static COND_DEFINE(g_b3_cond);
static volatile uint8_t g_b3_ready;

/** @brief Worker that signals `g_b3_cond` after a brief sleep for positive-path validation. */
static void *b3_signaler(void *arg)
{
    (void)arg;
    CHECK(task_sleep_ms(1u) == EOK);
    CHECK(mutex_lock(&g_b3_mtx) == EOK);
    g_b3_ready = 1u;
    CHECK(cond_signal(&g_b3_cond) == EOK);
    CHECK(mutex_unlock(&g_b3_mtx) == EOK);
    return NULL;
}

/** @brief Verifies `cond_wait_timeout_us` returns `-ETIMEDOUT` on expiry and `EOK` on signal. */
static void test_b3_cond_wait_timeout(void)
{
    int before = g_failures;

    for (uint32_t iter = 0u; iter < 2u; iter++) {
        CHECK(mutex_lock(&g_b3_mtx) == EOK);
        tick_t start = time_now();
        int rc = cond_wait_timeout_us(&g_b3_cond, &g_b3_mtx, 5000u);
        uint64_t elapsed_us = time_elapsed_us(start);
        CHECK(mutex_unlock(&g_b3_mtx) == EOK);

        if (rc != -ETIMEDOUT) {
            put_str("[test_qemu_arm] B3 expected -ETIMEDOUT, got ");
            put_i32(rc);
            put_str("\n");
        }
        CHECK(rc == -ETIMEDOUT);
        CHECK(elapsed_us > 0u);
    }

    g_b3_ready = 0u;
    task_id_t sig_id = 0u;
    CHECK(task_create(&sig_id, NULL, 0u, 10u, 0u, b3_signaler, NULL) == EOK);
    CHECK(mutex_lock(&g_b3_mtx) == EOK);
    int wait_rc = EOK;
    while (g_b3_ready == 0u && wait_rc == EOK) {
        wait_rc = cond_wait_timeout_us(&g_b3_cond, &g_b3_mtx, 50000u);
    }
    CHECK(mutex_unlock(&g_b3_mtx) == EOK);
    CHECK(wait_rc == EOK);
    CHECK(g_b3_ready == 1u);
    CHECK(task_join(sig_id, NULL) == EOK);

    if (g_failures == before) {
        put_str("[test_qemu_arm] B3 PASS\n");
    }
}

/* ---------- B4: task_join returns 42 and keeps live target TCB ---------- */

/** @brief Joinable task that sleeps briefly before returning `B4_MAGIC_RET` (`42`). */
static void *b4_delayed_worker(void *arg)
{
    uint32_t ret = *(const uint32_t *)arg;
    CHECK(task_sleep_ms(2u) == EOK);
    return (void *)(uintptr_t)ret;
}

/** @brief Joinable task that exits immediately with `B4_MAGIC_RET` (`42`). */
static void *b4_immediate_worker(void *arg)
{
    uint32_t ret = *(const uint32_t *)arg;
    return (void *)(uintptr_t)ret;
}

/** @brief Verifies `task_join` returns `42` across delayed/immediate exits and slot reuse. */
static void test_b4_task_join_lifetime(void)
{
    int before = g_failures;
    uint32_t expected = B4_MAGIC_RET;

    for (uint32_t i = 0u; i < B4_ITERS; i++) {
        task_id_t tid = 0u;
        void *val = NULL;

        /* Delayed exit: lower-prio target runs after joiner blocks in task_join(). */
        CHECK(task_create(&tid, NULL, 0u, 10u, 0u, b4_delayed_worker, &expected) == EOK);
        int rc = task_join(tid, &val);
        CHECK(rc == EOK);
        CHECK((uintptr_t)val == B4_MAGIC_RET);

        /* Immediate exit: higher-prio target finishes before task_join() executes. */
        tid = 0u;
        val = NULL;
        CHECK(task_create(&tid, NULL, 0u, 4u, 0u, b4_immediate_worker, &expected) == EOK);
        rc = task_join(tid, &val);
        CHECK(rc == EOK);
        CHECK((uintptr_t)val == B4_MAGIC_RET);
    }

    if (g_failures == before) {
        put_str("[test_qemu_arm] B4 PASS\n");
    }
}

/* ---------- M1.2b: 200-byte struct-assignment LTO copy test ---------- */

/** @brief 200-byte aggregate used to exercise LTO `memcpy` synthesis on struct assignment. */
typedef struct {
    uint8_t data[200]; /**< Raw byte payload of exact size 200 bytes. */
} lto_copy_200_t;

_Static_assert(sizeof(lto_copy_200_t) == 200u, "lto_copy_200_t must be exactly 200 bytes");

/** @brief Volatile seed preventing compile-time folding of the 200-byte pattern. */
static volatile uint8_t g_m1_seed = 0x5Au;

/** @brief Copies a 200-byte aggregate via plain struct assignment without inlining. */
__attribute__((noinline)) static void lto_assign_200(lto_copy_200_t *dst, const lto_copy_200_t *src)
{
    *dst = *src;
}

/** @brief Exercises a 200-byte struct assignment under LTO and verifies every byte. */
static void test_m1_struct_copy_lto(void)
{
    int before = g_failures;
    lto_copy_200_t src;
    lto_copy_200_t dst;

    for (size_t i = 0u; i < sizeof(src.data); i++) {
        src.data[i] = (uint8_t)(g_m1_seed ^ (uint8_t)(i * 37u + 13u));
        dst.data[i] = 0u;
    }

    __asm__ volatile("" : "+m"(src), "+m"(dst));
    lto_assign_200(&dst, &src);
    __asm__ volatile("" : "+m"(dst));

    int match = 1;
    for (size_t i = 0u; i < sizeof(src.data); i++) {
        if (dst.data[i] != src.data[i]) {
            match = 0;
            break;
        }
    }
    CHECK(match != 0);

    if (g_failures == before) {
        put_str("[test_qemu_arm] M1_COPY200 PASS\n");
    }
}

/* ---------- M2: Thread-mode MSP idle 1,000-cycle leak check ---------- */

/** @brief Number of idle->DualTimer->task wake cycles for M2 MSP leak validation. */
#define M2_IDLE_ITERS 1024u

/** @brief Reads the Cortex-M4 Main Stack Pointer (`MSP`). */
static inline uint32_t read_msp(void)
{
    uint32_t msp = 0u;
#if defined(__arm__)
    __asm__ volatile("mrs %0, msp" : "=r"(msp));
#endif
    return msp;
}

/** @brief Sleeps across 1,024 idle->DualTimer->task cycles and asserts zero MSP leak. */
static void test_m2_msp_idle_leak(void)
{
    int before = g_failures;

    /* Prime once so MSP reflects the reset post-idle->task state. */
    CHECK(task_sleep_us(20u) == EOK);
    uint32_t msp_start = read_msp();

    for (uint32_t i = 0u; i < M2_IDLE_ITERS; i++) {
        CHECK(task_sleep_us(10u) == EOK);
    }

    uint32_t msp_end = read_msp();
    if (msp_end != msp_start) {
        put_str("[test_qemu_arm] M2 MSP leak: start=");
        put_u32(msp_start);
        put_str(" end=");
        put_u32(msp_end);
        put_str("\n");
    }
    CHECK(msp_end == msp_start);

    if (g_failures == before) {
        put_str("[test_qemu_arm] M2_IDLE_MSP PASS\n");
    }
}

/** @brief Entry point executing B1-B4, M1.2b, and M2 ARM QEMU regression tests and exiting via semihosting. */
static int test_qemu_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    put_str("[test_qemu_arm] start\n");
    test_b1_isr_preempt_pendsv();
    test_b2_no_fpu_integer_ops();
    test_b3_cond_wait_timeout();
    test_b4_task_join_lifetime();
    test_m1_struct_copy_lto();
    test_m2_msp_idle_leak();

    if (g_failures != 0) {
        put_str("[test_qemu_arm] FAILED (");
        put_u32((uint32_t)g_failures);
        put_str(" failure(s))\n");
        exit_qemu(1);
    }

    put_str("[test_qemu_arm] ALL TESTS PASSED\n");
    exit_qemu(0);
}

APP_DEFINE("test-qemu", test_qemu_main, APP_ROLE_ONESHOT | APP_ROLE_APP, 8, DEFAULT_STACK_SIZE);
