#include "headers.hpp"

#include <cctype>
#include <cmath>

#ifndef P_TRACED
#define P_TRACED 0x00800
#endif

struct RemoteBefore
{
  bool ran;
  int64_t result;
};
enum class RemoteState
{
  Done,
  Failed,
  TimedOut
};
constexpr uint64_t remote_blob = 0x7ead000000000000ull;
RemoteState remote_call_with(pid_t pid, uintptr_t function,
                             const uint64_t args[6], const char *path,
                             void *data, size_t size, unsigned timeout_ms,
                             int64_t &result, uintptr_t before,
                             RemoteBefore *ran);

namespace
{
size_t page_round(size_t size)
{
  return (size + PAGE_SIZE - 1) & ~(size_t)(PAGE_SIZE - 1);
}

bool process_alive(pid_t pid, uint64_t proc)
{
  return pid > 0 && proc && (uint64_t)kernel_get_proc(pid) == proc;
}

void write_json_file(const char *path, const json &data)
{
  const std::string text = data.dump();
  const std::string temp = std::string(path) + ".tmp";

  FILE *f = fopen(temp.c_str(), "w");
  if (!f)
  {
    log_message("could not write %s", temp.c_str());
    return;
  }

  const bool written = fwrite(text.data(), 1, text.size(), f) == text.size();
  if (fclose(f) != 0 || !written || rename(temp.c_str(), path) != 0)
  {
    log_message("could not save %s", path);
    unlink(temp.c_str());
  }
}

json read_json_file(const char *path)
{
  std::ifstream file(path);
  return file ? json::parse(file, nullptr, false) : json(json::value_t::discarded);
}

uint64_t hex_field(const json &j, const char *key)
{
  const auto it = j.find(key);
  if (it == j.end() || !it->is_string())
    return 0;
  return strtoull(it->get_ref<const std::string &>().c_str(), nullptr, 16);
}

std::string hex_bytes(const std::vector<uint8_t> &bytes)
{
  return string_to_hex(bytes.data(), bytes.size());
}

PluginFailure failure_of(RemoteState state)
{
  return state == RemoteState::TimedOut ? PluginFailure::TimedOut : PluginFailure::NoThread;
}

const char *remote_failure(RemoteState state)
{
  return state == RemoteState::TimedOut ? "did not return within 10s" : "could not be run";
}

constexpr size_t HOOK_SIZE = 14;

constexpr size_t TRAMPOLINE_SIZE = 128;

void encode_jump_reg(uint8_t out[HOOK_SIZE], uint64_t destination)
{
  out[0] = 0x49;
  out[1] = 0xBB;
  memcpy(out + 2, &destination, sizeof(destination));
  out[10] = 0x41;
  out[11] = 0xFF;
  out[12] = 0xE3;
  out[13] = 0x90;
}

struct DetourRecord
{
  pid_t pid = 0;
  uint64_t proc = 0;
  uint64_t address = 0;
  uint64_t destination = 0;
  uint64_t trampoline = 0;
  bool own_page = false;
  std::vector<uint8_t> original;
  std::vector<uint8_t> patch;
  uint64_t blob = 0;
  uint64_t slot = 0;
  std::string name;
};

struct Range
{
  uint64_t start, end;
};

size_t mapped_run(pid_t pid, uint64_t address, size_t len)
{
  const uint64_t end = address + len;
  if (end < address)
    return 0;

  proc_vm_maps maps;
  if (!vm_maps_in_range(pid, address, len, maps))
    return 0;

  uint64_t at = address;
  for (const auto &m : maps.entries)
  {
    if (!m.prot || m.start > at)
      break;
    at = std::min<uint64_t>(m.end, end);
  }
  return at - address;
}

constexpr size_t STACK_SCAN = 16 * 1024;

int threads_in(pid_t pid, const std::vector<Range> &ranges, bool stacks)
{
  std::vector<dbg::ThreadSpot> spots;
  if (!dbg::thread_spots(pid, spots))
    return -1;

  auto inside = [&](uint64_t value)
  {
    for (const Range &r : ranges)
      if (value >= r.start && value < r.end)
        return true;
    return false;
  };

  std::vector<uint64_t> stack(STACK_SCAN / 8);
  for (const auto &spot : spots)
  {
    if (inside(spot.rip))
      return 1;
    if (!stacks || !spot.rsp)
      continue;

    std::fill(stack.begin(), stack.end(), 0);
    if (!proc_read_checked(pid, spot.rsp & ~(uintptr_t)7, (uint8_t *)stack.data(), STACK_SCAN, true))
      return -1;
    for (uint64_t value : stack)
      if (inside(value))
        return 1;
  }
  return 0;
}

bool detour_function(pid_t pid, uint64_t address, uint64_t destination, uint64_t trampoline_hint,
                     uint64_t slot, DetourRecord &record, std::string &why)
{
  auto fail = [&](const std::string &reason)
  {
    log_message("[Detour] Error: %s", reason.c_str());
    why = reason;
    return false;
  };

  if (!address || !destination)
    return fail("an address and a destination are both needed");

  log_message("[Detour] %d: 0x%llX -> 0x%llX", pid, (unsigned long long)address,
              (unsigned long long)destination);

  ScopedAttach target(pid);
  if (!target)
    return fail("could not attach to the process");

  uint8_t code[64];
  const size_t available = mapped_run(pid, address, sizeof(code));
  if (!available || !proc_read(pid, address, code, available))
    return fail("could not read the function at " + to_hex(address) +
                (available ? "" : " (not mapped, or the memory map could not be read)"));

  Relocated moved;
  if (!relocate_instructions(code, available, address, HOOK_SIZE, moved))
    return fail("its first instructions cannot be moved: " + moved.error);

  const size_t hook_len = moved.taken;
  std::vector<uint8_t> tramp = std::move(moved.code);
  append_abs_jump(tramp, address + hook_len);
  if (tramp.size() > TRAMPOLINE_SIZE)
    return fail("its first instructions need more room than a trampoline has");

  const int inside = threads_in(pid, {{address + 1, address + hook_len}}, false);
  if (inside < 0)
    return fail("the process's threads could not be read, so it is not safe to patch - try again");
  if (inside == 1)
    return fail("a thread is stopped inside the instructions the hook replaces - try again");

  log_message("[Detour] Moving %zu bytes (%zu instruction(s) rewritten) to a %zu-byte trampoline",
              hook_len, moved.rewritten, tramp.size());

  const bool own_page = (int64_t)trampoline_hint <= 0;
  const intptr_t trampoline = own_page ? remote_alloc(pid, PAGE_SIZE, PROT_RWX) : (intptr_t)trampoline_hint;
  if (trampoline <= 0)
    return fail("no memory for the trampoline");

  auto release = [&]()
  {
    if (own_page)
      pt_munmap(pid, trampoline, PAGE_SIZE);
  };

  if (!own_page)
  {
    const uintptr_t page = (uintptr_t)trampoline & ~(uintptr_t)(PAGE_SIZE - 1);
    const size_t span = page_round((uintptr_t)trampoline + tramp.size() - page);
    if (!remote_protect(pid, page, span, PROT_RWX))
      return fail("could not make the trampoline memory at " + to_hex((uint64_t)trampoline) + " executable");
  }

  if (!remote_write_code(pid, tramp.data(), trampoline, tramp.size()))
  {
    release();
    return fail("could not write the trampoline");
  }

  if (slot && !proc_write(pid, &trampoline, slot, 8))
  {
    release();
    return fail("could not point the hook's _og slot at its trampoline");
  }

  uint8_t patch[sizeof(code)];
  memset(patch, 0x90, hook_len);
  encode_jump_reg(patch, destination);
  if (!remote_write_code(pid, patch, address, hook_len))
  {
    if (slot)
      proc_write(pid, &address, slot, 8);
    release();
    return fail("could not write the hook into the function");
  }

  log_message("[Detour] Hooked 0x%llX; trampoline at 0x%llX", (unsigned long long)address,
              (unsigned long long)trampoline);

  record = DetourRecord{};
  record.pid = pid;
  record.proc = (uint64_t)kernel_get_proc(pid);
  record.address = address;
  record.destination = destination;
  record.trampoline = (uint64_t)trampoline;
  record.own_page = own_page;
  record.original.assign(code, code + hook_len);
  record.patch.assign(patch, patch + hook_len);
  record.slot = slot;
  return true;
}
}

