#include "headers.hpp"

#include <array>
#include <atomic>
#include <deque>

namespace
{
#ifdef __PROSPERO__
  constexpr unsigned long DEBUG_AUTHID = 0x4800000000010003UL;
#else
  constexpr unsigned long DEBUG_AUTHID = 0x3800000000010003UL;
#endif

  int g_elevated = 0;

  int raw_ptrace(int request, pid_t pid, void *addr, int data)
  {
#ifdef __PROSPERO__
    return (int)syscall(SYS_ptrace, request, pid, (caddr_t)addr, data);
#else
    return ptrace(request, pid, (caddr_t)addr, data);
#endif
  }

  struct Elevated
  {
    unsigned long saved = 0;

    Elevated()
    {
      if (g_elevated)
        return;

      saved = kernel_get_ucred_authid(getpid());
      if (saved && kernel_set_ucred_authid(getpid(), DEBUG_AUTHID) == 0)
        g_elevated = 1;
      else
        saved = 0;
    }

    ~Elevated()
    {
      if (!saved)
        return;

      const int error = errno;
      kernel_set_ucred_authid(getpid(), saved);
      g_elevated = 0;
      errno = error;
    }

    Elevated(const Elevated &) = delete;
    Elevated &operator=(const Elevated &) = delete;
  };

  int xptrace(int request, pid_t pid, void *addr, int data)
  {
    if (g_elevated)
    {
      errno = 0;
      return raw_ptrace(request, pid, addr, data);
    }

    const pid_t self = getpid();
    const unsigned long saved = kernel_get_ucred_authid(self);

    errno = 0;
    if (!saved || kernel_set_ucred_authid(self, DEBUG_AUTHID))
    {
      if (!errno)
        errno = EPERM;
      return -1;
    }

    errno = 0;
    const int ret = raw_ptrace(request, pid, addr, data);
    const int error = errno;

    kernel_set_ucred_authid(self, saved);

    errno = error;
    return ret;
  }

  constexpr size_t MAX_BREAKPOINTS = 256;
  constexpr size_t MAX_EVENTS = 512;
  constexpr size_t MAX_REMEMBERED = 64;
  constexpr int WATCH_SLOTS = 4;
  constexpr unsigned STOP_TIMEOUT_MS = 3000;
  constexpr unsigned STEP_TIMEOUT_MS = 1500;
  constexpr uint64_t EVENT_WAIT_MAX_MS = 20000;
  constexpr uint64_t MAX_STEPS = 10000;
  constexpr uint64_t STEP_WAIT_MS = 1000;
  constexpr uint64_t STEP_WAIT_MAX_MS = 10000;
  constexpr int HIDDEN_BP = -1;
  constexpr int WATCH_BP = -2;
  constexpr uintptr_t GUARD_PAGE = 0x4000;
  constexpr uint64_t MAX_GUARD_LENGTH = 0x10000;
  constexpr size_t MAX_GUARDS = 64;
  constexpr int MAX_GUARD_STEPS = 4;
  constexpr const char *DUMP_DIR = DATA_DIR "dumps";
  constexpr int MAX_CRASH_DUMPS = 5;
  constexpr uint64_t STACK_KEPT = 0x10000, STOP_STACK_KEPT = 0x80000;
  constexpr uint8_t INT3 = 0xCC;
  constexpr uint64_t FRAME_LOCALS = 0x1000, FRAME_CODE = 200, FRAME_CODE_BEFORE = 10;

  enum class Mode : uint8_t
  {
    Break,
    Trace,
    Once
  };

  enum class RunState : int
  {
    Detached,
    Running,
    Stopped
  };

  enum class Access : uint8_t
  {
    Execute = 0,
    Write = 1,
    ReadWrite = 3
  };

  struct Breakpoint
  {
    int id = 0;
    uintptr_t address = 0;
    uint8_t original = 0;
    bool enabled = true;
    bool armed = false;
    Mode mode = Mode::Break;
    uint64_t hits = 0;

    std::string condition;
    lwpid_t thread = 0;
    uint64_t skip = 0;

    bool hidden() const { return id < 0; }
  };

  struct Goal
  {
    uintptr_t address = 0;
    lwpid_t thread = 0;
    uint64_t min_sp = 0;
  };

  struct Watchpoint
  {
    bool used = false;
    uintptr_t address = 0;
    uint32_t length = 1;
    Access access = Access::Write;
    Mode mode = Mode::Break;
    uint64_t hits = 0;
    bool guard = false;
  };

  struct Guard
  {
    uintptr_t base = 0;
    int original = 0;
    int wanted = 0;
    bool armed = false;
    bool active = false;
  };

  using WatchSlots = std::array<Watchpoint, WATCH_SLOTS>;

  struct Session
  {
    pid_t pid = 0;

    lwpid_t stop_lwp = 0;
    int deliver_signal = 0;

    uintptr_t resume_skip = 0;

    struct Owed
    {
      lwpid_t lwp;
      uintptr_t skip;
      int signal;
    };
    std::vector<Owed> parked;

    bool pending_sigstop = false;

    lwpid_t late_step = 0;
    std::vector<lwpid_t> late_held;
    bool late_report = false;

    int borrow_depth = 0;
    bool borrow_resume = false;

    std::vector<lwpid_t> user_suspended;

    WatchSlots watch = {};
    bool watch_armed = false;
    int watch_threads = 0;
    std::vector<Guard> guards;
    uintptr_t syscall_at = 0;

    std::deque<uintptr_t> removed;

    Goal goal;
    int crash_dumps = 0;
  };

  Session S;

  std::atomic<int> g_state{(int)RunState::Detached};
  std::atomic<pid_t> g_pid{0};
  std::atomic<uint32_t> g_generation{0};

  pthread_mutex_t bp_mutex = PTHREAD_MUTEX_INITIALIZER;
  std::vector<Breakpoint> g_bps;
  int g_next_bp = 1;

  pthread_mutex_t event_mutex = PTHREAD_MUTEX_INITIALIZER;
  std::deque<json> g_events;
  uint64_t g_event_seq = 0;

  std::string g_stop_failure;
  std::atomic<bool> g_dump_on_crash{false};

  RunState state() { return (RunState)g_state.load(); }
  void set_state(RunState s) { g_state.store((int)s); }

  const char *state_name(RunState s)
  {
    switch (s)
    {
    case RunState::Running:
      return "RUNNING";
    case RunState::Stopped:
      return "STOPPED";
    default:
      return "DETACHED";
    }
  }

  const char *mode_name(Mode m)
  {
    switch (m)
    {
    case Mode::Trace:
      return "TRACE";
    case Mode::Once:
      return "ONCE";
    default:
      return "BREAK";
    }
  }

  const char *access_name(Access a)
  {
    switch (a)
    {
    case Access::Execute:
      return "EXECUTE";
    case Access::Write:
      return "WRITE";
    default:
      return "READWRITE";
    }
  }

  std::string lowercase(std::string s)
  {
    for (char &c : s)
      c = (char)std::tolower((unsigned char)c);

    return s;
  }

  bool parse_mode(const std::string &text, Mode &out)
  {
    const std::string s = lowercase(text);

    if (s.empty() || s == "break" || s == "stop")
      out = Mode::Break;
    else if (s == "trace" || s == "log")
      out = Mode::Trace;
    else if (s == "once" || s == "oneshot" || s == "temp")
      out = Mode::Once;
    else
      return false;

    return true;
  }

  bool parse_access(const std::string &text, Access &out)
  {
    const std::string s = lowercase(text);

    if (s == "exec" || s == "execute" || s == "x")
      out = Access::Execute;
    else if (s.empty() || s == "write" || s == "w")
      out = Access::Write;
    else if (s == "rw" || s == "readwrite" || s == "read" || s == "access")
      out = Access::ReadWrite;
    else
      return false;

    return true;
  }

  void push_event(json event)
  {
    MutexLock lock(event_mutex);

    event["ID"] = ++g_event_seq;
    event["TIME"] = monotonic_ms();
    g_events.push_back(std::move(event));

    while (g_events.size() > MAX_EVENTS)
      g_events.pop_front();
  }

  struct RegisterName
  {
    const char *name;
    size_t offset;
  };

#define NEXUS_GPR(label, field) {label, offsetof(struct reg, field)}
  const RegisterName GPRS[] = {
      NEXUS_GPR("RAX", r_rax), NEXUS_GPR("RBX", r_rbx),
      NEXUS_GPR("RCX", r_rcx), NEXUS_GPR("RDX", r_rdx),
      NEXUS_GPR("RSI", r_rsi), NEXUS_GPR("RDI", r_rdi),
      NEXUS_GPR("RBP", r_rbp), NEXUS_GPR("RSP", r_rsp),
      NEXUS_GPR("R8", r_r8), NEXUS_GPR("R9", r_r9),
      NEXUS_GPR("R10", r_r10), NEXUS_GPR("R11", r_r11),
      NEXUS_GPR("R12", r_r12), NEXUS_GPR("R13", r_r13),
      NEXUS_GPR("R14", r_r14), NEXUS_GPR("R15", r_r15),
      NEXUS_GPR("RIP", r_rip), NEXUS_GPR("RFLAGS", r_rflags),
      NEXUS_GPR("CS", r_cs), NEXUS_GPR("SS", r_ss),
  };
#undef NEXUS_GPR

  uint64_t reg_get(const struct reg &r, size_t offset)
  {
    uint64_t value;
    memcpy(&value, reinterpret_cast<const uint8_t *>(&r) + offset,
           sizeof(value));
    return value;
  }

  void reg_set(struct reg &r, size_t offset, uint64_t value)
  {
    memcpy(reinterpret_cast<uint8_t *>(&r) + offset, &value, sizeof(value));
  }

  json regs_json(const struct reg &r)
  {
    json out = json::object();

    for (const auto &g : GPRS)
      out[g.name] = to_hex(reg_get(r, g.offset));

    out["FS"] = r.r_fs;
    out["GS"] = r.r_gs;
    out["ES"] = r.r_es;
    out["DS"] = r.r_ds;
    out["TRAPNO"] = r.r_trapno;
    out["ERR"] = r.r_err;

    return out;
  }

  bool read_regs(lwpid_t lwp, struct reg &r)
  {
    memset(&r, 0, sizeof(r));
    return xptrace(PT_GETREGS, lwp, &r, 0) == 0;
  }

  bool write_regs(lwpid_t lwp, struct reg r)
  {
#ifdef __ORBIS__
    struct reg now;
    if (read_regs(lwp, now))
      r.r_rflags = (r.r_rflags & ~0x10000L) | (now.r_rflags & 0x10000L);
#endif
    return xptrace(PT_SETREGS, lwp, &r, 0) == 0;
  }

  void rewind_to(lwpid_t lwp, struct reg &r, uintptr_t pc)
  {
    r.r_rip = (int64_t)pc;

    if (!write_regs(lwp, r))
      log_message("[dbg] could not rewind thread %d to 0x%lx (errno %d)", lwp,
                  (unsigned long)pc, errno);
  }

  std::vector<lwpid_t> lwp_list(pid_t pid)
  {
    const int count = xptrace(PT_GETNUMLWPS, pid, nullptr, 0);
    if (count <= 0)
      return {};

    std::vector<lwpid_t> list((size_t)count + 8);
    const int got = xptrace(PT_GETLWPLIST, pid, list.data(), (int)list.size());

    if (got <= 0)
      return {};

    list.resize(std::min(list.size(), (size_t)got));
    return list;
  }

  bool lwp_info(struct ptrace_lwpinfo &info)
  {
    memset(&info, 0, sizeof(info));
    return xptrace(PT_LWPINFO, S.pid, &info, sizeof(info)) == 0;
  }

  lwpid_t reporting_thread()
  {
    struct ptrace_lwpinfo info;
    lwp_info(info);
    return info.pl_lwpid > 0 ? info.pl_lwpid : S.pid;
  }

  bool user_suspended(lwpid_t lwp)
  {
    return std::find(S.user_suspended.begin(), S.user_suspended.end(), lwp) !=
           S.user_suspended.end();
  }

  lwpid_t any_thread()
  {
    if (S.stop_lwp > 0)
      return S.stop_lwp;

    const std::vector<lwpid_t> list = lwp_list(S.pid);
    return list.empty() ? S.pid : list.front();
  }

  json make_event(const char *type, lwpid_t lwp, const std::string &thread_name,
                  const struct reg *r)
  {
    json ev;
    ev["TYPE"] = type;
    ev["PID"] = S.pid;
    ev["THREAD"] = lwp;

    if (!thread_name.empty())
      ev["THREAD_NAME"] = thread_name;

    if (r)
    {
      ev["PC"] = to_hex((uint64_t)r->r_rip);
      ev["REGS"] = regs_json(*r);
    }

    return ev;
  }

  bool read_code(uintptr_t addr, uint8_t *out, size_t len)
  {
    if (proc_read(S.pid, addr, out, len))
      return true;

    return state() == RunState::Stopped &&
           pt_copyout(S.pid, (intptr_t)addr, out, len) == 0;
  }

  bool write_code(uintptr_t addr, const uint8_t *buf, size_t len)
  {
    return remote_write_code(S.pid, buf, addr, len, false);
  }

  Breakpoint *find_bp(uintptr_t address)
  {
    for (auto &bp : g_bps)
      if (bp.address == address)
        return &bp;

    return nullptr;
  }

  Breakpoint *find_bp_id(int id)
  {
    for (auto &bp : g_bps)
      if (bp.id == id)
        return &bp;

    return nullptr;
  }

  void erase_bp(int id)
  {
    g_bps.erase(std::remove_if(g_bps.begin(), g_bps.end(),
                               [id](const Breakpoint &bp)
                               { return bp.id == id; }),
                g_bps.end());
  }

  bool armed_bp_at(uintptr_t address)
  {
    MutexLock lock(bp_mutex);
    const Breakpoint *bp = find_bp(address);
    return bp && bp->armed;
  }

  size_t shown_bps()
  {
    return (size_t)std::count_if(g_bps.begin(), g_bps.end(),
                                 [](const Breakpoint &bp) { return !bp.hidden(); });
  }

  void clear_bps()
  {
    MutexLock lock(bp_mutex);
    g_bps.clear();
  }

  void remember_removed(uintptr_t address)
  {
    S.removed.push_back(address);

    while (S.removed.size() > MAX_REMEMBERED)
      S.removed.pop_front();
  }

  bool was_removed(uintptr_t address)
  {
    return std::find(S.removed.begin(), S.removed.end(), address) !=
           S.removed.end();
  }

  bool arm(Breakpoint &bp)
  {
    if (bp.armed)
      return true;

    uint8_t original = 0;

    if (!read_code(bp.address, &original, 1))
      return false;

    if (!write_code(bp.address, &INT3, 1))
      return false;

    bp.original = original;
    bp.armed = true;
    return true;
  }

