#include "headers.hpp"

bool proc_read(pid_t pid, uintptr_t addr, void *buf, size_t len)
{
  return kernel_proc_copyout(pid, addr, buf, len) == 0;
}

bool proc_write(pid_t pid, const void *buf, uintptr_t addr, size_t len)
{
  return kernel_proc_copyin(pid, buf, addr, len) == 0;
}

bool proc_protect(pid_t pid, uintptr_t addr, size_t len, int prot)
{
#ifdef __PROSPERO__
  return remote_protect(pid, addr, len, prot);
#else
  ScopedAttach target(pid);

  return target && remote_protect(pid, addr, len, prot);
#endif
}

size_t proc_read_checked(pid_t pid, uintptr_t addr, uint8_t *buf, size_t len,
                         bool partial)
{
  if (!len || addr + len < addr)
    return 0;

  proc_vm_maps maps;
  if (!vm_maps_in_range(pid, addr, len, maps))
    return proc_read(pid, addr, buf, len) ? len : 0;

  std::vector<std::pair<uintptr_t, size_t>> pieces;
  size_t covered = 0;

  for (const auto &m : maps.entries)
  {
    if (!m.prot)
      continue;

    const uintptr_t start = std::max<uintptr_t>(m.start, addr);
    const uintptr_t end = std::min<uintptr_t>(m.end, addr + len);

    pieces.push_back({start, end - start});
    covered += end - start;
  }

  if (covered == 0 || (covered != len && !partial))
    return 0;

  if (covered == len)
    return proc_read(pid, addr, buf, len) ? len : 0;

  memset(buf, 0, len);
  size_t got = 0;

  for (const auto &piece : pieces)
    if (proc_read(pid, piece.first, buf + (piece.first - addr), piece.second))
      got += piece.second;

  return got;
}

