/**
 * @file apps/example/benchmark/ports/kokoos/benchmark_port.c
 * @brief KokoOS primitives for the shared RTOS benchmark workload.
 */

#include "../../benchmark.h"

#include <pthread.h>
#include <sys/ipc.h>

/** @brief Static request channel matching the example worker's message flow. */
MSG_COND_CHANNEL_DEFINE(bench_request_channel_t, uint32_t, 2);
static bench_request_channel_t request_channel = MSG_COND_CHANNEL_INIT;

/** @brief Static response channel matching the example worker's message flow. */
MSG_COND_CHANNEL_DEFINE(bench_response_channel_t, uint32_t, 2);
static bench_response_channel_t response_channel = MSG_COND_CHANNEL_INIT;

/** @brief Uncontended mutex measured by the shared workload. */
static pthread_mutex_t benchmark_mutex = PTHREAD_MUTEX_INITIALIZER;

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
    (void)pthread_mutex_lock(&benchmark_mutex);
}

void rtos_bench_mutex_unlock(void)
{
    (void)pthread_mutex_unlock(&benchmark_mutex);
}

void rtos_bench_write(const char *data, size_t size)
{
    uint32_t parameters[3] = {
        1u,
        (uint32_t)(uintptr_t)data,
        (uint32_t)size,
    };
    register uint32_t operation __asm__("r0") = 0x05u;
    register uint32_t argument __asm__("r1") =
        (uint32_t)(uintptr_t)parameters;
    __asm__ volatile("bkpt 0xab"
                     : "+r"(operation)
                     : "r"(argument)
                     : "memory");
}

const char *rtos_bench_os_name(void)
{
    return "KokoOS";
}