namespace cmds
{
  namespace injection
  {
    struct InjectedImage
    {
      ElfImage image;
      uint64_t proc;
    };
    static std::vector<InjectedImage> injected_images;

    static void forget_dead_images()
    {
      std::erase_if(injected_images, [](const InjectedImage &i)
                    {
                      if (i.proc)
                        return !process_alive(i.image.pid, i.proc);
                      return i.image.pid <= 0 || !kernel_get_proc(i.image.pid); });
    }

    static uint64_t entry_offset(const std::vector<uint8_t> &elf)
    {
      if (elf.size() < sizeof(Elf64_Ehdr))
        return 0;

      const auto *ehdr = reinterpret_cast<const Elf64_Ehdr *>(elf.data());
      if (ehdr->e_phoff > elf.size() || (elf.size() - ehdr->e_phoff) / sizeof(Elf64_Phdr) < ehdr->e_phnum)
        return ehdr->e_entry;

      const auto *phdr = reinterpret_cast<const Elf64_Phdr *>(elf.data() + ehdr->e_phoff);
      uint64_t min_vaddr = UINT64_MAX;
      for (int i = 0; i < ehdr->e_phnum; i++)
        if (phdr[i].p_type == PT_LOAD && phdr[i].p_vaddr < min_vaddr)
          min_vaddr = phdr[i].p_vaddr;

      return min_vaddr == UINT64_MAX ? ehdr->e_entry : ehdr->e_entry - min_vaddr;
    }

    static void send_elf_unreadable(const std::string &path)
    {
      struct stat st;
      if (stat(path.c_str(), &st) != 0)
      {
        const int err = errno;
        return send_error_response(err == ENOENT ? NOT_FOUND : OPERATION_FAILED,
                                   errno_text("cannot open " + path, err));
      }

      if (S_ISDIR(st.st_mode))
        return send_error_response(INVALID_ARGS, path + " is a folder");

      if (access(path.c_str(), R_OK) != 0)
      {
        const int err = errno;
        return send_error_response(OPERATION_FAILED, errno_text("cannot read " + path, err));
      }

      send_error_response(INVALID_ARGS, path + " is empty or not a valid ELF");
    }

    static bool map_only(pid_t pid, const std::vector<uint8_t> &elf, ElfImage &image,
                         uintptr_t &entry)
    {
      dbg::Yield yield(pid);
      Attachment attachment(pid);
      if (!attachment.held)
        return false;

      ElfMap map;
      map.crt = true;

      entry = map_elf(pid, elf.data(), elf.size(), map);
      if (!entry)
        return false;

      image.pid = pid;
      image.base = map.base;
      image.size = map.size;
      image.support = map.support;
      image.support_size = map.support_size;
      image.stop = map.stop;
      return true;
    }

    json place_elf(pid_t pid, const std::vector<uint8_t> &elf, bool start, const std::string &name)
    {
      ElfImage image;
      uintptr_t entry = 0;
      bool placed;

      if (start)
      {
        dbg::Yield yield(pid);
        placed = ::inject_elf(pid, elf.data(), elf.size(), true, &image);
        entry = image.base + entry_offset(elf);
      }
      else
        placed = map_only(pid, elf, image, entry);

      if (!placed)
        throw request_error(OPERATION_FAILED,
                            "could not inject " + name + " into pid " + std::to_string(pid) +
                                " (NineS could not attach, map or start it; the payload "
                                "log has the step)");

      forget_dead_images();
      injected_images.push_back({image, (uint64_t)kernel_get_proc(pid)});

      log_message("load_elf: %s into %d, base %s, entry %s, %zu bytes%s", name.c_str(), pid,
                  to_hex(image.base).c_str(), to_hex(entry).c_str(), image.size,
                  start ? "" : ", not started");

      return {{"BASE", to_hex(image.base)},
              {"ENTRY", to_hex(entry)},
              {"SIZE", image.size},
              {"STARTED", start}};
    }

    void load_elf()
    {
      const std::string path = param("path");
      if (path.empty())
        return send_error_response(INVALID_ARGS, "path= (the ELF on the console) is required");

      const pid_t pid = target_pid();

      const std::vector<uint8_t> elf = get_elf_bytes(path.c_str());
      if (elf.empty())
        return send_elf_unreadable(path);

      send_response(place_elf(pid, elf, param_bool("start", true), path));
    }

    void unload_elf()
    {
      uint64_t base_value = 0, size_value = 0;
      if (!param_number("base", base_value, 16) || !param_number("size", size_value))
        return send_error_response(INVALID_ARGS,
                                   "base= (hex) and size= (load_elf's BASE and SIZE) are required");

      const pid_t pid = target_pid();
      const intptr_t base = (intptr_t)base_value;

      ElfImage image;
      image.pid = pid;
      image.base = base;
      image.size = (size_t)size_value;

      forget_dead_images();
      auto known = std::find_if(injected_images.begin(), injected_images.end(), [&](const InjectedImage &i)
                                { return i.image.pid == pid && i.image.base == base; });
      const bool recorded = known != injected_images.end();
      if (recorded)
      {
        image = known->image;
        injected_images.erase(known);
      }

      bool unloaded;
      {
        dbg::Yield yield(pid);
        unloaded = ::unload_elf(image);
      }

      if (!unloaded)
        return send_error_response(OPERATION_FAILED,
                                   "could not unload the image at " + to_hex((uint64_t)base) +
                                       " (" + std::to_string(image.size) + " bytes) from pid " +
                                       std::to_string(pid) +
                                       (recorded ? ""
                                                 : " - load_elf did not record it, so only base= "
                                                   "and size= said what to unmap"));
      send_response(SUCCESS_MESSAGE);
    }

    static std::string module_param()
    {
      for (const char *key : {"module", "path", "file"})
      {
        std::string value = param(key);
        if (!value.empty())
          return value;
      }
      return "";
    }

    static std::string sandbox_view(const std::string &path)
    {
      for (const char *host : {"/user/data/", "/data/"})
        if (path.rfind(host, 0) == 0)
          return "/data/" + path.substr(strlen(host));
      return path;
    }

    static const char *plugin_failure(PluginFailure failure)
    {
      switch (failure)
      {
      case PluginFailure::BadPath:
        return "invalid module path";
      case PluginFailure::NoLoader:
        return "the process has no module loader to call";
      case PluginFailure::NoThread:
        return "could not start the loader thread in the process";
      case PluginFailure::TimedOut:
        return "the load timed out";
      case PluginFailure::Rejected:
        return "the process refused the module";
      default:
        return "failed";
      }
    }

    static bool plain_elf_file(const std::string &path)
    {
      static const uint8_t magic[] = {0x7f, 'E', 'L', 'F'};
      uint8_t head[4] = {};
      FILE *f = fopen(path.c_str(), "rb");
      if (!f)
        return false;
      const bool read = fread(head, 1, sizeof(head), f) == sizeof(head);
      fclose(f);
      return read && !memcmp(head, magic, sizeof(magic));
    }

    constexpr size_t MAX_MODULE_ARGS = 4096;
    constexpr unsigned MODULE_TIMEOUT_MS = 14000;

    static bool module_args(std::vector<uint8_t> &out, std::string &error)
    {
      out.clear();
      const std::string hex = param("args_hex");
      const std::string text = param("args");

      if (!hex.empty())
      {
        if (!decode_hex(hex, out))
        {
          error = "args_hex= is not whole hex bytes";
          return false;
        }
      }
      else if (!text.empty())
      {
        out.assign(text.begin(), text.end());
        out.push_back(0);
      }

      if (out.size() > MAX_MODULE_ARGS)
      {
        error = "module arguments are limited to 4KB";
        return false;
      }
      return true;
    }

    static size_t stage_args(const std::vector<uint8_t> &args, std::vector<uint8_t> &staged)
    {
      const size_t result_at = (args.size() + 7) & ~(size_t)7;
      staged.assign(result_at + sizeof(int32_t), 0);
      if (!args.empty())
        memcpy(staged.data(), args.data(), args.size());
      return result_at;
    }

