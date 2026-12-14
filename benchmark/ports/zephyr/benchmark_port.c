/**
 * @file apps/example/benchmark/ports/zephyr/benchmark_port.c
 * @brief Zephyr static queue, mutex, task, and UART operations.
 */

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>

#include "benchmark.h"

#define BENCH_STACK_SIZE 2048u
#define BENCH_PRIORITY 2

K_MSGQ_DEFINE(request_queue, sizeof(uint32_t), 2u, sizeof(uint32_t));
K_MSGQ_DEFINE(response_queue, sizeof(uint32_t), 2u, sizeof(uint32_t));
K_MUTEX_DEFINE(benchmark_mutex);
K_THREAD_STACK_DEFINE(worker_stack, BENCH_STACK_SIZE);

static struct k_thread worker_thread;
static void (*worker_function)(void *);
static void *worker_argument;
static const struct device *const console =
    DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

/** @brief Dispatches the shared response worker as a statically stacked thread. */
static void worker_entry(void *worker_arg, void *unused1, void *unused2)
{
    (void)worker_arg;
    (void)unused2;
    worker_function(worker_argument);
}

void rtos_bench_port_init(void)
{
    if (!device_is_ready(console)) {
        k_panic();
    }
}

void rtos_bench_port_start_worker(void (*worker)(void *), void *arg)
{
    worker_function = worker;
    worker_argument = arg;
    k_thread_create(&worker_thread, worker_stack, BENCH_STACK_SIZE,
                    worker_entry, NULL, NULL, NULL, BENCH_PRIORITY,
                    K_ESSENTIAL, K_NO_WAIT);
}

void rtos_bench_send_request(uint32_t value)
{
    if (k_msgq_put(&request_queue, &value, K_FOREVER) != 0) {
        k_panic();
    }
}

uint32_t rtos_bench_receive_request(void)
{
    uint32_t value;
    if (k_msgq_get(&request_queue, &value, K_FOREVER) != 0) {
        k_panic();
    }
    return value;
}

void rtos_bench_send_response(uint32_t value)
{
    if (k_msgq_put(&response_queue, &value, K_FOREVER) != 0) {
        k_panic();
    }
}

uint32_t rtos_bench_receive_response(void)
{
    uint32_t value;
    if (k_msgq_get(&response_queue, &value, K_FOREVER) != 0) {
        k_panic();
    }
    return value;
}

void rtos_bench_mutex_lock(void)
{
    if (k_mutex_lock(&benchmark_mutex, K_FOREVER) != 0) {
        k_panic();
    }
}

void rtos_bench_mutex_unlock(void)
{
    if (k_mutex_unlock(&benchmark_mutex) != 0) {
        k_panic();
    }
}

void rtos_bench_write(const char *data, size_t size)
{
    while (size-- > 0u) {
        uart_poll_out(console, (unsigned char)*data++);
    }
}

const char *rtos_bench_os_name(void)
{
    return "Zephyr";
}
