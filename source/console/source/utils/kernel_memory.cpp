#include "headers.hpp"

#ifdef __PROSPERO__
extern "C" int sceKernelMprotect(void *address, size_t length, int prot);
#else
struct thread;

struct kexec_args
{
  int (*function)(struct thread *, struct kexec_args *);
  long values[5];
};

extern "C" int kexec(int (*function)(struct thread *, struct kexec_args *), ...);
#endif

namespace
{
#ifdef __PROSPERO__
  constexpr uint64_t DATA_SPAN_MAX = 0x10000000;
#endif
  constexpr uint64_t DMAP_WINDOW = 1ULL << 39;
  constexpr uint64_t PAGE = 0x1000;

  constexpr size_t AVAIL_PAIRS_MIN = 3;
  constexpr size_t AVAIL_PAIRS_MAX = 64;
  constexpr uint64_t AVAIL_FIRST_MAX = 0x1000000;
  constexpr uint64_t AVAIL_TOP_MIN = 1ULL << 32;
  constexpr uint64_t AVAIL_TOP_MAX = 1ULL << 38;
  constexpr size_t SCAN_CHUNK = 0x100000;
  constexpr size_t SCAN_OVERLAP = (AVAIL_PAIRS_MAX + 1) * 16;

  struct range
  {
    uint64_t start;
    uint64_t end;
  };

  std::once_flag g_once;
  std::once_flag g_ram_once;
  std::vector<range> g_code;
  std::vector<range> g_data_phys;
  std::vector<range> g_ram;
  uint64_t g_data_end = 0;

  void merge(std::vector<range> &ranges)
  {
    std::sort(ranges.begin(), ranges.end(),
              [](const range &a, const range &b) { return a.start < b.start; });

    std::vector<range> merged;

    for (const range &r : ranges)
    {
      if (!merged.empty() && r.start <= merged.back().end)
        merged.back().end = std::max(merged.back().end, r.end);
      else
        merged.push_back(r);
    }

    ranges.swap(merged);
  }

  bool inside(const std::vector<range> &ranges, uint64_t start, uint64_t end)
  {
    for (const range &r : ranges)
      if (start >= r.start && end <= r.end)
        return true;

    return false;
  }

  bool overlaps(const std::vector<range> &ranges, uint64_t start, uint64_t end)
  {
    for (const range &r : ranges)
      if (start < r.end && end > r.start)
        return true;

    return false;
  }

  constexpr uint64_t FRAME = 0xffffffffff000ull;
  constexpr uint64_t PRESENT = 1, WRITABLE = 2, LARGE = 0x80, NO_EXECUTE = 1ull << 63;
#ifdef __PROSPERO__
  constexpr uint64_t EXECUTE_ONLY = 1ull << 58;
#endif
  constexpr size_t TABLE_ENTRIES = 512;

  std::once_flag g_root_once;
  uint64_t g_root = 0;

  bool read_table(uint64_t physical, uint64_t (&table)[TABLE_ENTRIES])
  {
    return kernel_copyout(KERNEL_ADDRESS_DMAP_BASE + physical, table, sizeof(table)) == 0;
  }

  uint64_t root_of(pid_t pid)
  {
    const uint64_t dmap = KERNEL_ADDRESS_DMAP_BASE;
    const uint64_t proc = kernel_get_proc(pid);
    uint64_t space = 0, words[128] = {};

    if (!dmap || !proc || kernel_copyout(proc + KERNEL_OFFSET_PROC_P_VMSPACE, &space, sizeof(space)) ||
        !space || kernel_copyout(space, words, sizeof(words)))
      return 0;

    for (size_t i = 0; i + 1 < std::size(words); i++)
      if (words[i + 1] && !(words[i + 1] & ~FRAME) && words[i] == dmap + words[i + 1])
        return words[i + 1];

    return 0;
  }

  void find_root() { g_root = root_of(0); }

  struct page
  {
    uint64_t entry;
    uint64_t size;
    bool writable;
  };

