#include "headers.hpp"
#include "wire/client.hpp"

#include <map>

namespace
{
  using namespace ps4debug;

  constexpr uint32_t BROADCAST_MAGIC = 0xFFFFAAAA;
  constexpr uint32_t AUTH_MAGIC = 0xBB40E64D;
  constexpr uint16_t DISCOVERY_PORT = 1010, FRAME4_DISCOVERY_PORT = 2813;
  constexpr uint64_t RETRY_MS = 5000;
  constexpr int MAX_FAILURES = 20;
  constexpr useconds_t RETRY_SHORT_US = 50'000;
  constexpr size_t MAX_CLIENTS = 16;
  constexpr uint32_t MAX_INSTRUCTIONS = 1'000'000;
  constexpr uint32_t WRITE_STATUS = 1;
  constexpr uint32_t STACK_DEPTH = 64, STACK_LOCALS = 0x1000, STACK_CODE = 200, STACK_BEFORE = 10;
  constexpr int ASSEMBLE_ERROR = 128;
  constexpr const char *OFF_FILE = DATA_DIR "ps4debug-off";

  std::atomic<bool> g_enabled{true};

  std::mutex g_clients_lock;
  std::vector<int> g_clients;

  std::mutex g_sections_lock;
  std::map<pid_t, std::vector<Section>> g_sections;

  template <size_t N>
  void copy_text(char (&out)[N], const std::string &text)
  {
    memset(out, 0, N);
    memcpy(out, text.data(), std::min(text.size(), N - 1));
  }

  void put_text(Client &c, const std::string &text)
  {
    c.put((uint32_t)text.size());
    c.send(text.data(), text.size());
  }

  struct TargetHold
  {
    const bool held = target_lock_acquire(TARGET_LOCK_TIMEOUT_MS);

    TargetHold() = default;
    ~TargetHold()
    {
      if (held)
        target_lock_release();
    }

    TargetHold(const TargetHold &) = delete;
    TargetHold &operator=(const TargetHold &) = delete;
  };

  void version(Client &c) { put_text(c, "1.3"); }

  void branding(Client &c)
  {
    static constexpr char text[] = NAME " (ps4debug, ps5debug and frame4 protocol)\0"
                                        "1.2";
    put_text(c, std::string(text, sizeof(text) - 1));
  }

  void firmware(Client &c)
  {
    const uint32_t bcd = g_system_info.firmware_int() >> 16;
    c.put((uint16_t)((bcd >> 12 & 15) * 1000 + (bcd >> 8 & 15) * 100 + (bcd >> 4 & 15) * 10 + (bcd & 15)));
  }

  void platform(Client &c)
  {
#ifdef __PROSPERO__
    c.put((uint16_t)5);
#else
    c.put((uint16_t)4);
#endif
  }

  void process_list(Client &c)
  {
    struct __attribute__((packed)) Entry
    {
      char name[32];
      int32_t pid;
    };

    std::vector<Entry> list;
    for (const process_info &p : get_proc_list())
    {
      Entry e;
      copy_text(e.name, p.exec);
      e.pid = p.process_id;
      list.push_back(e);
    }

    c.reply(DONE);
    c.put((uint32_t)list.size());
    c.send(list.data(), list.size() * sizeof(Entry));
  }

  void send_memory(Client &c, pid_t pid, uint64_t address, uint64_t length)
  {
    std::vector<uint8_t> buf(std::min<uint64_t>(length, BLOCK));

    for (uint64_t at = 0; at < length && c.alive; at += BLOCK)
    {
      const size_t n = (size_t)std::min<uint64_t>(BLOCK, length - at);
      read_padded(pid, address + at, buf.data(), n);
      c.send(buf.data(), n);
    }
  }

  void read_process(Client &c)
  {
    uint32_t pid, length;
    uint64_t address;
    if (!c.need(pid, address, length))
      return;

    c.reply(DONE);
    send_memory(c, (pid_t)pid, address, length);
  }

  bool receive_and_write(Client &c, pid_t pid, uint64_t address, uint64_t length)
  {
    bool ok = true;

    for (uint64_t at = 0; at < length && c.alive; at += BLOCK)
    {
      const std::vector<uint8_t> bytes =
          c.receive_bytes((size_t)std::min<uint64_t>(BLOCK, length - at));
      std::string error;

      if (!c.alive)
        return false;
      if (!cmds::memory::write_bytes(pid, address + at, bytes, error))
      {
        if (ok)
          log_message("[ps4debug] %s", error.c_str());
        ok = false;
      }
    }

    return ok;
  }

  void write_process(Client &c)
  {
    uint32_t pid, length;
    uint64_t address;
    if (!c.need(pid, address, length))
      return;

    c.reply(DONE);
    const bool ok = receive_and_write(c, (pid_t)pid, address, length);
    c.reply(ok ? DONE : FAILED);
  }

