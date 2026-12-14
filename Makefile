APP_NAME   ?= $(notdir $(CURDIR))
STANDALONE ?= 1

ifeq ($(OS),Windows_NT)
HOST_EXE_EXT := .exe
ifneq ($(findstring sh,$(SHELL)),)
HOST_POSIX := 1
else
HOST_POSIX := 0
endif
else
HOST_EXE_EXT :=
HOST_POSIX   := 1
endif

rwildcard = $(foreach d,$(wildcard $(1:=/*)),$(call rwildcard,$d,$2) $(filter $(subst *,%,$2),$d))

ifeq ($(HOST_POSIX),1)
MKDIR_P = mkdir -p $(1)
RM_RF   = rm -rf $(1)
RUN_CMD = ./$(1)
else
WINPATH = $(subst /,\,$(patsubst %/,%,$(1)))
MKDIR_P = if not exist "$(call WINPATH,$(1))" mkdir "$(call WINPATH,$(1))"
RM_RF   = $(foreach p,$(1),if exist "$(call WINPATH,$(p))" rmdir /s /q "$(call WINPATH,$(p))" &) exit /b 0
RUN_CMD = "$(call WINPATH,$(1))"
endif

C_SRCS   := $(call rwildcard,src,*.c)
CPP_SRCS := $(call rwildcard,src,*.cpp)
ASM_SRCS := $(call rwildcard,src,*.S)

ifeq ($(STANDALONE),0)
# Integrated OS build
ifeq ($(APP_CFLAGS),-DEXAMPLE_BENCHMARK=1)
C_SRCS += benchmark/workload.c benchmark/ports/kokoos/benchmark_port.c
endif

CC       := $(TARGET_CC)
CXX      := $(TARGET_CXX)
AS       := $(TARGET_AS)
AR       := $(TARGET_AR)
INC_FLAG := $(if $(SDK_FLAGS),$(SDK_FLAGS),-I$(SDK_INCLUDE))
OUT_DIR  := $(APP_OUT)

OBJS := $(patsubst %.c,$(OUT_DIR)/%.o,$(C_SRCS)) \
        $(patsubst %.cpp,$(OUT_DIR)/%.o,$(CPP_SRCS)) \
        $(patsubst %.S,$(OUT_DIR)/%.o,$(ASM_SRCS))

.PHONY: all clean
all: $(APP_ARCHIVE)

ifneq ($(strip $(STANDALONE)),1)
.PHONY: FORCE
FORCE:

$(OUT_DIR)/.app-flags: FORCE
	@$(call MKDIR_P,$(dir $@))
	@printf '%s\n' '$(APP_CFLAGS)' > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
	@rm -f $@.tmp

$(OBJS): $(OUT_DIR)/.app-flags
endif

$(OUT_DIR)/%.o: %.c
	@$(call MKDIR_P,$(dir $@))
	@echo "  CC  $<"
	@$(CC) $(TARGET_CFLAGS) $(APP_CFLAGS) -MMD -MP $(INC_FLAG) -c $< -o $@

$(OUT_DIR)/%.o: %.cpp
	@$(call MKDIR_P,$(dir $@))
	@echo "  CXX $<"
	@$(CXX) $(TARGET_CXXFLAGS) $(APP_CFLAGS) -MMD -MP $(INC_FLAG) -c $< -o $@

$(OUT_DIR)/%.o: %.S
	@$(call MKDIR_P,$(dir $@))
	@echo "  AS  $<"
	@$(AS) $(TARGET_ASFLAGS) -MMD -MP $(INC_FLAG) -c $< -o $@

$(APP_ARCHIVE): $(OBJS)
	@$(call MKDIR_P,$(dir $@))
	@$(call RM_RF,$@)
	$(AR) rcs $@ $^

clean:
	@$(call RM_RF,$(OUT_DIR))

-include $(OBJS:.o=.d)
else
# Standalone host build (after copying the example app independently)
CC         ?= gcc
CXX        ?= g++
AS         ?= gcc
CFLAGS     ?= -std=c2x -O2 -g -Wall -Wextra -Werror -ffunction-sections -fdata-sections
CXXFLAGS   ?= -std=c++2b -O2 -g -Wall -Wextra -Werror -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections
LDFLAGS    ?= -Wl,--gc-sections
INC_DIR    ?= sdk/include
OUT_DIR    := build
LINKER     := $(if $(strip $(CPP_SRCS)),$(CXX),$(CC))
LINK_FLAGS := -T sdk/standalone.ld

OBJS := $(patsubst %.c,$(OUT_DIR)/%.o,$(C_SRCS)) \
        $(patsubst %.cpp,$(OUT_DIR)/%.o,$(CPP_SRCS)) \
        $(patsubst %.S,$(OUT_DIR)/%.o,$(ASM_SRCS)) \
        $(OUT_DIR)/standalone.o

TEST_C_SRCS   := $(sort $(wildcard tests/*.c))
TEST_CPP_SRCS := $(sort $(wildcard tests/*.cpp))
TEST_C_BINS   := $(patsubst tests/%.c,$(OUT_DIR)/tests/%$(HOST_EXE_EXT),$(TEST_C_SRCS))
TEST_CPP_BINS := $(patsubst tests/%.cpp,$(OUT_DIR)/tests/%$(HOST_EXE_EXT),$(TEST_CPP_SRCS))
TEST_BINS     := $(TEST_C_BINS) $(TEST_CPP_BINS)
TEST_OBJS     := $(patsubst tests/%.c,$(OUT_DIR)/tests/%.o,$(TEST_C_SRCS)) \
                 $(patsubst tests/%.cpp,$(OUT_DIR)/tests/%.o,$(TEST_CPP_SRCS))

.PHONY: all run test clean
all: $(OUT_DIR)/$(APP_NAME)$(HOST_EXE_EXT)

$(OUT_DIR)/%.o: %.c
	@$(call MKDIR_P,$(dir $@))
	$(CC) $(CFLAGS) -MMD -MP -I$(INC_DIR) -c $< -o $@

$(OUT_DIR)/%.o: %.cpp
	@$(call MKDIR_P,$(dir $@))
	$(CXX) $(CXXFLAGS) -MMD -MP -I$(INC_DIR) -c $< -o $@

$(OUT_DIR)/%.o: %.S
	@$(call MKDIR_P,$(dir $@))
	$(AS) -x assembler-with-cpp -MMD -MP -I$(INC_DIR) -c $< -o $@

$(OUT_DIR)/standalone.o: sdk/standalone.c
	@$(call MKDIR_P,$(dir $@))
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT_DIR)/$(APP_NAME)$(HOST_EXE_EXT): $(OBJS)
	$(LINKER) $^ $(LDFLAGS) $(LINK_FLAGS) -o $@

$(OUT_DIR)/tests/%.o: tests/%.c
	@$(call MKDIR_P,$(dir $@))
	$(CC) $(CFLAGS) -MMD -MP -I$(INC_DIR) -c $< -o $@

$(OUT_DIR)/tests/%.o: tests/%.cpp
	@$(call MKDIR_P,$(dir $@))
	$(CXX) $(CXXFLAGS) -MMD -MP -I$(INC_DIR) -c $< -o $@

ifneq ($(strip $(TEST_C_BINS)),)
$(TEST_C_BINS): $(OUT_DIR)/tests/%$(HOST_EXE_EXT): $(OUT_DIR)/tests/%.o $(OUT_DIR)/standalone.o
	$(CC) $^ $(LDFLAGS) $(LINK_FLAGS) -o $@
endif

ifneq ($(strip $(TEST_CPP_BINS)),)
$(TEST_CPP_BINS): $(OUT_DIR)/tests/%$(HOST_EXE_EXT): $(OUT_DIR)/tests/%.o $(OUT_DIR)/standalone.o
	$(CXX) $^ $(LDFLAGS) $(LINK_FLAGS) -o $@
endif

run: all
	@$(call RUN_CMD,$(OUT_DIR)/$(APP_NAME)$(HOST_EXE_EXT))

test: $(TEST_BINS)
	@$(foreach t,$(TEST_BINS),echo "=== RUN $(t) ===" && $(call RUN_CMD,$(t)) &&) true
	@python3 -m unittest discover -s tests -p test_example_benchmark.py

clean:
	@$(call RM_RF,$(OUT_DIR))

-include $(OBJS:.o=.d) $(TEST_OBJS:.o=.d)
endif