  bool find_page_from(uint64_t root, uint64_t va, page &out)
  {
    uint64_t entry = root;
    if (!entry)
      return false;

    out.writable = true;

    for (int bit = 39; bit >= 12; bit -= 9)
    {
      const uint64_t at = (entry & FRAME) + ((va >> bit) & (TABLE_ENTRIES - 1)) * 8;

      if (kernel_copyout(KERNEL_ADDRESS_DMAP_BASE + at, &entry, sizeof(entry)) || !(entry & PRESENT))
        return false;

      out.writable = out.writable && entry & WRITABLE;

      if (bit == 12 || ((entry & LARGE) && bit < 39))
      {
        out.entry = entry;
        out.size = 1ull << bit;
        return true;
      }
    }

    return false;
  }

  bool find_page(uint64_t va, page &out)
  {
    std::call_once(g_root_once, find_root);
    return find_page_from(g_root, va, out);
  }

  bool translate(uint64_t va, unsigned long &pa, unsigned long &len)
  {
#ifdef __PROSPERO__
    return kernel_proc_getpaddr(0, va, &pa, &len) == 0;
#else
    page found;
    if (!find_page(va, found))
      return false;

    pa = (found.entry & FRAME & ~(found.size - 1)) | (va & (found.size - 1));
    len = found.size - (va & (found.size - 1));
    return true;
#endif
  }

#ifdef __PROSPERO__
  std::atomic<bool> g_code_open{false};

