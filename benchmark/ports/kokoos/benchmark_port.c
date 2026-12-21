/**
 * @file apps/example/benchmark/ports/kokoos/benchmark_port.c
 * @brief KokoOS native primitives for the shared RTOS benchmark workload.
 */

#include "../../benchmark.h"

#include <kernel/sync.h>
#include <os/io.h>
#include <os/ipc.h>

MSG_CHANNEL_DEFINE(bench_request_channel_t, uint32_t, 2);
static bench_request_channel_t request_channel = MSG_CHANNEL_INIT;

MSG_CHANNEL_DEFINE(bench_response_channel_t, uint32_t, 2);
static bench_response_channel_t response_channel = MSG_CHANNEL_INIT;

static MUTEX_DEFINE(benchmark_mutex);

#if defined(__arm__)
#define BENCH_SYST_CSR (*(volatile uint32_t *)0xE000E010u)
#define BENCH_SYST_RVR (*(volatile uint32_t *)0xE000E014u)
#define BENCH_SYST_CVR (*(volatile uint32_t *)0xE000E018u)
#endif

void rtos_bench_port_init(void)
{
#if defined(__arm__)
    if (BENCH_SYST_RVR == 0u) {
        BENCH_SYST_RVR = 0x00FFFFFFu;
        BENCH_SYST_CVR = 0u;
        BENCH_SYST_CSR = 0x05u;
    }
#endif
}

void rtos_bench_port_start_worker(void (*worker)(void *), void *arg)
{
    (void)worker;
    (void)arg;
}

void rtos_bench_send_request(uint32_t value)
{
    (void)bench_request_channel_t_send(&request_channel, value);
}

uint32_t rtos_bench_receive_request(void)
{
    uint32_t value;
    (void)bench_request_channel_t_recv(&request_channel, &value);
    return value;
}

void rtos_bench_send_response(uint32_t value)
{
    (void)bench_response_channel_t_send(&response_channel, value);
}

uint32_t rtos_bench_receive_response(void)
{
    uint32_t value;
    (void)bench_response_channel_t_recv(&response_channel, &value);
    return value;
}

void rtos_bench_mutex_lock(void)
{
    (void)mutex_lock(&benchmark_mutex);
}

void rtos_bench_mutex_unlock(void)
{
    (void)mutex_unlock(&benchmark_mutex);
}

void rtos_bench_write(const char *data, size_t size)
{
    (void)io_write(IO_STDOUT, data, size);
}

const char *rtos_bench_os_name(void)
{
    return "KokoOS";
}