  bool disarm(Breakpoint &bp, bool remember)
  {
    if (!bp.armed)
      return true;

    if (!write_code(bp.address, &bp.original, 1))
      return false;

    bp.armed = false;

    if (remember)
      remember_removed(bp.address);

    return true;
  }

  void cancel_goal()
  {
    if (!S.goal.address)
      return;

    MutexLock lock(bp_mutex);
    Breakpoint *bp = find_bp(S.goal.address);
    S.goal = {};

    if (bp && bp->hidden() && disarm(*bp, true))
      erase_bp(HIDDEN_BP);
  }

  bool patch_all()
  {
    MutexLock lock(bp_mutex);
    bool ok = true;

    for (auto &bp : g_bps)
      if (bp.enabled)
        ok = arm(bp) && ok;

    return ok;
  }

  void unpatch_all()
  {
    MutexLock lock(bp_mutex);

    for (auto &bp : g_bps)
      disarm(bp, false);
  }

  int watch_count()
  {
    int count = 0;

    for (const auto &w : S.watch)
      count += w.used ? 1 : 0;

    return count;
  }

  bool hardware_watches()
  {
#ifdef __PROSPERO__
    constexpr unsigned FIRST_WITHOUT = 0x1400;
    static const bool available = kernel_get_fw_version() >> 16 < FIRST_WITHOUT;
    return available;
#else
    return true;
#endif
  }

  bool in_debug_register(const Watchpoint &w)
  {
    return w.used && (!w.guard || !hardware_watches());
  }

  uint64_t dr7_value(int skip)
  {
    uint64_t dr7 = 0;

    for (int i = 0; i < WATCH_SLOTS; i++)
    {
      const Watchpoint &w = S.watch[i];
      if (!in_debug_register(w) || i == skip)
        continue;

      uint64_t len = 0;
      if (w.access != Access::Execute)
        len = w.length == 2 ? 1 : w.length == 4 ? 3 : w.length == 8 ? 2 : 0;

      dr7 |= 1ull << (i * 2);
      dr7 |= (uint64_t)w.access << (16 + i * 4);
      dr7 |= len << (18 + i * 4);
    }

    return dr7;
  }

  struct KernelDbreg
  {
    struct dbreg regs;
#ifdef __PROSPERO__
    uint64_t amd[7];
#endif
  };

#ifdef __PROSPERO__
  static_assert(sizeof(KernelDbreg) == 0xB8);
#endif

  void watch_registers(struct dbreg &d, int skip)
  {
    memset(&d, 0, sizeof(d));

    for (int i = 0; i < WATCH_SLOTS; i++)
      if (in_debug_register(S.watch[i]))
        d.dr[i] = S.watch[i].address;

    d.dr[7] = dr7_value(skip);
  }

  bool get_dbregs_of(lwpid_t lwp, struct dbreg &d)
  {
    if (!hardware_watches())
    {
      watch_registers(d, -1);
      return true;
    }

    KernelDbreg all = {};
    if (xptrace(PT_GETDBREGS, lwp, &all, 0))
      return false;

    d = all.regs;
    return true;
  }

  bool set_dbregs_of(lwpid_t lwp, const struct dbreg &d)
  {
    KernelDbreg all = {};
    all.regs = d;
    return xptrace(PT_SETDBREGS, lwp, &all, 0) == 0;
  }

  bool write_dbregs(lwpid_t lwp, bool enable, int skip)
  {
    struct dbreg d;
    memset(&d, 0, sizeof(d));

    if (enable)
      watch_registers(d, skip);

    return set_dbregs_of(lwp, d);
  }

  bool protect_stopped(uintptr_t base, int prot)
  {
    if (pt_mprotect(S.pid, (intptr_t)base, GUARD_PAGE, prot) == 0)
      return true;

    const int error = errno;
    log_message("[dbg] could not set protection %#x on %#lx (errno %d)", prot, (unsigned long)base, error);
    errno = error;
    return false;
  }

  Guard *find_guard(uintptr_t address)
  {
    for (Guard &g : S.guards)
      if (g.base == (address & ~(GUARD_PAGE - 1)))
        return &g;

    return nullptr;
  }

  bool sync_guards(bool enable)
  {
    for (Guard &g : S.guards)
      g.active = false;

    std::vector<std::pair<uintptr_t, int>> pages;

    if (enable)
      for (const Watchpoint &w : S.watch)
      {
        if (!w.used || !w.guard || w.access == Access::Execute)
          continue;

        const int dropped = w.access == Access::ReadWrite ? ~0 : PROT_WRITE;

        for (uintptr_t at = w.address & ~(GUARD_PAGE - 1); at < w.address + w.length; at += GUARD_PAGE)
        {
          const auto known = std::find_if(pages.begin(), pages.end(), [at](const auto &p)
                                          { return p.first == at; });
          if (known == pages.end())
            pages.emplace_back(at, dropped);
          else
            known->second |= dropped;
        }
      }

    bool ok = true;

    for (const auto &[base, dropped] : pages)
    {
      Guard *g = find_guard(base);

      if (!g || !g->armed)
      {
        const int now = kernel_get_vmem_protection(S.pid, base, GUARD_PAGE);
        if (now <= 0)
        {
          errno = EFAULT;
          ok = false;
          continue;
        }

        if (!g)
        {
          S.guards.push_back({});
          g = &S.guards.back();
          g->base = base;
        }

        g->original = now;
      }

      const int wanted = g->original & ~dropped;
      g->active = true;

      if (g->armed && g->wanted == wanted)
        continue;

      g->wanted = wanted;
      g->armed = protect_stopped(base, wanted);
      ok = ok && g->armed;
    }

    for (Guard &g : S.guards)
      if (!g.active && g.armed)
      {
        g.armed = !protect_stopped(g.base, g.original);
        ok = ok && !g.armed;
      }

    if (S.guards.size() > MAX_GUARDS)
      S.guards.erase(std::remove_if(S.guards.begin(), S.guards.end(), [](const Guard &g)
                                    { return !g.active && !g.armed; }),
                     S.guards.end());

    return ok;
  }

  bool sync_watch_breakpoints()
  {
    MutexLock lock(bp_mutex);
    bool ok = true;

    for (int i = 0; i < WATCH_SLOTS; i++)
    {
      const Watchpoint &w = S.watch[i];
      const int id = WATCH_BP - i;
      const bool wanted = w.used && w.guard && w.access == Access::Execute;
      Breakpoint *bp = find_bp_id(id);

      if (bp && (!wanted || bp->address != w.address))
      {
        ok = disarm(*bp, true) && ok;
        erase_bp(id);
        bp = nullptr;
      }

      if (!wanted || find_bp(w.address))
        continue;

      Breakpoint planted;
      planted.id = id;
      planted.address = w.address;
      g_bps.push_back(planted);

      if (!arm(g_bps.back()))
      {
        erase_bp(id);
        ok = false;
      }
    }

    return ok;
  }

  bool sync_watchpoints(bool enable)
  {
    const Elevated elevated;
    const bool guarded = sync_guards(enable) && (!enable || sync_watch_breakpoints());
    const int error = errno;
    const bool want = enable && hardware_watches() && dr7_value(-1);

    if (!want && !S.watch_armed)
    {
      errno = error;
      return guarded;
    }

    bool ok = guarded;
    int count = 0;

    for (lwpid_t lwp : lwp_list(S.pid))
    {
      ok = write_dbregs(lwp, want, -1) && ok;
      count++;
    }

    S.watch_armed = want;
    S.watch_threads = count;

    return ok;
  }

  int execute_watchpoint_at(uintptr_t pc)
  {
    if (!S.watch_armed)
      return -1;

    for (int i = 0; i < WATCH_SLOTS; i++)
      if (S.watch[i].used && !S.watch[i].guard && S.watch[i].access == Access::Execute &&
          S.watch[i].address == pc)
        return i;

    return -1;
  }

  enum class Wait
  {
    Stopped,
    Exited,
    Timeout,
    Interrupted,
    Error
  };

  Wait wait_event(int &status, unsigned timeout_ms)
  {
    constexpr unsigned QUICK_POLLS = 200;

    for (unsigned poll = 0; poll < QUICK_POLLS; poll++)
    {
      status = 0;

      if (waitpid(S.pid, &status, WNOHANG) == S.pid)
        return WIFSTOPPED(status) ? Wait::Stopped : Wait::Exited;

      sched_yield();
    }

    for (unsigned waited = 0;; waited++)
    {
      status = 0;
      const pid_t r = waitpid(S.pid, &status, WNOHANG);

      if (r == S.pid)
        return WIFSTOPPED(status) ? Wait::Stopped : Wait::Exited;

      if (r < 0 && errno != EINTR)
      {
        status = -1;
        return errno == ECHILD ? Wait::Exited : Wait::Error;
      }

      if (waited >= timeout_ms)
        return Wait::Timeout;

      usleep(1000);
    }
  }

  bool fatal_signal(int sig)
  {
    return sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGFPE ||
           sig == SIGABRT || sig == SIGSYS;
  }

  bool step_completed(int status)
  {
    const int sig = WSTOPSIG(status);
#ifdef __PROSPERO__
    return sig == SIGTRAP || (!fatal_signal(sig) && sig != SIGSTOP);
#else
    return sig == SIGTRAP;
#endif
  }

  Session::Owed *parked_entry(lwpid_t lwp)
  {
    for (auto &p : S.parked)
      if (p.lwp == lwp)
        return &p;

    return nullptr;
  }

  void park(lwpid_t lwp, uintptr_t skip, int signal)
  {
    auto &list = S.parked;
    list.erase(std::remove_if(list.begin(), list.end(),
                              [lwp](const Session::Owed &p)
                              { return p.lwp == lwp; }),
               list.end());

    if (lwp > 0 && (skip || signal))
      list.push_back({lwp, skip, signal});
  }

  int owed_signal(lwpid_t lwp)
  {
    if (lwp == S.stop_lwp)
      return S.deliver_signal;

    const Session::Owed *p = parked_entry(lwp);
    return p ? p->signal : 0;
  }

  void set_skip(lwpid_t lwp, uintptr_t skip)
  {
    if (lwp == S.stop_lwp)
      S.resume_skip = skip;
    else
      park(lwp, skip, owed_signal(lwp));
  }

  void drop_signal(lwpid_t lwp)
  {
    if (lwp == S.stop_lwp)
      S.deliver_signal = 0;
    else if (const Session::Owed *p = parked_entry(lwp))
      park(lwp, p->skip, 0);
  }

  void stepped_past(lwpid_t lwp)
  {
    const int sig = owed_signal(lwp);

    if (sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGFPE ||
        sig == SIGSYS)
      drop_signal(lwp);
  }

  void enter_stopped(lwpid_t lwp, int deliver, uintptr_t skip)
  {
    set_state(RunState::Stopped);

    if (S.stop_lwp > 0 && S.stop_lwp != lwp)
    {
      if (S.deliver_signal && !deliver)
      {
        park(lwp, skip, 0);
        return;
      }

      park(S.stop_lwp, S.resume_skip, S.deliver_signal);
    }

    park(lwp, 0, 0);
    S.stop_lwp = lwp;
    S.deliver_signal = deliver;
    S.resume_skip = skip;
  }

  bool continue_process()
  {
    lwpid_t to = S.stop_lwp;
    int sig = S.deliver_signal;

    if (!sig)
      for (const auto &p : S.parked)
        if (p.signal)
        {
          to = p.lwp;
          sig = p.signal;
          break;
        }

    const pid_t target = sig && to > 0 ? to : S.pid;
    int ret = xptrace(PT_CONTINUE, target, (void *)1, sig);

    if (ret && target != S.pid && errno == ESRCH)
      ret = xptrace(PT_CONTINUE, S.pid, (void *)1, sig);

    if (ret)
      return false;

    S.stop_lwp = 0;
    S.deliver_signal = 0;
    S.resume_skip = 0;
    S.parked.clear();
    set_state(RunState::Running);
    return true;
  }

  Wait step_thread(lwpid_t lwp, int &status, bool report_late)
  {
    const Elevated elevated;
    std::vector<lwpid_t> held;

    for (lwpid_t t : lwp_list(S.pid))
    {
      if (t == lwp || user_suspended(t))
        continue;

      if (xptrace(PT_SUSPEND, t, nullptr, 0) == 0)
        held.push_back(t);
    }

    Wait result = Wait::Error;

    if (xptrace(PT_STEP, lwp, (void *)1, 0) == 0)
    {
      result = wait_event(status, STEP_TIMEOUT_MS);

      if (result == Wait::Timeout)
      {
        if (!S.pending_sigstop && kill(S.pid, SIGSTOP) == 0)
          S.pending_sigstop = true;

        result = wait_event(status, STOP_TIMEOUT_MS);

        if (result == Wait::Stopped && WSTOPSIG(status) == SIGSTOP &&
            S.pending_sigstop)
        {
          S.pending_sigstop = false;
          result = Wait::Interrupted;
        }
      }

      if (result == Wait::Error)
        result = Wait::Timeout;
    }

    const int error = errno;

    if (result == Wait::Timeout)
    {
      S.late_step = lwp;
      S.late_held = held;
      S.late_report = report_late;
    }
    else if (result != Wait::Exited)
    {
      xptrace(PT_CLEARSTEP, lwp, nullptr, 0);

      for (lwpid_t t : held)
        xptrace(PT_RESUME, t, nullptr, 0);
    }

    errno = error;
    return result;
  }

  void finish_late_step()
  {
    const lwpid_t lwp = S.late_step;

    S.late_step = 0;
    S.late_report = false;

    xptrace(PT_CLEARSTEP, lwp, nullptr, 0);

    for (lwpid_t t : S.late_held)
      if (!user_suspended(t))
        xptrace(PT_RESUME, t, nullptr, 0);

    S.late_held.clear();

    if (S.watch_armed)
      write_dbregs(lwp, true, -1);
  }

  template <typename F>
  Wait with_lifted(lwpid_t lwp, uintptr_t pc, F &&step)
  {
    bool lifted = false;

    {
      MutexLock lock(bp_mutex);
      Breakpoint *bp = find_bp(pc);
      if (bp && bp->armed)
        lifted = disarm(*bp, false);
    }

    const int watch = execute_watchpoint_at(pc);
    if (watch >= 0)
      write_dbregs(lwp, true, watch);

    const Wait w = step();

    if (w != Wait::Exited)
    {
      const int error = errno;

      if (watch >= 0)
        write_dbregs(lwp, true, -1);

      if (lifted)
      {
        MutexLock lock(bp_mutex);
        Breakpoint *bp = find_bp(pc);
        if (bp && bp->enabled)
          arm(*bp);
      }

      errno = error;
    }

    return w;
  }

