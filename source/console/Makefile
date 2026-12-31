.PHONY: all incrementBuild deps ps4 ps5

MAKEFLAGS += -j$(shell nproc 2>/dev/null || echo 4) --no-print-directory

VERSION      := 1.00
BUILD_DIR    := build
BUILD_FILE   := $(BUILD_DIR)/.number
VERSION_FILE := $(BUILD_DIR)/.version

BUILD := $(shell cat $(BUILD_FILE) 2>/dev/null || echo 0)

export VERSION BUILD_DIR

define call_make
	+@$(MAKE) -f $(1).mk $(2) \
		VERSION=$(VERSION) \
		BUILD=$(shell cat $(BUILD_FILE) 2>/dev/null || echo 1)
endef

all: incrementBuild ps4 ps5

incrementBuild:
	@mkdir -p $(BUILD_DIR)

	@prev_ver=$$(cat $(VERSION_FILE) 2>/dev/null || echo); \
	prev_build=$$(cat $(BUILD_FILE) 2>/dev/null || echo 0); \
	if [ "$(VERSION)" != "$$prev_ver" ]; then \
		echo "$(VERSION)" > $(VERSION_FILE); \
		echo 1 > $(BUILD_FILE); \
	else \
		echo $$((prev_build + 1)) > $(BUILD_FILE); \
	fi

	@rm -f \
		$(BUILD_DIR)/ps4/commands/connection.o \
		$(BUILD_DIR)/ps5/commands/connection.o

deps:
	@$(MAKE) -f deps.mk clone

ps4: incrementBuild deps
	$(call call_make,ps4)

ps5: incrementBuild deps
	$(call call_make,ps5)

test-ps4:
	$(call call_make,ps4,test)

test-ps5:
	$(call call_make,ps5,test)

test: test-ps4 test-ps5

clean-ps4:
	$(call call_make,ps4,clean)

clean-ps5:
	$(call call_make,ps5,clean)

clean: clean-ps4 clean-ps5

master-ps4:
	$(call call_make,ps4,master)

master-ps5:
	$(call call_make,ps5,master)

master: master-ps4 master-ps5