  void read_multi(Client &c)
  {
    struct __attribute__((packed)) Item
    {
      uint64_t address;
      uint32_t length;
    };

    uint32_t pid, count;
    if (!c.need(pid, count))
      return;
    if ((uint64_t)count * sizeof(Item) > MAX_TRANSFER)
      return c.reply(NO_DATA);

    c.reply(DONE);
    std::vector<Item> items(count);
    if (!c.receive(items.data(), items.size() * sizeof(Item)))
      return;

    std::vector<uint8_t> out;

    for (const Item &item : items)
    {
      if (item.length > BLOCK)
      {
        c.send(out.data(), out.size());
        out.clear();
        send_memory(c, (pid_t)pid, item.address, item.length);
        continue;
      }

      const size_t at = out.size();
      out.resize(at + item.length);
      read_padded((pid_t)pid, item.address, out.data() + at, item.length);

      if (out.size() >= BLOCK)
      {
        c.send(out.data(), out.size());
        out.clear();
      }
    }

    c.send(out.data(), out.size());
    c.put(END_OF_LIST);
  }

  void write_multi(Client &c)
  {
    enum : uint8_t
    {
      WRITTEN = 0,
      INVALID = 1,
      NOT_WRITTEN = 4
    };

    uint32_t pid, count, flags;
    if (!c.need(pid, count, flags))
      return;
    if (count > 0xFFFF)
      return c.reply(FAILED);

    c.reply(DONE);
    std::vector<uint8_t> status(count, WRITTEN);
    bool ok = true;

    for (uint32_t i = 0; i < count && c.alive; i++)
    {
      uint64_t address = 0;
      uint32_t length = 0;
      if (!c.receive(&address, sizeof(address)) || !c.receive(&length, sizeof(length)))
        return;

      if (length > BLOCK)
      {
        c.reply(FAILED);
        c.alive = false;
        return;
      }

      if (!length)
        status[i] = INVALID;
      else if (!receive_and_write(c, (pid_t)pid, address, length))
        status[i] = NOT_WRITTEN;

      ok = ok && status[i] == WRITTEN;
    }

    c.reply(DONE);

    if (flags & WRITE_STATUS)
      c.send(status.data(), status.size());

    c.reply(ok || flags & WRITE_STATUS ? DONE : FAILED);
  }

  struct __attribute__((packed)) MapEntry
  {
    char name[32];
    uint64_t start, end, offset;
    uint16_t prot;
  };

  static_assert(sizeof(MapEntry) == 58);

  void send_maps(Client &c, const std::vector<MapEntry> &maps)
  {
    c.reply(DONE);
    c.put((uint32_t)maps.size());
    c.send(maps.data(), maps.size() * sizeof(MapEntry));
  }

  void process_maps(Client &c)
  {
    uint32_t pid;
    if (!c.need(pid))
      return;

    const proc_vm_maps maps = get_vm_maps((pid_t)pid);
    if (maps.entries.empty())
      return c.reply(FAILED);

    std::vector<MapEntry> list;
    std::vector<Section> sections;

    for (const proc_vm_map_entry &m : maps.entries)
    {
      MapEntry e;
      copy_text(e.name, std::string(m.name, strnlen(m.name, sizeof(m.name))));
      e.start = m.start;
      e.end = m.end;
      e.offset = m.offset;
      e.prot = (uint16_t)m.prot;
      list.push_back(e);
      sections.push_back({m.start, m.end, m.prot});
    }

    if (c.frame4)
    {
      std::lock_guard<std::mutex> lock(g_sections_lock);
      g_sections[(pid_t)pid] = std::move(sections);
    }

    send_maps(c, list);
  }

  void install_rpc(Client &c)
  {
    c.reply(DONE);
    c.put((uint64_t)0);
  }

  void call_function(Client &c)
  {
    uint32_t pid;
    uint64_t stub, function, args[6];
    if (!c.need(pid, stub, function, args))
      return;

    json params = {{"pid", pid}, {"address", to_hex(function)}};
    for (size_t i = 0; i < std::size(args); i++)
      params["arg" + std::to_string(i + 1)] = to_hex(args[i]);

    json answer;
    if (!run("/rpc_call", std::move(params), &answer))
      return c.reply(FAILED);

    c.reply(DONE);
    c.put(pid);
    c.put(answer_number(answer));
  }

  void load_elf(Client &c, bool start, bool send_entry)
  {
    uint32_t pid, length;
    if (!c.need(pid, length))
      return;
    if (!length || length > MAX_TRANSFER)
      return c.reply(NO_DATA);

    c.reply(DONE);
    const std::vector<uint8_t> elf = c.receive_bytes(length);
    if (!c.alive)
      return;

    json placed;
    {
      TargetHold target;

      if (target.held)
        try
        {
          placed = cmds::injection::place_elf((pid_t)pid, elf, start, "an ELF from a ps4debug client");
        }
        catch (const std::exception &e)
        {
          log_message("[ps4debug] %s", e.what());
        }
    }

    if (!placed.is_object())
      return c.reply(FAILED);

    c.reply(DONE);
    if (send_entry)
      c.put(answer_number(placed["ENTRY"]));
  }

