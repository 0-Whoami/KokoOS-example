/**
 * @file apps/example/benchmark/ports/zephyr/main.c
 * @brief Starts the shared RTOS benchmark workload under Zephyr.
 */

#include "benchmark.h"

int main(void)
{
    rtos_bench_run();
    return 0;
}
