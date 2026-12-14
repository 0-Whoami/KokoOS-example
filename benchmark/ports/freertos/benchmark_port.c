/**
 * @file apps/example/benchmark/ports/freertos/benchmark_port.c
 * @brief FreeRTOS static queue, mutex, task, and UART operations.
 */

#include "../../benchmark.h"

#include "FreeRTOS.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"

#define UART0_DR (*(volatile uint32_t *)0x40004000u)
#define UART0_FR (*(volatile uint32_t *)0x40004018u)
#define BENCH_STACK_WORDS 512u

/** @brief Statically allocated request queue storage. */
static StaticQueue_t request_queue_control;
static uint8_t request_queue_storage[2u * sizeof(uint32_t)];
static QueueHandle_t request_queue;

/** @brief Statically allocated response queue storage. */
static StaticQueue_t response_queue_control;
static uint8_t response_queue_storage[2u * sizeof(uint32_t)];
static QueueHandle_t response_queue;

/** @brief Statically allocated uncontended mutex storage. */
static StaticSemaphore_t benchmark_mutex_control;
static SemaphoreHandle_t benchmark_mutex;

/** @brief Statically allocated worker task control block and stack. */
static StaticTask_t worker_task_control;
static StackType_t worker_task_stack[BENCH_STACK_WORDS];

/** @brief Statically allocated benchmark task control block and stack. */
static StaticTask_t benchmark_task_control;
static StackType_t benchmark_task_stack[BENCH_STACK_WORDS];

/** @brief Statically allocated FreeRTOS idle task control block and stack. */
static StaticTask_t idle_task_control;
static StackType_t idle_task_stack[configMINIMAL_STACK_SIZE];

/** @brief Runs the shared workload in the statically allocated benchmark task. */
static void benchmark_task(void *arg)
{
    (void)arg;
    rtos_bench_run();
    for (;;) {
        vTaskSuspend(NULL);
    }
}

void rtos_bench_port_init(void)
{
    request_queue = xQueueCreateStatic(2u, sizeof(uint32_t),
                                       request_queue_storage,
                                       &request_queue_control);
    response_queue = xQueueCreateStatic(2u, sizeof(uint32_t),
                                        response_queue_storage,
                                        &response_queue_control);
    benchmark_mutex = xSemaphoreCreateMutexStatic(&benchmark_mutex_control);
    configASSERT(request_queue != NULL);
    configASSERT(response_queue != NULL);
    configASSERT(benchmark_mutex != NULL);
}

void rtos_bench_port_start_worker(void (*worker)(void *), void *arg)
{
    TaskHandle_t task = xTaskCreateStatic(worker, "example-worker",
                                          BENCH_STACK_WORDS, arg, 2u,
                                          worker_task_stack,
                                          &worker_task_control);
    configASSERT(task != NULL);
}

void rtos_bench_send_request(uint32_t value)
{
    configASSERT(xQueueSend(request_queue, &value, portMAX_DELAY) == pdPASS);
}

uint32_t rtos_bench_receive_request(void)
{
    uint32_t value = 0u;
    configASSERT(xQueueReceive(request_queue, &value, portMAX_DELAY) == pdPASS);
    return value;
}

void rtos_bench_send_response(uint32_t value)
{
    configASSERT(xQueueSend(response_queue, &value, portMAX_DELAY) == pdPASS);
}

uint32_t rtos_bench_receive_response(void)
{
    uint32_t value = 0u;
    configASSERT(xQueueReceive(response_queue, &value, portMAX_DELAY) == pdPASS);
    return value;
}

void rtos_bench_mutex_lock(void)
{
    configASSERT(xSemaphoreTake(benchmark_mutex, portMAX_DELAY) == pdPASS);
}

void rtos_bench_mutex_unlock(void)
{
    configASSERT(xSemaphoreGive(benchmark_mutex) == pdPASS);
}

void rtos_bench_write(const char *data, size_t size)
{
    while (size-- > 0u) {
        while ((UART0_FR & (1u << 5)) != 0u) {
        }
        UART0_DR = (uint8_t)*data++;
    }
}

const char *rtos_bench_os_name(void)
{
    return "FreeRTOS";
}

void vApplicationGetIdleTaskMemory(StaticTask_t **tcb, StackType_t **stack,
                                   uint32_t *stack_size)
{
    *tcb = &idle_task_control;
    *stack = idle_task_stack;
    *stack_size = configMINIMAL_STACK_SIZE;
}

int main(void)
{
    TaskHandle_t task = xTaskCreateStatic(benchmark_task, "example-main",
                                          BENCH_STACK_WORDS, NULL, 3u,
                                          benchmark_task_stack,
                                          &benchmark_task_control);
    configASSERT(task != NULL);
    vTaskStartScheduler();
    for (;;) {
    }
}