intptr_t remote_alloc(pid_t pid, size_t len, int prot, uintptr_t hint)
{
#ifdef __PROSPERO__
  intptr_t addr = pt_mmap(pid, hint, len, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

  if (addr > 0 && (prot & PROT_EXEC) && kernel_mprotect(pid, addr, len, prot))
  {
    pt_munmap(pid, addr, len);
    return -1;
  }

  return addr;
#else
  return pt_mmap(pid, hint, len, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
}

bool remote_protect(pid_t pid, uintptr_t addr, size_t len, int prot)
{
#ifdef __PROSPERO__
  return kernel_mprotect(pid, addr, len, prot) == 0;
#else
  return pt_mprotect(pid, addr, len, prot) == 0;
#endif
}

#ifndef __PROSPERO__
namespace
{
  struct EntryProt
  {
    uintptr_t entry;
    uint8_t original;
    uint8_t lifted;
  };

  bool lift_protection(pid_t pid, uintptr_t page, size_t span,
                       std::vector<EntryProt> &saved)
  {
    for (uintptr_t at = page; at < page + span; at += PAGE_SIZE)
    {
      const uintptr_t entry = vm_map_entry_at(pid, at);
      if (!entry)
        return false;

      bool seen = false;
      for (const auto &s : saved)
        seen = seen || s.entry == entry;
      if (seen)
        continue;

      uint8_t prot = 0;
      if (kernel_copyout(entry + VMSPACE_ENTRY_PROT, &prot, 1))
        return false;

      const uint8_t lifted = (uint8_t)(prot | PROT_RWX);
      if (lifted != prot &&
          kernel_copyin(&lifted, entry + VMSPACE_ENTRY_PROT, 1))
        return false;

      saved.push_back({entry, prot, lifted});
    }

    return true;
  }

  void restore_protection(const std::vector<EntryProt> &saved)
  {
    for (const auto &s : saved)
    {
      uint8_t now = 0;

      if (s.lifted != s.original &&
          kernel_copyout(s.entry + VMSPACE_ENTRY_PROT, &now, 1) == 0 &&
          now == s.lifted)
        kernel_copyin(&s.original, s.entry + VMSPACE_ENTRY_PROT, 1);
    }
  }
}
#endif

bool remote_write_code(pid_t pid, const void *buf, uintptr_t addr, size_t len,
                       bool remote_call)
{
  if (proc_write(pid, buf, addr, len))
    return true;

  const uintptr_t page = addr & ~(uintptr_t)(PAGE_SIZE - 1);
  const size_t span =
      (addr + len - page + PAGE_SIZE - 1) & ~(size_t)(PAGE_SIZE - 1);

#ifdef __ORBIS__
  std::vector<EntryProt> saved;
  const bool written = lift_protection(pid, page, span, saved) &&
                       proc_write(pid, buf, addr, len);
  restore_protection(saved);

  if (written || !remote_call)
    return written;
#endif

  return remote_protect(pid, page, span, PROT_RWX) &&
         proc_write(pid, buf, addr, len);
}

intptr_t remote_symbol(pid_t pid, const char *name)
{
  static constexpr const char *modules[] = {
      "libkernel.sprx", "libkernel_sys.sprx", "libkernel_web.sprx",
      "libSceLibcInternal.sprx"};

  uint32_t handles[std::size(modules)];
  size_t count = 0;

  for (const char *module : modules)
    if (kernel_dynlib_handle(pid, module, &handles[count]) == 0)
      count++;

  const std::string_view symbol = name;
  const bool nid =
      symbol.size() == 11 && std::all_of(symbol.begin(), symbol.end(), [](unsigned char c)
                                         { return isalnum(c) || c == '+' || c == '-'; });

  if (nid)
    for (size_t i = 0; i < count; i++)
      if (const intptr_t address = kernel_dynlib_resolve(pid, handles[i], name);
          address > 0)
        return address;

  for (size_t i = 0; i < count; i++)
    if (const intptr_t address = kernel_dynlib_dlsym(pid, handles[i], name);
        address > 0)
      return address;

  return 0;
}

static std::atomic<pid_t> suspended_pid{0};

bool suspend_target(pid_t pid)
{
  if (pid <= 0)
    return false;

  if (dbg::is_attached_to(pid))
    return dbg::stop(pid);

  if (pid == suspended_pid)
    return true;

  release_suspended();

  if (pt_attach(pid))
    return false;

  suspended_pid = pid;
  return true;
}

bool resume_target(pid_t pid)
{
  if (pid > 0 && dbg::is_attached_to(pid))
    return dbg::resume(pid);

  if (pid <= 0 || pid != suspended_pid)
    return false;

  release_suspended();
  return true;
}

void release_suspended()
{
  const pid_t pid = suspended_pid.exchange(0);

  if (pid > 0)
    pt_detach(pid, 0);
}

bool adopt_suspended(pid_t pid)
{
  if (pid <= 0)
    return false;

  pid_t expected = pid;
  return suspended_pid.compare_exchange_strong(expected, 0);
}

ScopedAttach::ScopedAttach(pid_t target)
    : pid(target)
{
  if (pid <= 0)
    return;

  int borrow = dbg::borrow(pid);
  if (borrow != 0)
  {
    borrowed = held = (borrow > 0);
    stop_failed = !held;
    return;
  }

  if (pid == suspended_pid)
    held = true;
  else
  {
    errno = 0;
    held = owned = (pt_attach(pid) == 0);
    if (!held)
      error = errno;
  }
}

std::string ScopedAttach::failure() const
{
  const std::string what = "could not attach to pid " + std::to_string(pid);

  if (pid <= 0)
    return what + ": not a process (pid 0 is the kernel)";
  if (stop_failed)
    return what + ": the debugger traces it and could not stop it";
  if (error == EBUSY)
    return errno_text(what, error) + "; something else already traces it";
  if (error == ESRCH)
    return errno_text(what, error) + "; the process has exited";

  return errno_text(what, error);
}

ScopedAttach::~ScopedAttach()
{
  if (borrowed)
    dbg::give_back(pid);
  else if (owned)
    pt_detach(pid, 0);
}

std::vector<uint8_t> get_elf_bytes(const char *path)
{
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file)
    return {};

  const std::streamoff size = file.tellg();
  if (size <= 0)
    return {};

  std::vector<uint8_t> bytes((size_t)size);
  file.seekg(0);

  if (!file.read(reinterpret_cast<char *>(bytes.data()), size) ||
      !elf_valid(bytes.data(), bytes.size()))
    return {};

  return bytes;
}
