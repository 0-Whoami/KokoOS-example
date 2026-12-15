# Example application Makefile (integrated OS firmware build + benchmark python unit test)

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

CC       := $(TARGET_CC)
CXX      := $(TARGET_CXX)
AS       := $(TARGET_AS)
LD       := $(TARGET_LD)
INC_FLAG := $(SDK_FLAGS)
OUT_DIR  := $(APP_OUT)

OBJS := $(patsubst %.c,$(OUT_DIR)/%.o,$(C_SRCS)) \
        $(patsubst %.cpp,$(OUT_DIR)/%.o,$(CPP_SRCS)) \
        $(patsubst %.S,$(OUT_DIR)/%.o,$(ASM_SRCS))

.PHONY: all test clean FORCE

all: $(APP_OBJECT)

FORCE:

$(OUT_DIR)/.app-flags: FORCE
	@mkdir -p $(dir $@)
	@printf '%s\n' '$(APP_CFLAGS)' > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
	@rm -f $@.tmp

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

# Produce a single relocatable object so root link requires zero --whole-archive and zero objcopy renames.
$(APP_OBJECT): $(OBJS)
	@mkdir -p $(dir $@)
	@rm -f $@
	@$(LD) -r -o $@ $^

test:
	@python3 -m unittest discover -s tests -p "test_*.py"

clean:
	@rm -rf build $(OUT_DIR)

-include $(OBJS:.o=.d)