  void protect(Client &c)
  {
    uint32_t pid, length, prot;
    uint64_t address;
    if (c.need(pid, address, length, prot))
      run_and_reply(c, "/memory_protection",
                    {{"pid", pid}, {"address", to_hex(address)}, {"length", length}, {"prot", prot & 7}});
  }

  void process_details(Client &c)
  {
    uint32_t pid;
    if (!c.need(pid))
      return;

    json info;
    if (!run("/get_proc_details", {{"pid", pid}}, &info))
      return c.reply(FAILED);

    struct __attribute__((packed))
    {
      uint32_t pid;
      char name[40], path[64], titleid[16], contentid[64];
    } out = {};

    static_assert(sizeof(out) == 188);

    out.pid = pid;
    copy_text(out.name, info.value("NAME", ""));
    copy_text(out.path, info.value("PATH", ""));
    copy_text(out.titleid, info.value("TID", ""));
    copy_text(out.contentid, info.value("CONTENT_ID", ""));

    c.reply(DONE);
    c.put(out);
  }

  uint64_t allocate(uint32_t pid, uint32_t length, uint64_t hint)
  {
    json params = {{"pid", pid}, {"length", length}, {"prot", PROT_RWX}};
    if (hint)
      params["address"] = to_hex(hint & ~(uint64_t)0x3FFF);

    json answer;
    return run("/allocate_memory", std::move(params), &answer) ? answer_number(answer) : 0;
  }

  void allocate_plain(Client &c)
  {
    uint32_t pid, length;
    if (!c.need(pid, length))
      return;

    const uint64_t address = allocate(pid, length, 0);
    c.reply(address ? DONE : FAILED);
    if (address)
      c.put(address);
  }

  void allocate_hinted(Client &c)
  {
    uint32_t pid, length;
    uint64_t hint;
    if (!c.need(pid, hint, length))
      return;

    const uint64_t address = allocate(pid, length, hint);
    c.reply(address ? DONE : FAILED);
    c.put(address);
  }

  void release(Client &c)
  {
    uint32_t pid, length;
    uint64_t address;
    if (c.need(pid, address, length))
      run_and_reply(c, "/free_memory", {{"pid", pid}, {"address", to_hex(address)}, {"length", length}});
  }

  void first_map(Client &c)
  {
    uint32_t pid;
    if (!c.need(pid))
      return;

    const proc_vm_maps maps = get_vm_maps((pid_t)pid);
    if (maps.entries.empty())
      return c.reply(FAILED);

    c.reply(DONE);
    c.put((uint64_t)maps.entries.front().start);
  }

  void load_prx(Client &c)
  {
    uint32_t pid;
    if (!c.need(pid))
      return;

    char process[32], path[100];
    if (!c.receive(process, sizeof(process)) || !c.receive(path, sizeof(path)))
      return;

    json answer;
    if (!run("/load_module", {{"pid", pid}, {"path", printable(path, sizeof(path))}}, &answer))
      return c.reply(NO_DATA);

    c.reply(DONE);
    c.put(answer.value("HANDLE", (uint32_t)0));
  }

  void unload_prx(Client &c)
  {
    uint32_t pid, handle;
    if (!c.need(pid, handle))
      return;

    char process[32];
    if (c.receive(process, sizeof(process)))
      run_and_reply(c, "/unload_module", {{"pid", pid}, {"handle", handle}});
  }

  void list_prx(Client &c)
  {
    struct __attribute__((packed)) Entry
    {
      uint32_t handle;
      char name[256];
      uint64_t text;
      uint32_t text_size;
      uint64_t data;
      uint32_t data_size;
    };

    uint32_t pid;
    if (!c.need(pid))
      return;

    const std::vector<ModuleInfo> modules = list_proc_modules((pid_t)pid);
    const proc_vm_maps maps = get_vm_maps((pid_t)pid);
    std::vector<Entry> list;

    for (const ModuleInfo &m : modules)
    {
      Entry e = {};
      e.handle = m.handle;
      copy_text(e.name, std::string(m.name, strnlen(m.name, sizeof(m.name))));

      uint64_t next = ~0ull;
      for (const ModuleInfo &other : modules)
        if (other.base > m.base)
          next = std::min<uint64_t>(next, other.base);

      for (const proc_vm_map_entry &map : maps.entries)
        if (m.base && map.start >= m.base && map.start < next)
        {
          if (map.start == m.base)
          {
            e.text = map.start;
            e.text_size = (uint32_t)map.size;
          }
          else if (!e.data && map.prot & PROT_WRITE)
          {
            e.data = map.start;
            e.data_size = (uint32_t)map.size;
          }
        }

      list.push_back(e);
    }

    c.reply(DONE);
    c.put((uint32_t)list.size());
    c.send(list.data(), list.size() * sizeof(Entry));
  }