  Wait step_over(lwpid_t lwp, uintptr_t pc, int &status, bool report_late)
  {
    return with_lifted(lwp, pc, [&]()
                       { return step_thread(lwp, status, report_late); });
  }

  void end_session(bool keep_config)
  {
    g_generation++;
    g_pid = 0;
    set_state(RunState::Detached);

    if (keep_config)
    {
      const WatchSlots watch = S.watch;
      const Goal goal = S.goal;
      S = Session{};
      S.watch = watch;
      S.goal = goal;
    }
    else
    {
      clear_bps();
      S = Session{};
    }
  }

  void on_exit(int status)
  {
    json ev;
    ev["PID"] = S.pid;

    if (status == -1 && kill(S.pid, 0) == 0)
      ev["TYPE"] = "DETACHED";
    else
    {
      ev["TYPE"] = "EXITED";

      if (status != -1 && WIFEXITED(status))
        ev["CODE"] = WEXITSTATUS(status);
      else if (status != -1 && WIFSIGNALED(status))
        ev["SIGNAL"] = WTERMSIG(status);
    }

    push_event(ev);
    end_session(false);
  }

  enum class Stop
  {
    Report,
    Pass
  };

  Stop on_stop(int status, bool want_stop);

  constexpr int MAX_RESUME_ROUNDS = 64;

  bool resume_process(int sig)
  {
    if (state() != RunState::Stopped)
      return state() == RunState::Running;

    if (sig >= 0)
      S.deliver_signal = sig;

    for (int round = 0; round < MAX_RESUME_ROUNDS; round++)
    {
      lwpid_t lwp = 0;
      uintptr_t skip = 0;

      if (S.resume_skip)
      {
        lwp = S.stop_lwp;
        skip = S.resume_skip;
        S.resume_skip = 0;
      }
      else
        for (auto &p : S.parked)
          if (p.skip)
          {
            lwp = p.lwp;
            skip = p.skip;
            p.skip = 0;
            break;
          }

      if (!skip)
        break;

      struct reg r;
      if (lwp <= 0 || !read_regs(lwp, r) || (uintptr_t)r.r_rip != skip)
        continue;

      int status = 0;
      const Wait w = step_over(lwp, skip, status, false);

      if (w == Wait::Exited)
      {
        on_exit(status);
        return true;
      }

      if (w == Wait::Timeout)
      {
        set_state(RunState::Running);
        return true;
      }

      if (w == Wait::Stopped && !step_completed(status))
      {
        const Stop stop = on_stop(status, false);

        if (state() != RunState::Stopped)
          return true;

        if (!owed_signal(lwp) && read_regs(lwp, r) &&
            (uintptr_t)r.r_rip == skip)
          set_skip(lwp, skip);

        if (stop == Stop::Report)
          return true;
      }
    }

    if (S.watch_armed)
    {
      const int threads = xptrace(PT_GETNUMLWPS, S.pid, nullptr, 0);
      if (threads > 0 && threads != S.watch_threads)
        sync_watchpoints(true);
    }

    if (std::any_of(S.guards.begin(), S.guards.end(), [](const Guard &g)
                    { return g.active && !g.armed; }))
      sync_guards(true);

    return continue_process();
  }

  bool register_value(const std::string &name, lwpid_t lwp, const struct reg &r, uint64_t &value)
  {
    if (name == "THREAD")
    {
      value = (uint64_t)lwp;
      return true;
    }

    for (const auto &g : GPRS)
      if (name == g.name)
      {
        value = reg_get(r, g.offset);
        return true;
      }

    std::string wide = name;
    if (name.size() == 3 && name[0] == 'E')
      wide[0] = 'R';
    else if (name.size() >= 3 && name[0] == 'R' && std::isdigit((unsigned char)name[1]) && name.back() == 'D')
      wide.pop_back();
    else
      return false;

    for (const auto &g : GPRS)
      if (wide == g.name)
      {
        value = reg_get(r, g.offset) & 0xFFFFFFFF;
        return true;
      }

    return false;
  }

  std::string condition_error(const std::string &text)
  {
    const struct reg r = {};
    const condition_source source = {
        [&](const std::string &name, uint64_t &value) { return register_value(name, 0, r, value); },
        [](uint64_t, void *, size_t) { return true; }};

    return evaluate_condition(text, source).error;
  }

  bool condition_met(const std::string &text, lwpid_t lwp, const struct reg &r)
  {
    if (text.empty())
      return true;

    const condition_source source = {
        [&](const std::string &name, uint64_t &value) { return register_value(name, lwp, r, value); },
        [](uint64_t address, void *out, size_t size)
        {
          uint8_t *bytes = static_cast<uint8_t *>(out);
          if (proc_read_checked(S.pid, (uintptr_t)address, bytes, size, false) != size)
            return false;
          dbg::mask_breakpoints(S.pid, (uintptr_t)address, bytes, size);
          return true;
        }};

    const condition_result result = evaluate_condition(text, source);
    return result.error.empty() && result.readable && result.value;
  }

  int report_watch(int index, lwpid_t lwp, const std::string &name, const struct reg &r, uintptr_t skip)
  {
    Watchpoint &w = S.watch[index];
    const Mode mode = w.mode;
    w.hits++;

    json ev = make_event(mode == Mode::Trace ? "WATCH_TRACE" : "WATCHPOINT", lwp, name, &r);
    ev["INDEX"] = index;
    ev["ADDRESS"] = to_hex(w.address);
    ev["ACCESS"] = access_name(w.access);
    ev["LENGTH"] = w.length;
    ev["HITS"] = w.hits;
    ev["MODE"] = mode_name(mode);
    push_event(ev);

    enter_stopped(lwp, 0, w.access == Access::Execute && mode != Mode::Once ? skip : 0);

    if (mode == Mode::Once)
    {
      w = Watchpoint{};
      sync_watchpoints(true);
    }

    return (int)(mode == Mode::Trace ? Stop::Pass : Stop::Report);
  }

  int on_trap(lwpid_t lwp, const std::string &name,
              const struct ptrace_lwpinfo &info, struct reg &r)
  {
    const uintptr_t pc = (uintptr_t)r.r_rip;

    bool found = false;
    Breakpoint hit;

    {
      MutexLock lock(bp_mutex);
      const Breakpoint *bp = find_bp(pc - 1);

      if (bp && bp->armed)
      {
        found = true;
        hit = *bp;
      }
    }

    if (found)
    {
      rewind_to(lwp, r, pc - 1);

      const bool wanted = S.goal.address == hit.address;

      if (wanted && lwp == S.goal.thread && (uint64_t)r.r_rsp >= S.goal.min_sp)
      {
        cancel_goal();

        json ev = make_event("STEP", lwp, name, &r);
        ev["STEPS"] = 1;
        ev["OUTCOME"] = "STEPPED";
        push_event(ev);

        enter_stopped(lwp, 0, hit.hidden() ? 0 : pc - 1);
        return (int)Stop::Report;
      }

      if (hit.id <= WATCH_BP)
        return report_watch(WATCH_BP - hit.id, lwp, name, r, pc - 1);

      if (hit.hidden())
      {
        if (!wanted)
        {
          MutexLock lock(bp_mutex);
          if (Breakpoint *bp = find_bp(hit.address); bp && disarm(*bp, true))
            erase_bp(HIDDEN_BP);
        }

        enter_stopped(lwp, 0, wanted ? pc - 1 : 0);
        return (int)Stop::Pass;
      }

      bool ignored = (hit.thread && hit.thread != lwp) || !condition_met(hit.condition, lwp, r);

      if (!ignored)
      {
        MutexLock lock(bp_mutex);

        if (Breakpoint *bp = find_bp(hit.address))
        {
          hit.hits = ++bp->hits;

          if (bp->skip)
          {
            bp->skip--;
            ignored = true;
          }
          else if (bp->mode == Mode::Once)
          {
            disarm(*bp, false);
            erase_bp(hit.id);
          }
        }
      }

      if (ignored)
      {
        enter_stopped(lwp, 0, pc - 1);
        return (int)Stop::Pass;
      }

      json ev = make_event(hit.mode == Mode::Trace ? "TRACE" : "BREAKPOINT",
                           lwp, name, &r);
      ev["BREAKPOINT"] = hit.id;
      ev["ADDRESS"] = to_hex(pc - 1);
      ev["HITS"] = hit.hits;
      ev["MODE"] = mode_name(hit.mode);
      push_event(ev);

      enter_stopped(lwp, 0, hit.mode == Mode::Once ? 0 : pc - 1);

      return (int)(hit.mode == Mode::Trace ? Stop::Pass : Stop::Report);
    }

    if (was_removed(pc - 1))
    {
      uint8_t now = 0;

      if (read_code(pc - 1, &now, 1) && now != INT3)
      {
        rewind_to(lwp, r, pc - 1);
        enter_stopped(lwp, 0, 0);
        return (int)Stop::Pass;
      }
    }

    if (S.watch_armed)
    {
      struct dbreg d;

      if (get_dbregs_of(lwp, d) && (d.dr[6] & 0xF))
      {
        const int index = __builtin_ctzll(d.dr[6] & 0xF);

        d.dr[6] = 0;
        set_dbregs_of(lwp, d);

        return report_watch(index, lwp, name, r, pc);
      }
    }

    if ((info.pl_flags & PL_FLAG_SI) && info.pl_siginfo.si_code == TRAP_TRACE)
    {
      enter_stopped(lwp, 0, 0);
      return (int)Stop::Pass;
    }

    return -1;
  }

  json step_event(lwpid_t lwp, uint64_t steps, const char *outcome)
  {
    struct reg r;
    const bool have = read_regs(lwp, r);

    json ev = make_event("STEP", lwp, "", have ? &r : nullptr);
    ev["STEPS"] = steps;
    ev["OUTCOME"] = outcome;
    return ev;
  }

  uintptr_t skip_at(lwpid_t lwp)
  {
    struct reg r;
    if (!read_regs(lwp, r))
      return 0;

    const uintptr_t pc = (uintptr_t)r.r_rip;
    return armed_bp_at(pc) || execute_watchpoint_at(pc) >= 0 ? pc : 0;
  }

  Stop classify_stop(int sig, const struct ptrace_lwpinfo &info, lwpid_t lwp,
                     const std::string &name, bool want_stop);

  bool memory_fault(int sig) { return sig == SIGSEGV || sig == SIGBUS; }

  uintptr_t fault_address(const struct ptrace_lwpinfo &info)
  {
    return info.pl_flags & PL_FLAG_SI ? (uintptr_t)info.pl_siginfo.si_addr : 0;
  }

  memory_access access_at(uintptr_t pc)
  {
    uint8_t code[INSTRUCTION_MAX] = {};
    memory_access access;

    if (!read_code(pc, code, sizeof(code)) || !decode_memory_access(code, sizeof(code), access))
      access = {8, true, true};

    return access;
  }

  int guard_hit(uintptr_t at, const memory_access &access, bool writes)
  {
    for (int i = 0; i < WATCH_SLOTS; i++)
    {
      const Watchpoint &w = S.watch[i];

      if (w.used && w.guard && w.access != Access::Execute && (writes || w.access == Access::ReadWrite) &&
          at < w.address + w.length && w.address < at + access.size)
        return i;
    }

    return -1;
  }

  uintptr_t syscall_instruction()
  {
    if (S.syscall_at)
      return S.syscall_at;

    constexpr size_t OFFSET = 10;
    unsigned handle = 0;

    for (const char *module : {"libkernel_sys.sprx", "libkernel.sprx", "libkernel_web.sprx"})
    {
      if (kernel_dynlib_handle(S.pid, module, &handle))
        continue;

      const long stub = kernel_dynlib_dlsym(S.pid, handle, "getppid");
      uint8_t code[2] = {};

      if (stub > 0 && read_code((uintptr_t)stub + OFFSET, code, sizeof(code)) && code[0] == 0x0F && code[1] == 0x05)
        return S.syscall_at = (uintptr_t)stub + OFFSET;
    }

    return 0;
  }

  Wait step_alone(lwpid_t lwp, int &status)
  {
    if (xptrace(PT_STEP, lwp, (void *)1, 0))
      return Wait::Error;

    return wait_event(status, STEP_TIMEOUT_MS);
  }

  bool protect_from(lwpid_t lwp, Guard &g, int prot)
  {
    const uintptr_t at = syscall_instruction();
    struct reg saved;

    if (!at || !read_regs(lwp, saved))
      return false;

    struct reg call = saved;
    call.r_rip = (int64_t)at;
    call.r_rax = SYS_mprotect;
    call.r_rdi = (int64_t)g.base;
    call.r_rsi = (int64_t)GUARD_PAGE;
    call.r_rdx = prot;

    if (!write_regs(lwp, call))
      return false;

    int status = 0;
    struct reg after = {};
    const bool done = step_alone(lwp, status) == Wait::Stopped && WSTOPSIG(status) == SIGTRAP &&
                      read_regs(lwp, after) && (uintptr_t)after.r_rip == at + 2 && !(after.r_rflags & 1);

    xptrace(PT_CLEARSTEP, lwp, nullptr, 0);
    return write_regs(lwp, saved) && done;
  }

