#pragma once

#define PROT_RWX (PROT_READ | PROT_WRITE | PROT_EXEC)

#ifdef __PROSPERO__
#define PROC_VMSPACE_OFFSET KERNEL_OFFSET_PROC_P_VMSPACE
#define VMSPACE_ENTRY_OFFSET 0x58
#define VMSPACE_ENTRY_PROT 0x64
#define VMSPACE_ENTRY_NAME 0x142
#else
#define PROC_VMSPACE_OFFSET 0x168
#define VMSPACE_ENTRY_OFFSET 0x50
#define VMSPACE_ENTRY_PROT 0x5C
#define VMSPACE_ENTRY_NAME 0x8D
#endif

#define VMSPACE_ENTRY_PREV 0x00
#define VMSPACE_ENTRY_NEXT 0x08
#define VMSPACE_ENTRY_LEFT 0x10
#define VMSPACE_ENTRY_RIGHT 0x18
#define VMSPACE_ENTRY_START 0x20
#define VMSPACE_ENTRY_END 0x28
#define VMSPACE_PROT_MASK 0x7

struct proc_vm_map_entry
{
  uintptr_t start;
  uintptr_t end;
  uintptr_t size;
  uintptr_t offset;
  uint32_t prot;
  char name[32];
};

struct proc_vm_maps
{
  std::vector<proc_vm_map_entry> entries;
};

proc_vm_maps get_vm_maps(pid_t pid);

proc_vm_maps cached_vm_maps(pid_t pid, bool refresh = false);

bool vm_maps_in_range(pid_t pid, uintptr_t addr, size_t len,
                      proc_vm_maps &maps);

uintptr_t vm_map_entry_at(pid_t pid, uintptr_t addr);

bool proc_read(pid_t pid, uintptr_t addr, void *buf, size_t len);
bool proc_write(pid_t pid, const void *buf, uintptr_t addr, size_t len);
bool proc_protect(pid_t pid, uintptr_t addr, size_t len, int prot);

size_t proc_read_checked(pid_t pid, uintptr_t addr, uint8_t *buf, size_t len,
                         bool partial);

intptr_t remote_alloc(pid_t pid, size_t len, int prot, uintptr_t hint = 0);
bool remote_protect(pid_t pid, uintptr_t addr, size_t len, int prot);
bool remote_write_code(pid_t pid, const void *buf, uintptr_t addr, size_t len,
                       bool remote_call = true);
intptr_t remote_symbol(pid_t pid, const char *name);

bool suspend_target(pid_t pid);
bool resume_target(pid_t pid);
void release_suspended();

bool adopt_suspended(pid_t pid);

struct ScopedAttach
{
  pid_t pid;
  bool owned = false;
  bool held = false;
  bool borrowed = false;

  int error = 0;
  bool stop_failed = false;

  explicit ScopedAttach(pid_t target);
  ~ScopedAttach();

  explicit operator bool() const { return held; }

  std::string failure() const;

  ScopedAttach(const ScopedAttach &) = delete;
  ScopedAttach &operator=(const ScopedAttach &) = delete;
};

std::vector<uint8_t> get_elf_bytes(const char *path);
