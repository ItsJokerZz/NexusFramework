DEPS_DIR    := deps

PTRACE_DIR  := $(abspath $(DEPS_DIR)/lib-ptrace)
ELFLDR_DIR  := $(abspath $(DEPS_DIR)/elfldr)
NINES_DIR   := $(abspath $(DEPS_DIR)/NineS)
JSON_DIR    := $(abspath $(DEPS_DIR)/json)
ZYDIS_DIR   := $(abspath $(DEPS_DIR)/zydis)
ZYCORE_DIR  := $(ZYDIS_DIR)/dependencies/zycore
ASMJIT_DIR  := $(abspath $(DEPS_DIR)/asmjit)
ASMTK_DIR   := $(abspath $(DEPS_DIR)/asmtk)

PTRACE_LIB  := $(PTRACE_DIR)/build/$(PLATFORM)/libptrace.a
ELFLDR_LIB  := $(ELFLDR_DIR)/build/$(PLATFORM)/lib-elfldr.a
NINES_LIB   := $(NINES_DIR)/build/$(PLATFORM)/libnineS.a
ASM_BUILD   := $(BUILD_DIR)/asm
ASM_LIB     := $(ASM_BUILD)/libasm.a

DEPS_LIBS     := $(NINES_LIB) $(ELFLDR_LIB) $(PTRACE_LIB) $(ASM_LIB)
DEPS_INCLUDES := -I$(PTRACE_DIR)/headers -I$(NINES_DIR)/headers \
                 -isystem $(JSON_DIR)/single_include \
                 -isystem $(ZYDIS_DIR)/include -isystem $(ZYCORE_DIR)/include \
                 -isystem $(ASMJIT_DIR) -isystem $(ASMTK_DIR)/src
DEPS_DEFINES  := -DZYDIS_STATIC_BUILD -DZYCORE_STATIC_BUILD \
                 -DASMJIT_STATIC -DASMTK_STATIC \
                 $(addprefix -DASMJIT_NO_,AARCH64 FOREIGN JIT UJIT COMPILER BUILDER)
DEPS_DIRS     := $(PTRACE_DIR) $(ELFLDR_DIR) $(NINES_DIR) $(JSON_DIR) \
                 $(ZYDIS_DIR) $(ASMJIT_DIR) $(ASMTK_DIR)

ASM_SOURCES   := $(wildcard $(ZYDIS_DIR)/src/*.c $(ZYCORE_DIR)/src/*.c) \
                 $(filter-out %_test.cpp,$(wildcard $(ASMJIT_DIR)/asmjit/core/*.cpp \
                   $(ASMJIT_DIR)/asmjit/support/*.cpp $(ASMJIT_DIR)/asmjit/x86/*.cpp)) \
                 $(wildcard $(ASMTK_DIR)/src/asmtk/*.cpp)
ASM_OBJECTS   := $(patsubst $(abspath $(DEPS_DIR))/%,$(ASM_BUILD)/%.o,$(ASM_SOURCES))
ASM_FLAGS     := -O2 -w -ffunction-sections -fdata-sections $(DEPS_DEFINES) \
                 $(addprefix -I,$(ZYDIS_DIR)/include $(ZYDIS_DIR)/src \
                   $(ZYCORE_DIR)/include $(ASMJIT_DIR) $(ASMTK_DIR)/src)

.PHONY: deps clone FORCE

deps: $(DEPS_LIBS)

clone:
	@for dir in $(DEPS_DIRS); do \
		[ -e $$dir/.git ] || git submodule update --init --depth 1 $$dir || exit 1; \
	done
	@[ -e $(ZYCORE_DIR)/.git ] || git -C $(ZYDIS_DIR) submodule update --init --depth 1 dependencies/zycore

$(PTRACE_LIB): FORCE | clone
	$(MAKE) -C $(PTRACE_DIR) PLATFORM=$(PLATFORM)

$(ELFLDR_LIB): FORCE | clone
	$(MAKE) -C $(ELFLDR_DIR) PLATFORM=$(PLATFORM) PTRACE_DIR=$(PTRACE_DIR) \
		build/$(PLATFORM)/lib-elfldr.a

$(NINES_LIB): FORCE | clone
	$(MAKE) -C $(NINES_DIR) PLATFORM=$(PLATFORM) PTRACE_DIR=$(PTRACE_DIR) \
		ELFLDR_DIR=$(ELFLDR_DIR)

$(ASM_BUILD)/%.c.o: $(DEPS_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ASM_FLAGS) -c $< -o $@

$(ASM_BUILD)/%.cpp.o: $(DEPS_DIR)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) -std=c++2b -fno-exceptions -fno-rtti $(ASM_FLAGS) -c $< -o $@

$(ASM_LIB): $(ASM_OBJECTS)
	rm -f $@
	$(AR) rcs $@ $^

FORCE:
