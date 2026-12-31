#include "headers.hpp"

namespace
{
  constexpr uint32_t MAX_MAP_ENTRIES = 1u << 20;
  constexpr int MAP_ATTEMPTS = 3;

  struct KernelMapEntry
  {
    uintptr_t addr = 0;
    uintptr_t prev = 0, next = 0, left = 0, right = 0;
    uintptr_t start = 0, end = 0, offset = 0;
    uint32_t prot = 0;
    char name[32] = {};
  };

  struct KernelMap
  {
    uintptr_t header = 0;
    uintptr_t root = 0;
  };

  bool is_kernel_pointer(uintptr_t p)
  {
    return p >= 0xFFFF800000000000 && !(p & 7);
  }

  bool read_entry(uintptr_t addr, KernelMapEntry &e)
  {
    uint8_t raw[VMSPACE_ENTRY_NAME + sizeof(e.name)];

    if (!is_kernel_pointer(addr) || kernel_copyout(addr, raw, sizeof(raw)))
      return false;

    auto field = [&raw](size_t at)
    {
      uintptr_t value;
      memcpy(&value, raw + at, sizeof(value));
      return value;
    };

    e.addr = addr;
    e.prev = field(VMSPACE_ENTRY_PREV);
    e.next = field(VMSPACE_ENTRY_NEXT);
    e.left = field(VMSPACE_ENTRY_LEFT);
    e.right = field(VMSPACE_ENTRY_RIGHT);
    e.start = field(VMSPACE_ENTRY_START);
    e.end = field(VMSPACE_ENTRY_END);
    e.offset = field(VMSPACE_ENTRY_OFFSET);
    e.prot = raw[VMSPACE_ENTRY_PROT] & VMSPACE_PROT_MASK;
    memcpy(e.name, raw + VMSPACE_ENTRY_NAME, sizeof(e.name));

    return true;
  }

  uintptr_t next_of(uintptr_t entry)
  {
    uintptr_t next = 0;
    return kernel_copyout(entry + VMSPACE_ENTRY_NEXT, &next, sizeof(next)) ? 0
                                                                           : next;
  }

  bool open_map(pid_t pid, KernelMap &map)
  {
    const uintptr_t proc = (uintptr_t)kernel_get_proc(pid);
    if (!proc)
      return false;

    if (kernel_copyout(proc + PROC_VMSPACE_OFFSET, &map.header,
                       sizeof(map.header)) ||
        !is_kernel_pointer(map.header))
      return false;

    if (KERNEL_OFFSET_VMSPACE_P_ROOT &&
        kernel_copyout(map.header + KERNEL_OFFSET_VMSPACE_P_ROOT, &map.root,
                       sizeof(map.root)))
      map.root = 0;

    return true;
  }

  struct Hint
  {
    uintptr_t header = 0, entry = 0;
    uintptr_t start = 0, end = 0;
    uint64_t time = 0;
  };

  constexpr uint64_t HINT_MS = 2000;

  pthread_mutex_t g_hint_mutex = PTHREAD_MUTEX_INITIALIZER;
  Hint g_hints[32];
  size_t g_next_hint = 0;

  void remember(const KernelMap &map, const KernelMapEntry &e)
  {
    MutexLock lock(g_hint_mutex);

    Hint *slot = nullptr;
    for (Hint &h : g_hints)
      if (h.header == map.header && h.entry == e.addr)
        slot = &h;

    if (!slot)
      slot = &g_hints[g_next_hint++ % std::size(g_hints)];

    *slot = {map.header, e.addr, e.start, e.end, monotonic_ms()};
  }

  bool recall(const KernelMap &map, uintptr_t addr, KernelMapEntry &e)
  {
    uintptr_t entry = 0;
    {
      MutexLock lock(g_hint_mutex);
      const uint64_t now = monotonic_ms();

      for (const Hint &h : g_hints)
        if (h.header == map.header && addr >= h.start && addr < h.end &&
            now - h.time < HINT_MS)
          entry = h.entry;
    }

    return entry && read_entry(entry, e) && addr >= e.start && addr < e.end &&
           is_kernel_pointer(e.prev) && next_of(e.prev) == entry;
  }

  bool search_tree(const KernelMap &map, uintptr_t addr, KernelMapEntry &e)
  {
    KernelMapEntry below, above;
    uintptr_t at = map.root;

    if (!at)
      return false;

    for (uint32_t depth = 0; at; depth++)
    {
      if (depth == MAX_MAP_ENTRIES || !read_entry(at, e) || e.start > e.end)
        return false;

      if (addr < e.start)
      {
        above = e;
        at = e.left;
      }
      else if (addr >= e.end)
      {
        below = e;
        at = e.right;
      }
      else
        return true;
    }

    const uintptr_t after = below.addr ? below.next : next_of(map.header);
    if (after != (above.addr ? above.addr : map.header))
      return false;

    e = above;
    e.addr = after;
    return true;
  }

  bool search_list(const KernelMap &map, uintptr_t addr, KernelMapEntry &e)
  {
    uintptr_t at = next_of(map.header);

    for (uint32_t i = 0; i < MAX_MAP_ENTRIES && at != map.header; i++)
    {
      if (!read_entry(at, e))
        return false;
      if (e.end > addr)
        return true;
      at = e.next;
    }

    e = {};
    e.addr = map.header;
    return at == map.header;
  }

  bool find_entry(const KernelMap &map, uintptr_t addr, KernelMapEntry &e)
  {
    if (recall(map, addr, e))
      return true;

    bool found = false;
    for (int i = 0; i < MAP_ATTEMPTS && !found; i++)
    {
      KernelMap now = map;
      if (i && map.root &&
          kernel_copyout(map.header + KERNEL_OFFSET_VMSPACE_P_ROOT, &now.root,
                         sizeof(now.root)))
        break;

      found = search_tree(now, addr, e);
    }

    if (!found && !search_list(map, addr, e))
      return false;

    if (e.addr != map.header && addr >= e.start)
      remember(map, e);

    return true;
  }

  proc_vm_map_entry describe(const KernelMapEntry &e, size_t index)
  {
    proc_vm_map_entry out{};

    out.start = e.start;
    out.end = e.end;
    out.size = e.end - e.start;
    out.offset = e.offset;
    out.prot = e.prot;

    const std::string name = printable(e.name, sizeof(e.name));
    if (!name.empty())
      strncpy(out.name, name.c_str(), sizeof(out.name) - 1);
    else
      snprintf(out.name, sizeof(out.name), "(NoName)%zu", index);

    return out;
  }

  bool collect(const KernelMap &map, KernelMapEntry e, uintptr_t end,
               proc_vm_maps &maps)
  {
    for (uint32_t i = 0; e.addr != map.header && e.start < end; i++)
    {
      if (i == MAX_MAP_ENTRIES)
        return false;

      if (e.end > e.start)
        maps.entries.push_back(describe(e, i));

      if (e.next == map.header)
        break;

      const uintptr_t from = e.end;
      if (!read_entry(e.next, e) || e.start < from || e.end < e.start)
        return false;
    }

    return true;
  }
}

proc_vm_maps get_vm_maps(pid_t pid)
{
  proc_vm_maps best;

  for (int i = 0; i < MAP_ATTEMPTS; i++)
  {
    KernelMap map;
    KernelMapEntry first;
    proc_vm_maps maps;

    if (!open_map(pid, map))
      break;

    const uintptr_t at = next_of(map.header);
    if (at == map.header)
      break;

    maps.entries.reserve(best.entries.size());
    const bool whole =
        read_entry(at, first) && collect(map, first, UINTPTR_MAX, maps);

    if (whole || maps.entries.size() > best.entries.size())
      best = std::move(maps);
    if (whole)
      break;
  }

  return best;
}

bool vm_maps_in_range(pid_t pid, uintptr_t addr, size_t len,
                      proc_vm_maps &maps)
{
  for (int i = 0; i < MAP_ATTEMPTS; i++)
  {
    KernelMap map;
    KernelMapEntry first;

    maps.entries.clear();

    if (!open_map(pid, map))
      return false;
    if (find_entry(map, addr, first) && collect(map, first, addr + len, maps))
      return true;
  }

  maps.entries.clear();
  return false;
}

uintptr_t vm_map_entry_at(pid_t pid, uintptr_t addr)
{
  KernelMap map;
  KernelMapEntry e;

  if (!open_map(pid, map) || !find_entry(map, addr, e))
    return 0;

  return e.addr != map.header && addr >= e.start ? e.addr : 0;
}

namespace
{
  constexpr uint64_t MAP_CACHE_MS = 2000;

  pthread_mutex_t g_map_mutex = PTHREAD_MUTEX_INITIALIZER;
  pid_t g_map_pid = -1;
  uint64_t g_map_time = 0;
  proc_vm_maps g_map_cache;
}

proc_vm_maps cached_vm_maps(pid_t pid, bool refresh)
{
  if (!refresh)
  {
    MutexLock lock(g_map_mutex);

    if (g_map_pid == pid && monotonic_ms() - g_map_time < MAP_CACHE_MS &&
        !g_map_cache.entries.empty())
      return g_map_cache;
  }

  proc_vm_maps maps = get_vm_maps(pid);

  MutexLock lock(g_map_mutex);
  g_map_cache = maps;
  g_map_pid = pid;
  g_map_time = monotonic_ms();

  return maps;
}
