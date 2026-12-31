#include "headers.hpp"

static bool read_kinfo_sysctl(const int (&mib)[4], std::vector<uint8_t> &buf)
{
  size_t size = 0;

  if (sysctl(mib, 4, NULL, &size, NULL, 0) || !size)
    return false;

  size += size / 4 + sizeof(kinfo_proc) * 8;
  buf.resize(size);

  if (sysctl(mib, 4, buf.data(), &size, NULL, 0))
    return false;

  buf.resize(size);
  return true;
}

template <typename F>
static void for_each_kinfo(const std::vector<uint8_t> &buf, F &&visit)
{
  const uint8_t *ptr = buf.data();
  const uint8_t *const end = buf.data() + buf.size();

  while (ptr + sizeof(int) <= end)
  {
    const kinfo_proc *ki = (const kinfo_proc *)ptr;
    if (ki->ki_structsize <= 0 || ptr + ki->ki_structsize > end)
      break;

    ptr += ki->ki_structsize;
    visit(*ki);
  }
}

static std::vector<lwpid_t> threads_from_kernel(pid_t pid);

std::string process_name(const kinfo_proc &ki)
{
  std::string comm = printable(ki.ki_comm, sizeof(ki.ki_comm));
  if (comm.size() < COMMLEN || ki.ki_pid <= 0)
    return comm;

  struct cached
  {
    pid_t pid;
    struct timeval started;
    std::string name;
  };
  static std::mutex lock;
  static std::vector<cached> cache;

  {
    std::lock_guard<std::mutex> guard(lock);
    for (const cached &c : cache)
      if (c.pid == ki.ki_pid && c.started.tv_sec == ki.ki_start.tv_sec &&
          c.started.tv_usec == ki.ki_start.tv_usec)
        return c.name;
  }

  std::string name = comm;
  const std::vector<lwpid_t> tids = threads_from_kernel(ki.ki_pid);

  auto ends_with = [](const std::string &s, std::string_view tail)
  {
    return s.size() > tail.size() &&
           s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
  };

  for (size_t n = 0; n < tids.size() && n < 6; n++)
  {
    const size_t i = (n % 2 == 0) ? n / 2 : tids.size() - 1 - n / 2;

    char buf[64] = {};
    if (sceKernelGetThreadName(tids[i], buf) != 0)
      continue;

    std::string thread = printable(buf, sizeof(buf));
    if (ends_with(thread, "Main"))
      thread.resize(thread.size() - 4);
    else if (!ends_with(thread, ".self") && !ends_with(thread, ".elf") &&
             !ends_with(thread, ".sprx") && !ends_with(thread, ".bin"))
      continue;

    if (thread.size() > comm.size() && thread.rfind(comm, 0) == 0)
    {
      name = std::move(thread);
      break;
    }
  }

  std::lock_guard<std::mutex> guard(lock);
  if (cache.size() >= 256)
    cache.clear();
  cache.push_back({ki.ki_pid, ki.ki_start, name});
  return name;
}

std::vector<process_info> get_proc_list()
{
  const int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
  std::vector<uint8_t> buf;

  if (!read_kinfo_sysctl(mib, buf))
    return {};

  std::vector<process_info> list;

  for_each_kinfo(buf, [&](const kinfo_proc &ki)
                 {
    app_info appinfo = {};
    sceKernelGetAppInfo(ki.ki_pid, &appinfo);

    process_info info;
    info.process_id = ki.ki_pid;
    info.app_id = appinfo.AppId;
    info.tid = printable(appinfo.TitleId, sizeof(appinfo.TitleId));
    info.exec = process_name(ki);
    info.parent_id = ki.ki_ppid;
    info.threads = ki.ki_numthreads;
    info.state = ki.ki_stat;
    info.vm_size = (uint64_t)ki.ki_size;
    info.rss_pages = (uint64_t)ki.ki_rssize;
    list.push_back(info); });

  return list;
}

bool get_kinfo(pid_t pid, struct kinfo_proc &out)
{
  if (pid < 0)
    return false;

  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
  size_t size = sizeof(out);
  memset(&out, 0, sizeof(out));

  return sysctl(mib, 4, &out, &size, NULL, 0) == 0 && size >= sizeof(int) &&
         out.ki_pid == pid;
}

const char *proc_state_name(char state)
{
  switch (state)
  {
  case SIDL:
    return "IDLE";
  case SRUN:
    return "RUN";
  case SSLEEP:
    return "SLEEP";
  case SSTOP:
    return "STOP";
  case SZOMB:
    return "ZOMBIE";
  case SWAIT:
    return "WAIT";
  case SLOCK:
    return "LOCK";
  default:
    return "UNKNOWN";
  }
}

