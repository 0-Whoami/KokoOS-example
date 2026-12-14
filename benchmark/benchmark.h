/**
 * @file apps/example/benchmark/benchmark.h
 * @brief Shared example-app workload contract for cross-RTOS benchmarks.
 */

#ifndef RTOS_BENCHMARK_H
#define RTOS_BENCHMARK_H

#include <stddef.h>
#include <stdint.h>

/** @brief Initializes each port's statically allocated benchmark primitives. */
void rtos_bench_port_init(void);

/**
 * @brief Starts the response task when the RTOS port creates tasks at runtime.
 * @param worker Worker entry function.
 * @param arg Opaque argument passed to @p worker.
 */
void rtos_bench_port_start_worker(void (*worker)(void *), void *arg);

/** @brief Sends one request message to the worker, blocking when the queue is full. */
void rtos_bench_send_request(uint32_t value);

/** @brief Receives one request message in the worker task. */
uint32_t rtos_bench_receive_request(void);

/** @brief Sends one response message to the benchmark task, blocking when full. */
void rtos_bench_send_response(uint32_t value);

/** @brief Receives one response message in the benchmark task. */
uint32_t rtos_bench_receive_response(void);

/** @brief Locks the port's statically allocated uncontended mutex. */
void rtos_bench_mutex_lock(void);

/** @brief Unlocks the port's statically allocated mutex. */
void rtos_bench_mutex_unlock(void);

/** @brief Writes unformatted benchmark output to the platform console. */
void rtos_bench_write(const char *data, size_t size);

/** @brief Returns the printable name of the RTOS port. */
const char *rtos_bench_os_name(void);

/** @brief Runs the shared queue round-trip and mutex latency workload. */
void rtos_bench_run(void);

/** @brief Worker task that receives a request and replies with the same value. */
void rtos_bench_worker(void *arg);

#endif
