# Declarative manifest for the example application.

APP_NAME     := example
APP_FEATURES :=
APP_MIN_KEYS :=

ifeq ($(EXAMPLE_BENCHMARK),1)
APP_SRCS     := src/main.c benchmark/workload.c benchmark/ports/kokoos/benchmark_port.c
APP_REQUIRES := console ipc
APP_HW       := uart
APP_CFLAGS   := -DEXAMPLE_BENCHMARK=1
else ifeq ($(EXAMPLE_TESTS),1)
APP_SRCS     := tests/test_sdk_c.c tests/test_sdk_cpp.cpp
APP_REQUIRES := console ipc timers fs hooks app_spawn dyn_task join task_errno stack_guard libc
APP_HW       := uart timer
APP_CFLAGS   := -DEXAMPLE_TESTS=1
else ifeq ($(EXAMPLE_QEMU_TESTS),1)
APP_SRCS     := tests/test_qemu_arm.c
APP_REQUIRES := console ipc timers fs dyn_task join task_errno libc
APP_HW       := uart timer
APP_CFLAGS   := -DEXAMPLE_QEMU_TESTS=1
else
APP_SRCS     := src/main.c
APP_REQUIRES := console ipc timers fs hooks app_spawn dyn_task join task_errno libc
APP_HW       := uart timer
APP_CFLAGS   :=
endif
