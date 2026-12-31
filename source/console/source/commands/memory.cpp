#include "headers.hpp"

namespace cmds
{
  namespace memory
  {
    namespace
    {
      constexpr uint64_t PAGE = 0x4000;

      struct TargetLock
      {
        const bool held;

        TargetLock() : held(target_lock_acquire(TARGET_LOCK_TIMEOUT_MS)) {}
        ~TargetLock()
        {
          if (held)
            target_lock_release();
        }

        TargetLock(const TargetLock &) = delete;
        TargetLock &operator=(const TargetLock &) = delete;
      };

      constexpr size_t MAX_TRACKED = 4096;
      constexpr size_t MAX_BATCH = 65535;
      constexpr uint64_t MAX_BATCH_BYTES = 16 * 1024 * 1024;

      std::string hex_bytes(const std::vector<uint8_t> &bytes)
      {
        static constexpr char digits[] = "0123456789ABCDEF";
        std::string out;
        out.reserve(bytes.size() * 2);

        for (const uint8_t b : bytes)
        {
          out += digits[b >> 4];
          out += digits[b & 15];
        }

        return out;
      }

      struct Allocation
      {
        pid_t pid;
        struct timeval started;
        uintptr_t address;
        uint64_t length;
        int prot;
        time_t when;
      };

      pthread_mutex_t alloc_mutex = PTHREAD_MUTEX_INITIALIZER;
      std::vector<Allocation> g_allocs;

      bool process_start(pid_t pid, struct timeval &started, std::string *name = nullptr)
      {
        struct kinfo_proc ki;
        if (!get_kinfo(pid, ki))
          return false;

        started = ki.ki_start;
        if (name)
          *name = process_name(ki);
        return true;
      }

      void track_alloc(pid_t pid, uintptr_t address, uint64_t length, int prot)
      {
        Allocation a{};
        if (!process_start(pid, a.started))
          return;

        a.pid = pid;
        a.address = address;
        a.length = (length + PAGE - 1) & ~(PAGE - 1);
        a.prot = prot & PROT_RWX;
        a.when = time(nullptr);

        MutexLock lock(alloc_mutex);
        if (g_allocs.size() >= MAX_TRACKED)
          g_allocs.erase(g_allocs.begin());
        g_allocs.push_back(a);
      }

      void track_range(pid_t pid, uintptr_t address, uint64_t length, int prot)
      {
        const uintptr_t lo = address & ~(PAGE - 1);
        const uintptr_t hi = (address + length + PAGE - 1) & ~(PAGE - 1);

        if (hi <= lo)
          return;

        MutexLock lock(alloc_mutex);
        std::vector<Allocation> out;
        out.reserve(g_allocs.size() + 2);

        for (const Allocation &a : g_allocs)
        {
          const uintptr_t end = a.address + a.length;
          if (a.pid != pid || end <= lo || a.address >= hi)
          {
            out.push_back(a);
            continue;
          }

          if (a.address < lo)
          {
            Allocation head = a;
            head.length = lo - a.address;
            out.push_back(head);
          }

          if (prot >= 0)
          {
            Allocation mid = a;
            mid.address = std::max(a.address, lo);
            mid.length = std::min(end, hi) - mid.address;
            mid.prot = prot & PROT_RWX;
            out.push_back(mid);
          }

          if (end > hi)
          {
            Allocation tail = a;
            tail.address = hi;
            tail.length = end - hi;
            out.push_back(tail);
          }
        }

        g_allocs.swap(out);
      }

      std::string dump_name(pid_t pid, const char *module)
      {
        app_info app = {};
        sceKernelGetAppInfo(pid, &app);
        std::string owner(app.TitleId, strnlen(app.TitleId, sizeof(app.TitleId)));
        if (owner.empty())
          owner = "pid" + std::to_string(pid);

        std::string name = module;
        const size_t dot = name.find('.');
        if (dot != std::string::npos && dot > 0)
          name.resize(dot);

        std::string out = owner + "_" + name + ".elf";
        for (char &c : out)
          if (!std::isalnum((unsigned char)c) && c != '_' && c != '-' && c != '.')
            c = '_';
        return out;
      }

