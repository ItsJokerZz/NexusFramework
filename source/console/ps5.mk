PLATFORM    := ps5
HOST        ?= ps5
PORT        ?= 9021

BUILD_DIR   := build/ps5
OUTPUT_DIR  := output

ifdef PS5_PAYLOAD_SDK
	include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
else
	$(error PS5_PAYLOAD_SDK is undefined)
endif

STUBS       := -lSceLibcInternal -lkernel_sys -lSceSystemService \
			   -lSceUserService -lSceSysCore -lSceNotification -lSceNetCtl

ELF         := $(OUTPUT_DIR)/nexus-ps5.elf
DEPLOY      := $(PS5_DEPLOY)

include payload.mk