  template <typename F>
  void walk_code(pid_t pid, uint64_t address, uint32_t length, F &&found)
  {
    std::vector<uint8_t> buf(BLOCK + INSTRUCTION_MAX);

    for (uint64_t at = 0; at < length && !unloaded;)
    {
      const size_t have = (size_t)std::min<uint64_t>(buf.size(), length - at);
      const size_t starts = std::min(BLOCK, have);
      read_padded(pid, address + at, buf.data(), have);

      size_t i = 0;
      while (i < starts)
      {
        instruction insn;
        if (!decode_instruction(buf.data() + i, have - i, address + at + i, insn, false) || !insn.length)
        {
          i++;
          continue;
        }

        if (!found(insn))
          return;
        i += insn.length;
      }

      at += i;
    }
  }

  void disassemble(Client &c)
  {
    struct __attribute__((packed)) Entry
    {
      uint64_t address, target;
      int64_t displacement;
      uint8_t length, kind, base, index, scale, mnemonic;
      uint16_t pad;
    };

    static_assert(sizeof(Entry) == 32);

    uint32_t pid, length, max;
    uint64_t address;
    if (!c.need(pid, address, length, max))
      return;
    if (!max || max > MAX_INSTRUCTIONS)
      return c.reply(FAILED);

    c.reply(DONE);
    Stream<Entry> out(c);
    uint32_t count = 0;

    walk_code((pid_t)pid, address, length, [&](const instruction &i)
              {
                const uint64_t target = i.flags & INSN_RIP_RELATIVE ? i.memory : 0;
                return out.add({i.address, target, i.displacement, (uint8_t)i.length, i.flags, i.base,
                                i.index, i.scale, (uint8_t)i.mnemonic, 0}) &&
                       ++count < max; });

    out.flush();
    Entry end;
    memset(&end, 0xFF, sizeof(end));
    c.put(end);
  }

  void extract_references(Client &c)
  {
    uint32_t pid, length, max;
    uint64_t address;
    if (!c.need(pid, address, length, max))
      return;

    c.reply(DONE);
    Stream<uint64_t> out(c);
    uint32_t left = max ? max : 10 * MAX_INSTRUCTIONS;

    walk_code((pid_t)pid, address, length, [&](const instruction &i)
              { return (!(i.flags & INSN_RIP_RELATIVE) || out.add(i.memory)) && --left; });

    out.flush();
    c.put(END_OF_LIST);
  }

  void find_references(Client &c)
  {
    uint32_t pid, length;
    uint64_t address, target;
    if (!c.need(pid, address, length, target))
      return;

    c.reply(DONE);
    Stream<uint64_t> out(c);

    walk_code((pid_t)pid, address, length, [&](const instruction &i)
              { return !(i.flags & INSN_RIP_RELATIVE) || i.memory != target || out.add(i.address); });

    out.flush();
    c.put(END_OF_LIST);
  }

  void read_stack(Client &c)
  {
    struct __attribute__((packed)) Frame
    {
      uint64_t rbp, rsp, saved, ret;
      uint32_t flags, locals, code;
    };

    uint32_t pid, depth;
    uint64_t rbp, rsp;
    if (!c.need(pid, rbp, rsp, depth))
      return;

    std::vector<uint8_t> bundle(sizeof(uint32_t));
    uint32_t frames = 0;

    auto append = [&](const void *data, size_t len)
    {
      const uint8_t *at = static_cast<const uint8_t *>(data);
      bundle.insert(bundle.end(), at, at + len);
    };

    while (frames < std::min(depth, STACK_DEPTH) && rbp)
    {
      uint64_t pair[2];
      if (proc_read_checked((pid_t)pid, rbp, reinterpret_cast<uint8_t *>(pair), sizeof(pair), false) !=
          sizeof(pair))
        break;

      Frame f = {rbp, rsp, pair[0], pair[1], 0, 0, 0};
      std::vector<uint8_t> locals, code(STACK_CODE);

      if (rbp + 8 > rsp && rbp + 8 - rsp <= STACK_LOCALS)
      {
        locals.resize(rbp + 8 - rsp);
        read_padded((pid_t)pid, rsp, locals.data(), locals.size());
      }
      else
        f.flags = 1;

      if (f.ret <= STACK_BEFORE ||
          !cmds::memory::read_bytes((pid_t)pid, f.ret - STACK_BEFORE, code.data(), code.size()))
        code.clear();

      f.locals = (uint32_t)locals.size();
      f.code = (uint32_t)code.size();
      append(&f, sizeof(f));
      append(locals.data(), locals.size());
      append(code.data(), code.size());
      frames++;

      if (f.saved <= rbp)
        break;
      rsp = rbp + 8;
      rbp = f.saved;
    }

    memcpy(bundle.data(), &frames, sizeof(frames));
    c.reply(DONE);
    c.put((uint32_t)bundle.size());
    c.send(bundle.data(), bundle.size());
  }