pid_t find_pid_by_exec(const char *exec)
{
  return get_proc_info(exec, &process_info::exec, &process_info::process_id,
                       -1);
}

static uint64_t timeval_us(const struct timeval &tv)
{
  return (uint64_t)tv.tv_sec * 1000000ull + (uint64_t)tv.tv_usec;
}

static std::vector<thread_entry> threads_from_sysctl(pid_t pid)
{
  const int mib[4] = {CTL_KERN, KERN_PROC,
                      KERN_PROC_PID | KERN_PROC_INC_THREAD, pid};
  std::vector<uint8_t> buf;

  if (!read_kinfo_sysctl(mib, buf))
    return {};

  std::vector<thread_entry> list;

  for_each_kinfo(buf, [&](const kinfo_proc &ki)
                 {
    thread_entry t;
    t.tid = ki.ki_tid;
    t.name = printable(ki.ki_tdname, sizeof(ki.ki_tdname));
#ifdef __PROSPERO__
    t.name += printable(ki.ki_moretdname, sizeof(ki.ki_moretdname));
#endif
    t.state = ki.ki_stat;
    t.priority = ki.ki_pri.pri_level;
    t.priority_class = ki.ki_pri.pri_class;
    t.nice = ki.ki_nice;
    t.last_cpu = (int)ki.ki_lastcpu;
    t.runtime_us = ki.ki_runtime;
    t.user_us = timeval_us(ki.ki_rusage.ru_utime);
    t.system_us = timeval_us(ki.ki_rusage.ru_stime);
    t.wait_channel = printable(ki.ki_wmesg, sizeof(ki.ki_wmesg));
    t.detailed = true;

    list.push_back(t); });

  return list;
}

static constexpr uintptr_t PROC_P_THREADS = 0x10;
static constexpr uintptr_t THREAD_TD_PLIST = 0x10;
static constexpr size_t MAX_THREADS = 4096;

static std::vector<lwpid_t> threads_from_kernel(pid_t pid)
{
  if (pid <= 0)
    return {};

  uintptr_t proc = (uintptr_t)kernel_get_proc(pid);
  if (!proc)
    return {};

  std::vector<lwpid_t> tids;
  uintptr_t td = (uintptr_t)kernel_getlong(proc + PROC_P_THREADS);

  while (td && tids.size() < MAX_THREADS)
  {
    lwpid_t tid = (lwpid_t)kernel_getint(td + KERNEL_OFFSET_THREAD_TD_TID);

    if (tid <= 0 || std::find(tids.begin(), tids.end(), tid) != tids.end())
      break;

    tids.push_back(tid);
    td = (uintptr_t)kernel_getlong(td + THREAD_TD_PLIST);
  }

  return tids;
}

std::vector<thread_entry> get_thread_list(pid_t pid)
{
  if (pid < 0)
    return {};

  std::vector<thread_entry> list = threads_from_sysctl(pid);
  if (!list.empty())
    return list;

  std::vector<lwpid_t> tids = threads_from_kernel(pid);
  if (tids.empty())
    return {};

  std::vector<process_stats> usage(CPU_USAGE_MAX_ENTRIES);
  int count = (int)usage.size();
  if (sceKernelGetCpuUsage(usage.data(), &count) != 0)
    count = 0;
  count = std::clamp(count, 0, (int)usage.size());

  for (lwpid_t tid : tids)
  {
    thread_entry t;
    t.tid = tid;

    char name[64] = {};
    if (sceKernelGetThreadName(tid, name) == 0)
      t.name = printable(name, sizeof(name));

    for (int i = 0; i < count; i++)
      if ((lwpid_t)usage[i].td_tid == tid)
      {
        t.user_us = timeval_us(usage[i].user_cpu_usage_time);
        t.system_us = timeval_us(usage[i].system_cpu_usage_time);
        t.runtime_us = t.user_us + t.system_us;
        break;
      }

    list.push_back(t);
  }

  return list;
}

bool has_target_selector()
{
  for (const char *key : {"pid", "exec", "tid", "aid"})
    if (has_param(key))
      return true;

  return false;
}