  int on_guard_fault(int sig, const struct ptrace_lwpinfo &info, lwpid_t lwp,
                     const std::string &name, const struct reg &r, bool want_stop)
  {
    if (!memory_fault(sig) || S.guards.empty())
      return -1;

    const uintptr_t pc = (uintptr_t)r.r_rip;
    uintptr_t at = fault_address(info);
    Guard *g = at ? find_guard(at) : nullptr;

    if (!g)
      return -1;

    const memory_access access = access_at(pc);
    const auto genuine = [&](const Guard &guard)
    {
      const bool writes = guard.wanted & PROT_READ || (access.writes && !access.reads);
      return !(guard.original & (writes ? PROT_WRITE : PROT_READ));
    };

    if (genuine(*g))
      return -1;

    if (!g->armed)
    {
      enter_stopped(lwp, 0, 0);
      return (int)Stop::Pass;
    }

    const Elevated elevated;
    std::vector<lwpid_t> held;

    for (lwpid_t t : lwp_list(S.pid))
      if (t != lwp && !user_suspended(t) && xptrace(PT_SUSPEND, t, nullptr, 0) == 0)
        held.push_back(t);

    int hit = -1, status = 0;

    const Wait result = with_lifted(lwp, pc, [&]()
    {
      for (int round = 0; round < MAX_GUARD_STEPS; round++)
      {
        const int found = guard_hit(at, access, g->wanted & PROT_READ || access.writes);
        if (hit < 0)
          hit = found;

        if (!protect_from(lwp, *g, g->original))
          return Wait::Error;
        g->armed = false;

        const Wait w = step_alone(lwp, status);
        struct ptrace_lwpinfo next;

        if (w != Wait::Stopped || !memory_fault(WSTOPSIG(status)) || !lwp_info(next) || next.pl_lwpid != lwp)
          return w;

        at = fault_address(next);
        g = at ? find_guard(at) : nullptr;
        if (!g || !g->armed || genuine(*g))
          return w;
      }

      return Wait::Error;
    });

    if (result == Wait::Exited)
    {
      on_exit(status);
      return (int)Stop::Pass;
    }

    xptrace(PT_CLEARSTEP, lwp, nullptr, 0);

    const bool stepped = result == Wait::Stopped && step_completed(status);

    if (result == Wait::Stopped)
      for (Guard &guard : S.guards)
        if (guard.active && !guard.armed && stepped)
          guard.armed = protect_from(lwp, guard, guard.wanted);

    for (lwpid_t t : held)
      xptrace(PT_RESUME, t, nullptr, 0);

    if (result == Wait::Stopped && !stepped)
    {
      struct ptrace_lwpinfo next;
      lwp_info(next);
      const lwpid_t stopped = next.pl_lwpid > 0 ? next.pl_lwpid : lwp;
      return (int)classify_stop(WSTOPSIG(status), next, stopped, printable(next.pl_tdname, sizeof(next.pl_tdname)),
                                want_stop);
    }

    if (!stepped)
    {
      json ev = make_event("STOPPED", lwp, name, &r);
      ev["REASON"] = "a page watch could not step past the access";
      push_event(ev);
      enter_stopped(lwp, 0, 0);
      return (int)Stop::Report;
    }

    if (hit < 0)
    {
      enter_stopped(lwp, 0, 0);
      return (int)Stop::Pass;
    }

    struct reg after;
    return report_watch(hit, lwp, name, read_regs(lwp, after) ? after : r, 0);
  }

  struct Dump
  {
    std::vector<core_thread> threads;
    std::vector<core_region> regions;
    std::vector<uint8_t> head;
    std::string name, process;
    uint64_t size = 0;
  };

  struct DumpResult
  {
    std::string path, error;
    uint64_t size = 0;
    size_t threads = 0, regions = 0;
  };

  core_regs core_regs_of(const struct reg &r)
  {
    core_regs c{};
    c.r15 = r.r_r15, c.r14 = r.r_r14, c.r13 = r.r_r13, c.r12 = r.r_r12;
    c.r11 = r.r_r11, c.r10 = r.r_r10, c.r9 = r.r_r9, c.r8 = r.r_r8;
    c.rax = c.orig_rax = r.r_rax, c.rbx = r.r_rbx, c.rcx = r.r_rcx, c.rdx = r.r_rdx;
    c.rsi = r.r_rsi, c.rdi = r.r_rdi, c.rbp = r.r_rbp, c.rsp = r.r_rsp;
    c.rip = r.r_rip, c.rflags = r.r_rflags, c.cs = r.r_cs, c.ss = r.r_ss;
    c.ds = r.r_ds, c.es = r.r_es, c.fs = r.r_fs, c.gs = r.r_gs;
    return c;
  }

  void keep_region(std::vector<core_region> &regions, const proc_vm_maps &maps,
                   uint64_t address, uint64_t before, uint64_t after)
  {
    for (const auto &m : maps.entries)
      if (address >= m.start && address < m.end)
      {
        if (!(m.prot & PROT_READ))
          return;

        const uint64_t page = address / CORE_PAGE * CORE_PAGE;
        const uint64_t start = std::max<uint64_t>(m.start, page - std::min(page, before));
        const uint64_t end = std::min<uint64_t>(m.end, page + CORE_PAGE + after);
        regions.push_back({start, end, m.prot});
        return;
      }
  }

  Dump prepare_dump(bool full)
  {
    Dump dump;
    const proc_vm_maps maps = get_vm_maps(S.pid);
    if (maps.entries.empty())
      throw std::runtime_error("could not read the process memory map");

    std::vector<lwpid_t> list = lwp_list(S.pid);
    const auto first = std::find(list.begin(), list.end(), S.stop_lwp);
    if (first != list.end())
      std::iter_swap(list.begin(), first);

    for (const lwpid_t lwp : list)
    {
      struct reg r;
      if (!read_regs(lwp, r))
        continue;

      core_thread thread;
      thread.id = lwp;
      thread.signal = owed_signal(lwp);
      thread.regs = core_regs_of(r);

      alignas(64) uint8_t area[1024] = {};
      if (xptrace(PT_GETFPREGS, lwp, area, 0) == 0)
        thread.fpregs.assign(area, area + 512);

      dump.threads.push_back(std::move(thread));

      if (full)
        continue;

      const bool stopped = lwp == S.stop_lwp;
      keep_region(dump.regions, maps, (uint64_t)r.r_rsp, 0, stopped ? STOP_STACK_KEPT : STACK_KEPT);
      keep_region(dump.regions, maps, (uint64_t)r.r_rip, stopped ? CORE_PAGE : 0, stopped ? CORE_PAGE : 0);

      if (stopped)
        for (const auto &g : GPRS)
          keep_region(dump.regions, maps, reg_get(r, g.offset), 0, 0);
    }

    if (dump.threads.empty())
      throw std::runtime_error("could not read any thread's registers");

    if (full)
      for (const auto &m : maps.entries)
        if (m.prot & PROT_READ)
          dump.regions.push_back({m.start, m.end, m.prot});

    merge_regions(dump.regions);

    struct kinfo_proc info;
    dump.process = get_kinfo(S.pid, info) ? process_name(info) : "process";

    app_info app = {};
    sceKernelGetAppInfo(S.pid, &app);
    std::string owner(app.TitleId, strnlen(app.TitleId, sizeof(app.TitleId)));
    if (owner.empty())
      owner = dump.process;
    for (char &c : owner)
      if (!std::isalnum((unsigned char)c) && c != '-')
        c = '_';

    const time_t now = time(nullptr);
    struct tm utc = {};
    gmtime_r(&now, &utc);
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &utc);
    dump.name = owner + "-" + stamp;

    dump.head = core_header(S.pid, dump.process, dump.threads, dump.regions);
    dump.size = dump.head.size();
    for (const core_region &region : dump.regions)
      dump.size += region.end - region.start;

