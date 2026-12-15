/**
 * @file apps/example/benchmark/ports/kokoos/benchmark_port.c
 * @brief KokoOS native primitives for the shared RTOS benchmark workload.
 */

#include "../../benchmark.h"

#include <io.h>
#include <ipc.h>
#include <sync.h>

MSG_COND_CHANNEL_DEFINE(bench_request_channel_t, uint32_t, 2);
static bench_request_channel_t request_channel = MSG_COND_CHANNEL_INIT;

MSG_COND_CHANNEL_DEFINE(bench_response_channel_t, uint32_t, 2);
static bench_response_channel_t response_channel = MSG_COND_CHANNEL_INIT;

static OS_MUTEX_DEFINE(benchmark_mutex);

void rtos_bench_port_init(void)
{
}

void rtos_bench_port_start_worker(void (*worker)(void *), void *arg)
{
    (void)worker;
    (void)arg;
}

void rtos_bench_send_request(uint32_t value)
{
    (void)msg_cond_send(&request_channel, value);
}

uint32_t rtos_bench_receive_request(void)
{
    uint32_t value;
    (void)msg_cond_recv(&request_channel, &value);
    return value;
}

void rtos_bench_send_response(uint32_t value)
{
    (void)msg_cond_send(&response_channel, value);
}

uint32_t rtos_bench_receive_response(void)
{
    uint32_t value;
    (void)msg_cond_recv(&response_channel, &value);
    return value;
}

void rtos_bench_mutex_lock(void)
{
    (void)os_mutex_lock(&benchmark_mutex);
}

void rtos_bench_mutex_unlock(void)
{
    (void)os_mutex_unlock(&benchmark_mutex);
}

void rtos_bench_write(const char *data, size_t size)
{
    (void)io_write(IO_STDOUT, data, size);
}

const char *rtos_bench_os_name(void)
{
    return "KokoOS";
}