  void assemble(Client &c)
  {
    uint64_t base;
    uint32_t syntax;
    if (!c.need(base, syntax))
      return;

    const char *at = reinterpret_cast<const char *>(c.body.data()) + sizeof(base) + sizeof(syntax);
    const size_t len = c.body.size() - sizeof(base) - sizeof(syntax);

    std::vector<uint8_t> code;
    size_t count = 0;
    std::string error;

    if (!assemble_code(std::string(at, strnlen(at, len)), base, code, count, error))
    {
      c.reply(FAILED);
      c.put((uint32_t)ASSEMBLE_ERROR);
      return put_text(c, error);
    }

    c.reply(DONE);
    c.put((uint32_t)code.size());
    c.put((uint32_t)count);
    c.send(code.data(), code.size());
  }

  void authenticate(Client &c)
  {
    uint32_t magic;
    if (!c.need(magic))
      return;
    if (magic != AUTH_MAGIC)
      return c.reply(FAILED);

    uint8_t block[64];
    for (size_t i = 0; i < sizeof(block); i++)
      block[i] = (uint8_t)(monotonic_ms() * (i + 1) >> 3);

    c.reply(DONE);
    c.put((uint16_t)sizeof(block));
    c.send(block, sizeof(block));

    if (c.receive(block, sizeof(block)))
      c.reply(DONE);
  }

  void arena(Client &c)
  {
    c.reply(DONE);
    put_text(c, NAME " maps every allocation on its own; there is no arena to switch");
  }

  void kernel_base(Client &c)
  {
    c.reply(DONE);
    c.put((uint64_t)kmem::get_layout().text);
  }

  void kernel_transfer(Client &c, bool write, bool physical)
  {
    uint64_t address;
    uint32_t length;
    if (!c.need(address, length))
      return;

    const std::string refused = physical                ? kmem::physical_refusal(address, length)
                                : length > MAX_TRANSFER ? "the transfer is over 64MB"
                                                        : kmem::refusal(address, length);

    if (!refused.empty())
      log_message("[ps4debug] kernel %s at %s refused: %s", write ? "write" : "read",
                  to_hex(address).c_str(), refused.c_str());

    if (length > MAX_TRANSFER || (!refused.empty() && !write))
      return c.reply(FAILED);

    const uint64_t at = physical ? kmem::get_layout().dmap + address : address;

    if (!write)
    {
      std::vector<uint8_t> buf(length);
      if (kernel_copyout((intptr_t)at, buf.data(), buf.size()) != 0)
        return c.reply(FAILED);

      c.reply(DONE);
      c.send(buf.data(), buf.size());
      return;
    }

    c.reply(DONE);
    const std::vector<uint8_t> buf = c.receive_bytes(length);
    if (c.alive)
      c.reply(refused.empty() && kernel_copyin(buf.data(), (intptr_t)at, buf.size()) == 0 ? DONE : FAILED);
  }

  void kernel_maps(Client &c)
  {
    json answer;
    if (!run("/get_kern_maps", json::object(), &answer))
      return c.reply(FAILED);

    std::vector<MapEntry> list;
    for (const json &m : answer["LIST"])
    {
      MapEntry e;
      copy_text(e.name, m.value("NAME", ""));
      e.start = answer_number(m["START"]);
      e.end = answer_number(m["END"]);
      e.offset = answer_number(m["PHYSICAL"]);
      e.prot = m.value("PROT", (uint16_t)0);
      list.push_back(e);
    }

    send_maps(c, list);
  }

  std::string take_text(Client &c, uint32_t length)
  {
    const std::vector<uint8_t> bytes = c.receive_bytes(std::min<uint32_t>(length, MAX_BODY));
    const char *text = reinterpret_cast<const char *>(bytes.data());
    return bytes.empty() ? "" : printable(text, bytes.size());
  }

  void print(Client &c)
  {
    uint32_t length;
    if (!c.need(length))
      return;

    const std::string text = take_text(c, length);
    log_message("[ps4debug] %s", text.c_str());
    c.reply(DONE);
  }

  void show_notification(Client &c)
  {
    uint32_t type, length;
    if (!c.need(type, length))
      return;

    const std::string text = take_text(c, length);
    if (!text.empty())
      run("/send_notify", {{"msg", text}});
    c.reply(DONE);
  }

  void console_info(Client &c)
  {
    struct
    {
      uint8_t psid[16];
      int32_t update, sdk;
      char ostype[50], osrelease[50];
      int32_t osrev;
      char version[100], model[100];
      int32_t cpus;
    } info = {};

    static_assert(sizeof(info) == 332);

    auto fill = [](const char *name, auto &out)
    {
      size_t len = sizeof(out);
      sysctlbyname(name, &out, &len, nullptr, 0);
    };

    c.reply(DONE);
    if (!c.frame4)
      return;

    fill("machdep.openpsid", info.psid);
    fill("machdep.upd_version", info.update);
    fill("kern.sdk_version", info.sdk);
    fill("kern.ostype", info.ostype);
    fill("kern.osrelease", info.osrelease);
    fill("kern.osrevision", info.osrev);
    fill("kern.version", info.version);
    fill("hw.model", info.model);
    fill("hw.ncpu", info.cpus);
    c.put(info);
  }

