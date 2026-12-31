#pragma once

namespace dbg
{
  bool attached();
  pid_t attached_pid();
  bool is_attached_to(pid_t pid);

  void mask_breakpoints(pid_t pid, uintptr_t addr, uint8_t *buf, size_t len);

  void adopt_write(pid_t pid, uintptr_t addr, uint8_t *buf, size_t len);

  int borrow(pid_t pid);
  void give_back(pid_t pid);

  struct Yield
  {
    pid_t pid = 0;
    bool yielded = false;
    bool was_running = false;

    explicit Yield(pid_t target);
    ~Yield();

    Yield(const Yield &) = delete;
    Yield &operator=(const Yield &) = delete;
  };

  bool stop(pid_t pid);
  bool resume(pid_t pid);

  struct ThreadSpot
  {
    uintptr_t rip;
    uintptr_t rsp;
  };
  bool thread_spots(pid_t pid, std::vector<ThreadSpot> &spots);

  void shutdown();
}

namespace cmds
{
  namespace debugger
  {
    void attach();
    void detach();
    void status();
    void events();
    void stop();
    void resume();
    void step();
    void threads();
    void suspend_thread();
    void resume_thread();
    void get_regs();
    void set_regs();
    void get_fpregs();
    void set_fpregs();
    void get_dbregs();
    void set_dbregs();
    void get_segments();
    void set_segments();
    void bp_add();
    void bp_remove();
    void bp_enable();
    void bp_list();
    void wp_set();
    void wp_clear();
    void wp_list();
    void backtrace();
    void dump();
    void crash_dumps();
  }
}