    return dump;
  }

  template <typename Sink>
  bool stream_dump(const Dump &dump, Sink &&sink)
  {
    if (!sink(dump.head.data(), dump.head.size()))
      return false;

    std::vector<uint8_t> buffer(1 << 20);

    for (const core_region &region : dump.regions)
      for (uint64_t at = region.start; at < region.end;)
      {
        const size_t n = (size_t)std::min<uint64_t>(buffer.size(), region.end - at);
        memset(buffer.data(), 0, n);
        proc_read_checked(S.pid, (uintptr_t)at, buffer.data(), n, true);
        dbg::mask_breakpoints(S.pid, (uintptr_t)at, buffer.data(), n);

        if (unloaded || !sink(buffer.data(), n))
          return false;
        at += n;
      }

    return true;
  }

  std::vector<uint64_t> call_stack(const struct reg &r, size_t max)
  {
    std::vector<uint64_t> frames = {(uint64_t)r.r_rip};

    for (uint64_t fp = (uint64_t)r.r_rbp; frames.size() <= max && fp && !(fp & 7);)
    {
      uint64_t pair[2] = {};
      if (proc_read_checked(S.pid, (uintptr_t)fp, reinterpret_cast<uint8_t *>(pair),
                            sizeof(pair), false) != sizeof(pair) || !pair[1])
        break;

      frames.push_back(pair[1]);
      if (pair[0] <= fp)
        break;
      fp = pair[0];
    }

    return frames;
  }

  std::string dump_report(const Dump &dump)
  {
    std::vector<ModuleInfo> modules = list_proc_modules(S.pid);
    std::sort(modules.begin(), modules.end(),
              [](const ModuleInfo &a, const ModuleInfo &b) { return a.base < b.base; });

    const auto named = [&](uint64_t address)
    {
      const ModuleInfo *in = nullptr;
      for (const ModuleInfo &m : modules)
        if (m.base && m.base <= address)
          in = &m;

      std::string text = to_hex(address);
      if (in && address - in->base < 0x20000000)
        text += "  " + std::string(in->name) + "+" + to_hex(address - in->base);
      return text;
    };

    std::string out = "NexusFramework " + std::string(payload_version) + "\n" + dump.process + ", PID " +
                      std::to_string(S.pid) + ", " + dump.name + " (UTC)\n";

    const std::vector<thread_entry> info = get_thread_list(S.pid);

    for (const core_thread &thread : dump.threads)
    {
      struct reg r;
      if (!read_regs(thread.id, r))
        continue;

      std::string label;
      for (const thread_entry &e : info)
        if (e.tid == thread.id)
          label = " " + e.name;

      out += "\nThread " + std::to_string(thread.id) + label;
      if (thread.signal)
        out += ", signal " + std::to_string(thread.signal);
      out += "\n";

      if (thread.id == S.stop_lwp)
        for (const auto &g : GPRS)
          out += "  " + std::string(g.name) + std::string(8 - strlen(g.name), ' ') + to_hex(reg_get(r, g.offset)) + "\n";

      for (const uint64_t frame : call_stack(r, 32))
        out += "  at " + named(frame) + "\n";
    }

    out += "\nModules\n";
    for (const ModuleInfo &m : modules)
      out += "  " + to_hex(m.base) + "  " + std::string(m.name) + "\n";

    return out;
  }

  DumpResult save_dump(bool full)
  {
    DumpResult result;
    std::string path;
    FILE *file = nullptr;

    try
    {
      const Dump dump = prepare_dump(full);

      if (!make_dirs(DUMP_DIR))
        throw std::runtime_error(errno_text("cannot make " + std::string(DUMP_DIR), errno));

      struct statfs disk;
      if (statfs(DUMP_DIR, &disk) == 0)
      {
        const uint64_t free = disk.f_bavail > 0 ? (uint64_t)disk.f_bavail * disk.f_bsize : 0;
        if (free < dump.size)
          throw std::runtime_error("not enough space: " + std::to_string(dump.size) +
                                   " bytes needed, " + std::to_string(free) + " free");
      }

      path = std::string(DUMP_DIR) + "/" + dump.name + ".core";
      file = fopen(path.c_str(), "wb");
      if (!file)
        throw std::runtime_error(errno_text("cannot create " + path, errno));

      const bool written = stream_dump(dump, [&](const void *data, size_t size)
                                       { return fwrite(data, 1, size, file) == size; });
      const int error = errno;
      const bool closed = fclose(file) == 0;
      file = nullptr;
      if (!written || !closed)
        throw std::runtime_error(errno_text("writing " + path, error));

      write_file(std::string(DUMP_DIR) + "/" + dump.name + ".txt", dump_report(dump), true);

      result.path = path;
      result.size = dump.size;
      result.threads = dump.threads.size();
      result.regions = dump.regions.size();
      log_message("[dbg] saved %s (%lu bytes)", path.c_str(), (unsigned long)dump.size);
    }
    catch (const std::exception &e)
    {
      if (file)
        fclose(file);
      if (!path.empty())
        unlink(path.c_str());
      result.error = e.what();
      log_message("[dbg] dump failed: %s", e.what());
    }

    return result;
  }

  Stop on_stop(int status, bool want_stop)
  {
    const int sig = WSTOPSIG(status);

    struct ptrace_lwpinfo info;
    lwp_info(info);

    const lwpid_t lwp = info.pl_lwpid > 0 ? info.pl_lwpid : S.pid;
    const std::string name = printable(info.pl_tdname, sizeof(info.pl_tdname));

    const lwpid_t late = S.late_step;
    if (!late)
      return classify_stop(sig, info, lwp, name, want_stop);

    const bool report = S.late_report;
    finish_late_step();

    if (lwp == late && step_completed(status))
    {
      if (!report)
      {
        enter_stopped(late, owed_signal(late), 0);
        return Stop::Pass;
      }

      stepped_past(late);

      const int owed = owed_signal(late);
      enter_stopped(late, owed, owed ? 0 : skip_at(late));
      push_event(step_event(late, 1, "STEPPED"));
      return Stop::Report;
    }

    if (!report)
      return classify_stop(sig, info, lwp, name, want_stop);

    if (sig == SIGSTOP && S.pending_sigstop)
    {
      S.pending_sigstop = false;

      const int owed = owed_signal(late);
      enter_stopped(late, owed, owed ? 0 : skip_at(late));
    }
    else
    {
      classify_stop(sig, info, lwp, name, want_stop);

      if (!owed_signal(late))
        set_skip(late, skip_at(late));
    }

    push_event(step_event(late, 0, "BLOCKED"));
    return Stop::Report;
  }

  Stop classify_stop(int sig, const struct ptrace_lwpinfo &info, lwpid_t lwp,
                     const std::string &name, bool want_stop)
  {
    if (sig == SIGSTOP && S.pending_sigstop)
    {
      S.pending_sigstop = false;
      enter_stopped(lwp, 0, 0);
      return want_stop ? Stop::Report : Stop::Pass;
    }

    struct reg r;
    const bool have_regs = read_regs(lwp, r);

    if (sig == SIGTRAP && have_regs)
    {
      const int handled = on_trap(lwp, name, info, r);
      if (handled >= 0)
        return (Stop)handled;
    }

    if (have_regs)
    {
      const int handled = on_guard_fault(sig, info, lwp, name, r, want_stop);
      if (handled >= 0)
        return (Stop)handled;
    }

    if (fatal_signal(sig))
    {
      json ev = make_event("EXCEPTION", lwp, name, have_regs ? &r : nullptr);
      ev["SIGNAL"] = sig;

      if (info.pl_flags & PL_FLAG_SI)
      {
        ev["CODE"] = info.pl_siginfo.si_code;
        ev["FAULT_ADDRESS"] =
            to_hex((uint64_t)(uintptr_t)info.pl_siginfo.si_addr);
      }

      enter_stopped(lwp, sig, 0);

      if (g_dump_on_crash && S.crash_dumps < MAX_CRASH_DUMPS)
      {
        S.crash_dumps++;
        const DumpResult dump = save_dump(false);
        if (dump.error.empty())
          ev["DUMP"] = dump.path;
        else
          ev["DUMP_ERROR"] = dump.error;
      }

      push_event(ev);
      return Stop::Report;
    }

    if (sig == SIGTRAP || sig == SIGSTOP)
    {
      json ev = make_event(sig == SIGSTOP ? "STOPPED" : "SIGNAL", lwp, name,
                           have_regs ? &r : nullptr);
      ev["SIGNAL"] = sig;
      push_event(ev);

      enter_stopped(lwp, 0, 0);
      return Stop::Report;
    }

    enter_stopped(lwp, sig, 0);
    return Stop::Pass;
  }

  bool interrupt(bool &ours)
  {
    ours = false;

    if (state() == RunState::Stopped)
      return true;

    if (state() != RunState::Running)
      return false;

    for (;;)
    {
      if (!S.pending_sigstop)
      {
        if (kill(S.pid, SIGSTOP))
          return false;

        S.pending_sigstop = true;
      }

      int status = 0;
      const Wait w = wait_event(status, STOP_TIMEOUT_MS);

      if (w == Wait::Exited)
      {
        on_exit(status);
        return false;
      }

      if (w != Wait::Stopped)
        return false;

      const bool was_ours = WSTOPSIG(status) == SIGSTOP && S.pending_sigstop &&
                            !(S.late_step && S.late_report);

      if (on_stop(status, true) == Stop::Report)
      {
        ours = was_ours;
        return true;
      }

      resume_process(-1);

      if (state() == RunState::Stopped)
        return true;

      if (state() == RunState::Detached)
        return false;
    }
  }

  template <typename F>
  bool with_stopped(F &&f)
  {
    bool resume = false;
    g_stop_failure.clear();

    if (state() == RunState::Running)
    {
      bool ours = false;

      if (!interrupt(ours))
      {
        g_stop_failure = state() == RunState::Detached
                             ? "the process exited"
                             : "the process did not stop within " +
                                   std::to_string(STOP_TIMEOUT_MS / 1000) +
                                   " s (it may be exiting)";
        return false;
      }

      resume = ours;
    }

    if (state() != RunState::Stopped)
    {
      g_stop_failure = state() == RunState::Detached
                           ? "the process exited"
                           : "the process is not stopped";
      return false;
    }

    const bool ok = f();

    if (resume && state() == RunState::Stopped)
    {
      const int error = errno;
      resume_process(-1);
      errno = error;
    }

    return ok;
  }

  bool set_armed(uintptr_t address, bool armed, bool remember)
  {
    auto apply = [&]()
    {
      MutexLock lock(bp_mutex);
      Breakpoint *bp = find_bp(address);
      return bp && (armed ? arm(*bp) : disarm(*bp, remember));
    };

    if (apply())
      return true;

    if (state() != RunState::Running)
      return false;

    return with_stopped(apply);
  }

  void poll_target()
  {
    int status = 0;
    const pid_t r = waitpid(S.pid, &status, WNOHANG);

    if (r == 0)
      return;

    if (r < 0)
    {
      if (errno == ECHILD)
        on_exit(-1);

      return;
    }

    if (!WIFSTOPPED(status))
      on_exit(status);
    else if (on_stop(status, false) == Stop::Pass)
      resume_process(-1);
  }

  void *pump(void *arg)
  {
    const uint32_t generation = (uint32_t)(uintptr_t)arg;
    unsigned idle = 0;

    while (!unloaded && g_generation.load() == generation)
    {
      usleep(2000);

      const RunState now = state();
      if (now == RunState::Detached)
        continue;

      if (now == RunState::Stopped && ++idle % 100)
        continue;

      if (!target_lock_acquire(10))
        continue;

      try
      {
        if (g_generation.load() == generation &&
            state() != RunState::Detached)
          poll_target();
      }
      catch (...)
      {
      }

      target_lock_release();
    }

    return nullptr;
  }

  void start_pump()
  {
    const uint32_t generation = ++g_generation;

    pthread_t thread;
    if (pthread_create(&thread, nullptr, pump,
                       (void *)(uintptr_t)generation) == 0)
      pthread_detach(thread);
    else
      log_message("[dbg] could not start the event pump (errno %d)", errno);
  }

  void begin_session(pid_t pid)
  {
    S.pid = pid;
    g_pid = pid;

    enter_stopped(reporting_thread(), 0, 0);
    start_pump();
  }

  bool attach_to(pid_t pid, std::string &error, bool &fresh)
  {
    fresh = false;

    if (state() != RunState::Detached)
    {
      if (S.pid == pid)
        return true;

      dbg::shutdown();
    }

    if (!adopt_suspended(pid) && pt_attach(pid))
    {
      error = "ptrace attach to " + std::to_string(pid) + " failed (errno " +
              std::to_string(errno) + ")";
      return false;
    }

    clear_bps();
    S = Session{};
    begin_session(pid);
    fresh = true;

    push_event({{"TYPE", "ATTACHED"}, {"PID", pid}});
    log_message("[dbg] attached to %d", pid);
    return true;
  }

  bool detach_session(bool keep_config)
  {
    if (state() == RunState::Detached)
      return false;

    const pid_t pid = S.pid;

    if (state() == RunState::Running)
    {
      bool ours = false;
      interrupt(ours);

      if (state() == RunState::Detached)
        return false;
    }

    unpatch_all();

    if (state() == RunState::Stopped)
    {
      sync_watchpoints(false);

      for (lwpid_t t : S.user_suspended)
        xptrace(PT_RESUME, t, nullptr, 0);
    }

    const bool pending = S.pending_sigstop;

    if (pt_detach(pid, 0))
      log_message("[dbg] detach from %d failed (errno %d)", pid, errno);

    if (pending)
      kill(pid, SIGCONT);

    end_session(keep_config);

    if (!keep_config)
    {
      push_event({{"TYPE", "DETACHED"}, {"PID", pid}});
      log_message("[dbg] detached from %d", pid);
    }

    return true;
  }

  void reattach(pid_t pid, bool run)
  {
    if (pt_attach(pid))
    {
      log_message("[dbg] could not re-attach to %d (errno %d)", pid, errno);

      end_session(false);
      push_event({{"TYPE", "DETACHED"},
                  {"PID", pid},
                  {"REASON", "re-attach failed"}});
      return;
    }

    begin_session(pid);

    patch_all();
    sync_watchpoints(true);

    if (run)
      resume_process(0);
    else
      push_event({{"TYPE", "STOPPED"},
                  {"PID", pid},
                  {"THREAD", S.stop_lwp},
                  {"REASON", "REATTACHED"}});
  }

  json status_json()
  {
    json out;
    out["ATTACHED"] = state() != RunState::Detached;
    out["PID"] = S.pid;
    out["STATE"] = state_name(state());

    if (state() == RunState::Stopped)
    {
      out["THREAD"] = S.stop_lwp;
      out["SIGNAL"] = S.deliver_signal;

      struct reg r;
      if (S.stop_lwp > 0 && read_regs(S.stop_lwp, r))
        out["PC"] = to_hex((uint64_t)r.r_rip);
    }

    {
      MutexLock lock(bp_mutex);
      out["BREAKPOINTS"] = shown_bps();
    }

    out["WATCHPOINTS"] = watch_count();
    out["CRASH_DUMPS"] = g_dump_on_crash.load();

    {
      MutexLock lock(event_mutex);
      out["LAST_EVENT"] = g_event_seq;
    }

    return out;
  }

  json bp_json(const Breakpoint &bp)
  {
    json out = {{"ID", bp.id},
                {"ADDRESS", to_hex(bp.address)},
                {"ENABLED", bp.enabled},
                {"ARMED", bp.armed},
                {"ORIGINAL", to_hex(bp.original)},
                {"MODE", mode_name(bp.mode)},
                {"HITS", bp.hits}};

    if (!bp.condition.empty())
      out["CONDITION"] = bp.condition;
    if (bp.thread)
      out["THREAD"] = bp.thread;
    if (bp.skip)
      out["SKIP"] = bp.skip;
    return out;
  }

  json bp_snapshot(int id)
  {
    MutexLock lock(bp_mutex);
    const Breakpoint *bp = find_bp_id(id);
    return bp ? bp_json(*bp) : json{{"ID", id}};
  }

  json wp_json(int index)
  {
    const Watchpoint &w = S.watch[index];

    return {{"INDEX", index},
            {"USED", w.used},
            {"ADDRESS", to_hex(w.address)},
            {"LENGTH", w.length},
            {"ACCESS", access_name(w.access)},
            {"MODE", mode_name(w.mode)},
            {"METHOD", w.guard ? "page" : "hardware"},
            {"HITS", w.hits}};
  }

  bool attach_target(bool keep_stopped)
  {
    const pid_t pid = target_pid();

    if (pid <= 0)
    {
      send_error_response(INVALID_ARGS, "cannot debug the kernel");
      return false;
    }

    if (!has_target_selector() && (get_running_app_tid() == SHELLUI_TID ||
                                   pid == find_pid_by_exec("SceShellUI")))
    {
      send_error_response(NO_OPEN_APP,
                          "no game is running (the home screen's UI is only "
                          "debugged when named: pid= or exec=SceShellUI)");
      return false;
    }

    if (pid == getpid())
    {
      send_error_response(INVALID_ARGS, "the payload cannot debug itself");
      return false;
    }

    std::string error;
    bool fresh = false;

    if (!attach_to(pid, error, fresh))
    {
      send_error_response(OPERATION_FAILED, error);
      return false;
    }

    if (fresh)
    {
      if (!keep_stopped)
        resume_process(0);

      return true;
    }

    if (keep_stopped && state() == RunState::Running && !dbg::stop(pid))
    {
      send_error_response(OPERATION_FAILED,
                          state() == RunState::Detached
                              ? "the process exited"
                              : "the process did not stop in time");
      return false;
    }

    return true;
  }

  bool require_attached(bool keep_stopped = false)
  {
    g_stop_failure.clear();

    if (state() != RunState::Detached)
      return true;

    return attach_target(keep_stopped);
  }

  lwpid_t thread_param()
  {
    uint64_t value = 0;

    if (param_number("thread", value) && value > 0)
      return (lwpid_t)value;

    return any_thread();
  }

  std::string errno_detail(const char *what, lwpid_t lwp = 0)
  {
    const int error = errno;

    std::string why;
    why.swap(g_stop_failure);
    if (!why.empty())
      return std::string(what) + ": " + why;

    if (state() != RunState::Detached)
      poll_target();

    if (state() == RunState::Detached)
      return std::string(what) + ": the process exited";

    if (lwp > 0)
    {
      const std::vector<lwpid_t> list = lwp_list(S.pid);
      if (!list.empty() &&
          std::find(list.begin(), list.end(), lwp) == list.end())
        return std::string(what) + ": thread " + std::to_string(lwp) +
               " is not in the process any more";
    }

    if (error)
      return std::string(what) + " (errno " + std::to_string(error) + ": " +
             strerror(error) + ")";

    return std::string(what) +
           " (the kernel gave no reason; the process may be exiting)";
  }

  std::string register_hex(const uint8_t *p, size_t n)
  {
    static const char digits[] = "0123456789ABCDEF";
    std::string s = "0x";

    for (size_t i = n; i-- > 0;)
    {
      s += digits[p[i] >> 4];
      s += digits[p[i] & 15];
    }

    return s;
  }

  std::string bytes_hex(const uint8_t *p, size_t n)
  {
    static const char digits[] = "0123456789ABCDEF";
    std::string s;

    for (size_t i = 0; i < n; i++)
    {
      s += digits[p[i] >> 4];
      s += digits[p[i] & 15];
    }

    return s;
  }

  constexpr size_t FPU_AREA = 832, FPU_LEGACY = 512;
  constexpr size_t ST_AT = 32, XMM_AT = 160, STATE_AT = 512, YMM_AT = 576;
  constexpr int XMM_COUNT = 16, ST_COUNT = 8;
  constexpr uint32_t MXCSR_VALID = 0xFFFF;
  constexpr uint64_t USER_END = 0x800000000000ull;

#ifdef __PROSPERO__
  constexpr uint64_t THREAD_PCB = 0x3F8;
#else
  constexpr uint64_t THREAD_PCB = 0x388;
#endif
  constexpr uint64_t PCB_FSBASE = 0x40;

  struct alignas(64) FpuArea
  {
    uint8_t bytes[1024] = {};
    bool wide = false;
  };

  bool kernel_pointer(uint64_t value) { return value >> 48 == 0xFFFF; }

  uint64_t thread_pcb(lwpid_t lwp)
  {
    const uint64_t thread = kernel_get_proc_thread(S.pid, lwp);
    uint64_t pcb = 0;

    if (!kernel_pointer(thread) || kernel_copyout(thread + THREAD_PCB, &pcb, sizeof(pcb)))
      return 0;

    return kernel_pointer(pcb) ? pcb : 0;
  }

#ifdef __PROSPERO__
  constexpr uint64_t PCB_SAVE = 0x148;

  uint64_t saved_fpu(lwpid_t lwp, const uint8_t *known, uint8_t (&saved)[FPU_AREA])
  {
    const uint64_t pcb = thread_pcb(lwp);
    uint64_t at = 0;

    if (!pcb || kernel_copyout(pcb + PCB_SAVE, &at, sizeof(at)) || !kernel_pointer(at) ||
        kernel_copyout(at, saved, sizeof(saved)))
      return 0;

    const bool same = !memcmp(saved, known, 5) && !memcmp(saved + 24, known + 24, 4) &&
                      !memcmp(saved + ST_AT, known + ST_AT, XMM_AT + XMM_COUNT * 16 - ST_AT);
    return same ? at : 0;
  }