  bool rwx_allowed()
  {
    constexpr size_t LENGTH = 0x4000;

    void *probe = mmap(nullptr, LENGTH, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (probe == MAP_FAILED)
      return false;

    const bool allowed = sceKernelMprotect(probe, LENGTH, PROT_READ | PROT_WRITE | PROT_EXEC) == 0;
    munmap(probe, LENGTH);
    return allowed;
  }

  bool code_pages_open()
  {
    bool any = false;

    for (uint64_t va = KERNEL_ADDRESS_TEXT_BASE; va < KERNEL_ADDRESS_DATA_BASE;)
    {
      page found;
      if (!find_page(va, found))
      {
        va = (va + PAGE) & ~(PAGE - 1);
        continue;
      }

      if (!found.writable || found.entry & EXECUTE_ONLY)
        return false;

      any = true;
      va = (va + found.size) & ~(found.size - 1);
    }

    return any;
  }

  uintptr_t syscall_instruction()
  {
    static const uintptr_t at = []() -> uintptr_t
    {
      constexpr size_t OFFSET = 10;
      unsigned handle = 0;

      for (const char *module : {"libkernel_sys.sprx", "libkernel.sprx", "libkernel_web.sprx"})
      {
        if (kernel_dynlib_handle(getpid(), module, &handle))
          continue;

        const long stub = kernel_dynlib_dlsym(getpid(), handle, "getppid");
        uint8_t code[2] = {};

        if (stub > 0 && proc_read(getpid(), (uintptr_t)stub + OFFSET, code, sizeof(code)) &&
            code[0] == 0x0F && code[1] == 0x05)
          return (uintptr_t)stub + OFFSET;
      }

      return 0;
    }();

    return at;
  }

  bool kstuff_msr(uint32_t reg, uint64_t &value)
  {
    constexpr uint64_t CALL = 0x300000027;

    const uintptr_t at = syscall_instruction();
    if (!at)
      return false;

    constexpr uint64_t RED_ZONE = 128;
    uint64_t result = CALL;

    asm volatile("sub %[zone], %%rsp\n\t"
                 "call *%[at]\n\t"
                 "add %[zone], %%rsp"
                 : "+a"(result)
                 : [at] "b"(at), "D"((uint64_t)reg), [zone] "i"(RED_ZONE)
                 : "rcx", "rdx", "rsi", "r8", "r9", "r10", "r11", "memory", "cc");

    value = result;
    return result != ~0ull;
  }

  bool kstuff_reads_msrs()
  {
    static std::atomic<bool> known{false};
    if (known)
      return true;

    constexpr uint32_t EFER = 0xC0000080;
    constexpr uint64_t LONG_MODE = 0x501;

    uint64_t efer = 0;
    if (!kstuff_msr(EFER, efer) || (efer & LONG_MODE) != LONG_MODE || efer == (uint64_t)getppid())
      return false;

    known = true;
    return true;
  }
#else
  int msr_in_kernel(struct thread *, struct kexec_args *args)
  {
    const auto rdmsr_safe = reinterpret_cast<int (*)(unsigned, uint64_t *)>(args->values[0]);
    uint64_t value = 0;

    const int error = rdmsr_safe((unsigned)args->values[1], &value);
    if (!error)
      *reinterpret_cast<volatile uint64_t *>(args->values[2]) = value;

    return error;
  }

  unsigned long find_msr_reader()
  {
    static const unsigned long at = []
    {
      constexpr unsigned CODE_MAX = 0xD00000;
      const unsigned size = (unsigned)std::min<unsigned long>(KERNEL_IMAGE_SIZE, CODE_MAX);

      unsigned long found = 0;
      for (const char *pattern :
           {"654C8B0425200000004C8B0D????????4D8988????????89F90F3248C1E220",
            "654C8B04252000000049C780????????????????89F90F3248C1E220"})
        if (!found)
          found = kernel_find_pattern(KERNEL_ADDRESS_IMAGE_BASE, size, pattern);

      return found;
    }();

    return at;
  }
#endif

  int entry_prot(uint64_t entry, int above)
  {
    int prot = above;

    if (!(entry & WRITABLE))
      prot &= ~PROT_WRITE;
    if (entry & NO_EXECUTE)
      prot &= ~PROT_EXEC;

    return prot;
  }

  struct MapWalk
  {
    std::vector<kmem::mapping> &out;
    size_t max;
    bool full = false;

    void add(uint64_t va, uint64_t pa, uint64_t size, int prot)
    {
      if (!out.empty())
      {
        kmem::mapping &last = out.back();

        if (last.end == va && last.prot == prot && last.physical + (last.end - last.start) == pa)
        {
          last.end += size;
          return;
        }
      }

      if (out.size() >= max)
        full = true;
      else
        out.push_back({va, va + size, pa, prot});
    }

    bool visit(uint64_t physical, uint64_t base, int bit, int prot)
    {
      uint64_t table[TABLE_ENTRIES];
      if (!read_table(physical, table))
        return false;

      for (size_t i = bit == 39 ? TABLE_ENTRIES / 2 : 0; i < TABLE_ENTRIES && !full && !unloaded; i++)
      {
        const uint64_t entry = table[i];
        if (!(entry & PRESENT) || (bit == 39 && (entry & FRAME) == physical))
          continue;

        const uint64_t size = 1ull << bit;
        uint64_t va = base + i * size;
        if (bit == 39)
          va |= 0xffff000000000000ull;

        const int now = entry_prot(entry, prot);

        if (bit == 12 || ((entry & LARGE) && bit < 39))
          add(va, entry & FRAME & ~(size - 1), size, now);
        else
          visit(entry & FRAME, va, bit - 9, now);
      }

      return true;
    }
  };

  uint64_t walk(uint64_t from, uint64_t to, std::vector<range> &out, bool stop_at_hole)
  {
    uint64_t va = from;

    while (va < to)
    {
      unsigned long pa = 0, len = 0;

      if (!translate(va, pa, len) || !len)
      {
        if (stop_at_hole)
          break;

        va = (va + PAGE) & ~(PAGE - 1);
        continue;
      }

      len = std::min<uint64_t>(len, to - va);
      out.push_back({pa, pa + len});
      va += len;
    }

    return va;
  }

  uint64_t data_start()
  {
#ifdef __PROSPERO__
    return KERNEL_ADDRESS_DATA_BASE;
#else
    return KERNEL_ADDRESS_IMAGE_BASE;
#endif
  }

  void load()
  {
#ifdef __ORBIS__
    g_data_end = walk(data_start(), data_start() + KERNEL_IMAGE_SIZE, g_data_phys, true);
    merge(g_data_phys);
#else
    walk(KERNEL_ADDRESS_TEXT_BASE, KERNEL_ADDRESS_DATA_BASE, g_code, false);
    g_data_end = walk(KERNEL_ADDRESS_DATA_BASE,
                      KERNEL_ADDRESS_DATA_BASE + DATA_SPAN_MAX, g_data_phys, true);
    merge(g_code);
    merge(g_data_phys);
#endif
  }

  bool avail_list(const uint64_t *q, size_t n, std::vector<range> &out)
  {
    out.clear();

    if (n < 6 || q[0] >= AVAIL_FIRST_MAX)
      return false;

    uint64_t last = 0;

    for (size_t k = 0; k + 1 < n && k / 2 <= AVAIL_PAIRS_MAX; k += 2)
    {
      const uint64_t s = q[k], e = q[k + 1];

      if (!s && !e)
        return out.size() >= AVAIL_PAIRS_MIN && last >= AVAIL_TOP_MIN && last <= AVAIL_TOP_MAX;

      if ((s | e) & (PAGE - 1) || e <= s || s < last)
        return false;

      out.push_back({s, e});
      last = e;
    }

    return false;
  }

  void load_ram()
  {
    std::call_once(g_once, load);

    const uint64_t t0 = monotonic_ms();
    std::vector<uint8_t> buf(SCAN_CHUNK + SCAN_OVERLAP);
    std::vector<range> found, best;
    uint64_t best_bytes = ~0ULL;
    size_t candidates = 0;

    for (uint64_t at = data_start(); at < g_data_end; at += SCAN_CHUNK)
    {
      const size_t len = std::min<uint64_t>(buf.size(), g_data_end - at);

      if (kernel_copyout(at, buf.data(), len))
        continue;

      const uint64_t *q = reinterpret_cast<const uint64_t *>(buf.data());
      const size_t words = len / 8;
      const size_t starts = std::min<size_t>(words, SCAN_CHUNK / 8);

      for (size_t i = 0; i < starts; ++i)
      {
        if (q[i] >= AVAIL_FIRST_MAX)
          continue;

        if (!avail_list(q + i, words - i, found))
          continue;

        ++candidates;
        i += found.size() * 2 + 1;

        bool covers = true;

        for (const range &r : g_data_phys)
          if (!inside(found, r.start, r.end))
          {
            covers = false;
            break;
          }

        uint64_t bytes = 0;

        for (const range &r : found)
          bytes += r.end - r.start;

        if (covers && bytes < best_bytes)
        {
          best = found;
          best_bytes = bytes;
        }
      }
    }

    g_ram = best;
    merge(g_ram);

    log_message("[kernel] %zu physical memory list(s) in kernel data, kept %zu range(s) "
                "with %lu MiB up to %#lx, in %lu ms",
                candidates, g_ram.size(), (unsigned long)(best_bytes == ~0ULL ? 0 : best_bytes >> 20),
                (unsigned long)(g_ram.empty() ? 0 : g_ram.back().end),
                (unsigned long)(monotonic_ms() - t0));
  }

  std::string page_refusal(uint64_t va, uint64_t pa, uint64_t length)
  {
    char why[160];

    if (overlaps(g_code, pa, pa + length) && !kmem::get_code_access().open())
      snprintf(why, sizeof(why),
               "%#lx is the kernel's code (physical %#lx), which is execute-only",
               (unsigned long)va, (unsigned long)pa);
    else if (!inside(g_ram, pa, pa + length))
      snprintf(why, sizeof(why), "%#lx is not RAM (physical %#lx)",
               (unsigned long)va, (unsigned long)pa);
    else
      return "";

    return why;
  }
}

namespace kmem
{
  std::string refusal(uintptr_t address, size_t length)
  {
#ifdef __PROSPERO__
    std::call_once(g_once, load);

    if (!length || address + length < address)
      return "the range wraps around the address space";

    const uint64_t end = address + length;

    if (address < KERNEL_ADDRESS_DATA_BASE && end > KERNEL_ADDRESS_TEXT_BASE)
    {
      if (!get_code_access().open())
        return "the range touches the kernel's code, which the hypervisor keeps execute-only";

      for (uint64_t va = address; va < std::min<uint64_t>(end, KERNEL_ADDRESS_DATA_BASE);)
      {
        unsigned long pa = 0, len = 0;
        if (!translate(va, pa, len) || !len)
          return "part of the range is not mapped";
        va += len;
      }

      if (end <= g_data_end)
        return "";
    }

    if (address >= KERNEL_ADDRESS_DATA_BASE && end <= g_data_end)
      return "";

    std::call_once(g_ram_once, load_ram);

    if (g_ram.empty())
      return "the kernel's list of physical memory was not found, so only kernel data "
             "can be checked";

    const uint64_t dmap = KERNEL_ADDRESS_DMAP_BASE;

    if (address >= dmap && end <= dmap + DMAP_WINDOW)
      return page_refusal(address, address - dmap, length);

    for (uint64_t va = address; va < end;)
    {
      unsigned long pa = 0, len = 0;

      if (!translate(va, pa, len) || !len)
      {
        char why[96];
        snprintf(why, sizeof(why), "%#lx is not mapped", (unsigned long)va);
        return why;
      }

      len = std::min<uint64_t>(len, end - va);

      std::string why = page_refusal(va, pa, len);

      if (!why.empty())
        return why;

      va += len;
    }
#else
    (void)address;
    (void)length;
#endif

    return "";
  }