    static PluginCall load_plugin_args(pid_t pid, const char *path, const std::vector<uint8_t> &args,
                                       int32_t &start_result, bool &have_start, unsigned timeout_ms)
    {
      PluginCall call{};
      have_start = false;

      const intptr_t loader = remote_symbol(pid, "sceKernelLoadStartModule");
      if (!loader)
      {
        call.failure = PluginFailure::NoLoader;
        return call;
      }

      std::vector<uint8_t> staged;
      const size_t result_at = stage_args(args, staged);

      const uint64_t deadline = monotonic_ms() + timeout_ms;
      auto remaining = [&]()
      {
        const uint64_t now = monotonic_ms();
        return now >= deadline ? 1u : (unsigned)(deadline - now);
      };

      const uint64_t load_args[6] = {0, args.size(), remote_blob, 0, 0, remote_blob + result_at};
      int64_t result = 0;
      RemoteState state = remote_call_with(pid, (uintptr_t)loader, load_args, path, staged.data(),
                                           staged.size(), remaining(), result, 0, nullptr);

      if (state != RemoteState::Done)
      {
        call.failure = failure_of(state);
        return call;
      }
      if ((int32_t)result <= 0)
      {
        call.result = (int32_t)result;
        call.failure = PluginFailure::Rejected;
        return call;
      }

      call.done = true;
      have_start = true;
      memcpy(&start_result, staged.data() + result_at, sizeof(start_result));

      const intptr_t entry = kernel_dynlib_dlsym(pid, (uint32_t)result, "plugin_load");
      if (entry <= 0)
        return call;

      std::vector<uint8_t> again(args);
      const uint64_t entry_args[6] = {args.size(), remote_blob};
      state = remote_call_with(pid, (uintptr_t)entry, entry_args, nullptr, again.data(), again.size(),
                               remaining(), result, 0, nullptr);

      if (state == RemoteState::Done)
      {
        call.entered = true;
        call.result = (int32_t)result;
      }
      else
        call.failure = failure_of(state);

      return call;
    }

    static PluginCall unload_plugin_args(pid_t pid, uint32_t handle, const std::vector<uint8_t> &args,
                                         int32_t &stop_result, int32_t &status, unsigned timeout_ms)
    {
      PluginCall call{};

      const intptr_t stop = remote_symbol(pid, "sceKernelStopUnloadModule");
      if (!stop)
      {
        call.failure = PluginFailure::NoLoader;
        return call;
      }

      const intptr_t entry = kernel_dynlib_dlsym(pid, handle, "plugin_unload");

      std::vector<uint8_t> staged;
      const size_t result_at = stage_args(args, staged);

      const uint64_t stop_args[6] = {handle, args.size(), remote_blob, 0, 0, remote_blob + result_at};
      int64_t result = 0;
      RemoteBefore before{};
      const RemoteState state =
          remote_call_with(pid, (uintptr_t)stop, stop_args, nullptr, staged.data(), staged.size(),
                           timeout_ms, result, entry > 0 ? (uintptr_t)entry : 0, &before);

      if (state != RemoteState::Done)
      {
        call.failure = failure_of(state);
        return call;
      }

      memcpy(&stop_result, staged.data() + result_at, sizeof(stop_result));
      status = (int32_t)result;
      call.entered = before.ran;
      call.result = (int32_t)before.result;
      call.done = status == 0;
      if (!call.done)
        call.failure = PluginFailure::Rejected;

      return call;
    }

    struct ModuleRecord
    {
      pid_t pid = 0;
      uint64_t proc = 0;
      uint32_t handle = 0;
      std::string name;
      std::string path;
    };

    static std::mutex modules_lock;
    static std::vector<ModuleRecord> module_records;
    static bool modules_loaded = false;

    static void save_modules()
    {
      json list = json::array();
      for (const auto &m : module_records)
        list.push_back({{"PID", m.pid}, {"PROC", to_hex(m.proc)}, {"HANDLE", m.handle},
                        {"NAME", m.name}, {"PATH", m.path}});
      write_json_file(MODULES_FILE, list);
    }

    static void refresh_modules()
    {
      if (!modules_loaded)
      {
        modules_loaded = true;
        const json saved = read_json_file(MODULES_FILE);
        if (saved.is_array())
          for (const auto &j : saved)
          {
            if (!j.is_object())
              continue;
            try
            {
              ModuleRecord m;
              m.pid = j.value("PID", 0);
              m.proc = hex_field(j, "PROC");
              m.handle = j.value("HANDLE", 0u);
              m.name = j.value("NAME", std::string());
              m.path = j.value("PATH", std::string());
              module_records.push_back(m);
            }
            catch (const std::exception &)
            {
              log_message("modules: skipping a malformed entry in %s", MODULES_FILE);
            }
          }
      }

      const size_t before = module_records.size();
      std::erase_if(module_records, [](const ModuleRecord &m)
                    { return !process_alive(m.pid, m.proc); });
      if (module_records.size() != before)
        save_modules();
    }

    static const ModuleRecord *nexus_module(pid_t pid, const ModuleInfo &info)
    {
      for (const auto &m : module_records)
        if (m.pid == pid && m.handle == info.handle && m.name == info.name)
          return &m;
      return nullptr;
    }

    void load_module()
    {
      const std::string module = module_param();
      if (module.empty())
        return send_error_response(INVALID_ARGS, "path= is required");

      std::vector<uint8_t> args;
      std::string args_error;
      if (!module_args(args, args_error))
        return send_error_response(INVALID_ARGS, args_error);

      const std::string inside = sandbox_view(module);
      const std::string file_name = get_filename_from_path(module);
      const pid_t pid = target_pid();

      ModuleInfo existing{};
      const bool already = ::get_module_handle(pid, file_name.c_str(), &existing);
      if (already && !args.empty())
        return send_error_response(OPERATION_FAILED,
                                   "already loaded, so its module_start will not run "
                                   "again - unload it first to pass arguments");

      PluginCall call{};
      int32_t start_result = 0;
      bool have_start = false;
      {
        dbg::Yield yield(pid);
        call = args.empty()
                   ? load_plugin(pid, inside.c_str(), MODULE_TIMEOUT_MS)
                   : load_plugin_args(pid, inside.c_str(), args, start_result, have_start, MODULE_TIMEOUT_MS);
      }

      ModuleInfo info{};
      if (!call.done || !::get_module_handle(pid, file_name.c_str(), &info))
      {
        log_message("load_module: %s into %d failed (failure %d, result 0x%X)", inside.c_str(), pid,
                    (int)call.failure, call.result);

        struct kinfo_proc ki;
        if (get_kinfo(pid, ki) && (ki.ki_flag & P_TRACED) && !dbg::is_attached_to(pid))
          pt_detach(pid, 0);

        char detail[160];
        if (call.failure == PluginFailure::Rejected && call.result == (int)0x80020008 &&
            plain_elf_file(module))
          snprintf(detail, sizeof(detail),
                   "0x%08X: the file is a plain ELF, not a signed SPRX - use the original plugin file",
                   (unsigned)call.result);
        else if (call.failure == PluginFailure::Rejected)
          snprintf(detail, sizeof(detail), "%s (0x%08X)", plugin_failure(call.failure),
                   (unsigned)call.result);
        else
          snprintf(detail, sizeof(detail), "%s",
                   call.done ? "loaded, but no module by that name appeared" : plugin_failure(call.failure));

        return send_error_response(OPERATION_FAILED, detail);
      }

      bool ours = false;
      {
        std::lock_guard<std::mutex> lock(modules_lock);
        refresh_modules();
        ours = nexus_module(pid, info) != nullptr;
        if (!already && !ours)
        {
          ModuleRecord m;
          m.pid = pid;
          m.proc = (uint64_t)kernel_get_proc(pid);
          m.handle = info.handle;
          m.name = info.name;
          m.path = module;
          module_records.push_back(m);
          save_modules();
          ours = true;
        }
      }

      json response;
      response["HANDLE"] = info.handle;
      response["NAME"] = std::string(info.name);
      response["MODULE"] = module;
      response["LOADED_AS"] = inside;
      response["LOADED_BY_NEXUS"] = ours;
      if (info.base)
        response["BASE"] = to_hex(info.base);
      if (already)
        response["ALREADY_LOADED"] = true;
      if (!args.empty())
        response["ARGS_SIZE"] = args.size();
      if (have_start)
        response["START_RESULT"] = start_result;
      if (call.entered)
        response["PLUGIN_LOAD_RESULT"] = call.result;
      send_response(response);
    }

