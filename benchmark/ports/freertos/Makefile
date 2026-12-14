FREERTOS_KERNEL_PATH ?=
BUILD_DIR ?= ../../../../../build/rtos-benchmark/freertos
CC = arm-none-eabi-gcc
OBJCOPY = arm-none-eabi-objcopy
SIZE = arm-none-eabi-size

ifeq ($(strip $(FREERTOS_KERNEL_PATH)),)
$(error Set FREERTOS_KERNEL_PATH to a FreeRTOS-Kernel checkout)
endif

CPU_FLAGS := -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard
CFLAGS := $(CPU_FLAGS) -std=c2x -Os -g -ffreestanding -fdata-sections -ffunction-sections \
          -fno-unwind-tables -fno-asynchronous-unwind-tables -Wall -Wextra -Werror \
          -I. -I../.. -I$(FREERTOS_KERNEL_PATH)/include \
          -I$(FREERTOS_KERNEL_PATH)/portable/GCC/ARM_CM4F
LDFLAGS := $(CPU_FLAGS) -nostdlib -Wl,--gc-sections -Wl,-Map,$(BUILD_DIR)/freertos.map \
           -T memory.ld -Wl,-e,Reset_Handler
LDLIBS := -lc -lnosys -lgcc

KERNEL_SRCS := $(FREERTOS_KERNEL_PATH)/tasks.c \
               $(FREERTOS_KERNEL_PATH)/queue.c \
               $(FREERTOS_KERNEL_PATH)/list.c \
               $(FREERTOS_KERNEL_PATH)/portable/GCC/ARM_CM4F/port.c
APP_SRCS := benchmark_port.c startup.c
OBJS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(APP_SRCS)) \
        $(patsubst $(FREERTOS_KERNEL_PATH)/%.c,$(BUILD_DIR)/freertos/%.o,$(KERNEL_SRCS)) \
        $(BUILD_DIR)/workload.o

.PHONY: all clean
all: $(BUILD_DIR)/freertos.elf $(BUILD_DIR)/freertos.bin

$(BUILD_DIR)/freertos.elf: $(OBJS) memory.ld
	@mkdir -p $(dir $@)
	$(CC) $(LDFLAGS) $(OBJS) $(LDLIBS) -o $@
	$(SIZE) $@

$(BUILD_DIR)/freertos.bin: $(BUILD_DIR)/freertos.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/freertos/%.o: $(FREERTOS_KERNEL_PATH)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/workload.o: ../../workload.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -rf $(BUILD_DIR)