  layout get_layout()
  {
#ifdef __PROSPERO__
    std::call_once(g_once, load);
    return {KERNEL_ADDRESS_TEXT_BASE, KERNEL_ADDRESS_DATA_BASE, g_data_end,
            KERNEL_ADDRESS_DMAP_BASE};
#else
    return {KERNEL_ADDRESS_IMAGE_BASE, 0, 0, KERNEL_ADDRESS_DMAP_BASE};
#endif
  }

  code_access get_code_access()
  {
#ifdef __PROSPERO__
    if (g_code_open)
      return {true, true};

    const code_access now = {rwx_allowed(), code_pages_open()};

    if (now.open())
    {
      g_code_open = true;
      log_message("[kernel] the kernel's code is readable and writable; its limits are lifted");
    }

    return now;
#else
    return {true, true};
#endif
  }

  bool uncached(pid_t pid, uintptr_t address)
  {
    constexpr uint64_t CACHE_DISABLE = 0x10;

    page found;
    return find_page_from(root_of(pid), address, found) && found.entry & CACHE_DISABLE;
  }

  uint64_t image_size()
  {
#ifdef __PROSPERO__
    std::call_once(g_once, load);
    return g_data_end - KERNEL_ADDRESS_TEXT_BASE;
#else
    return KERNEL_IMAGE_SIZE;
#endif
  }