#endif

  bool read_fpu(lwpid_t lwp, FpuArea &area)
  {
    if (xptrace(PT_GETFPREGS, lwp, area.bytes, 0))
      return false;

#ifdef __PROSPERO__
    uint8_t saved[FPU_AREA];
    if (saved_fpu(lwp, area.bytes, saved))
    {
      memcpy(area.bytes + STATE_AT, saved + STATE_AT, FPU_AREA - STATE_AT);
      area.wide = true;
    }
#else
    area.wide = true;
#endif

    if (area.wide && !(area.bytes[STATE_AT] & 4))
      memset(area.bytes + YMM_AT, 0, FPU_AREA - YMM_AT);

    return true;
  }

  bool write_fpu(lwpid_t lwp, const FpuArea &before, FpuArea &area, bool uppers)
  {
    uint32_t mxcsr;
    memcpy(&mxcsr, area.bytes + 24, 4);
    mxcsr &= MXCSR_VALID;
    memcpy(area.bytes + 24, &mxcsr, 4);

    memcpy(area.bytes + STATE_AT, before.bytes + STATE_AT, YMM_AT - STATE_AT);
    area.bytes[STATE_AT] |= uppers ? 7 : 3;

    if (xptrace(PT_SETFPREGS, lwp, area.bytes, 0))
      return false;

#ifdef __PROSPERO__
    if (uppers)
    {
      FpuArea now;
      uint8_t saved[FPU_AREA];

      if (xptrace(PT_GETFPREGS, lwp, now.bytes, 0))
        return false;

      const uint64_t at = saved_fpu(lwp, now.bytes, saved);
      const uint8_t state = (uint8_t)(saved[STATE_AT] | 7);

      if (!at || kernel_copyin(area.bytes + YMM_AT, at + YMM_AT, FPU_AREA - YMM_AT) ||
          kernel_copyin(&state, at + STATE_AT, 1))
      {
        errno = ENOTSUP;
        return false;
      }
    }
#endif

    return true;
  }

  bool register_bytes(const std::string &name, uint8_t *out, size_t len, bool &given)
  {
    const std::string text = param(name);
    given = !text.empty();
    if (!given)
      return true;

    std::string digits = text.compare(0, 2, "0x") && text.compare(0, 2, "0X") ? text : text.substr(2);
    std::vector<uint8_t> bytes;

    if (digits.size() % 2)
      digits.insert(digits.begin(), '0');
    if (!decode_hex(digits, bytes) || bytes.size() > len)
      return false;

    memset(out, 0, len);
    std::reverse_copy(bytes.begin(), bytes.end(), out);
    return true;
  }

  bool raw_param(uint8_t *out, size_t least, size_t most, size_t &len)
  {
    std::vector<uint8_t> bytes;
    len = 0;

    if (!has_param("raw_data"))
      return true;
    if (!decode_hex(param("raw_data"), bytes) || bytes.size() < least)
      return false;

    len = std::min(bytes.size(), most);
    memcpy(out, bytes.data(), len);
    return true;
  }

  bool thread_has_tls(uint64_t base)
  {
    uint64_t self = 0;
    return base && base < USER_END &&
           proc_read_checked(S.pid, base, reinterpret_cast<uint8_t *>(&self), sizeof(self), false) &&
           self == base;
  }

  bool read_segments(lwpid_t lwp, uint64_t (&base)[2], uint64_t &pcb)
  {
    pcb = thread_pcb(lwp);
    if (pcb && kernel_copyout(pcb + PCB_FSBASE, base, sizeof(base)) == 0 && thread_has_tls(base[0]))
      return true;

    errno = ENOTSUP;
    return false;
  }
}

namespace dbg
{
  bool attached() { return state() != RunState::Detached; }

  pid_t attached_pid() { return g_pid.load(); }

  bool is_attached_to(pid_t pid)
  {
    return pid > 0 && attached() && g_pid.load() == pid;
  }

  void mask_breakpoints(pid_t pid, uintptr_t addr, uint8_t *buf, size_t len)
  {
    if (!buf || !len || g_pid.load() != pid)
      return;

    MutexLock lock(bp_mutex);

    for (const auto &bp : g_bps)
      if (bp.armed && bp.address >= addr && bp.address - addr < len)
        buf[bp.address - addr] = bp.original;
  }

  void adopt_write(pid_t pid, uintptr_t addr, uint8_t *buf, size_t len)
  {
    if (!buf || !len || g_pid.load() != pid)
      return;

    MutexLock lock(bp_mutex);

    for (auto &bp : g_bps)
      if (bp.armed && bp.address >= addr && bp.address - addr < len)
      {
        bp.original = buf[bp.address - addr];
        buf[bp.address - addr] = INT3;
      }
  }

  int borrow(pid_t pid)
  {
    if (!is_attached_to(pid))
      return 0;

    if (S.borrow_depth > 0)
    {
      S.borrow_depth++;
      return 1;
    }

    bool resume = false;

    if (state() == RunState::Running)
    {
      bool ours = false;
      if (!interrupt(ours))
        return state() == RunState::Detached ? 0 : -1;

      resume = ours;
    }

    if (state() != RunState::Stopped)
      return -1;

    unpatch_all();
    sync_watchpoints(false);

    S.borrow_depth = 1;
    S.borrow_resume = resume;
    return 1;
  }

  void give_back(pid_t pid)
  {
    if (!is_attached_to(pid) || S.borrow_depth == 0)
      return;

    if (--S.borrow_depth > 0)
      return;

    if (kill(pid, 0) && errno == ESRCH)
    {
      on_exit(-1);
      return;
    }

    patch_all();
    sync_watchpoints(true);

    if (S.borrow_resume)
      resume_process(-1);

    S.borrow_resume = false;
  }

  Yield::Yield(pid_t target) : pid(target)
  {
    if (!is_attached_to(target))
      return;

    was_running = state() == RunState::Running;
    yielded = detach_session(true);
  }

  Yield::~Yield()
  {
    if (!yielded)
      return;

    try
    {
      reattach(pid, was_running);
    }
    catch (...)
    {
    }
  }

  bool stop(pid_t pid)
  {
    if (!is_attached_to(pid))
      return false;

    if (state() == RunState::Stopped)
      return true;

    bool ours = false;
    if (!interrupt(ours))
      return false;

    if (ours)
      push_event({{"TYPE", "STOPPED"},
                  {"PID", S.pid},
                  {"THREAD", S.stop_lwp},
                  {"REASON", "USER"}});

    return true;
  }

  bool resume(pid_t pid)
  {
    if (!is_attached_to(pid))
      return false;

    if (state() == RunState::Running)
      return true;

    cancel_goal();
    return resume_process(-1);
  }

  bool thread_spots(pid_t pid, std::vector<ThreadSpot> &spots)
  {
    spots.clear();

    const std::vector<lwpid_t> list = lwp_list(pid);
    if (list.empty())
      return false;

    for (lwpid_t lwp : list)
    {
      struct reg r;
      if (!read_regs(lwp, r))
        return false;

      spots.push_back({(uintptr_t)r.r_rip, (uintptr_t)r.r_rsp});
    }

    return true;
  }

  void shutdown() { detach_session(false); }
}

namespace cmds
{
  namespace debugger
  {
    void attach()
    {
      if (!attach_target(param_bool("stop", false)))
        return;

      send_response(status_json());
    }

    void detach()
    {
      dbg::shutdown();
      send_response(status_json());
    }

    void status() { send_response(status_json()); }

    void events()
    {
      uint64_t after = 0, wait_ms = 0, max = 64;
      param_number("after", after);
      param_number("wait", wait_ms);
      param_number("max", max);

      wait_ms = std::min(wait_ms, EVENT_WAIT_MAX_MS);
      max = std::max<uint64_t>(1, std::min<uint64_t>(max, MAX_EVENTS));

      json list = json::array();
      uint64_t oldest = 0;

      for (uint64_t waited = 0;; waited += 10)
      {
        {
          MutexLock lock(event_mutex);
          const uint64_t seq = g_event_seq;
          oldest = g_events.empty() ? seq + 1
                                    : g_events.front().at("ID").get<uint64_t>();

          if (after > seq)
            after = 0;

          for (const auto &ev : g_events)
          {
            if (ev.at("ID").get<uint64_t>() <= after)
              continue;

            list.push_back(ev);
            if (list.size() >= max)
              break;
          }
        }

        if (!list.empty() || waited >= wait_ms || unloaded)
          break;

        usleep(10000);
      }

      json out;
      out["EVENTS"] = list;
      out["NEXT"] = list.empty() ? after : list.back().at("ID").get<uint64_t>();
      out["OLDEST"] = oldest;
      out["MISSED"] = after + 1 < oldest && after != 0;
      out["STATE"] = state_name(state());
      out["PID"] = g_pid.load();

      send_response(out);
    }

    void stop()
    {
      if (!require_attached(true))
        return;

      if (!dbg::stop(S.pid))
        return send_error_response(OPERATION_FAILED,
                                   state() == RunState::Detached
                                       ? "the process exited"
                                       : "the process did not stop in time");

      json out = status_json();

      struct reg r;
      if (S.stop_lwp > 0 && read_regs(S.stop_lwp, r))
        out["REGS"] = regs_json(r);

      send_response(out);
    }

    void resume()
    {
      if (!require_attached())
        return;

      int64_t sig = -1;
      param_signed("signal", sig);

      if (sig > 127)
        return send_error_response(INVALID_ARGS,
                                   "signal= must be 0-127 (or -1 for whatever the stop owes), got " +
                                       std::to_string(sig));

      if (state() == RunState::Stopped)
        cancel_goal();

      if (state() == RunState::Stopped && !resume_process((int)sig))
        return send_error_response(OPERATION_FAILED,
                                   errno_detail("PT_CONTINUE failed"));

      send_response(status_json());
    }

    static bool follows_call(uint64_t address)
    {
      uint8_t code[7] = {};
      if (address < sizeof(code) ||
          proc_read_checked(S.pid, (uintptr_t)address - sizeof(code), code, sizeof(code), false) != sizeof(code))
        return false;
      dbg::mask_breakpoints(S.pid, (uintptr_t)address - sizeof(code), code, sizeof(code));

      if (code[2] == 0xE8)
        return true;
      for (size_t i = 0; i + 1 < sizeof(code); i++)
        if (code[i] == 0xFF && ((code[i + 1] >> 3) & 7) == 2)
          return true;
      return false;
    }

    static bool return_slot(const struct reg &r, const uint8_t *code, uint64_t &slot, uint64_t &target)
    {
      const uint64_t sp = (uint64_t)r.r_rsp, frame = (uint64_t)r.r_rbp + 8;
      const bool at_return = code[0] == 0xC3 || code[0] == 0xC2 || (code[0] == 0xF3 && code[1] == 0xC3);
      const bool at_entry = code[0] == 0x55;
      const bool frame_pushed = (code[0] == 0x48 && code[1] == 0x89 && code[2] == 0xE5) ||
                                (code[0] == 0x48 && code[1] == 0x8B && code[2] == 0xEC) ||
                                (code[0] == 0x5D && code[1] == 0xC3);

      for (const uint64_t at : {at_return || at_entry ? sp : frame_pushed ? sp + 8 : frame, frame})
        if (!(at & 7) &&
            proc_read_checked(S.pid, (uintptr_t)at, reinterpret_cast<uint8_t *>(&target), sizeof(target), false) == sizeof(target) &&
            follows_call(target))
        {
          slot = at;
          return true;
        }

      return false;
    }

    static void run_to_goal(lwpid_t lwp, uint64_t target, uint64_t min_sp)
    {
      bool planted = false, armed = false;
      {
        MutexLock lock(bp_mutex);
        Breakpoint *bp = find_bp((uintptr_t)target);

        if (!bp)
        {
          Breakpoint hidden;
          hidden.id = HIDDEN_BP;
          hidden.address = (uintptr_t)target;
          g_bps.push_back(hidden);
          bp = &g_bps.back();
          planted = true;
        }

        armed = planted ? arm(*bp) : bp->armed;
        if (planted && !armed)
          erase_bp(HIDDEN_BP);
      }

      if (!armed)
        return send_error_response(OPERATION_FAILED,
                                   planted ? "could not plant int3 at " + to_hex(target)
                                           : "the disabled breakpoint at " + to_hex(target) +
                                                 " is where this step ends; enable or remove it first");

      uint64_t wait_ms = STEP_WAIT_MS;
      param_number("wait", wait_ms);
      const uint64_t end = monotonic_ms() + std::min(wait_ms, STEP_WAIT_MAX_MS);

      S.goal = {(uintptr_t)target, lwp, min_sp};

      if (!resume_process(-1))
      {
        const std::string why = errno_detail("PT_CONTINUE failed");
        cancel_goal();
        return send_error_response(OPERATION_FAILED, why);
      }

      while (state() == RunState::Running && monotonic_ms() < end && !unloaded)
      {
        poll_target();
        if (state() == RunState::Running)
          usleep(500);
      }

      if (state() == RunState::Detached)
        return send_response({{"OUTCOME", "EXITED"}, {"STEPS", 0}});

      if (state() == RunState::Running)
        return send_response({{"TYPE", "STEP"},
                              {"PID", S.pid},
                              {"THREAD", lwp},
                              {"STEPS", 0},
                              {"OUTCOME", "RUNNING"},
                              {"TARGET", to_hex(target)}});

      const bool reached = !S.goal.address;
      cancel_goal();
      send_response(step_event(lwp, reached ? 1 : 0, reached ? "STEPPED" : "INTERRUPTED"));
    }

    static bool step_far(lwpid_t lwp, bool out)
    {
      struct reg r;
      if (!read_regs(lwp, r))
      {
        send_error_response(OPERATION_FAILED, errno_detail("could not read registers", lwp));
        return true;
      }

      const uintptr_t pc = (uintptr_t)r.r_rip;
      uint8_t code[32] = {};
      if (!proc_read_checked(S.pid, pc, code, 16, true))
      {
        send_error_response(OPERATION_FAILED, "no code to read at " + to_hex(pc));
        return true;
      }
      dbg::mask_breakpoints(S.pid, pc, code, 16);

      if (out)
      {
        uint64_t slot = 0, target = 0;
        if (return_slot(r, code, slot, target))
          run_to_goal(lwp, target, slot + 8);
        else
          send_error_response(OPERATION_FAILED,
                              "no caller found: this code keeps no frame pointer here");
        return true;
      }

      hde64s hs;
      const unsigned length = hde64_disasm(code, &hs);
      const bool call = hs.opcode == 0xE8 || (hs.opcode == 0xFF && (hs.modrm_reg == 2 || hs.modrm_reg == 3));
      const bool repeats = hs.p_rep && hs.opcode >= 0xA4 && hs.opcode <= 0xAF;

      if (!length || (hs.flags & F_ERROR) || (!call && !repeats))
        return false;

      run_to_goal(lwp, pc + length, (uint64_t)r.r_rsp);
      return true;
    }