      bool module_segments(pid_t pid, uintptr_t base, std::vector<proc_vm_map_entry> &segs)
      {
        proc_vm_maps maps = cached_vm_maps(pid, true);
        std::sort(maps.entries.begin(), maps.entries.end(),
                  [](const proc_vm_map_entry &a, const proc_vm_map_entry &b)
                  { return a.start < b.start; });

        auto name_of = [](const proc_vm_map_entry &e)
        { return std::string(e.name, strnlen(e.name, sizeof(e.name))); };

        std::string tag;
        for (const auto &e : maps.entries)
          if (base >= e.start && base < e.end)
            tag = name_of(e);

        segs.clear();
        if (tag.empty())
          return false;

        for (const auto &e : maps.entries)
        {
          if (e.end <= base)
            continue;

          if (name_of(e) == tag)
          {
            if (e.prot & PROT_RWX)
              segs.push_back(e);
          }
          else if (!segs.empty() && (e.prot & PROT_RWX))
            break;
        }

        return true;
      }

      std::vector<uint8_t> elf_head(const ModuleInfo &mod,
                                    const std::vector<proc_vm_map_entry> &segs,
                                    size_t size)
      {
        std::vector<uint8_t> head(size, 0);

        auto *eh = reinterpret_cast<Elf64_Ehdr *>(head.data());
        memcpy(eh->e_ident, ELFMAG, SELFMAG);
        eh->e_ident[EI_CLASS] = ELFCLASS64;
        eh->e_ident[EI_DATA] = ELFDATA2LSB;
        eh->e_ident[EI_VERSION] = EV_CURRENT;
        eh->e_ident[EI_OSABI] = ELFOSABI_FREEBSD;
        eh->e_type = ET_EXEC;
        eh->e_machine = EM_X86_64;
        eh->e_version = EV_CURRENT;
        eh->e_entry = mod.entry;
        eh->e_phoff = sizeof(Elf64_Ehdr);
        eh->e_ehsize = sizeof(Elf64_Ehdr);
        eh->e_phentsize = sizeof(Elf64_Phdr);
        eh->e_phnum = (Elf64_Half)segs.size();

        auto *ph = reinterpret_cast<Elf64_Phdr *>(head.data() + sizeof(Elf64_Ehdr));
        uint64_t offset = size;

        for (size_t i = 0; i < segs.size(); i++)
        {
          const uint64_t seg_size = segs[i].end - segs[i].start;
          ph[i].p_type = PT_LOAD;
          ph[i].p_flags = ((segs[i].prot & PROT_READ) ? PF_R : 0) |
                          ((segs[i].prot & PROT_WRITE) ? PF_W : 0) |
                          ((segs[i].prot & PROT_EXEC) ? PF_X : 0);
          ph[i].p_offset = offset;
          ph[i].p_vaddr = ph[i].p_paddr = segs[i].start;
          ph[i].p_filesz = ph[i].p_memsz = seg_size;
          ph[i].p_align = PAGE;
          offset += seg_size;
        }

        return head;
      }
    }

    void send_memory(const uint8_t *data, size_t len, bool raw)
    {
      if (!raw)
        return send_raw_file_response(data, len);

      static constexpr char digits[] = "0123456789ABCDEF";
      std::string out;

      try
      {
        out.reserve(len * 5);
      }
      catch (const std::exception &)
      {
        throw out_of_memory("a raw=1 listing (5 bytes per byte read; raw=0 sends the bytes as they are)",
                            (uint64_t)len * 5);
      }

      for (size_t i = 0; i < len; i++)
      {
        out += "0x";
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
        out += ' ';
      }

      send_response(out);
    }

    void read_memory()
    {
      const uintptr_t address = need_number("address", 16);
      const uint64_t length = need_number("length");
      const pid_t pid = target_pid();

      if (!length || length > MAX_TRANSFER)
        return send_error_response(INVALID_ARGS, "length must be 1 to 64MB");

      std::vector<uint8_t> buffer = request_buffer(length, "the read");
      const bool partial = param_bool("partial", false);

      if (!proc_read_checked(pid, address, buffer.data(), length, partial))
        return send_error_response(OPERATION_FAILED,
                                   "could not read " + std::to_string(length) + " bytes at " +
                                       to_hex(address) + " in pid " + std::to_string(pid) +
                                       (partial ? ": nothing in the range is mapped and readable"
                                                : ": the range is not wholly mapped and readable "
                                                  "(partial=1 zero-fills the holes)"));

      dbg::mask_breakpoints(pid, address, buffer.data(), length);

      send_memory(buffer.data(), buffer.size(), param_bool("raw", false));
    }