pid_t resolve_target_pid(std::string *error)
{
  auto fail = [&](std::string why)
  {
    if (error)
      *error = std::move(why);
    return (pid_t)-1;
  };

  const std::string pid_text = param("pid");
  if (!pid_text.empty())
  {
    uint64_t value = 0;
    if (!parse_u64(pid_text, value, 0) || value > 0x7FFFFFFF)
      return fail("pid= is not a number");

    struct kinfo_proc ki;
    if (!get_kinfo((pid_t)value, ki))
      return fail("no process with pid " + pid_text);

    return (pid_t)value;
  }

  const std::string exec = param("exec");
  if (!exec.empty())
  {
    const std::string want = to_lower(exec);
    pid_t exact = -1, partial = -1;

    for (const auto &p : get_proc_list())
    {
      const std::string have = to_lower(p.exec);
      if (have.empty() || p.process_id < 0)
        continue;

      if (have == want)
      {
        exact = p.process_id;
        break;
      }

      const bool truncated = have.size() >= 16 && want.rfind(have, 0) == 0;
      const bool fragment = have.rfind(want, 0) == 0;

      if (partial < 0 && (truncated || fragment))
        partial = p.process_id;
    }

    if (exact >= 0)
      return exact;

    if (partial >= 0)
      return partial;

    return fail("no process named like '" + exec + "'");
  }

  const std::string title = param("tid");
  if (!title.empty())
  {
    std::string upper = title;
    for (char &c : upper)
      c = (char)std::toupper((unsigned char)c);

    pid_t pid = get_proc_info(upper.c_str(), &process_info::tid,
                              &process_info::process_id, -1);
    if (pid < 0)
      return fail("no process for title id " + title);

    return pid;
  }

  const std::string aid_text = param("aid");
  if (!aid_text.empty())
  {
    uint64_t value = 0;
    if (!parse_u64(aid_text, value, 0))
      return fail("aid= is not a number");

    pid_t pid = get_proc_info((int)value, &process_info::app_id,
                              &process_info::process_id, -1);
    if (pid < 0)
      return fail("no process with app id " + aid_text);

    return pid;
  }

  pid_t pid = get_running_app_pid();
  if (pid < 0)
    return fail("no running app; pass pid=, exec=, tid= or aid=");

  return pid;
}

pid_t target_pid_or_home()
{
  std::string error;
  pid_t pid = resolve_target_pid(&error);

  if (pid < 0)
    throw request_error(has_target_selector() ? NOT_FOUND : NO_OPEN_APP,
                        error);

  return pid;
}

pid_t target_pid()
{
  const pid_t pid = target_pid_or_home();

  if (!has_target_selector() &&
      (get_running_app_tid() == SHELLUI_TID || pid == find_pid_by_exec("SceShellUI")))
    throw request_error(NO_OPEN_APP,
                        "no game is running (the home screen is only used when "
                        "named with pid= or exec=SceShellUI)");

  return pid;
}

bool find_module_range(pid_t pid, const std::string &wanted_name,
                       const proc_vm_maps &maps, uintptr_t &start,
                       uintptr_t &end, ModuleInfo *found)
{
  const std::string wanted = to_lower(wanted_name);
  std::vector<ModuleInfo> modules = list_proc_modules(pid);
  const ModuleInfo *hit = nullptr;

  for (const auto &m : modules)
    if (to_lower(m.name) == wanted)
      hit = &m;

  for (const auto &m : modules)
    if (!hit && to_lower(m.name).rfind(wanted, 0) == 0)
      hit = &m;

  if (!hit && (wanted == "main" || wanted == "executable" ||
               wanted == "eboot" || wanted == "eboot.bin"))
    for (const auto &m : modules)
      if (m.handle == 0)
        hit = &m;

  if (!hit || !hit->base)
    return false;

  uintptr_t next = UINTPTR_MAX;
  for (const auto &m : modules)
    if (m.base > hit->base && m.base < next)
      next = m.base;

  const auto &entries = maps.entries;
  size_t i = 0;

  while (i < entries.size() && entries[i].end <= hit->base)
    i++;

  if (i == entries.size() || entries[i].start > hit->base)
    return false;

  start = hit->base;
  end = entries[i].end;

  size_t j = i + 1;
  for (; j < entries.size() && entries[j].start == end && entries[j].start < next; j++)
    end = entries[j].end;

  const char *name = entries[i].name;
  const size_t name_max = sizeof(entries[i].name);
  if (name[0])
    for (; j < entries.size() && entries[j].start < next; j++)
    {
      if (strncmp(entries[j].name, name, name_max) == 0)
        end = entries[j].end;
      else if (entries[j].name[0])
        break;
    }

  end = std::min(end, next);

  if (found)
    *found = *hit;
  return true;
}

int big_app_id()
{
#ifdef __PROSPERO__
  return sceSystemServiceGetAppIdOfRunningBigApp();
#else
  return sceSystemServiceGetAppIdOfBigApp();
#endif
}

int get_running_app_id()
{
  const int app_id = big_app_id();

  return app_id < 0 ? get_proc_info(SHELLUI_TID, &process_info::tid,
                                    &process_info::app_id, -1)
                    : app_id;
}