  void foreground_app(Client &c)
  {
    struct __attribute__((packed))
    {
      uint32_t pid;
      char titleid[16], contentid[64], name[40], version[16];
    } app = {};

    static_assert(sizeof(app) == 140);

    json info;
    if (run("/get_proc_info", json::object(), &info) && info.value("type", "DAEMON") != "DAEMON")
    {
      app.pid = (uint32_t)std::strtoul(info.value("PID", "0").c_str(), nullptr, 10);
      copy_text(app.titleid, info.value("TID", ""));
      copy_text(app.contentid, get_content_id((pid_t)app.pid, info.value("TID", "")));
      copy_text(app.name, info.value("NAME", ""));
      copy_text(app.version, info.value("VER", ""));
    }

    c.reply(DONE);
    c.put(app);
  }

  void fan(Client &c)
  {
    uint8_t limit;
    if (c.need(limit))
      run_and_reply(c, "/fan_threshold", {{"limit", limit}});
  }

  void read_msr(Client &c)
  {
    uint32_t reg;
    if (!c.need(reg))
      return;

    json answer;
    if (!run("/read_msr", {{"register", to_hex(reg)}}, &answer))
      return c.reply(FAILED);

    c.reply(DONE);
    c.put(answer_number(answer["VALUE"]));
  }

  bool frame4_command(Client &c, uint32_t command)
  {
    switch (command)
    {
    case 0xBDAA0007: load_elf(c, true, true); return true;
    case 0xBDAA000F: load_prx(c); return true;
    case 0xBDAA0010: unload_prx(c); return true;
    case 0xBDAA0011: list_prx(c); return true;
    case 0xBDCC0004: kernel_maps(c); return true;
    case 0xBDCC0005: read_msr(c); return true;
    case 0xBDCC0006: kernel_transfer(c, false, true); return true;
    case 0xBDCC0007: kernel_transfer(c, true, true); return true;
    case 0xBDDD0006: fan(c); return true;
    }

    return false;
  }

  void handle(Client &c, uint32_t command)
  {
    if (scan_command(c, command) || debug_command(c, command) ||
        (c.frame4 && frame4_command(c, command)))
      return;

    switch (command)
    {
    case 0xBD000001: return version(c);
    case 0xBD0000FF: c.reply(DONE); return set_enabled(false, false);
    case 0xBD000500: return firmware(c);
    case 0xBD000501: return branding(c);
    case 0xBD000502: return platform(c);

    case 0xBDAA0001: return process_list(c);
    case 0xBDAA0002: return read_process(c);
    case 0xBDAA0003: return write_process(c);
    case 0xBDAA0004: return process_maps(c);
    case 0xBDAA0005: return install_rpc(c);
    case 0xBDAA0006: return call_function(c);
    case 0xBDAA0007: return load_elf(c, true, false);
    case 0xBDAA0008: return protect(c);
    case 0xBDAA000A: return process_details(c);
    case 0xBDAA000B: return allocate_plain(c);
    case 0xBDAA000C: return release(c);
    case 0xBDAA000D: return first_map(c);
    case 0xBDAA000E: return allocate_hinted(c);
    case 0xBDAA0010: return load_elf(c, false, true);
    case 0xBDAA0020: return disassemble(c);
    case 0xBDAA0021: return extract_references(c);
    case 0xBDAA0022: return find_references(c);
    case 0xBDAA0023: return read_stack(c);
    case 0xBDAA0024: return assemble(c);
    case 0xBDAACC03: return read_multi(c);
    case 0xBDAACC04: return write_multi(c);
    case 0xBDAACC06: return c.reply(DONE);
    case 0xBDAACC24: return arena(c);
    case 0xBDAACCFF: return authenticate(c);

    case 0xBDCC0001: return kernel_base(c);
    case 0xBDCC0002: return kernel_transfer(c, false, false);
    case 0xBDCC0003: return kernel_transfer(c, true, false);

    case 0xBDDD0001: run_and_reply(c, "/system_state", {{"action", "reboot"}}); return;
    case 0xBDDD0002: return c.reply(DONE);
    case 0xBDDD0003: return print(c);
    case 0xBDDD0004: return show_notification(c);
    case 0xBDDD0005: return console_info(c);
    case 0xBDDD0006: return foreground_app(c);
    }

    c.reply(FAILED);
  }

  void serve(Client &c)
  {
    while (c.alive && !unloaded)
    {
      struct
      {
        uint32_t magic, command, length;
      } header;

      if (!c.receive(&header, sizeof(header)))
        return;
      if (header.magic != PACKET_MAGIC)
        continue;
      if (header.length > MAX_BODY)
        return c.reply(TOO_MUCH_DATA);

      c.body = c.receive_bytes(header.length);
      if (!c.alive)
        return;

      try
      {
        handle(c, header.command);
      }
      catch (const std::exception &e)
      {
        log_message("[ps4debug] command %s failed: %s", to_hex(header.command).c_str(), e.what());
        return c.reply(FAILED);
      }
    }
  }