    void unload_module()
    {
      std::string module = module_param();
      uint64_t handle = 0;
      const bool by_handle = param_number("handle", handle);
      if (!by_handle && module.empty())
        return send_error_response(INVALID_ARGS, "give module= (or path=) or handle=");
      if (by_handle && handle > UINT32_MAX)
        return send_error_response(INVALID_ARGS, "handle= is out of range");

      std::vector<uint8_t> args;
      std::string args_error;
      if (!module_args(args, args_error))
        return send_error_response(INVALID_ARGS, args_error);

      const pid_t pid = target_pid();

      ModuleInfo info{};
      bool found = false;
      if (by_handle)
      {
        for (const ModuleInfo &m : list_proc_modules(pid))
          if (m.handle == handle)
          {
            info = m;
            found = true;
            break;
          }
      }
      else
        found = ::get_module_handle(pid, get_filename_from_path(module).c_str(), &info);

      if (!found)
        return send_error_response(NOT_FOUND, "no module by that name or handle is loaded");

      module = info.name;

      {
        std::lock_guard<std::mutex> lock(modules_lock);
        refresh_modules();
        if (!nexus_module(pid, info) && param("force") != "1")
          return send_error_response(OPERATION_FAILED,
                                     std::string(info.name) +
                                         " was not loaded by Nexus - the game or the system loaded it "
                                         "and still uses it");
      }

      auto forget = [&]()
      {
        std::lock_guard<std::mutex> lock(modules_lock);
        std::erase_if(module_records, [&](const ModuleRecord &m)
                      { return m.pid == pid && m.handle == info.handle && m.name == info.name; });
        save_modules();
      };

      if (args.empty())
      {
        PluginCall unload{};
        {
          dbg::Yield yield(pid);
          unload = unload_plugin(pid, module.c_str());
        }
        if (!unload.done)
        {
          char detail[200];
          if (unload.failure == PluginFailure::Rejected)
            snprintf(detail, sizeof(detail), "could not unload %s: %s (0x%08X)", info.name,
                     plugin_failure(unload.failure), (unsigned)unload.result);
          else
            snprintf(detail, sizeof(detail), "could not unload %s: %s", info.name,
                     plugin_failure(unload.failure));
          return send_error_response(OPERATION_FAILED, detail);
        }

        forget();
        return send_response(SUCCESS_MESSAGE);
      }

      PluginCall call{};
      int32_t stop_result = 0;
      int32_t status = 0;
      {
        dbg::Yield yield(pid);
        call = unload_plugin_args(pid, info.handle, args, stop_result, status, MODULE_TIMEOUT_MS);
      }

      if (!call.done)
      {
        ModuleInfo after{};
        struct kinfo_proc ki;
        const bool gone = call.failure != PluginFailure::Rejected &&
                          !::get_module_handle(pid, get_filename_from_path(module).c_str(), &after);
        const bool alive = get_kinfo(pid, ki);
        const bool stopped = alive && ki.ki_stat == SSTOP;

        if (gone)
          forget();

        char detail[200];
        if (gone && (!alive || stopped))
          snprintf(detail, sizeof(detail),
                   "unloaded, but the process %s right after - a thread of the module "
                   "was probably still running in its code",
                   alive ? "stopped (crashing)" : "exited");
        else if (gone)
          snprintf(detail, sizeof(detail), "unloaded, but module_stop's result could not be read back");
        else if (call.failure == PluginFailure::Rejected)
          snprintf(detail, sizeof(detail), "the process refused to unload it (0x%08X)", (unsigned)status);
        else
          snprintf(detail, sizeof(detail), "%s", plugin_failure(call.failure));

        return send_error_response(OPERATION_FAILED, detail);
      }

      forget();

      json response;
      response["MODULE"] = info.name;
      response["HANDLE"] = info.handle;
      response["ARGS_SIZE"] = args.size();
      response["STOP_RESULT"] = stop_result;
      if (call.entered)
        response["PLUGIN_UNLOAD_RESULT"] = call.result;
      send_response(response);
    }

    void get_module_handle()
    {
      const std::string name = param("name");
      if (name.empty())
        return send_error_response(INVALID_ARGS, "name= (the module's file name) is required");

      ModuleInfo info{};
      if (!::get_module_handle(target_pid(), name.c_str(), &info))
        return send_response(-1);

      send_response((int)info.handle);
    }

    void get_all_modules()
    {
      const pid_t pid = target_pid();
      const std::vector<ModuleInfo> modules = list_proc_modules(pid);

      std::lock_guard<std::mutex> lock(modules_lock);
      refresh_modules();

      json list = json::array();
      for (const ModuleInfo &module : modules)
      {
        json entry;
        entry["HANDLE"] = module.handle;
        entry["NAME"] = module.name;
        if (module.base)
          entry["BASE"] = to_hex(module.base);
        if (module.entry)
          entry["ENTRY"] = to_hex(module.entry);
        if (const ModuleRecord *m = nexus_module(pid, module))
        {
          entry["LOADED_BY_NEXUS"] = true;
          entry["PATH"] = m->path;
        }
        list.push_back(entry);
      }

      if (!modules.empty())
      {
        const size_t before = module_records.size();
        std::erase_if(module_records, [&](const ModuleRecord &m)
                      {
                        if (m.pid != pid)
                          return false;
                        for (const ModuleInfo &now : modules)
                          if (now.handle == m.handle && m.name == now.name)
                            return false;
                        return true; });
        if (module_records.size() != before)
          save_modules();
      }

      json info;
      info["COUNT"] = list.size();
      info["LIST"] = list;
      send_response(info);
    }

    void resolve_symbol()
    {
      const std::string name = param("name");
      if (name.empty())
        return send_error_response(INVALID_ARGS, "name= (the symbol's name or NID) is required");

      uint64_t handle = 0;
      const bool by_handle = param_number("handle", handle);
      if (by_handle && handle > UINT32_MAX)
        return send_error_response(INVALID_ARGS, "handle= is out of range");

      const pid_t pid = target_pid();

      const intptr_t address =
          by_handle ? kernel_dynlib_dlsym(pid, (uint32_t)handle, name.c_str())
                    : remote_symbol(pid, name.c_str());

      if (address <= 0)
        return send_error_response(
            NOT_FOUND, "'" + name + "' not found in " +
                           (by_handle ? "module handle " + std::to_string(handle)
                                      : std::string("libkernel or libc")) +
                           " of pid " + std::to_string(pid));

      send_response(to_hex(address));
    }

    enum class ArgKind
    {
      Integer,
      Double,
      Float
    };
    struct CallArg
    {
      ArgKind kind = ArgKind::Integer;
      uint64_t bits = 0;
    };

    static bool parse_call_int(const std::string &s, uint64_t &out)
    {
      const bool negative = !s.empty() && s[0] == '-';
      const std::string digits = s.substr(negative ? 1 : 0);
      if (digits.empty() || !std::isdigit((unsigned char)digits[0]))
        return false;

      const bool hex = digits.size() > 1 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X');
      uint64_t value = 0;
      if (!parse_u64(digits, value, hex ? 16 : 10))
        return false;
      if (negative)
      {
        if (value > (1ull << 63))
          return false;
        value = 0 - value;
      }
      out = value;
      return true;
    }

