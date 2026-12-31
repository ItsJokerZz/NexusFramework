#pragma once

#ifdef __PROSPERO__
#define SHELLUI_TID "NPXS40087"
#else
#define SHELLUI_TID "NPXS20001"
#endif

struct process_info
{
  int app_id;
  std::string tid;
  std::string exec;
  pid_t process_id;

  pid_t parent_id = 0;
  int threads = 0;
  char state = 0;
  uint64_t vm_size = 0;
  uint64_t rss_pages = 0;
};

std::vector<process_info> get_proc_list();

struct thread_entry
{
  lwpid_t tid = 0;
  std::string name;
  char state = 0;
  int priority = 0;
  int priority_class = 0;
  int nice = 0;
  int last_cpu = -1;
  uint64_t runtime_us = 0;
  uint64_t user_us = 0;
  uint64_t system_us = 0;
  std::string wait_channel;

  bool detailed = false;
};

std::vector<thread_entry> get_thread_list(pid_t pid);

bool get_kinfo(pid_t pid, struct kinfo_proc &out);

std::string process_name(const struct kinfo_proc &ki);

const char *proc_state_name(char state);

template <typename F>
process_info find_in_proc_list(F &&predicate)
{
  process_info best_match{};

  for (const auto &p : get_proc_list())
  {
    if (p.process_id <= 0 || !predicate(p))
      continue;

    if (p.exec == "SceShellUI" || p.exec == "eboot.bin")
      return p;

    if (best_match.process_id <= 0)
      best_match = p;
  }

  return best_match;
}

template <typename V, typename M>
bool is_match(const process_info &p, V v, M m)
{
  return p.*m == v;
}

inline bool is_match(const process_info &p, const char *v,
                     std::string process_info::*m)
{
  return v && (p.*m == v);
}

template <typename Key, typename KeyMem, typename RetMem, typename Default>
auto get_proc_info(Key key, KeyMem key_mem, RetMem ret_mem, Default def)
{
  auto p = find_in_proc_list(
      [&](const auto &proc)
      { return is_match(proc, key, key_mem); });

  using RetT = std::remove_reference_t<decltype(p.*ret_mem)>;

  if (p.process_id > 0)
    return static_cast<RetT>(p.*ret_mem);

  return static_cast<RetT>(def);
}

pid_t find_pid_by_exec(const char *name);

pid_t resolve_target_pid(std::string *error = nullptr);

bool has_target_selector();

pid_t target_pid();

pid_t target_pid_or_home();

bool find_module_range(pid_t pid, const std::string &wanted,
                       const proc_vm_maps &maps, uintptr_t &start,
                       uintptr_t &end, ModuleInfo *found = nullptr);

int big_app_id();
int get_running_app_id();
std::string get_running_app_tid();
std::string get_running_app_exec();
pid_t get_running_app_pid();

std::string get_name_by_tid(std::string_view tid);

std::string get_content_id(pid_t pid, const std::string &tid);

std::string get_app_version();
std::string get_app_sdk();
std::string get_app_region();

bool is_daemon_process();