  void *serve_client(void *arg)
  {
    const std::unique_ptr<Client> client(static_cast<Client *>(arg));

    serve(*client);
    end_turbo(*client);
    client_left(*client);

    std::lock_guard<std::mutex> lock(g_clients_lock);
    std::erase(g_clients, client->fd);
    close(client->fd);
    return nullptr;
  }

  struct Listener
  {
    const uint16_t port;
    const bool datagram;
    const bool frame4;
    int fd = -1;
    int failures = 0;
    uint64_t next_try = 0;

    void open()
    {
      const int type = datagram ? SOCK_DGRAM : SOCK_STREAM;
      const int s = socket(AF_INET, type, 0);
      if (s < 0)
        return;

      int one = 1;
      if (!datagram)
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

      struct sockaddr_in at = {};
      at.sin_family = AF_INET;
      at.sin_port = htons(port);
      at.sin_addr.s_addr = INADDR_ANY;

      if (bind(s, reinterpret_cast<sockaddr *>(&at), sizeof(at)) < 0 ||
          (!datagram && listen(s, SOMAXCONN) < 0))
      {
        ::close(s);
        return;
      }

      fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
      fd = s;
    }

    void close()
    {
      if (fd >= 0)
        ::close(fd);
      fd = -1;
      failures = 0;
      next_try = 0;
    }

    void serve()
    {
      if (datagram ? answer_broadcast() : accept_client())
      {
        failures = 0;
        return;
      }

      usleep(RETRY_SHORT_US);
      if (++failures < MAX_FAILURES)
        return;

      log_message("ps4debug port %d stopped answering; opening it again.", port);
      close();
      next_try = monotonic_ms() + RETRY_MS;
    }

    bool answer_broadcast() const
    {
      uint32_t magic = 0;
      struct sockaddr_in from = {};
      socklen_t len = sizeof(from);

      const ssize_t n = recvfrom(fd, &magic, sizeof(magic), 0, reinterpret_cast<sockaddr *>(&from), &len);
      if (n < 0)
        return false;

      if (n == sizeof(magic) && magic == BROADCAST_MAGIC)
        sendto(fd, &magic, sizeof(magic), 0, reinterpret_cast<sockaddr *>(&from), len);
      return true;
    }

    bool accept_client() const
    {
      struct sockaddr_in from = {};
      socklen_t len = sizeof(from);

      const int s = accept(fd, reinterpret_cast<sockaddr *>(&from), &len);
      if (s < 0)
        return false;

      if (!access_allowed(from.sin_addr))
      {
        ::close(s);
        return true;
      }

      fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) & ~O_NONBLOCK);

      int one = 1, buffer = (int)BLOCK;
      setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
      setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
      setsockopt(s, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof(buffer));
      setsockopt(s, SOL_SOCKET, SO_RCVBUF, &buffer, sizeof(buffer));

      auto client = std::make_unique<Client>();
      client->fd = s;
      client->frame4 = frame4;
      client->peer = from.sin_addr;

      std::lock_guard<std::mutex> lock(g_clients_lock);
      pthread_t thread;

      if (g_clients.size() >= MAX_CLIENTS ||
          pthread_create(&thread, nullptr, serve_client, client.get()) != 0)
      {
        ::close(s);
        return true;
      }

      client.release();
      g_clients.push_back(s);
      pthread_detach(thread);
      return true;
    }
  };

  std::atomic<bool> g_listening[2];
}

namespace ps4debug
{
  bool Client::send(const void *data, size_t len)
  {
    const char *at = static_cast<const char *>(data);

    while (alive && len)
    {
      const ssize_t n = ::send(fd, at, len, MSG_NOSIGNAL);

      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
      {
        alive = false;
        break;
      }

      at += n;
      len -= (size_t)n;
    }

    return alive;
  }

  bool Client::receive(void *data, size_t len)
  {
    char *at = static_cast<char *>(data);

    while (alive && len)
    {
      const ssize_t n = recv(fd, at, len, 0);

      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
      {
        alive = false;
        break;
      }

      at += n;
      len -= (size_t)n;
    }

    return alive;
  }

  std::vector<uint8_t> Client::receive_bytes(size_t len)
  {
    std::vector<uint8_t> bytes(len);
    if (!receive(bytes.data(), len))
      bytes.clear();
    return bytes;
  }

  bool run(const char *path, json params, json *answer)
  {
    json result = call_command(path, std::move(params));
    const bool failed = command_failed(result);

    if (failed)
      log_message("[ps4debug] %s: %s", path, command_error(result).c_str());
    if (answer)
      *answer = std::move(result);

    return !failed;
  }