    static bool parse_call_float(const std::string &s, CallArg &out)
    {
      const size_t sign = !s.empty() && s[0] == '-' ? 1 : 0;
      std::string body = s.substr(sign);
      std::transform(body.begin(), body.end(), body.begin(),
                     [](unsigned char c)
                     { return (char)std::tolower(c); });

      static const char *const words[] = {"inf", "infinity", "nan"};
      auto word = [&](const std::string &b)
      {
        for (const char *w : words)
          if (b == w)
            return true;
        return false;
      };

      bool single = false;
      if (!word(body) && !body.empty() && body.back() == 'f')
      {
        single = true;
        body.pop_back();
      }

      if (!word(body))
      {
        if (body.empty() || !(std::isdigit((unsigned char)body[0]) || body[0] == '.'))
          return false;
        if (body.size() > 1 && body[1] == 'x')
          return false;
        if (body.find_first_of(".e") == std::string::npos)
          return false;
      }

      const std::string text = s.substr(0, sign + body.size());
      const char *begin = text.c_str();
      char *end = nullptr;
      errno = 0;
      if (single)
      {
        const float f = strtof(begin, &end);
        if (end != begin + text.size() || (errno == ERANGE && std::isinf(f)))
          return false;
        uint32_t bits;
        memcpy(&bits, &f, sizeof(bits));
        out.kind = ArgKind::Float;
        out.bits = bits;
      }
      else
      {
        const double d = strtod(begin, &end);
        if (end != begin + text.size() || (errno == ERANGE && std::isinf(d)))
          return false;
        memcpy(&out.bits, &d, sizeof(d));
        out.kind = ArgKind::Double;
      }
      return true;
    }

    static bool parse_call_arg(const std::string &s, CallArg &out)
    {
      out = CallArg{};
      if (s == "false")
        return true;
      if (s == "true")
      {
        out.bits = 1;
        return true;
      }
      return parse_call_int(s, out.bits) || parse_call_float(s, out);
    }

    constexpr int CALL_POSITIONS = 14;
    constexpr size_t CALL_INT_REGS = 6;
    constexpr size_t CALL_XMM_REGS = 8;

    static std::vector<uint8_t> xmm_stub(uint64_t function, const uint64_t *values, size_t count)
    {
      constexpr size_t DATA_AT = 128;
      std::vector<uint8_t> stub;
      for (size_t i = 0; i < count; i++)
      {
        const int32_t disp = (int32_t)(DATA_AT + 8 * i - (stub.size() + 8));
        const uint8_t movq[] = {0xF3, 0x0F, 0x7E, (uint8_t)(0x05 | (i << 3))};
        stub.insert(stub.end(), movq, movq + sizeof(movq));
        stub.insert(stub.end(), (const uint8_t *)&disp, (const uint8_t *)&disp + 4);
      }

      const uint32_t n = (uint32_t)count;
      stub.push_back(0xB8);
      stub.insert(stub.end(), (const uint8_t *)&n, (const uint8_t *)&n + 4);
      stub.push_back(0x49);
      stub.push_back(0xBB);
      stub.insert(stub.end(), (const uint8_t *)&function, (const uint8_t *)&function + 8);
      const uint8_t jmp[] = {0x41, 0xFF, 0xE3};
      stub.insert(stub.end(), jmp, jmp + sizeof(jmp));

      stub.resize(DATA_AT, 0xCC);
      stub.insert(stub.end(), (const uint8_t *)values, (const uint8_t *)(values + count));
      return stub;
    }

    static std::string call_failure(int error, bool left_mapped)
    {
      std::string why;
      switch (error)
      {
      case ETIMEDOUT:
        why = "the function did not return in time";
        if (left_mapped)
          why += " (its buffers were left mapped, in case it is still running)";
        break;
      case EFAULT:
        why = "the function crashed or stopped on a signal before returning";
        break;
      case ESRCH:
        why = "the process exited during the call";
        break;
      case 0:
        why = "the call could not be made or did not return";
        break;
      default:
        why = std::string("the call could not be made or did not return (") + strerror(error) + ")";
        break;
      }
      return "remote call failed: " + why;
    }

    void rpc_call()
    {
      uint64_t function = 0;
      if (!param_number("address", function) || !function)
        return send_error_response(INVALID_ARGS, "address= must be the function's address (0x hex or decimal)");

      struct PendingBuffer
      {
        int position;
        size_t reg;
        std::vector<uint8_t> bytes;
      };
      std::vector<PendingBuffer> pending;
      uint64_t args[CALL_INT_REGS] = {};
      uint64_t xmm[CALL_XMM_REGS] = {};
      size_t ints = 0, floats = 0;

      int last = 0;
      for (int n = 1; n <= CALL_POSITIONS; n++)
        if (!param("arg" + std::to_string(n)).empty() || !param("buf" + std::to_string(n)).empty())
          last = n;

      for (int n = 1; n <= last; n++)
      {
        const std::string index = std::to_string(n);
        const std::string hex = param("buf" + index);

        if (!hex.empty())
        {
          std::vector<uint8_t> bytes;
          if (!decode_hex(hex, bytes) || bytes.empty())
            return send_error_response(INVALID_ARGS, "buf" + index + "= is not hex bytes");
          if (bytes.size() > MAX_TRANSFER)
            return send_error_response(INVALID_ARGS, "buf" + index + "= is over 64MB");
          if (ints == CALL_INT_REGS)
            return send_error_response(INVALID_ARGS, "buf" + index + "= is a 7th integer/pointer argument - only 6 go in registers");
          pending.push_back({n, ints++, std::move(bytes)});
          continue;
        }

        const std::string value = param("arg" + index);
        CallArg arg;
        if (!value.empty() && !parse_call_arg(value, arg))
          return send_error_response(INVALID_ARGS, "arg" + index + "= (\"" + value.substr(0, 40) +
                                                       "\") is not true/false, an integer (0x hex or decimal) "
                                                       "or a decimal floating-point value");

        if (arg.kind == ArgKind::Integer)
        {
          if (ints == CALL_INT_REGS)
            return send_error_response(INVALID_ARGS, "arg" + index + "= is a 7th integer/pointer argument - only 6 go in registers");
          args[ints++] = arg.bits;
        }
        else
        {
          if (floats == CALL_XMM_REGS)
            return send_error_response(INVALID_ARGS, "arg" + index + "= is a 9th floating-point argument - only 8 go in registers");
          xmm[floats++] = arg.bits;
        }
      }

      const pid_t target_id = target_pid();
      ScopedAttach target(target_id);
      if (!target)
        return send_error_response(OPERATION_FAILED, target.failure());

      const pid_t pid = target.pid;

      struct RemoteBuffer
      {
        intptr_t address;
        size_t size;
      };
      std::vector<RemoteBuffer> mapped;
      std::string error;

      for (const PendingBuffer &b : pending)
      {
        const std::string name = "buf" + std::to_string(b.position) + "=";
        const size_t size = page_round(b.bytes.size());
        const intptr_t remote = remote_alloc(pid, size, PROT_READ | PROT_WRITE);
        if (remote <= 0)
        {
          error = "could not map " + name + " (" + std::to_string(b.bytes.size()) + " bytes) in the process";
          break;
        }

        mapped.push_back({remote, size});

        if (!proc_write(pid, b.bytes.data(), remote, b.bytes.size()))
        {
          error = "could not write " + name + " into the process at " + to_hex((uint64_t)remote);
          break;
        }

        args[b.reg] = (uint64_t)remote;
      }

      intptr_t entry = (intptr_t)function;
      if (error.empty() && floats)
      {
        const std::vector<uint8_t> stub = xmm_stub(function, xmm, floats);
        const intptr_t at = remote_alloc(pid, PAGE_SIZE, PROT_RWX);
        if (at <= 0)
          error = "could not map the stub that loads the floating-point arguments";
        else
        {
          mapped.push_back({at, PAGE_SIZE});
          if (!remote_write_code(pid, stub.data(), at, stub.size()))
            error = "could not write the stub that loads the floating-point arguments";
          else
            entry = at;
        }
      }

      bool called = false;
      int call_errno = 0;
      intptr_t ret = 0;
      if (error.empty())
      {
        errno = 0;
        called = pt_call(pid, entry, args, &ret) == 0;
        if (!called)
          call_errno = errno;
      }

      const bool keep = !called && error.empty() && call_errno == ETIMEDOUT;
      if (!keep)
        for (const auto &buffer : mapped)
          pt_munmap(pid, buffer.address, buffer.size);

      if (!error.empty())
        return send_error_response(OPERATION_FAILED, error);
      if (!called)
      {
        log_message("rpc_call: %s in %d failed (errno %d)", to_hex(function).c_str(), pid, call_errno);
        return send_error_response(OPERATION_FAILED, call_failure(call_errno, keep && !mapped.empty()));
      }

      char text[24];
      snprintf(text, sizeof(text), "0x%lx", (unsigned long)ret);
      send_response(text);
    }

