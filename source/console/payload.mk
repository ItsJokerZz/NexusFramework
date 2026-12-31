include path.mk
include deps.mk

SOURCE      := $(shell find source -type f -name '*.cpp')
HEADERS     := $(shell find headers -type f -name '*.hpp')
OBJECTS     := $(patsubst source/%.cpp,$(BUILD_DIR)/%.o,$(SOURCE))
INCLUDES    := $(addprefix -I, $(shell find headers -type d)) $(DEPS_INCLUDES)

WEB_DIR     := ../web
WEB_FILES   := $(shell find $(WEB_DIR) -type f 2>/dev/null)
WEB_SOURCE  := $(BUILD_DIR)/gen/web_assets.cpp
WEB_OBJECT  := $(BUILD_DIR)/gen/web_assets.o
OBJECTS     += $(WEB_OBJECT)

ICON_FILE   := assets/nexus.png
ICON_SOURCE := $(BUILD_DIR)/gen/nexus_icon.cpp
ICON_OBJECT := $(BUILD_DIR)/gen/nexus_icon.o
OBJECTS     += $(ICON_OBJECT)

CFLAGS      := -Wall -Werror -std=c++2b -Wno-unused-variable -Wno-misleading-indentation -O2
CXXFLAGS    := $(CFLAGS) $(DEPS_DEFINES) $(INCLUDES)

PCH         := $(BUILD_DIR)/headers.hpp.pch

$(BUILD_DIR)/commands/connection.o: CXXFLAGS += -D VERSION=\"$(VERSION)\" -D BUILD=$(BUILD)

KERNEL_WRAP := kernel_copyin kernel_copyout kernel_dynlib_dlsym \
	kernel_dynlib_entry_addr kernel_dynlib_fini_addr kernel_dynlib_handle \
	kernel_dynlib_init_addr kernel_dynlib_mapbase_addr kernel_dynlib_obj \
	kernel_dynlib_resolve kernel_get_fw_version kernel_get_proc \
	kernel_get_proc_currdir kernel_get_proc_file kernel_get_proc_jaildir \
	kernel_get_proc_rootdir kernel_get_proc_thread kernel_get_proc_ucred \
	kernel_get_qaflags kernel_get_root_vnode kernel_get_ucred_authid \
	kernel_get_ucred_caps kernel_get_ucred_prison kernel_getint \
	kernel_getlong kernel_getshort kernel_mprotect kernel_patch \
	kernel_proc_copyin kernel_proc_copyout kernel_set_proc_currdir \
	kernel_set_proc_jaildir kernel_set_proc_rootdir kernel_set_qaflags \
	kernel_set_ucred_authid kernel_set_ucred_caps kernel_set_ucred_prison \
	kernel_set_ucred_uid
KERNEL_WRAP_ps4 := kernel_find_pattern
KERNEL_WRAP_ps5 := kernel_overlap_sockets
comma       := ,
WRAP_FLAGS  := $(addprefix -Wl$(comma)--wrap=,$(KERNEL_WRAP) $(KERNEL_WRAP_$(PLATFORM)))

COPY_ELF    := $(BUILD_DIR)/gen/nexus.elf
COPY_NONE   := $(BUILD_DIR)/gen/nexus_copy_none.o
COPY_OBJECT := $(BUILD_DIR)/gen/nexus_copy.o

define link_payload
	@mkdir -p $(dir $@)
	$(CXX) -o $@ $^ $(WRAP_FLAGS) $(STUBS)
	$(STRIP) --strip-unneeded --strip-debug $@
endef

.PHONY: all test clean master
.DEFAULT_GOAL := all

all: $(ELF)

$(ELF): $(OBJECTS) $(COPY_OBJECT) $(DEPS_LIBS)
	$(link_payload)

$(COPY_ELF): $(OBJECTS) $(COPY_NONE) $(DEPS_LIBS)
	$(link_payload)

$(COPY_ELF).gz: $(COPY_ELF)
	gzip -9nc $< > $@

$(COPY_OBJECT): tools/nexus_copy.S $(COPY_ELF).gz
	$(CC) -DCOPY_FILE='"$(COPY_ELF).gz"' -c $< -o $@

$(COPY_NONE): tools/nexus_copy.S
	@mkdir -p $(dir $@)
	$(CC) -c $< -o $@

$(PCH): headers/headers.hpp $(HEADERS) | $(DEPS_LIBS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -fpch-instantiate-templates -x c++-header -c $< -o $@

$(BUILD_DIR)/%.o: source/%.cpp $(PCH) | $(DEPS_LIBS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -include-pch $(PCH) -MMD -MP -c $< -o $@

$(WEB_SOURCE): tools/embed_web.py $(WEB_FILES)
	@mkdir -p $(dir $@)
	python3 tools/embed_web.py $(WEB_DIR) $@

$(WEB_OBJECT): $(WEB_SOURCE) headers/http/web.hpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(ICON_SOURCE): tools/embed_file.py $(ICON_FILE)
	@mkdir -p $(dir $@)
	python3 tools/embed_file.py $(ICON_FILE) nexus_icon $@

$(ICON_OBJECT): $(ICON_SOURCE) headers/core/assets.hpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

-include $(OBJECTS:.o=.d)

test: $(ELF)
	$(DEPLOY) -h $(HOST) -p $(PORT) $^

clean:
	rm -rf $(BUILD_DIR) $(ELF)

master: clean all