    bool read_bytes(pid_t pid, uintptr_t address, uint8_t *out, size_t len, bool partial)
    {
      if (!proc_read_checked(pid, address, out, len, partial))
        return false;

      dbg::mask_breakpoints(pid, address, out, len);
      return true;
    }

    bool write_bytes(pid_t pid, uintptr_t address, const std::vector<uint8_t> &bytes,
                     std::string &error)
    {
      std::vector<uint8_t> patched = bytes;
      dbg::adopt_write(pid, address, patched.data(), patched.size());

      if (proc_write(pid, patched.data(), address, patched.size()))
        return true;

      std::string why;
      TargetLock lock;

      if (!lock.held)
        why = "the plain write was refused, and lifting the page protection needs the target: " +
              target_busy_detail();
      else
      {
        ScopedAttach target(pid);
        const std::vector<uint8_t> &data = target.borrowed ? bytes : patched;

        if (!target)
          why = "the plain write was refused, and lifting the page protection failed: " +
                target.failure();
        else if (remote_write_code(pid, data.data(), address, data.size()))
          return true;
        else
          why = "the range is not mapped, or its protection could not be lifted";
      }

      error = "could not write " + std::to_string(bytes.size()) + " bytes at " + to_hex(address) +
              " in pid " + std::to_string(pid) + ": " + why;
      return false;
    }

    void write_memory()
    {
      const uintptr_t address = need_number("address", 16);
      const std::string data_param = param("data");

      if (data_param.empty())
        return send_error_response(INVALID_ARGS, "data= is required");

      std::vector<uint8_t> buffer;
      if (!decode_hex(data_param, buffer))
        return send_error_response(INVALID_ARGS, "data= is not hex");

      const pid_t pid = target_pid();
      std::string error;
      if (!write_bytes(pid, address, buffer, error))
        return send_error_response(OPERATION_FAILED, error);

      send_response(SUCCESS_MESSAGE);
    }

    static const json &batch_items()
    {
      const json &body = req().body;

      if (!body.is_object() || !body.contains("items") || !body["items"].is_array() ||
          body["items"].empty())
        throw request_error(INVALID_ARGS, "send a JSON body with an items array");

      if (body["items"].size() > MAX_BATCH)
        throw request_error(INVALID_ARGS,
                            "at most " + std::to_string(MAX_BATCH) + " items per request");

      return body["items"];
    }

    static uint64_t item_number(const json &item, const char *key, int base)
    {
      uint64_t value = 0;

      if (item.is_object() && item.contains(key))
      {
        const json &v = item[key];

        if (v.is_number_unsigned())
          return v.get<uint64_t>();
        if (v.is_string() && parse_u64(v.get<std::string>(), value, base))
          return value;
      }

      throw request_error(INVALID_ARGS, std::string("every item needs a valid ") + key);
    }

    void read_many()
    {
      const json &items = batch_items();
      const pid_t pid = target_pid();

      uint64_t total = 0;
      for (const json &item : items)
      {
        const uint64_t length = item_number(item, "length", 0);
        if (!length || length > MAX_BATCH_BYTES || (total += length) > MAX_BATCH_BYTES)
          return send_error_response(INVALID_ARGS, "lengths must be above 0 and add up to at most 16 MB");
      }

      json list = json::array();
      size_t failed = 0;

      for (const json &item : items)
      {
        std::vector<uint8_t> bytes(item_number(item, "length", 0));

        if (read_bytes(pid, item_number(item, "address", 16), bytes.data(), bytes.size()))
          list.push_back(hex_bytes(bytes));
        else
        {
          list.push_back(nullptr);
          failed++;
        }
      }

      send_response({{"COUNT", list.size()}, {"FAILED", failed}, {"LIST", list}});
    }

    void write_many()
    {
      const json &items = batch_items();
      const pid_t pid = target_pid();

      std::vector<std::pair<uintptr_t, std::vector<uint8_t>>> writes;

      for (const json &item : items)
      {
        std::vector<uint8_t> bytes;
        const uintptr_t address = item_number(item, "address", 16);

        if (!item.contains("data") || !item["data"].is_string() ||
            !decode_hex(item["data"].get<std::string>(), bytes))
          return send_error_response(INVALID_ARGS, "every item needs data as hex bytes");

        writes.emplace_back(address, std::move(bytes));
      }

      json errors = json::array();

      for (size_t i = 0; i < writes.size(); i++)
      {
        std::string error;
        if (!write_bytes(pid, writes[i].first, writes[i].second, error))
          errors.push_back({{"INDEX", i}, {"REASON", error}});
      }

      send_response({{"COUNT", writes.size()},
                     {"WRITTEN", writes.size() - errors.size()},
                     {"FAILED", errors}});
    }