    void install_shellcode()
    {
      std::vector<uint8_t> code;
      if (!decode_hex(param("data"), code))
        return send_error_response(INVALID_ARGS, "data= must be hex bytes");

      uint64_t size = code.size();
      param_number("size", size);

      if (size < code.size() || size > MAX_TRANSFER)
        return send_error_response(INVALID_ARGS, "size= must cover the code, up to 64MB");

      const size_t mapped = page_round(size);
      const pid_t pid = target_pid();

      ScopedAttach target(pid);
      if (!target)
        return send_error_response(OPERATION_FAILED, target.failure());

      const intptr_t remote = remote_alloc(pid, mapped, PROT_RWX);
      if (remote <= 0)
        return send_error_response(OPERATION_FAILED, "could not map executable memory");

      if (!remote_write_code(pid, code.data(), remote, code.size()))
      {
        pt_munmap(pid, remote, mapped);
        return send_error_response(OPERATION_FAILED, "could not copy the code in");
      }

      log_message("install_shellcode: %zu bytes at %s in %d", code.size(), to_hex(remote).c_str(), pid);
      send_response(to_hex(remote));
    }

    struct BlobRecord
    {
      pid_t pid = 0;
      uint64_t proc = 0;
      uint64_t base = 0;
      uint64_t mapped = 0;
      uint64_t size = 0;
      uint64_t trampolines = 0;
      uint64_t stop = 0;
      std::string name;
    };

    static std::mutex hooks_lock;
    static std::vector<BlobRecord> blob_records;
    static std::vector<DetourRecord> detour_records;
    static bool hooks_loaded = false;

    static void save_hooks()
    {
      json blobs = json::array(), detours = json::array();
      for (const auto &b : blob_records)
        blobs.push_back({{"PID", b.pid}, {"PROC", to_hex(b.proc)}, {"BASE", to_hex(b.base)},
                         {"MAPPED", b.mapped}, {"SIZE", b.size}, {"TRAMPOLINES", to_hex(b.trampolines)},
                         {"STOP", to_hex(b.stop)}, {"NAME", b.name}});
      for (const auto &d : detour_records)
        detours.push_back({{"PID", d.pid}, {"PROC", to_hex(d.proc)}, {"ADDRESS", to_hex(d.address)},
                           {"DESTINATION", to_hex(d.destination)}, {"TRAMPOLINE", to_hex(d.trampoline)},
                           {"OWN_PAGE", d.own_page}, {"ORIGINAL", hex_bytes(d.original)},
                           {"PATCH", hex_bytes(d.patch)}, {"BLOB", to_hex(d.blob)},
                           {"SLOT", to_hex(d.slot)}, {"NAME", d.name}});

      write_json_file(HOOKS_FILE, json{{"BLOBS", blobs}, {"DETOURS", detours}});
    }

    static BlobRecord blob_from_json(const json &j)
    {
      BlobRecord b;
      b.pid = j.value("PID", 0);
      b.proc = hex_field(j, "PROC");
      b.base = hex_field(j, "BASE");
      b.mapped = j.value("MAPPED", (uint64_t)0);
      b.size = j.value("SIZE", (uint64_t)0);
      b.trampolines = hex_field(j, "TRAMPOLINES");
      b.stop = hex_field(j, "STOP");
      b.name = j.value("NAME", std::string());
      return b;
    }

    static DetourRecord detour_from_json(const json &j)
    {
      auto bytes = [&](const char *key)
      {
        std::vector<uint8_t> out;
        const auto it = j.find(key);
        if (it != j.end() && it->is_string() && !decode_hex(it->get_ref<const std::string &>(), out))
          out.clear();
        return out;
      };

      DetourRecord d;
      d.pid = j.value("PID", 0);
      d.proc = hex_field(j, "PROC");
      d.address = hex_field(j, "ADDRESS");
      d.destination = hex_field(j, "DESTINATION");
      d.trampoline = hex_field(j, "TRAMPOLINE");
      d.own_page = j.value("OWN_PAGE", false);
      d.original = bytes("ORIGINAL");
      d.patch = bytes("PATCH");
      d.blob = hex_field(j, "BLOB");
      d.slot = hex_field(j, "SLOT");
      d.name = j.value("NAME", std::string());
      return d;
    }

    static void refresh_hooks()
    {
      if (!hooks_loaded)
      {
        hooks_loaded = true;
        const json saved = read_json_file(HOOKS_FILE);

        auto each = [&](const char *key, auto &&take)
        {
          if (!saved.is_object() || !saved.contains(key) || !saved[key].is_array())
            return;
          for (const auto &j : saved[key])
          {
            if (!j.is_object())
              continue;
            try
            {
              take(j);
            }
            catch (const std::exception &)
            {
              log_message("hooks: skipping a malformed %s entry in %s", key, HOOKS_FILE);
            }
          }
        };

        each("BLOBS", [](const json &j)
             { blob_records.push_back(blob_from_json(j)); });
        each("DETOURS", [](const json &j)
             {
               DetourRecord d = detour_from_json(j);
               if (!d.patch.empty() && d.patch.size() == d.original.size())
                 detour_records.push_back(std::move(d)); });
      }

      const size_t before = blob_records.size() + detour_records.size();
      std::erase_if(blob_records, [](const BlobRecord &b)
                    { return !process_alive(b.pid, b.proc); });
      std::erase_if(detour_records, [](const DetourRecord &d)
                    { return !process_alive(d.pid, d.proc); });
      if (blob_records.size() + detour_records.size() != before)
        save_hooks();
    }

    static void record_detour(const DetourRecord &d)
    {
      std::lock_guard<std::mutex> lock(hooks_lock);
      refresh_hooks();
      detour_records.push_back(d);
      save_hooks();
    }

    static bool restore_detour(const DetourRecord &d, std::string &why)
    {
      std::vector<uint8_t> now(d.patch.size());
      if (!proc_read(d.pid, d.address, now.data(), now.size()))
      {
        why = "could not read the hooked function";
        return false;
      }
      if (now != d.patch)
      {
        why = "the function has changed since it was hooked (hooked again on top?) - remove that first";
        return false;
      }
      const int inside = threads_in(d.pid, {{d.address + 1, d.address + d.patch.size()}}, false);
      if (inside < 0)
      {
        why = "the process's threads could not be read, so it is not safe to patch - try again";
        return false;
      }
      if (inside == 1)
      {
        why = "a thread is stopped inside the hook's jump - try again";
        return false;
      }
      if (!remote_write_code(d.pid, d.original.data(), d.address, d.original.size()))
      {
        why = "could not write the original bytes back";
        return false;
      }
      if (d.slot)
        proc_write(d.pid, &d.address, d.slot, 8);
      return true;
    }

    static bool unmap_when_idle(pid_t pid, const std::vector<Range> &ranges, std::string &why)
    {
      for (int attempt = 0; attempt < 10; attempt++)
      {
        usleep(attempt ? 100 * 1000 : 200 * 1000);

        ScopedAttach target(pid);
        if (!target)
        {
          why = target.failure() + ", so it was left mapped";
          return false;
        }

        const int busy = threads_in(pid, ranges, true);
        if (busy < 0)
        {
          why = "the threads could not be read, so it was left mapped";
          return false;
        }
        if (busy == 0)
        {
          for (const Range &r : ranges)
            pt_munmap(pid, r.start, r.end - r.start);
          return true;
        }
      }
      why = "a thread is still running in it (or will return into it), so it was left mapped - remove it again later to free it";
      return false;
    }