  bool run_and_reply(Client &c, const char *path, json params)
  {
    const bool ok = run(path, std::move(params));
    c.reply(ok ? DONE : FAILED);
    return ok;
  }

  uint64_t answer_number(const json &answer)
  {
    if (answer.is_number())
      return answer.get<uint64_t>();
    return answer.is_string() ? std::strtoull(answer.get_ref<const std::string &>().c_str(), nullptr, 16) : 0;
  }

  std::vector<uint8_t> hex_field(const json &answer, const char *key)
  {
    std::vector<uint8_t> bytes;
    decode_hex(answer.value(key, ""), bytes);
    return bytes;
  }

  std::string to_digits(const std::vector<uint8_t> &bytes)
  {
    static constexpr char DIGITS[] = "0123456789ABCDEF";
    std::string text;
    text.reserve(bytes.size() * 2);

    for (const uint8_t b : bytes)
    {
      text += DIGITS[b >> 4];
      text += DIGITS[b & 15];
    }

    return text;
  }

  void read_padded(pid_t pid, uint64_t address, uint8_t *out, size_t len)
  {
    constexpr size_t STEP = 0x4000;

    if (!len)
      return;

    memset(out, 0, len);

    if (!proc_read_checked(pid, address, out, len, true) && len > STEP)
      for (size_t at = 0; at < len;)
      {
        const size_t n = std::min(len - at, STEP - (size_t)((address + at) & (STEP - 1)));
        if (!proc_read_checked(pid, address + at, out + at, n, true))
          memset(out + at, 0, n);
        at += n;
      }

    dbg::mask_breakpoints(pid, address, out, len);
  }

  std::vector<Section> last_sections(pid_t pid)
  {
    std::lock_guard<std::mutex> lock(g_sections_lock);
    const auto found = g_sections.find(pid);
    return found == g_sections.end() ? std::vector<Section>() : found->second;
  }

  bool enabled() { return g_enabled; }

  void set_enabled(bool on, bool remember)
  {
    g_enabled = on;

    if (!remember)
      return;

    if (on)
      unlink(OFF_FILE);
    else
    {
      make_dirs(DATA_DIR);
      const int fd = ::open(OFF_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0600);
      if (fd >= 0)
        ::close(fd);
    }
  }

  json status()
  {
    std::lock_guard<std::mutex> lock(g_clients_lock);
    return {{"ENABLED", g_enabled.load()},
            {"PORT", PORT},
            {"LISTENING", g_listening[0].load()},
            {"FRAME4_PORT", FRAME4_PORT},
            {"FRAME4_LISTENING", g_listening[1].load()},
            {"CLIENTS", g_clients.size()}};
  }
}

namespace cmds
{
  namespace connection
  {
    void ps4debug_server()
    {
      if (has_param("enabled"))
      {
        ps4debug::set_enabled(param_bool("enabled", true), param_bool("remember", true));

        for (int waited = 0; waited < 20; waited++)
        {
          const bool listening = g_listening[0] || g_listening[1];
          if (listening == ps4debug::enabled())
            break;
          usleep(50'000);
        }
      }

      send_response(ps4debug::status());
    }
  }
}

namespace threads
{
  void *PS4DEBUG(void *)
  {
    g_enabled = access(OFF_FILE, F_OK) != 0;

    Listener listeners[] = {{PORT, false, false},
                            {FRAME4_PORT, false, true},
                            {DISCOVERY_PORT, true, false},
                            {FRAME4_DISCOVERY_PORT, true, true}};

    while (!unloaded)
    {
      if (!g_enabled)
      {
        for (Listener &l : listeners)
          l.close();
        g_listening[0] = g_listening[1] = false;

        {
          std::lock_guard<std::mutex> lock(g_clients_lock);
          for (const int fd : g_clients)
            shutdown(fd, SHUT_RDWR);
        }

        usleep(100'000);
        continue;
      }

      fd_set readable;
      FD_ZERO(&readable);
      int highest = -1;

      for (Listener &l : listeners)
      {
        if (l.fd < 0 && monotonic_ms() >= l.next_try)
        {
          l.open();
          l.next_try = monotonic_ms() + RETRY_MS;

          if (l.fd >= 0 && !l.datagram)
            log_message("ps4debug server started on port %d.", l.port);
        }

        if (l.fd >= 0)
        {
          FD_SET(l.fd, &readable);
          highest = std::max(highest, l.fd);
        }
      }

      g_listening[0] = listeners[0].fd >= 0;
      g_listening[1] = listeners[1].fd >= 0;

      struct timeval timeout = {0, 100'000};
      const int ready = select(highest + 1, &readable, nullptr, nullptr, &timeout);
      if (ready < 0 && errno != EINTR)
      {
        for (Listener &l : listeners)
          l.close();
        usleep(RETRY_SHORT_US);
      }
      if (ready <= 0)
        continue;

      for (Listener &l : listeners)
        if (l.fd >= 0 && FD_ISSET(l.fd, &readable))
          l.serve();
    }

    return nullptr;
  }
}
