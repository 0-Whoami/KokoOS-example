/**
 * @file apps/example/benchmark/workload.c
 * @brief Shared example-app RTOS workload and cycle statistics.
 */

#include "benchmark.h"

#define BENCH_SAMPLES 64u
#define BENCH_WARMUP  8u

#define SYST_RVR_ADDR 0xE000E014u
#define SYST_CVR_ADDR 0xE000E018u

/** @brief Storage for per-transaction cycle samples, shared across ports. */
static uint32_t samples[BENCH_SAMPLES];

/** @brief Cortex-M SysTick period in core cycles, initialized before sampling. */
static uint32_t tick_cycles;

/** @brief Reads elapsed core cycles within the current SysTick period. */
static uint32_t read_cycles(void)
{
    uint32_t current = *(volatile uint32_t *)SYST_CVR_ADDR;
    return current == 0u ? 0u : tick_cycles - current;
}

/** @brief Reads the SysTick period and verifies that the timer is configured. */
static int init_cycle_timer(void)
{
    tick_cycles = *(volatile uint32_t *)SYST_RVR_ADDR + 1u;
    return tick_cycles > 1u ? 0 : -1;
}

/** @brief Computes a sub-tick cycle delta across one SysTick reload. */
static uint32_t elapsed_cycles(uint32_t start, uint32_t end)
{
    return end >= start ? end - start : tick_cycles - start + end;
}

/** @brief Sorts the small fixed-size sample buffer in ascending order. */
static void sort_samples(void)
{
    for (size_t i = 1u; i < BENCH_SAMPLES; i++) {
        uint32_t sample = samples[i];
        size_t j = i;
        while (j > 0u && samples[j - 1u] > sample) {
            samples[j] = samples[j - 1u];
            j--;
        }
        samples[j] = sample;
    }
}

/** @brief Appends a fixed string to the output buffer. */
static char *append_text(char *dst, const char *src)
{
    while (*src != '\0') {
        *dst++ = *src++;
    }
    return dst;
}

/** @brief Appends an unsigned decimal integer to the output buffer. */
static char *append_u32(char *dst, uint32_t value)
{
    char digits[10];
    size_t count = 0u;

    do {
        digits[count++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value != 0u);

    while (count > 0u) {
        *dst++ = digits[--count];
    }
    return dst;
}

/** @brief Emits one machine-readable benchmark result without stdio formatting. */
static void emit_metric(const char *metric, uint32_t median, uint32_t p95)
{
    char line[128];
    char *end = append_text(line, "RTOSBENCH os=");
    end = append_text(end, rtos_bench_os_name());
    end = append_text(end, " metric=");
    end = append_text(end, metric);
    end = append_text(end, " median_cycles=");
    end = append_u32(end, median);
    end = append_text(end, " p95_cycles=");
    end = append_u32(end, p95);
    end = append_text(end, " samples=");
    end = append_u32(end, BENCH_SAMPLES);
    *end++ = '\r';
    *end++ = '\n';
    rtos_bench_write(line, (size_t)(end - line));
}

/** @brief Emits an error marker that the comparison runner treats as a failure. */
static void emit_error(const char *reason)
{
    char line[96];
    char *end = append_text(line, "RTOSBENCH ERROR ");
    end = append_text(end, reason);
    *end++ = '\r';
    *end++ = '\n';
    rtos_bench_write(line, (size_t)(end - line));
}

/** @brief Measures the blocking request/response round-trip through the worker task. */
static int measure_queue_roundtrip(void)
{
    for (uint32_t i = 0u; i < BENCH_WARMUP; i++) {
        rtos_bench_send_request(i);
        if (rtos_bench_receive_response() != i) {
            return -1;
        }
    }

    for (uint32_t i = 0u; i < BENCH_SAMPLES; i++) {
        uint32_t start = read_cycles();
        rtos_bench_send_request(i);
        uint32_t response = rtos_bench_receive_response();
        samples[i] = elapsed_cycles(start, read_cycles());
        if (response != i) {
            return -1;
        }
    }

    sort_samples();
    emit_metric("queue_pingpong_roundtrip",
                (uint32_t)(((uint64_t)samples[(BENCH_SAMPLES / 2u) - 1u] +
                            samples[BENCH_SAMPLES / 2u]) / 2u),
                samples[(BENCH_SAMPLES * 95u) / 100u]);
    return 0;
}

/** @brief Measures one uncontended native mutex lock/unlock pair per sample. */
static void measure_mutex(void)
{
    for (uint32_t i = 0u; i < BENCH_WARMUP; i++) {
        rtos_bench_mutex_lock();
        rtos_bench_mutex_unlock();
    }

    for (uint32_t i = 0u; i < BENCH_SAMPLES; i++) {
        uint32_t start = read_cycles();
        rtos_bench_mutex_lock();
        rtos_bench_mutex_unlock();
        samples[i] = elapsed_cycles(start, read_cycles());
    }

    sort_samples();
    emit_metric("mutex_lock_unlock",
                (uint32_t)(((uint64_t)samples[(BENCH_SAMPLES / 2u) - 1u] +
                            samples[BENCH_SAMPLES / 2u]) / 2u),
                samples[(BENCH_SAMPLES * 95u) / 100u]);
}

void rtos_bench_worker(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t request = rtos_bench_receive_request();
        rtos_bench_send_response(request);
    }
}

void rtos_bench_run(void)
{
    rtos_bench_port_init();
    rtos_bench_write("RTOSBENCH starting\r\n", 20u);
    if (init_cycle_timer() != 0) {
        emit_error("cycle_timer_unavailable");
        return;
    }
    rtos_bench_port_start_worker(rtos_bench_worker, NULL);

    uint32_t first = read_cycles();
    uint32_t attempts = 1000000u;
    while (read_cycles() == first && attempts > 0u) {
        attempts--;
    }
    if (attempts == 0u) {
        emit_error("cycle_timer_stalled");
        return;
    }

    if (measure_queue_roundtrip() != 0) {
        emit_error("queue_response_mismatch");
        return;
    }
    measure_mutex();
    rtos_bench_write("RTOSBENCH complete\r\n", 20u);
}