    void allocate_memory()
    {
      const uint64_t length = need_number("length");
      if (length == 0)
        return send_error_response(INVALID_ARGS, "length= must be above 0");

      uint64_t prot = PROT_READ | PROT_WRITE;
      param_number("prot", prot);

      if (!prot || (prot & ~(uint64_t)PROT_RWX))
        return send_error_response(INVALID_ARGS, "prot must be 1-7");

      uint64_t hint = 0;
      param_number("address", hint, 16);
      if (hint & (PAGE - 1))
        return send_error_response(INVALID_ARGS, "address= must be a multiple of 0x4000");

      ScopedAttach target(target_pid());
      if (!target)
        return send_error_response(OPERATION_FAILED, target.failure());

      errno = 0;
      const intptr_t address = remote_alloc(target.pid, length, (int)prot, hint);
      if (address <= 0)
      {
        const int err = errno;
        return send_error_response(
            OPERATION_FAILED,
            errno_text("mmap of " + std::to_string(length) + " bytes (prot " + std::to_string(prot) +
                           ") in pid " + std::to_string(target.pid) + " failed (returned " +
                           std::to_string((int64_t)address) + ")",
                       err));
      }

      track_alloc(target.pid, (uintptr_t)address, length, (int)prot);

      char buf[24];
      snprintf(buf, sizeof(buf), "0x%" PRIxPTR, (uintptr_t)address);
      send_response(std::string(buf));
    }

    void free_memory()
    {
      const uintptr_t address = need_number("address", 16);
      const uintptr_t length = need_number("length");

      if (length == 0)
        return send_error_response(INVALID_ARGS, "length= must be above 0");

      ScopedAttach target(target_pid());
      if (!target)
        return send_error_response(OPERATION_FAILED, target.failure());

      errno = 0;
      if (const int result = pt_munmap(target.pid, address, length))
      {
        const int err = errno;
        return send_error_response(
            OPERATION_FAILED,
            errno_text("munmap of " + std::to_string(length) + " bytes at " + to_hex(address) +
                           " in pid " + std::to_string(target.pid) + " failed (returned " +
                           std::to_string(result) + ")",
                       err));
      }

      track_range(target.pid, address, length, -1);
      send_response(SUCCESS_MESSAGE);
    }

    void memory_protection()
    {
      const uint64_t address = need_number("address", 16);
      const uint64_t length = need_number("length");
      const uint64_t prot_bits = need_number("prot");

      constexpr uint64_t VALID_PROT = VM_PROT_NONE | VM_PROT_READ | VM_PROT_WRITE |
                                      VM_PROT_EXECUTE | VM_PROT_COPY | VM_PROT_ALL |
                                      VM_PROT_RW | VM_PROT_DEFAULT;

      if (prot_bits & ~VALID_PROT)
        return send_error_response(INVALID_ARGS,
                                   "prot= takes only the bits in " + to_hex(VALID_PROT) +
                                       " (1 read, 2 write, 4 execute); got " + to_hex(prot_bits));

      const uint32_t prot = static_cast<uint32_t>(prot_bits);

      const pid_t pid = target_pid();

      errno = 0;
      if (!proc_protect(pid, address, length, prot))
      {
        const int err = errno;
        return send_error_response(
            OPERATION_FAILED,
            errno_text("could not set protection " + to_hex(prot) + " on " +
                           std::to_string(length) + " bytes at " + to_hex(address) + " in pid " +
                           std::to_string(pid) +
                           " (not mapped, not attachable, or refused by the kernel)",
                       err));
      }

      track_range(pid, address, length, (int)prot);
      send_response(SUCCESS_MESSAGE);
    }