    void step()
    {
      if (!require_attached(true))
        return;

      if (state() != RunState::Stopped)
        return send_error_response(NOT_STOPPED,
                                   std::string("the process is ") + state_name(state()) +
                                       "; stop it (debug_stop) before stepping");

      const lwpid_t lwp = thread_param();

      uint64_t count = 1;
      param_number("count", count);
      count = std::max<uint64_t>(1, std::min(count, MAX_STEPS));

      const std::string how = to_lower(param_text("mode"));
      if (!how.empty() && how != "into" && how != "over" && how != "out")
        return send_error_response(INVALID_ARGS, "mode must be into, over or out");

      cancel_goal();

      if (how == "over" || how == "out")
      {
        if (step_far(lwp, how == "out"))
          return;
        count = 1;
      }

      uint64_t done = 0;
      const char *outcome = "STEPPED";
      bool completed = true;

      for (; done < count; done++)
      {
        struct reg r;
        if (!read_regs(lwp, r))
          return send_error_response(
              OPERATION_FAILED, errno_detail("could not read registers", lwp));

        const uintptr_t pc = (uintptr_t)r.r_rip;

        int status = 0;
        const Wait w = (armed_bp_at(pc) || execute_watchpoint_at(pc) >= 0)
                           ? step_over(lwp, pc, status, true)
                           : step_thread(lwp, status, true);

        if (w == Wait::Exited)
        {
          on_exit(status);
          return send_response({{"OUTCOME", "EXITED"}, {"STEPS", done}});
        }

        if (w == Wait::Timeout)
        {
          set_state(RunState::Running);

          return send_error_response(
              OPERATION_FAILED,
              "the step did not finish and the process did not stop within " +
                  std::to_string((STEP_TIMEOUT_MS + STOP_TIMEOUT_MS) / 1000) +
                  " s" +
                  (done ? " (after " + std::to_string(done) + " steps)" : "") +
                  "; it runs until it stops, which ends the step with a STEP "
                  "event");
        }

        if (w == Wait::Interrupted)
        {
          outcome = "BLOCKED";
          completed = false;
          break;
        }

        if (w != Wait::Stopped)
          return send_error_response(OPERATION_FAILED,
                                     errno_detail("PT_STEP failed", lwp));

        if (!step_completed(status))
        {
          const bool guarded = memory_fault(WSTOPSIG(status)) && !S.guards.empty();

          if (on_stop(status, true) == Stop::Pass && guarded && state() == RunState::Stopped)
            continue;

          outcome = "INTERRUPTED";
          completed = false;
          break;
        }

        stepped_past(lwp);
      }

      if (state() == RunState::Stopped)
      {
        const int owed = owed_signal(lwp);
        const uintptr_t skip = owed ? 0 : skip_at(lwp);

        if (completed && lwp != S.stop_lwp)
          enter_stopped(lwp, owed, skip);
        else if (!owed)
          set_skip(lwp, skip);
      }

      json ev = step_event(lwp, done, outcome);
      push_event(ev);

      send_response(ev);
    }

    void threads()
    {
      if (!require_attached())
        return;

      json list = json::array();

      const bool ok = with_stopped(
          [&]()
          {
            const std::vector<thread_entry> info = get_thread_list(S.pid);

            for (lwpid_t lwp : lwp_list(S.pid))
            {
              json t;
              t["ID"] = lwp;
              t["SUSPENDED"] = user_suspended(lwp);
              t["STOP_THREAD"] = lwp == S.stop_lwp;

              for (const auto &e : info)
                if (e.tid == lwp)
                {
                  t["NAME"] = e.name;
                  t["PRIORITY"] = e.priority;
                  t["WAIT"] = e.wait_channel;
                  t["RUNTIME_US"] = e.runtime_us;
                }

              struct reg r;
              if (read_regs(lwp, r))
              {
                t["PC"] = to_hex((uint64_t)r.r_rip);
                t["SP"] = to_hex((uint64_t)r.r_rsp);
              }

              list.push_back(t);
            }

            return true;
          });

      if (!ok)
        return send_error_response(OPERATION_FAILED,
                                   "could not stop the process to list "
                                   "its threads");

      send_response({{"PID", S.pid}, {"COUNT", list.size()}, {"THREADS", list}});
    }

    static void set_thread_suspended(bool suspend)
    {
      if (!require_attached())
        return;

      uint64_t value = 0;
      if (!param_number("thread", value) || !value)
        return send_error_response(INVALID_ARGS, "thread= is required");

      const lwpid_t lwp = (lwpid_t)value;

      const bool ok = with_stopped(
          [&]()
          {
            if (xptrace(suspend ? PT_SUSPEND : PT_RESUME, lwp, nullptr, 0))
              return false;

            auto &list = S.user_suspended;
            list.erase(std::remove(list.begin(), list.end(), lwp), list.end());

            if (suspend)
              list.push_back(lwp);

            return true;
          });

      if (!ok)
        return send_error_response(
            OPERATION_FAILED,
            errno_detail(suspend ? "PT_SUSPEND failed" : "PT_RESUME failed",
                         lwp));

      send_response({{"THREAD", lwp}, {"SUSPENDED", suspend}});
    }

    void suspend_thread() { set_thread_suspended(true); }

    void resume_thread() { set_thread_suspended(false); }

    void get_regs()
    {
      if (!require_attached())
        return;

      const lwpid_t lwp = thread_param();
      struct reg r;

      if (!with_stopped([&]()
                        { return read_regs(lwp, r); }))
        return send_error_response(OPERATION_FAILED,
                                   errno_detail("PT_GETREGS failed", lwp));

      json out = {{"THREAD", lwp}, {"REGS", regs_json(r)}};
      if (param_bool("raw", false))
        out["RAW"] = bytes_hex(reinterpret_cast<const uint8_t *>(&r), sizeof(r));

      send_response(out);
    }

    void set_regs()
    {
      if (!require_attached())
        return;

      const lwpid_t lwp = thread_param();

      std::vector<std::pair<size_t, uint64_t>> changes;

      for (const auto &g : GPRS)
      {
        const std::string text = param(g.name);
        if (text.empty())
          continue;

        uint64_t value = 0;
        if (!parse_u64(text, value, 0))
          return send_error_response(INVALID_ARGS,
                                     std::string(g.name) + "= must be a number (decimal, or hex "
                                                           "with 0x), got \"" +
                                         text.substr(0, 32) + "\"");

        changes.push_back({g.offset, value});
      }

      struct reg given = {}, r;
      size_t raw_len = 0;
      if (!raw_param(reinterpret_cast<uint8_t *>(&given), sizeof(given), sizeof(given), raw_len))
        return send_error_response(INVALID_ARGS, "raw_data= must be " + std::to_string(sizeof(given)) +
                                                     " bytes of hex");

      if (raw_len)
        for (const auto &g : GPRS)
          changes.push_back({g.offset, reg_get(given, g.offset)});

      const bool ok = with_stopped(
          [&]()
          {
            if (!read_regs(lwp, r))
              return false;

            for (const auto &[offset, value] : changes)
              reg_set(r, offset, value);

            return changes.empty() || write_regs(lwp, r);
          });

      if (!ok)
        return send_error_response(OPERATION_FAILED,
                                   errno_detail("PT_SETREGS failed", lwp));

      send_response({{"THREAD", lwp},
                     {"CHANGED", (int)changes.size()},
                     {"REGS", regs_json(r)}});
    }

    static json fpu_json(lwpid_t lwp, const FpuArea &area)
    {
      const uint8_t *fx = area.bytes;
      uint16_t fcw, fsw;
      uint32_t mxcsr;
      memcpy(&fcw, fx + 0, 2);
      memcpy(&fsw, fx + 2, 2);
      memcpy(&mxcsr, fx + 24, 4);

      json out;
      out["THREAD"] = lwp;
      out["FCW"] = to_hex(fcw);
      out["FSW"] = to_hex(fsw);
      out["FTW"] = to_hex(fx[4]);
      out["MXCSR"] = to_hex(mxcsr);

      json st = json::array(), xmm = json::array(), ymm = json::array();

      for (int i = 0; i < ST_COUNT; i++)
        st.push_back(register_hex(fx + ST_AT + i * 16, 10));

      for (int i = 0; i < XMM_COUNT; i++)
      {
        xmm.push_back(register_hex(fx + XMM_AT + i * 16, 16));
        if (area.wide)
          ymm.push_back(register_hex(fx + YMM_AT + i * 16, 16));
      }

      out["ST"] = st;
      out["XMM"] = xmm;
      if (area.wide)
        out["YMM_HIGH"] = ymm;

      if (param_bool("raw", false))
        out["RAW"] = bytes_hex(fx, area.wide ? FPU_AREA : FPU_LEGACY);

      return out;
    }

    void get_fpregs()
    {
      if (!require_attached())
        return;

      const lwpid_t lwp = thread_param();
      FpuArea area;

      if (!with_stopped([&]()
                        { return read_fpu(lwp, area); }))
        return send_error_response(OPERATION_FAILED,
                                   errno_detail("PT_GETFPREGS failed", lwp));

      send_response(fpu_json(lwp, area));
    }

    void set_fpregs()
    {
      if (!require_attached())
        return;

      const lwpid_t lwp = thread_param();

      uint8_t raw[FPU_AREA];
      size_t raw_len = 0;
      if (!raw_param(raw, FPU_LEGACY, sizeof(raw), raw_len))
        return send_error_response(INVALID_ARGS, "raw_data= must be 512 or 832 bytes of hex");
      if (raw_len < FPU_AREA)
        raw_len = std::min(raw_len, FPU_LEGACY);

      struct Change
      {
        size_t at;
        size_t len;
        uint8_t bytes[16];
      };

      std::vector<Change> changes;
      bool uppers = raw_len == FPU_AREA;

      auto take = [&](const std::string &name, size_t at, size_t len)
      {
        Change c{at, len, {}};
        bool given = false;

        if (!register_bytes(name, c.bytes, len, given))
          throw request_error(INVALID_ARGS, name + "= must be hex, at most " + std::to_string(len) + " bytes");
        if (given)
          changes.push_back(c);
        return given;
      };

      take("FCW", 0, 2);
      take("FSW", 2, 2);
      take("FTW", 4, 1);
      take("MXCSR", 24, 4);

      for (int i = 0; i < ST_COUNT; i++)
        take("ST" + std::to_string(i), ST_AT + i * 16, 10);

      for (int i = 0; i < XMM_COUNT; i++)
      {
        const std::string n = std::to_string(i);
        take("XMM" + n, XMM_AT + i * 16, 16);
        uppers |= take("YMM_HIGH" + n, YMM_AT + i * 16, 16);

        uint8_t whole[32];
        bool given = false;
        if (!register_bytes("YMM" + n, whole, sizeof(whole), given))
          return send_error_response(INVALID_ARGS, "YMM" + n + "= must be hex, at most 32 bytes");

        if (given)
        {
          Change low{XMM_AT + i * 16, 16, {}}, high{YMM_AT + i * 16, 16, {}};
          memcpy(low.bytes, whole, 16);
          memcpy(high.bytes, whole + 16, 16);
          changes.push_back(low);
          changes.push_back(high);
          uppers = true;
        }
      }

      if (changes.empty() && !raw_len)
        return send_error_response(INVALID_ARGS,
                                   "give at least one of FCW, FSW, FTW, MXCSR, ST0-7, XMM0-15, YMM0-15");

      FpuArea area;
      bool narrow = false;

      const bool ok = with_stopped(
          [&]()
          {
            FpuArea before;
            if (!read_fpu(lwp, before))
              return false;

            if (uppers && !before.wide)
            {
              narrow = true;
              return false;
            }

            area = before;
            memcpy(area.bytes, raw, raw_len);
            for (const Change &c : changes)
              memcpy(area.bytes + c.at, c.bytes, c.len);

            return write_fpu(lwp, before, area, uppers) && read_fpu(lwp, area);
          });

      if (narrow)
        return send_error_response(OPERATION_FAILED,
                                   "the upper halves of the YMM registers could not be found for this "
                                   "thread; set the XMM registers instead");

      if (!ok)
        return send_error_response(OPERATION_FAILED, errno_detail("PT_SETFPREGS failed", lwp));

      send_response(fpu_json(lwp, area));
    }

    static json dbregs_json(lwpid_t lwp, const struct dbreg &d)
    {
      json out = {{"THREAD", lwp},
                  {"DR0", to_hex(d.dr[0])},
                  {"DR1", to_hex(d.dr[1])},
                  {"DR2", to_hex(d.dr[2])},
                  {"DR3", to_hex(d.dr[3])},
                  {"DR6", to_hex(d.dr[6])},
                  {"DR7", to_hex(d.dr[7])}};

      if (param_bool("raw", false))
        out["RAW"] = bytes_hex(reinterpret_cast<const uint8_t *>(&d), sizeof(d));

      return out;
    }

    void get_dbregs()
    {
      if (!require_attached())
        return;

      const lwpid_t lwp = thread_param();
      struct dbreg d;

      if (!with_stopped([&]()
                        { return get_dbregs_of(lwp, d); }))
        return send_error_response(OPERATION_FAILED,
                                   errno_detail("PT_GETDBREGS failed", lwp));

      send_response(dbregs_json(lwp, d));
    }

    static std::string slots_from(const struct dbreg &d, WatchSlots &slots)
    {
      static constexpr uint8_t LENGTHS[4] = {1, 2, 8, 4};
      const uint64_t dr7 = d.dr[7];

      for (int i = 0; i < WATCH_SLOTS; i++)
      {
        if (!(dr7 >> (i * 2) & 3))
          continue;

        const unsigned type = dr7 >> (16 + i * 4) & 3;
        const std::string name = "DR" + std::to_string(i);

        if (type == 2)
          return "DR7 asks for an I/O watch on " + name + ", which the console does not support";

        Watchpoint w;
        w.used = true;
        w.guard = !hardware_watches();
        w.address = d.dr[i];
        w.access = (Access)type;
        w.length = w.access == Access::Execute ? 1 : LENGTHS[dr7 >> (18 + i * 4) & 3];

        if (!w.address || w.address >= USER_END)
          return name + " is not an address in the process";
        if (w.address % w.length)
          return name + " must be aligned to its length";

        const Watchpoint &old = S.watch[i];
        if (old.used && old.address == w.address && old.access == w.access && old.length == w.length)
          w = old;

        slots[i] = w;
      }

      return "";
    }

    void set_dbregs()
    {
      if (!require_attached())
        return;

      const lwpid_t lwp = thread_param();
      struct dbreg d;
      memset(&d, 0, sizeof(d));

      size_t raw_len = 0;
      if (!raw_param(reinterpret_cast<uint8_t *>(&d), 64, sizeof(d), raw_len))
        return send_error_response(INVALID_ARGS, "raw_data= must be 64 to 128 bytes of hex");

      if (!raw_len)
      {
        for (int i = 0; i < WATCH_SLOTS; i++)
          d.dr[i] = S.watch[i].address;
        d.dr[7] = dr7_value(-1);

        bool any = false;
        for (const int i : {0, 1, 2, 3, 7})
        {
          uint64_t value = 0;
          if (param_number("DR" + std::to_string(i), value, 16))
          {
            d.dr[i] = value;
            any = true;
          }
        }

        if (!any)
          return send_error_response(INVALID_ARGS, "give at least one of DR0, DR1, DR2, DR3 and DR7");
      }

      WatchSlots slots = {};
      const std::string error = slots_from(d, slots);
      if (!error.empty())
        return send_error_response(INVALID_ARGS, error);

      const WatchSlots previous = S.watch;
      S.watch = slots;

      if (!with_stopped([&]()
                        { return sync_watchpoints(true) && get_dbregs_of(lwp, d); }))
      {
        const std::string detail = errno_detail("PT_SETDBREGS failed", lwp);

        S.watch = previous;
        with_stopped([&]()
                     { return sync_watchpoints(true); });

        return send_error_response(OPERATION_FAILED, detail);
      }

      send_response(dbregs_json(lwp, d));
    }

