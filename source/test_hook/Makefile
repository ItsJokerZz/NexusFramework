CXX      = clang++
OBJCOPY  = llvm-objcopy
LD       = ld.lld
NM       = llvm-nm
PYTHON   = python3

TARGET   = x86_64-unknown-freebsd
SRC      = shell.cpp
OBJ      = shell.o
ELF      = shell.elf
BIN      = shell.bin

CXXFLAGS = -target $(TARGET) -std=c++17 -Oz -fPIC -fno-stack-protector -ffreestanding -fno-builtin \
           -fno-exceptions -fno-rtti -fno-asynchronous-unwind-tables -Wall
LDFLAGS  = --oformat=elf64-x86-64-freebsd

define LINKER_SCRIPT
OUTPUT_FORMAT("elf64-x86-64-freebsd")
OUTPUT_ARCH(i386:x86-64)

SECTIONS
{
    . = 0;

    .text : {
        *(.text .text.*)
    }

    .rodata : {
        *(.rodata .rodata.*)
    }

    .data : {
        *(.data .data.*)
    }

    .nx_import : ALIGN(8) {
        __nx_import_start = .;
        *(.nx_import)
        __nx_import_end = .;
    }

    .bss : ALIGN(8) {
        *(.bss .bss.*)
        *(COMMON)
    }

    __nx_end = .;

    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
endef
export LINKER_SCRIPT

define APPEND_SCRIPT
import sys, struct, subprocess

elf  = sys.argv[1]
bin_ = sys.argv[2]

out = subprocess.check_output(["llvm-nm", "--defined-only", "--numeric-sort", elf]).decode()

syms, marks = [], {}
for line in out.strip().splitlines():
    parts = line.split(None, 2)
    if len(parts) != 3:
        continue
    addr, kind, name = int(parts[0], 16), parts[1], parts[2].strip()
    if name in ('__nx_import_start', '__nx_import_end', '__nx_end'):
        marks[name] = addr
    elif kind in 'TtDdRrBb':
        syms.append((name, addr, kind))

start, end = marks.get('__nx_import_start', 0), marks.get('__nx_import_end', 0)
table = []
for name, addr, kind in syms:
    if start <= addr < end and kind in 'Dd':
        name = 'nx_import_' + name
    table.append((name, addr))
if '__nx_end' in marks:
    table.append(('__nx_end', marks['__nx_end']))

if not any(n == '_start' for n, _ in table):
    sys.exit('no _start: the blob needs NX_START')

payload = open(bin_, 'rb').read()
MAGIC = 0x584E4600

trailer = b''
for name, offset in table:
    trailer += name.encode('ascii') + b'\x00' + struct.pack('<I', offset)
trailer += struct.pack('<III', len(table), len(payload), MAGIC)

with open(bin_, 'wb') as f:
    f.write(payload)
    f.write(trailer)

imports = [n[len('nx_import_'):] for n, _ in table if n.startswith('nx_import_')]
hooks = [n[:-3] for n, _ in table if n.endswith('_og') and (n[:-3] + '_hk') in dict(table)]
print('Imports: %s' % (', '.join(imports) or 'none'))
print('Hooks:   %s' % (', '.join(hooks) or 'none'))
print('Stop:    %s' % ('_stop runs on uninstall' if any(n == '_stop' for n, _ in table) else 'none (add NX_STOP to undo what _start does)'))
endef
export APPEND_SCRIPT

all: $(BIN)

$(OBJ): $(SRC) nexus_hook.h
	$(CXX) $(CXXFLAGS) -c $(SRC) -o $(OBJ)

$(ELF): $(OBJ)
	@printf "%s\n" "$$LINKER_SCRIPT" > .linker.tmp.ld
	$(LD) -T .linker.tmp.ld $(LDFLAGS) $(OBJ) -o $(ELF)
	@rm -f .linker.tmp.ld

$(BIN): $(ELF)
	$(OBJCOPY) -O binary $(ELF) $(BIN)
	@printf "%s\n" "$$APPEND_SCRIPT" | $(PYTHON) - $(ELF) $(BIN)
	@printf "Size:    %s bytes\n" $$(wc -c < $(BIN))
	@rm -f $(OBJ)

clean:
	@rm -f $(OBJ) $(ELF) $(BIN)

master:
	@clear
	$(MAKE) clean
	$(MAKE) all

.PHONY: all clean master