std::string get_running_app_tid()
{
  const int app_id = big_app_id();
  if (app_id < 0)
    return SHELLUI_TID;

  std::string tid =
      get_proc_info(app_id, &process_info::app_id, &process_info::tid, "");
  return tid.empty() ? SHELLUI_TID : tid;
}

pid_t get_running_app_pid()
{
  std::string tid = get_running_app_tid();
  pid_t pid = get_proc_info(tid.c_str(), &process_info::tid,
                            &process_info::process_id, -1);

  if (pid < 0)
    pid = find_pid_by_exec("SceShellUI");

  return pid;
}

std::string get_running_app_exec()
{
  return get_proc_info(get_running_app_pid(), &process_info::process_id,
                       &process_info::exec, "");
}

std::string get_name_by_tid(std::string_view tid)
{
  const std::string title = tid.empty() ? get_running_app_tid() : std::string(tid);

  if (title == SHELLUI_TID)
    return "User Interface (UI)";

  std::string name = parse_param_file("TITLE", title);

#ifdef __PROSPERO__
  std::string ps5_name = parse_param_file("titleName", title);
  if (!ps5_name.empty())
    name = ps5_name;
#endif

  return name;
}

std::string get_content_id(pid_t pid, const std::string &tid)
{
  constexpr size_t LENGTH = 36, TITLE_AT = 7;
  char bytes[0x1000];
  const intptr_t proc = pid > 0 && tid.size() == 9 ? kernel_get_proc(pid) : 0;

  if (!proc)
    return "";

  size_t have = 0;
  while (have < sizeof(bytes) && kernel_copyout(proc + have, bytes + have, 0x200) == 0)
    have += 0x200;

  const std::string_view all(bytes, have);
  for (size_t at = all.find(tid); at != all.npos; at = all.find(tid, at + 1))
  {
    if (at < TITLE_AT || at - TITLE_AT + LENGTH > have)
      continue;

    const std::string_view id = all.substr(at - TITLE_AT, LENGTH);
    if (id[6] == '-' && id[16] == '_' && id[19] == '-' &&
        std::all_of(id.begin(), id.end(), [](char c)
                    { return isalnum((unsigned char)c) || c == '-' || c == '_'; }))
      return std::string(id);
  }

  return "";
}

std::string get_app_version()
{
#ifdef __PROSPERO__
  std::string content = parse_param_file("contentVersion");
  if (!content.empty())
    return content;
#endif

  const std::string app = parse_param_file("APP_VER");
  const std::string master = parse_param_file("VERSION");

  if (app.empty())
    return master;
  if (master.size() == app.size() && master > app)
    return master;
  return app;
}

std::string get_app_sdk()
{
  std::string sdk;

#ifdef __PROSPERO__
  sdk = parse_param_file("requiredSystemSoftwareVersion");
#endif

  if (sdk.empty())
    sdk = parse_param_file("SYSTEM_VER");

  if (sdk.empty())
    return "";

  if (sdk.rfind("0x", 0) == 0 || sdk.rfind("0X", 0) == 0)
  {
    sdk = sdk.substr(2);

    if (sdk.size() < 4)
      return "";

    char buf[8];
    std::snprintf(buf, sizeof(buf), "%.2s.%.2s", sdk.c_str(), sdk.c_str() + 2);
    return buf;
  }

  unsigned long value = 0;
  try
  {
    value = std::stoul(sdk);
  }
  catch (...)
  {
    return "";
  }

  int major = (value >> 24) & 0xFF;
  int minor = (value >> 16) & 0xFF;

  char buf[8];
  std::snprintf(buf, sizeof(buf), "%02d.%02d", major, minor);
  return buf;
}

std::string get_app_region()
{
  std::string content_id;

#ifdef __PROSPERO__
  content_id = parse_param_file("contentId");
#endif

  if (content_id.empty())
    content_id = parse_param_file("CONTENT_ID");

  if (content_id.empty())
    return "";

  static const std::regex region_prefix("^(\\w{2})\\d+");
  std::smatch match;

  if (std::regex_search(content_id, match, region_prefix) && match.size() > 1)
  {
    const std::string prefix = match.str(1);
    if (prefix == "UP")
      return "USA";
    if (prefix == "JP")
      return "JAP";
    if (prefix == "AS")
      return "ASIA";
    if (prefix == "EP")
      return "EUR";
  }

  return "";
}

bool is_daemon_process()
{
  return get_running_app_tid() == SHELLUI_TID ||
         parse_param_file("CATEGORY") == "gdd";
}
