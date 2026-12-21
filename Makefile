# Example application Makefile (integrated OS firmware build)

APP_NAME ?= example

rwildcard = $(foreach d,$(wildcard $(1:=/*)),$(call rwildcard,$d,$2) $(filter $(subst *,%,$2),$d))

C_SRCS   := $(call rwildcard,src,*.c)
CPP_SRCS := $(call rwildcard,src,*.cpp)
ASM_SRCS := $(call rwildcard,src,*.S)

ifeq ($(APP_CFLAGS),-DEXAMPLE_BENCHMARK=1)
C_SRCS += benchmark/workload.c benchmark/ports/kokoos/benchmark_port.c
endif
ifeq ($(APP_CFLAGS),-DEXAMPLE_TESTS=1)
C_SRCS   := tests/test_sdk_c.c
CPP_SRCS := tests/test_sdk_cpp.cpp
ASM_SRCS :=
endif
ifeq ($(APP_CFLAGS),-DEXAMPLE_QEMU_TESTS=1)
C_SRCS   := tests/test_qemu_arm.c
CPP_SRCS :=
ASM_SRCS :=
endif

CC       := $(TARGET_CC)
CXX      := $(TARGET_CXX)
AS       := $(TARGET_AS)
LD       := $(TARGET_LD)
AR       := $(TARGET_AR)
INC_FLAG := $(SDK_FLAGS)
OUT_DIR  := $(APP_OUT)

OBJS := $(patsubst %.c,$(OUT_DIR)/%.o,$(C_SRCS)) \
        $(patsubst %.cpp,$(OUT_DIR)/%.o,$(CPP_SRCS)) \
        $(patsubst %.S,$(OUT_DIR)/%.o,$(ASM_SRCS))

.PHONY: all test clean FORCE

all: $(APP_OBJECT)

FORCE:

APP_FLAGS_SIG := $(APP_CFLAGS)|$(TARGET_CC)|$(TARGET_CXX)|$(TARGET_AS)|$(TARGET_LD)|$(TARGET_AR)|$(TARGET_CFLAGS)|$(TARGET_CXXFLAGS)|$(TARGET_ASFLAGS)|$(SDK_FLAGS)
ifneq ($(filter clean test,$(MAKECMDGOALS)),clean)
ifeq ($(filter clean test,$(MAKECMDGOALS)),)
APP_FLAGS_PREV := $(if $(wildcard $(OUT_DIR)/.app-flags),$(file < $(OUT_DIR)/.app-flags),)
ifneq ($(APP_FLAGS_SIG),$(APP_FLAGS_PREV))
$(shell mkdir -p $(OUT_DIR))
$(file >$(OUT_DIR)/.app-flags,$(APP_FLAGS_SIG))
endif
endif
endif

$(OUT_DIR)/.app-flags:
	@mkdir -p $(dir $@)
	@printf '%s\n' '$(APP_FLAGS_SIG)' > $@

$(OBJS): $(OUT_DIR)/.app-flags

$(OUT_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	@echo "  CC  $<"
	@$(CC) $(TARGET_CFLAGS) $(APP_CFLAGS) -MMD -MP $(INC_FLAG) -c $< -o $@

$(OUT_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	@echo "  CXX $<"
	@$(CXX) $(TARGET_CXXFLAGS) $(APP_CFLAGS) -MMD -MP $(INC_FLAG) -c $< -o $@

$(OUT_DIR)/%.o: %.S
	@mkdir -p $(dir $@)
	@echo "  AS  $<"
	@$(AS) $(TARGET_ASFLAGS) -MMD -MP $(INC_FLAG) -c $< -o $@

# Produce a thin archive so LTO bitcode is preserved without ld -r; root link wraps APP_OBJECTS with --whole-archive.
$(APP_OBJECT): $(OBJS)
	@mkdir -p $(dir $@)
	@rm -f $@
	@$(AR) rcsT $(APP_OBJECT) $(OBJS)

test:
	@echo "No host C unit tests in example"

clean:
	@rm -rf build $(OUT_DIR)

-include $(OBJS:.o=.d)