    void detour_method()
    {
      uint64_t address = 0, destination = 0, trampoline = 0;
      if (!param_number("address", address) || !param_number("destination", destination))
        return send_error_response(INVALID_ARGS, "address= and destination= are required");

      param_number("trampoline", trampoline);

      std::string why;
      DetourRecord record;
      if (!detour_function(target_pid(), address, destination, trampoline, 0, record, why))
        return send_error_response(OPERATION_FAILED, "could not place the detour: " + why);

      record_detour(record);
      send_response(to_hex(record.trampoline));
    }

    void remove_detour()
    {
      uint64_t address = 0;
      if (!param_number("address", address))
        return send_error_response(INVALID_ARGS, "address= (the hooked function) is required");

      const pid_t pid = target_pid();
      std::lock_guard<std::mutex> lock(hooks_lock);
      refresh_hooks();

      auto newest = std::find_if(detour_records.rbegin(), detour_records.rend(), [&](const DetourRecord &d)
                                 { return d.pid == pid && d.address == address; });
      if (newest == detour_records.rend())
        return send_error_response(NOT_FOUND, "no hook of ours on " + to_hex(address) + " in " + std::to_string(pid));

      const DetourRecord d = *newest;
      {
        ScopedAttach target(pid);
        if (!target)
          return send_error_response(OPERATION_FAILED, target.failure());

        std::string why;
        if (!restore_detour(d, why))
          return send_error_response(OPERATION_FAILED, why);
      }
      detour_records.erase(std::next(newest).base());
      save_hooks();

      json response{{"ADDRESS", to_hex(address)}, {"RESTORED", true}};
      if (!d.blob)
      {
        bool freed = false;
        std::string why = "the trampoline is in memory the caller supplied";
        if (d.own_page)
        {
          const uint64_t page = d.trampoline & ~(uint64_t)(PAGE_SIZE - 1);
          freed = unmap_when_idle(pid, {{page, page + PAGE_SIZE}}, why);
        }
        response["FREED"] = freed;
        if (!freed)
          response["NOTE"] = "trampoline " + to_hex(d.trampoline) + ": " + why;
      }
      log_message("remove_detour: %s in %d restored", to_hex(address).c_str(), pid);
      send_response(response);
    }

    constexpr uint32_t NXF_MAGIC = 0x584E4600;
    constexpr size_t NXF_TRAILER = 12;
    constexpr uint32_t NXF_MAX_SYMBOLS = 4096;

    struct HookBlob
    {
      size_t code_size = 0;
      size_t image_size = 0;
      uint32_t entry = 0;
      int64_t stop = -1;
      std::vector<std::pair<std::string, uint32_t>> imports;
      struct Hook
      {
        std::string name;
        uint32_t slot, hook;
        uint64_t original;
      };
      std::vector<Hook> hooks;
    };

    static uint32_t read_u32(const std::vector<uint8_t> &b, size_t at)
    {
      uint32_t out;
      memcpy(&out, b.data() + at, 4);
      return out;
    }

    static bool slot_within(uint32_t offset, size_t limit)
    {
      return offset % 8 == 0 && (uint64_t)offset + 8 <= limit;
    }

    static bool parse_hook_blob(const std::vector<uint8_t> &bytes, HookBlob &blob, std::string &error)
    {
      const size_t n = bytes.size();
      if (n < NXF_TRAILER || read_u32(bytes, n - 4) != NXF_MAGIC)
      {
        error = "no NXF symbol table at the end - build the blob with test_hook's Makefile";
        return false;
      }

      const size_t table_end = n - NXF_TRAILER;
      const uint32_t table = read_u32(bytes, n - 8);
      const uint32_t count = read_u32(bytes, n - 12);
      if (!table || table > table_end || !count || count > NXF_MAX_SYMBOLS)
      {
        error = "the NXF symbol table is malformed";
        return false;
      }

      std::map<std::string, uint32_t> symbols;
      size_t pos = table;
      for (uint32_t i = 0; i < count; i++)
      {
        const size_t start = pos;
        while (pos < table_end && bytes[pos])
          pos++;
        if (pos + 1 + 4 > table_end)
        {
          error = "the NXF symbol table runs past its end";
          return false;
        }
        symbols[std::string((const char *)bytes.data() + start, pos - start)] = read_u32(bytes, pos + 1);
        pos += 5;
      }

      blob.code_size = table;
      blob.image_size = table;
      if (auto end = symbols.find("__nx_end"); end != symbols.end() && end->second > table)
        blob.image_size = end->second;
      if (blob.image_size > MAX_TRANSFER)
      {
        error = "__nx_end puts the image over 64MB";
        return false;
      }

      auto entry = symbols.find("_start");
      if (entry == symbols.end() || entry->second >= table)
      {
        error = "the blob has no _start";
        return false;
      }
      blob.entry = entry->second;

      if (auto stop = symbols.find("_stop"); stop != symbols.end() && stop->second < table)
        blob.stop = stop->second;

      static const std::string import_prefix = "nx_import_";
      for (const auto &[name, offset] : symbols)
      {
        if (name.rfind(import_prefix, 0) == 0 && name.size() > import_prefix.size())
        {
          if (!slot_within(offset, blob.image_size))
          {
            error = name + " is not an 8-byte slot inside the image";
            return false;
          }
          blob.imports.push_back({name.substr(import_prefix.size()), offset});
        }

        if (name.size() > 3 && name.compare(name.size() - 3, 3, "_og") == 0)
        {
          const std::string base = name.substr(0, name.size() - 3);
          auto hook = symbols.find(base + "_hk");
          if (hook == symbols.end())
            continue;

          if (!slot_within(offset, table) || hook->second >= table)
          {
            error = name + " must be an initialised 8-byte slot (NX_HOOK declares it)";
            return false;
          }
          uint64_t original = 0;
          memcpy(&original, bytes.data() + offset, 8);
          if (!original)
          {
            error = name + " does not say which function to hook";
            return false;
          }
          blob.hooks.push_back({base, offset, hook->second, original});
        }
      }

      if (blob.hooks.size() > PAGE_SIZE / TRAMPOLINE_SIZE)
      {
        error = "too many hooks in one blob";
        return false;
      }

      return true;
    }

    static intptr_t resolve_in_process(pid_t pid, const std::string &name)
    {
      intptr_t address = remote_symbol(pid, name.c_str());
      if (address > 0)
        return address;

      for (const ModuleInfo &m : list_proc_modules(pid))
      {
        address = kernel_dynlib_dlsym(pid, m.handle, name.c_str());
        if (address > 0)
          return address;
      }
      return 0;
    }

    void install_hooks()
    {
      std::vector<uint8_t> bytes;
      const std::string path = param("path");

      if (!path.empty())
      {
        struct stat st;
        if (stat(path.c_str(), &st) != 0)
        {
          const int err = errno;
          return send_error_response(err == ENOENT ? NOT_FOUND : OPERATION_FAILED,
                                     errno_text("cannot open " + path, err));
        }
        if ((uint64_t)st.st_size > MAX_TRANSFER)
          return send_error_response(INVALID_ARGS, "the blob is over 64MB");

        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
          const int err = errno;
          return send_error_response(OPERATION_FAILED, errno_text("cannot read " + path, err));
        }
        bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());

        if (bytes.empty())
          return send_error_response(INVALID_ARGS, path + " is empty");
      }
      else if (!decode_hex(param("data"), bytes))
        return send_error_response(INVALID_ARGS, "give path= (the blob on the console) or data= (as hex)");

      if (bytes.empty())
        return send_error_response(INVALID_ARGS, "the blob is empty");
      if (bytes.size() > MAX_TRANSFER)
        return send_error_response(INVALID_ARGS, "the blob is over 64MB");

      HookBlob blob;
      std::string error;
      if (!parse_hook_blob(bytes, blob, error))
        return send_error_response(INVALID_ARGS, error);

      const pid_t pid = target_pid();
      const size_t mapped = page_round(blob.image_size);
      intptr_t base = 0, trampolines = 0;
      json imports = json::array();

