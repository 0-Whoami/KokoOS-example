#ifndef CONFIG_H
#define CONFIG_H

/* Auto-generated compile-time constants. Do not edit by hand. */
#define TARGET_HOST 1
 #define TARGET_ARMV7EM 0
 #define TICK_HZ 1000
 #define MAX_TASKS 32
 #define MAX_DYNAMIC_TASKS 8
 #define MAX_PRIORITIES 32
 #define MAX_FILES 16
 #define DEFAULT_STACK_SIZE 65536
 #define IDLE_STACK_SIZE 8192
 #define SCHED_ROUND_ROBIN 1
 #define SCHED_RR_TICKS 1
 #define MUTEX_PRIORITY_INHERIT 1
 #define ENABLE_APP_HOOKS 1
 #define ENABLE_SLEEP_HOOKS 1
 #define ENABLE_EVENTS 1
 #define ENABLE_PRINTF_64 1
 #define PRINTF_BUF_SIZE 256
 #define ENABLE_TASK_JOIN 1
 #define ENABLE_TASK_ERRNO 1
 #define ENABLE_CONDVAR 1
 #define ENABLE_STACK_GUARD 0
 #define MAX_SPAWN_SLOTS 4
 #define ENABLE_FD_ACCESS_CHECK 0
 #define CRC32_FAST 0
 #define HAS_FPU 0
 #define HAS_MPU 0
 #define HAS_DMA 0
 #define HAS_DSP 0
 #define HAS_CRC 0
 #define KERNEL_IRQ_PRIO 0x80

#endif /* CONFIG_H */