  bool read_image(uint64_t offset, void *out, size_t length)
  {
#ifdef __PROSPERO__
    uint8_t *to = static_cast<uint8_t *>(out);
    memset(to, 0, length);

    for (size_t done = 0; done < length;)
    {
      const uint64_t va = KERNEL_ADDRESS_TEXT_BASE + offset + done;
      unsigned long pa = 0, len = 0;

      if (!translate(va, pa, len) || !len)
      {
        done += std::min<uint64_t>(length - done, PAGE - (va & (PAGE - 1)));
        continue;
      }

      len = std::min<uint64_t>(len, length - done);
      if (kernel_copyout(va, to + done, len))
        return false;
      done += len;
    }

    return true;
#else
    return kernel_copyout(KERNEL_ADDRESS_IMAGE_BASE + offset, out, length) == 0;
#endif
  }

  bool read_msr(uint32_t reg, uint64_t &value, std::string &error)
  {
    value = 0;

#ifdef __PROSPERO__
    if (!kstuff_reads_msrs())
    {
      error = "kstuff is not running, and it is what reads these registers on PS5";
      return false;
    }

    if (kstuff_msr(reg, value))
      return true;

    value = 0;
#else
    const unsigned long reader = find_msr_reader();
    if (!reader)
    {
      error = "the kernel's own reader was not found on this firmware";
      return false;
    }

    if (kexec(msr_in_kernel, reader, (long)reg, &value) == 0)
      return true;
#endif

    error = "the processor has no register " + to_hex(reg) + ", or refuses to read it";
    return false;
  }

  bool list_mappings(size_t max, std::vector<mapping> &out, std::string &error)
  {
    std::call_once(g_root_once, find_root);
    out.clear();

    if (!g_root)
    {
      error = "the kernel's page tables were not found on this firmware";
      return false;
    }

    MapWalk walk{out, max};
    if (!walk.visit(g_root, 0, 39, PROT_READ | PROT_WRITE | PROT_EXEC))
    {
      error = "the kernel's page tables could not be read";
      return false;
    }

    return true;
  }

  std::string physical_refusal(uint64_t address, uint64_t length)
  {
    if (!length || address + length < address)
      return "the range wraps around";

    if (!KERNEL_ADDRESS_DMAP_BASE)
      return "the kernel's window on physical memory was not found on this firmware";

    std::call_once(g_ram_once, load_ram);

    if (g_ram.empty())
      return "the kernel's list of physical memory was not found, so the range cannot be checked";

    return page_refusal(address, address, length);
  }
}