    static void send_segments(lwpid_t lwp, const uint64_t (&base)[2])
    {
      send_response({{"THREAD", lwp}, {"FS_BASE", to_hex(base[0])}, {"GS_BASE", to_hex(base[1])}});
    }

    void get_segments()
    {
      if (!require_attached())
        return;

      const lwpid_t lwp = thread_param();
      uint64_t base[2] = {}, pcb = 0;

      if (!with_stopped([&]()
                        { return read_segments(lwp, base, pcb); }))
        return send_error_response(OPERATION_FAILED,
                                   errno_detail("the thread's FS and GS base could not be confirmed", lwp));

      send_segments(lwp, base);
    }

    void set_segments()
    {
      if (!require_attached())
        return;

      const lwpid_t lwp = thread_param();
      uint64_t want[2] = {};
      const bool fs = param_number("FS_BASE", want[0], 16);
      const bool gs = param_number("GS_BASE", want[1], 16);

      if (!fs && !gs)
        return send_error_response(INVALID_ARGS, "give FS_BASE= or GS_BASE=");
      if (want[0] >= USER_END || want[1] >= USER_END)
        return send_error_response(INVALID_ARGS, "a segment base must be an address in the process");

      uint64_t base[2] = {}, pcb = 0;

      const bool ok = with_stopped(
          [&]()
          {
            struct reg r;
            if (!read_regs(lwp, r) || !read_segments(lwp, base, pcb))
              return false;

            if (fs)
              base[0] = want[0];
            if (gs)
              base[1] = want[1];

            return kernel_copyin(base, pcb + PCB_FSBASE, sizeof(base)) == 0 && write_regs(lwp, r);
          });

      if (!ok)
        return send_error_response(OPERATION_FAILED,
                                   errno_detail("the thread's FS and GS base could not be changed", lwp));

      send_segments(lwp, base);
    }

    void bp_add()
    {
      if (!require_attached())
        return;

      uint64_t address = 0;
      if (!param_number("address", address, 16) || !address)
        return send_error_response(INVALID_ARGS, "address= is required");

      Mode mode = Mode::Break;
      if (!parse_mode(param("mode"), mode))
        return send_error_response(INVALID_ARGS,
                                   "mode must be break, trace or once");

      const std::string condition = param_text("condition");
      if (!condition.empty())
        if (const std::string why = condition_error(condition); !why.empty())
          return send_error_response(INVALID_ARGS, "condition=: " + why);

      uint64_t thread = 0, skip = 0;
      param_number("thread", thread);
      param_number("skip", skip);

      const bool enabled = param_bool("enabled", true);
      int id = 0;
      bool existed = false, full = false;
      Breakpoint before;

      {
        MutexLock lock(bp_mutex);

        if (Breakpoint *bp = find_bp(address))
        {
          if (bp->hidden())
            bp->id = g_next_bp++;

          before = *bp;
          bp->mode = mode;
          bp->condition = condition;
          bp->thread = (lwpid_t)thread;
          bp->skip = skip;
          bp->enabled = bp->enabled || enabled;
          id = bp->id;
          existed = true;
        }
        else if (shown_bps() >= MAX_BREAKPOINTS)
          full = true;
        else
        {
          Breakpoint bp;
          bp.id = g_next_bp++;
          bp.address = address;
          bp.enabled = enabled;
          bp.mode = mode;
          bp.condition = condition;
          bp.thread = (lwpid_t)thread;
          bp.skip = skip;
          g_bps.push_back(bp);
          id = bp.id;
        }
      }

      if (full)
        return send_error_response(LIMIT_REACHED,
                                   "all " + std::to_string(MAX_BREAKPOINTS) +
                                       " breakpoints are in use; remove one first");

      if (enabled && !set_armed(address, true, false))
      {
        {
          MutexLock lock(bp_mutex);

          if (!existed)
            erase_bp(id);
          else if (Breakpoint *bp = find_bp_id(id))
          {
            bp->mode = before.mode;
            bp->condition = before.condition;
            bp->thread = before.thread;
            bp->skip = before.skip;
            bp->enabled = before.enabled;
          }
        }

        return send_error_response(OPERATION_FAILED,
                                   "could not plant int3 at " + to_hex(address));
      }

      send_response(bp_snapshot(id));
    }

    void bp_remove()
    {
      if (!require_attached())
        return;

      uint64_t id = 0, address = 0;
      const bool all = param_bool("all", false);
      const bool by_id = param_number("id", id);
      const bool by_address = param_number("address", address, 16);

      if (!all && !by_id && !by_address)
        return send_error_response(INVALID_ARGS,
                                   "give id=, address= or all=1");

      std::vector<std::pair<int, uintptr_t>> targets;
      {
        MutexLock lock(bp_mutex);

        for (const auto &bp : g_bps)
          if (!bp.hidden() && (all || (by_id && bp.id == (int)id) ||
                               (by_address && bp.address == address)))
            targets.push_back({bp.id, bp.address});
      }

      if (targets.empty())
        return send_error_response(NOT_FOUND,
                                   all ? std::string("there are no breakpoints")
                                       : by_id ? "no breakpoint with id " + std::to_string(id)
                                               : "no breakpoint at " + to_hex(address));

      int removed = 0;
      std::string stuck;
      for (const auto &[bp_id, bp_address] : targets)
      {
        if (!set_armed(bp_address, false, true))
        {
          stuck += (stuck.empty() ? "" : ", ") + to_hex(bp_address);
          continue;
        }

        MutexLock lock(bp_mutex);
        erase_bp(bp_id);
        removed++;
      }

      if (removed != (int)targets.size())
        return send_error_response(OPERATION_FAILED,
                                   "removed " + std::to_string(removed) + " of " +
                                       std::to_string(targets.size()) +
                                       " breakpoints; the original bytes could not be written "
                                       "back at " +
                                       stuck);

      send_response({{"REMOVED", removed}});
    }

    void bp_enable()
    {
      if (!require_attached())
        return;

      uint64_t id = 0;
      if (!param_number("id", id))
        return send_error_response(INVALID_ARGS, "id= is required");

      const bool enable = param_bool("enable", true);
      uintptr_t address = 0;
      bool was_enabled = false;

      {
        MutexLock lock(bp_mutex);
        Breakpoint *bp = find_bp_id((int)id);

        if (!bp || bp->hidden())
          return send_error_response(NOT_FOUND, "no breakpoint with id " + std::to_string(id));

        was_enabled = bp->enabled;
        bp->enabled = enable;
        address = bp->address;
      }

      if (!set_armed(address, enable, !enable))
      {
        {
          MutexLock lock(bp_mutex);
          if (Breakpoint *bp = find_bp_id((int)id))
            bp->enabled = was_enabled;
        }

        return send_error_response(OPERATION_FAILED,
                                   "could not patch " + to_hex(address));
      }

      send_response(bp_snapshot((int)id));
    }

    void bp_list()
    {
      json list = json::array();

      {
        MutexLock lock(bp_mutex);
        for (const auto &bp : g_bps)
          if (!bp.hidden())
            list.push_back(bp_json(bp));
      }

      send_response({{"COUNT", list.size()}, {"LIST", list}});
    }

    void wp_set()
    {
      if (!require_attached())
        return;

      int64_t index = -1;
      param_signed("index", index);

      if (index >= WATCH_SLOTS)
        return send_error_response(INVALID_ARGS, "index must be 0-3");

      if (index < 0)
      {
        for (int i = 0; i < WATCH_SLOTS && index < 0; i++)
          if (!S.watch[i].used)
            index = i;

        if (index < 0)
          return send_error_response(LIMIT_REACHED,
                                     "all four debug registers are in use");
      }

      uint64_t address = 0;
      if (!param_number("address", address, 16) || !address)
        return send_error_response(INVALID_ARGS, "address= is required");

      Access access = Access::Write;
      if (!parse_access(param("type"), access))
        return send_error_response(INVALID_ARGS,
                                   "type must be exec, write or rw");

      Mode mode = Mode::Break;
      if (!parse_mode(param("mode"), mode))
        return send_error_response(INVALID_ARGS,
                                   "mode must be break, trace or once");

      uint64_t length = 4;
      param_number("length", length);

      if (access == Access::Execute)
        length = 1;

      const std::string given = to_lower(param_text("method"));
      const std::string method = given.empty() ? "auto" : given;
      if (method != "auto" && method != "page" && method != "hardware")
        return send_error_response(INVALID_ARGS, "method must be auto, page or hardware");

      const bool fits = (length == 1 || length == 2 || length == 4 || length == 8) && address % length == 0;
      const bool guard = method == "page" || (method == "auto" && (!hardware_watches() || !fits));

      if (method == "hardware" && !hardware_watches())
        return send_error_response(INVALID_ARGS, "this firmware has no usable debug registers; use method=page");

      if (!guard && !fits)
        return send_error_response(INVALID_ARGS,
                                   "a hardware watch covers 1, 2, 4 or 8 bytes at an address aligned to that; "
                                   "use method=page for more");

      if (guard && (!length || length > MAX_GUARD_LENGTH || address >= USER_END - length))
        return send_error_response(INVALID_ARGS, "a page watch covers 1 to 65536 bytes of the process");

      const Watchpoint previous = S.watch[index];

      Watchpoint &w = S.watch[index];
      w = Watchpoint{};
      w.used = true;
      w.address = address;
      w.length = (uint32_t)length;
      w.guard = guard;
      w.access = access;
      w.mode = mode;

      if (!with_stopped([&]()
                        { return sync_watchpoints(true); }))
      {
        const std::string detail = errno_detail(guard ? "the page could not be protected" : "PT_SETDBREGS failed");

        S.watch[index] = previous;
        with_stopped([&]()
                     { return sync_watchpoints(true); });

        return send_error_response(OPERATION_FAILED, detail);
      }

      send_response(wp_json((int)index));
    }

    void wp_clear()
    {
      if (!require_attached())
        return;

      int64_t index = -1;
      const bool all = param_bool("all", false);

      if (!all && (!param_signed("index", index) || index < 0 ||
                   index >= WATCH_SLOTS))
        return send_error_response(INVALID_ARGS, "give index=0-3 or all=1");

      for (int i = 0; i < WATCH_SLOTS; i++)
        if (all || i == index)
          S.watch[i] = Watchpoint{};

      if (!with_stopped([&]()
                        { return sync_watchpoints(true); }))
        return send_error_response(OPERATION_FAILED,
                                   errno_detail("the watch could not be removed"));

      send_response(SUCCESS_MESSAGE);
    }

    void wp_list()
    {
      json list = json::array();

      for (int i = 0; i < WATCH_SLOTS; i++)
        list.push_back(wp_json(i));

      send_response({{"COUNT", WATCH_SLOTS}, {"LIST", list}});
    }

    void backtrace()
    {
      if (!require_attached())
        return;

      const lwpid_t lwp = thread_param();
      uint64_t max = 32;
      param_number("max", max);
      max = std::max<uint64_t>(1, std::min<uint64_t>(max, 128));

      const bool with_data = param_bool("data", false);
      json frames = json::array();

      auto add_data = [&](json &frame, uint64_t sp, uint64_t fp)
      {
        if (fp > sp && fp - sp <= FRAME_LOCALS)
        {
          std::vector<uint8_t> locals(fp - sp);
          if (proc_read_checked(S.pid, sp, locals.data(), locals.size(), false))
            frame["LOCALS"] = bytes_hex(locals.data(), locals.size());
        }

        const uint64_t pc = std::strtoull(frame["PC"].get<std::string>().c_str(), nullptr, 16);
        std::vector<uint8_t> code(FRAME_CODE);
        if (pc > FRAME_CODE_BEFORE &&
            proc_read_checked(S.pid, pc - FRAME_CODE_BEFORE, code.data(), code.size(), true))
        {
          dbg::mask_breakpoints(S.pid, pc - FRAME_CODE_BEFORE, code.data(), code.size());
          frame["CODE_ADDRESS"] = to_hex(pc - FRAME_CODE_BEFORE);
          frame["CODE"] = bytes_hex(code.data(), code.size());
        }
      };
      struct reg r;

      const bool ok = with_stopped(
          [&]()
          {
            if (!read_regs(lwp, r))
              return false;

            frames.push_back({{"PC", to_hex((uint64_t)r.r_rip)},
                              {"SP", to_hex((uint64_t)r.r_rsp)},
                              {"FP", to_hex((uint64_t)r.r_rbp)}});

            uint64_t fp = (uint64_t)r.r_rbp;
            if (with_data)
              add_data(frames.back(), (uint64_t)r.r_rsp, fp);
            for (uint64_t i = 0; i < max && fp && !(fp & 7); i++)
            {
              uint64_t pair[2] = {};
              if (proc_read_checked(S.pid, (uintptr_t)fp,
                                    reinterpret_cast<uint8_t *>(pair),
                                    sizeof(pair), false) != sizeof(pair))
                break;

              const uint64_t next = pair[0], ret = pair[1];
              if (!ret)
                break;

              frames.push_back({{"PC", to_hex(ret)}, {"SP", to_hex(fp + 16)}, {"FP", to_hex(next)}});
              if (with_data)
                add_data(frames.back(), fp + 16, next);

              if (next <= fp)
                break;
              fp = next;
            }
            return true;
          });

      if (!ok)
        return send_error_response(OPERATION_FAILED,
                                   errno_detail("PT_GETREGS failed", lwp));

      send_response({{"THREAD", lwp}, {"FRAMES", frames}});
    }

    void dump()
    {
      if (!require_attached())
        return;

      const bool full = param_bool("full", false);
      const bool download = param_bool("download", false);
      DumpResult result;

      const bool stopped = with_stopped(
          [&]()
          {
            if (!download)
            {
              result = save_dump(full);
              return true;
            }

            try
            {
              const Dump dump = prepare_dump(full);
              if (begin_download(dump.size, dump.name + ".core"))
                stream_dump(dump, [](const void *data, size_t size) { return send_chunk(data, size); });
              end_download();
            }
            catch (const std::exception &e)
            {
              result.error = e.what();
            }
            return true;
          });

      if (!stopped)
        return send_error_response(OPERATION_FAILED, errno_detail("could not stop the process"));
      if (!result.error.empty())
        return send_error_response(OPERATION_FAILED, result.error);
      if (download)
        return;

      send_response({{"PATH", result.path},
                     {"REPORT", result.path.substr(0, result.path.size() - 5) + ".txt"},
                     {"SIZE", result.size},
                     {"FULL", full},
                     {"THREADS", result.threads},
                     {"REGIONS", result.regions}});
    }

    void crash_dumps()
    {
      if (has_param("on"))
        g_dump_on_crash = param_bool("on", false);

      send_response({{"ON", g_dump_on_crash.load()}, {"FOLDER", DUMP_DIR}});
    }
  }
}