      {
        ScopedAttach target(pid);
        if (!target)
          return send_error_response(OPERATION_FAILED, target.failure());

        std::vector<std::pair<uint32_t, intptr_t>> slots;
        std::string missing;
        for (const auto &[name, slot] : blob.imports)
        {
          const intptr_t address = resolve_in_process(pid, name);
          if (address <= 0)
            missing += (missing.empty() ? "" : ", ") + name;
          slots.push_back({slot, address});
          imports.push_back({{"NAME", name}, {"ADDRESS", to_hex(address)}});
        }
        if (!missing.empty())
          return send_error_response(NOT_FOUND, "not found in the process: " + missing);

        std::vector<uint8_t> image(blob.image_size, 0);
        memcpy(image.data(), bytes.data(), blob.code_size);
        for (const auto &[slot, address] : slots)
          memcpy(image.data() + slot, &address, 8);

        base = remote_alloc(pid, mapped, PROT_RWX);
        if (base <= 0)
          return send_error_response(OPERATION_FAILED, "could not map executable memory");

        if (!remote_write_code(pid, image.data(), base, image.size()))
        {
          pt_munmap(pid, base, mapped);
          return send_error_response(OPERATION_FAILED, "could not copy the blob in");
        }

        if (!blob.hooks.empty())
        {
          trampolines = remote_alloc(pid, PAGE_SIZE, PROT_RWX);
          if (trampolines <= 0)
          {
            pt_munmap(pid, base, mapped);
            return send_error_response(OPERATION_FAILED, "could not map the trampolines");
          }
        }
      }

      log_message("install_hooks: %zu bytes at %s in %d, %zu imports, %zu hooks", blob.image_size,
                  to_hex(base).c_str(), pid, blob.imports.size(), blob.hooks.size());

      {
        BlobRecord record;
        record.pid = pid;
        record.proc = (uint64_t)kernel_get_proc(pid);
        record.base = (uint64_t)base;
        record.mapped = mapped;
        record.size = blob.image_size;
        record.trampolines = (uint64_t)trampolines;
        record.stop = blob.stop >= 0 ? (uint64_t)base + (uint64_t)blob.stop : 0;
        record.name = param("name");
        if (record.name.empty() && !path.empty())
          record.name = get_filename_from_path(path);

        std::lock_guard<std::mutex> lock(hooks_lock);
        refresh_hooks();
        blob_records.push_back(record);
        save_hooks();
      }

      int64_t start_result = 0;
      RemoteState state;
      {
        dbg::Yield yield(pid);
        const uint64_t args[6]{};
        state = remote_call_with(pid, base + blob.entry, args, nullptr, nullptr, 0, 10000,
                                 start_result, 0, nullptr);
      }
      if (state != RemoteState::Done)
        return send_error_response(OPERATION_FAILED, std::string("_start ") + remote_failure(state) +
                                                         " - the blob stays at " + to_hex(base) +
                                                         ", no hooks were placed");

      json hooks = json::array();
      unsigned placed = 0;
      for (size_t i = 0; i < blob.hooks.size(); i++)
      {
        const auto &h = blob.hooks[i];
        const uint64_t tramp = trampolines + i * TRAMPOLINE_SIZE;
        const uint64_t slot = base + h.slot;
        json entry{{"NAME", h.name}, {"ORIGINAL", to_hex(h.original)}, {"HOOK", to_hex(base + h.hook)}};

        std::string why;
        DetourRecord record;
        if (detour_function(pid, h.original, base + h.hook, tramp, slot, record, why))
        {
          record.blob = (uint64_t)base;
          record.name = h.name;
          record_detour(record);
          entry["TRAMPOLINE"] = to_hex(tramp);
          placed++;
        }
        else
          entry["ERROR"] = why;
        hooks.push_back(entry);
      }

      json response;
      response["BASE"] = to_hex(base);
      response["SIZE"] = blob.image_size;
      response["ENTRY"] = to_hex(base + blob.entry);
      response["IMPORTS"] = imports;
      response["START_RESULT"] = start_result;
      response["HOOKS"] = hooks;
      response["PLACED"] = placed;
      send_response(response);
    }

    void uninstall_hooks()
    {
      uint64_t base = 0;
      if (!param_number("base", base))
        return send_error_response(INVALID_ARGS, "base= (the blob's address) is required");

      const pid_t pid = target_pid();
      std::lock_guard<std::mutex> lock(hooks_lock);
      refresh_hooks();

      auto blob = std::find_if(blob_records.begin(), blob_records.end(), [&](const BlobRecord &b)
                               { return b.pid == pid && b.base == base; });
      if (blob == blob_records.end())
        return send_error_response(NOT_FOUND, "no hook blob of ours at " + to_hex(base) + " in " + std::to_string(pid));

      json response{{"BASE", to_hex(base)}, {"NAME", blob->name}};

      if (blob->stop)
      {
        int64_t stop_result = 0;
        RemoteState state;
        {
          dbg::Yield yield(pid);
          const uint64_t args[6]{};
          state = remote_call_with(pid, blob->stop, args, nullptr, nullptr, 0, 10000, stop_result, 0, nullptr);
        }
        if (state != RemoteState::Done)
          return send_error_response(OPERATION_FAILED,
                                     std::string("_stop ") + remote_failure(state) + " - nothing was taken out");
        response["STOP_RESULT"] = stop_result;
        blob->stop = 0;
        save_hooks();
      }

      json hooks = json::array();
      unsigned restored = 0, failed = 0;
      {
        ScopedAttach target(pid);
        if (!target)
          return send_error_response(OPERATION_FAILED, target.failure());

        for (auto it = detour_records.end(); it != detour_records.begin();)
        {
          --it;
          if (it->pid != pid || it->blob != base)
            continue;

          json entry{{"NAME", it->name}, {"ADDRESS", to_hex(it->address)}};
          std::string why;
          if (restore_detour(*it, why))
          {
            entry["RESTORED"] = true;
            restored++;
            it = detour_records.erase(it);
          }
          else
          {
            entry["RESTORED"] = false;
            entry["ERROR"] = why;
            failed++;
          }
          hooks.push_back(entry);
        }
      }
      response["HOOKS"] = hooks;
      response["RESTORED"] = restored;

      bool freed = false;
      if (failed)
        response["NOTE"] = "not every hook could be taken out, so the blob stays mapped";
      else
      {
        std::vector<Range> ranges{{base, base + blob->mapped}};
        if (blob->trampolines)
          ranges.push_back({blob->trampolines, blob->trampolines + PAGE_SIZE});

        std::string why;
        freed = unmap_when_idle(pid, ranges, why);
        if (freed)
          blob_records.erase(blob);
        else
          response["NOTE"] = "the blob: " + why;
      }
      response["FREED"] = freed;
      save_hooks();

      log_message("uninstall_hooks: %s in %d, %u hook(s) restored, %s", to_hex(base).c_str(), pid,
                  restored, freed ? "freed" : "left mapped");
      send_response(response);
    }

    void list_hooks()
    {
      const bool one = !param_bool("all", false);
      const pid_t pid = one ? target_pid_or_home() : 0;

      std::lock_guard<std::mutex> lock(hooks_lock);
      refresh_hooks();

      json blobs = json::array(), detours = json::array();
      for (const auto &b : blob_records)
      {
        if (one && b.pid != pid)
          continue;
        json hooks = json::array();
        for (const auto &d : detour_records)
          if (d.pid == b.pid && d.blob == b.base)
            hooks.push_back({{"NAME", d.name}, {"ADDRESS", to_hex(d.address)},
                             {"HOOK", to_hex(d.destination)}, {"TRAMPOLINE", to_hex(d.trampoline)}});
        blobs.push_back({{"PID", b.pid}, {"BASE", to_hex(b.base)}, {"SIZE", b.size},
                         {"NAME", b.name}, {"HAS_STOP", b.stop != 0}, {"HOOKS", hooks}});
      }
      for (const auto &d : detour_records)
      {
        if ((one && d.pid != pid) || d.blob)
          continue;
        detours.push_back({{"PID", d.pid}, {"ADDRESS", to_hex(d.address)}, {"DESTINATION", to_hex(d.destination)},
                           {"TRAMPOLINE", to_hex(d.trampoline)}, {"SIZE", d.patch.size()}});
      }
      send_response(json{{"BLOBS", blobs}, {"DETOURS", detours}});
    }
  }
}