    void list_allocations()
    {
      const pid_t only = has_target_selector() ? target_pid_or_home() : -1;

      struct Owner
      {
        pid_t pid;
        bool alive;
        struct timeval started;
        std::string name;
        std::string title;
        proc_vm_maps maps;
      };

      std::deque<Owner> owners;

      auto owner_of = [&](pid_t pid) -> const Owner &
      {
        for (const Owner &o : owners)
          if (o.pid == pid)
            return o;

        Owner &o = owners.emplace_back();
        o.pid = pid;
        o.alive = process_start(pid, o.started, &o.name);

        if (o.alive)
        {
          app_info app = {};
          if (sceKernelGetAppInfo(pid, &app) == 0)
            o.title.assign(app.TitleId, strnlen(app.TitleId, sizeof(app.TitleId)));
          o.maps = get_vm_maps(pid);
        }

        return o;
      };

      MutexLock lock(alloc_mutex);

      json list = json::array();
      std::vector<Allocation> kept;
      kept.reserve(g_allocs.size());
      const time_t now = time(nullptr);

      for (const Allocation &a : g_allocs)
      {
        const Owner &o = owner_of(a.pid);
        if (!o.alive || o.started.tv_sec != a.started.tv_sec ||
            o.started.tv_usec != a.started.tv_usec)
          continue;

        const proc_vm_map_entry *mapped = nullptr;
        for (const auto &e : o.maps.entries)
          if (a.address >= e.start && a.address < e.end)
          {
            mapped = &e;
            break;
          }

        if (!mapped && !o.maps.entries.empty())
          continue;

        kept.push_back(a);

        if (only >= 0 && a.pid != only)
          continue;

        char address[24];
        snprintf(address, sizeof(address), "0x%" PRIXPTR, a.address);

        list.push_back({{"PID", a.pid},
                        {"NAME", o.name},
                        {"TID", o.title},
                        {"ADDRESS", address},
                        {"LENGTH", a.length},
                        {"PROT", mapped ? (int)(mapped->prot & PROT_RWX) : a.prot},
                        {"AGE", (int64_t)(now - a.when)}});
      }

      g_allocs.swap(kept);
      send_response({{"COUNT", list.size()}, {"LIST", list}});
    }

    void dump_module()
    {
      const pid_t pid = target_pid();

      const std::vector<ModuleInfo> modules = list_proc_modules(pid);
      if (modules.empty())
        return send_error_response(NOT_FOUND, "no modules in that process");

      const std::string want = param("module");
      uint64_t handle = 0;
      const bool by_handle = param_number("handle", handle);

      const ModuleInfo *mod = nullptr;
      for (const auto &m : modules)
        if (!want.empty() ? strcasecmp(m.name, want.c_str()) == 0
                          : m.handle == (by_handle ? handle : 0))
        {
          mod = &m;
          break;
        }

      if (!mod && want.empty() && !by_handle)
        mod = &modules.front();
      if (!mod)
        return send_error_response(NOT_FOUND, "no such module in that process");

      std::vector<proc_vm_map_entry> segs;
      if (!module_segments(pid, mod->base, segs))
        return send_error_response(NOT_FOUND, "the module's base is not mapped");
      if (segs.empty())
        return send_error_response(NOT_FOUND, "nothing readable in the module");

      const size_t head_size =
          ((sizeof(Elf64_Ehdr) + sizeof(Elf64_Phdr) * segs.size() + PAGE - 1) / PAGE) * PAGE;

      uint64_t total = head_size;
      for (const auto &s : segs)
        total += s.end - s.start;

      const std::string file = dump_name(pid, mod->name);

      if (param_bool("info", false))
      {
        json list = json::array();
        for (const auto &s : segs)
          list.push_back({{"START", to_hex(s.start)},
                          {"SIZE", s.end - s.start},
                          {"PROT", s.prot}});

        return send_response({{"MODULE", mod->name},
                              {"HANDLE", mod->handle},
                              {"BASE", to_hex(mod->base)},
                              {"ENTRY", to_hex(mod->entry)},
                              {"FILE", file},
                              {"SIZE", total},
                              {"SEGMENTS", list}});
      }

      const std::vector<uint8_t> head = elf_head(*mod, segs, head_size);
      std::vector<uint8_t> buf(1 << 20);

      log_message("[dump] %s of pid %d: %zu segments, %lu bytes -> %s",
                  mod->name, pid, segs.size(), (unsigned long)total, file.c_str());

      if (!begin_download(total, file) || !send_chunk(head.data(), head.size()))
        return end_download();

      for (const auto &s : segs)
        for (uintptr_t at = s.start; at < s.end;)
        {
          const size_t n = std::min<size_t>(buf.size(), s.end - at);
          memset(buf.data(), 0, n);
          proc_read_checked(pid, at, buf.data(), n, true);
          dbg::mask_breakpoints(pid, at, buf.data(), n);

          if (!send_chunk(buf.data(), n))
          {
            log_message("[dump] %s: the client went away", file.c_str());
            return end_download();
          }
          at += n;
        }

      end_download();
    }
  }
}
