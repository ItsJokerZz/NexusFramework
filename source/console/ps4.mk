PLATFORM    := ps4
HOST        ?= ps4
PORT        ?= 9021

BUILD_DIR   := build/ps4
OUTPUT_DIR  := output

ifdef PS4_PAYLOAD_SDK
	include $(PS4_PAYLOAD_SDK)/toolchain/orbis.mk
else
	$(error PS4_PAYLOAD_SDK is undefined)
endif

STUBS       := -lSceLibcInternal -lkernel_sys -lSceSystemService \
			   -lSceUserService -lSceSysCore -lSceNetCtl -lSceSysmodule

ELF         := $(OUTPUT_DIR)/nexus-ps4.elf
DEPLOY      := $(PS4_DEPLOY)

include payload.mk
