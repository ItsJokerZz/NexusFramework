#include "headers.hpp"
#include "wire/client.hpp"

#include <map>

namespace
{
  using namespace ps4debug;

  constexpr uint16_t INTERRUPT_PORT = 755;
  constexpr int CONNECT_TIMEOUT_MS = 3000;
  constexpr uint64_t EVENT_WAIT_MS = 500;
  constexpr uint32_t MAX_BREAKPOINTS = 30, MAX_WATCHPOINTS = 4;
  constexpr size_t GPR_AREA = 176, FPU_AREA = 832, FPU_LEGACY = 512, DEBUG_AREA = 128;
  constexpr size_t DR6_AT = 6 * 8;
  constexpr uint32_t STOPPED_STATUS = 0x7F;

  struct __attribute__((packed)) InterruptPacket
  {
    uint32_t lwpid;
    uint32_t status;
    char tdname[40];
    uint8_t reg[GPR_AREA];
    uint8_t savefpu[FPU_AREA];
    uint8_t dbreg[DEBUG_AREA];
  };

  static_assert(sizeof(InterruptPacket) == 1184);

  struct Session
  {
    pid_t pid = 0;
    int owner = -1;
    int fd = -1;
    uint64_t after = 0;
    std::atomic<bool> active{true};
    std::map<uint32_t, uint64_t> breakpoints;

    ~Session()
    {
      if (fd >= 0)
        close(fd);
    }
  };

  std::mutex g_session_lock;
  std::shared_ptr<Session> g_session;

  std::shared_ptr<Session> current_session()
  {
    std::lock_guard<std::mutex> lock(g_session_lock);
    return g_session && g_session->active ? g_session : nullptr;
  }

  void end_session()
  {
    std::shared_ptr<Session> ended;
    {
      std::lock_guard<std::mutex> lock(g_session_lock);
      ended = std::exchange(g_session, nullptr);
    }

    if (ended)
    {
      ended->active = false;
      shutdown(ended->fd, SHUT_RDWR);
    }
  }

  int connect_back(struct in_addr peer, uint16_t port)
  {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
      return -1;

    struct sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr = peer;

    const int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    bool ok = connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof(to)) == 0;

    if (!ok && errno == EINPROGRESS)
    {
      fd_set writable;
      FD_ZERO(&writable);
      FD_SET(fd, &writable);
      struct timeval timeout = {CONNECT_TIMEOUT_MS / 1000, 0};

      int error = 0;
      socklen_t len = sizeof(error);
      ok = select(fd + 1, nullptr, &writable, nullptr, &timeout) == 1 &&
           getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) == 0 && error == 0;
    }

    if (!ok)
    {
      close(fd);
      return -1;
    }

    fcntl(fd, F_SETFL, flags);

    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    struct timeval timeout = {5, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    return fd;
  }

  bool read_registers(const char *path, uint32_t lwpid, uint8_t *out, size_t len)
  {
    json answer;
    if (!run(path, {{"thread", lwpid}, {"raw", 1}}, &answer))
      return false;

    const std::vector<uint8_t> raw = hex_field(answer, "RAW");
    memset(out, 0, len);
    memcpy(out, raw.data(), std::min(raw.size(), len));
    return !raw.empty();
  }

  bool report(Session &s, const json &event)
  {
    const std::string type = event.value("TYPE", "");
    const bool exception = type == "EXCEPTION";

    if (type != "BREAKPOINT" && type != "WATCHPOINT" && type != "SIGNAL" && type != "STEP" && !exception)
      return true;

    InterruptPacket p = {};
    p.lwpid = event.value("THREAD", 0u);

    const int signal = exception ? event.value("SIGNAL", 0) : 0;
    p.status = (uint32_t)(signal ? signal : SIGTRAP) << 8 | STOPPED_STATUS;

    const std::string name = event.value("THREAD_NAME", "");
    memcpy(p.tdname, name.data(), std::min(name.size(), sizeof(p.tdname) - 1));

    read_registers("/debug_get_regs", p.lwpid, p.reg, sizeof(p.reg));
    read_registers("/debug_get_fpregs", p.lwpid, p.savefpu, sizeof(p.savefpu));
    read_registers("/debug_get_dbregs", p.lwpid, p.dbreg, sizeof(p.dbreg));

    if (type == "WATCHPOINT")
      p.dbreg[DR6_AT] |= (uint8_t)(1u << (event.value("INDEX", 0) & 3));

    const char *at = reinterpret_cast<const char *>(&p);
    for (size_t sent = 0; sent < sizeof(p);)
    {
      const ssize_t n = ::send(s.fd, at + sent, sizeof(p) - sent, MSG_NOSIGNAL);
      if (n <= 0 && errno != EINTR)
        return false;
      if (n > 0)
        sent += (size_t)n;
    }

    return true;
  }

  void *forward_events(void *arg)
  {
    const std::unique_ptr<std::shared_ptr<Session>> held(static_cast<std::shared_ptr<Session> *>(arg));
    Session &s = **held;

    while (s.active && !unloaded)
    {
      json answer;
      if (!run("/debug_events", {{"after", s.after}, {"wait", EVENT_WAIT_MS}, {"max", 64}}, &answer))
      {
        usleep(100'000);
        continue;
      }

      s.after = answer.value("NEXT", s.after);

      for (const json &event : answer.value("EVENTS", json::array()))
      {
        if (!s.active || event.value("PID", 0) != s.pid)
          continue;

        const std::string type = event.value("TYPE", "");
        if (type == "EXITED" || type == "DETACHED")
        {
          s.active = false;
          shutdown(s.fd, SHUT_RDWR);
          break;
        }

        if (!report(s, event))
          log_message("[ps4debug] the client stopped taking debug events");
      }
    }

    return nullptr;
  }

  void attach(Client &c)
  {
    uint32_t pid = 0, address = 0, port = 0;
    if (!c.need(pid))
      return;

    if (!c.read(pid, address, port) || !port)
      port = INTERRUPT_PORT;

    json now;
    if (current_session() || (run("/debug_status", json::object(), &now) && now.value("ATTACHED", false)))
      return c.reply(ALREADY_DEBUGGING);

    if ((int32_t)pid <= 0 || port > 65535)
      return c.reply(FAILED);

    auto next = std::make_shared<Session>();
    next->pid = (pid_t)pid;
    next->owner = c.fd;
    next->after = now.is_object() ? now.value("LAST_EVENT", (uint64_t)0) : 0;
    next->fd = connect_back(c.peer, (uint16_t)port);

    if (next->fd < 0)
    {
      log_message("[ps4debug] could not reach the client's port %u for debug events", port);
      return c.reply(FAILED);
    }

    if (!run("/debug_attach", {{"pid", pid}, {"stop", 0}}))
      return c.reply(FAILED);

    {
      std::lock_guard<std::mutex> lock(g_session_lock);
      g_session = next;
    }

    pthread_t thread;
    auto *arg = new std::shared_ptr<Session>(next);

    if (pthread_create(&thread, nullptr, forward_events, arg) != 0)
    {
      delete arg;
      end_session();
      run("/debug_detach", json::object());
      return c.reply(FAILED);
    }

    pthread_detach(thread);
    c.reply(DONE);
  }

  void detach(Client &c)
  {
    end_session();
    run_and_reply(c, "/debug_detach", json::object());
  }

  void breakpoint(Client &c, Session &s)
  {
    uint32_t index, on;
    uint64_t address;
    if (!c.need(index, on, address))
      return;
    if (index >= MAX_BREAKPOINTS)
      return c.reply(BAD_INDEX);

    if (const auto old = s.breakpoints.find(index); old != s.breakpoints.end())
    {
      if (on && old->second == address)
        return c.reply(DONE);

      const uint64_t before = old->second;
      s.breakpoints.erase(old);

      const bool shared = std::any_of(s.breakpoints.begin(), s.breakpoints.end(), [&](const auto &b)
                                      { return b.second == before; });

      if (!shared && !run("/debug_bp_remove", {{"address", to_hex(before)}}))
        return c.reply(FAILED);
    }

    if (on)
    {
      if (!run("/debug_bp_add", {{"address", to_hex(address)}}))
        return c.reply(FAILED);

      s.breakpoints[index] = address;
    }

    c.reply(DONE);
  }

  void watchpoint(Client &c)
  {
    static constexpr int LENGTHS[4] = {1, 2, 8, 4};
    static constexpr const char *TYPES[4] = {"exec", "write", "rw", "rw"};

    uint32_t index, on, length, type;
    uint64_t address;
    if (!c.need(index, on, length, type, address))
      return;
    if (index >= MAX_WATCHPOINTS)
      return c.reply(BAD_INDEX);

    if (!on)
      return run_and_reply(c, "/debug_wp_clear", {{"index", index}}), void();

    run_and_reply(c, "/debug_wp_set", {{"index", index},
                                       {"address", to_hex(address)},
                                       {"length", LENGTHS[length & 3]},
                                       {"type", TYPES[type & 3]}});
  }

  void list_threads(Client &c, const Session &s)
  {
    const std::vector<thread_entry> threads = get_thread_list(s.pid);
    if (threads.empty())
      return c.reply(FAILED);

    std::vector<uint32_t> ids;
    for (const thread_entry &t : threads)
      ids.push_back((uint32_t)t.tid);

    c.reply(DONE);
    c.put((uint32_t)ids.size());
    c.send(ids.data(), ids.size() * sizeof(uint32_t));
  }

  void thread_info(Client &c, const Session &s)
  {
    uint32_t lwpid;
    if (!c.need(lwpid))
      return;

    for (const thread_entry &t : get_thread_list(s.pid))
      if ((uint32_t)t.tid == lwpid)
      {
        struct __attribute__((packed))
        {
          uint32_t lwpid, priority;
          char name[32];
        } info = {lwpid, (uint32_t)t.priority, {}};

        memcpy(info.name, t.name.data(), std::min(t.name.size(), sizeof(info.name) - 1));
        c.reply(DONE);
        return c.put(info);
      }

    c.reply(FAILED);
  }

  void get_registers(Client &c, const char *path, size_t len)
  {
    uint32_t lwpid;
    if (!c.need(lwpid))
      return;

    std::vector<uint8_t> area(len);
    if (!read_registers(path, lwpid, area.data(), len))
      return c.reply(FAILED);

    c.reply(DONE);
    c.send(area.data(), len);
  }

  void set_registers(Client &c, const char *path, size_t least)
  {
    uint32_t lwpid, length;
    if (!c.need(lwpid, length))
      return;
    if (length < least || length > MAX_BODY)
      return c.reply(FAILED);

    c.reply(DONE);
    std::vector<uint8_t> area = c.receive_bytes(length);
    if (!c.alive)
      return;

    json params = {{"thread", lwpid}, {"raw_data", to_digits(area)}};
    bool ok = run(path, params);

    if (!ok && least == FPU_LEGACY && area.size() > FPU_LEGACY)
    {
      area.resize(FPU_LEGACY);
      params["raw_data"] = to_digits(area);
      ok = run(path, params);
    }

    c.reply(ok ? DONE : FAILED);
  }

  void get_segments(Client &c)
  {
    uint32_t lwpid;
    if (!c.need(lwpid))
      return;

    json answer;
    if (!run("/debug_get_segments", {{"thread", lwpid}}, &answer))
      return c.reply(FAILED);

    const uint64_t base[2] = {answer_number(answer["FS_BASE"]), answer_number(answer["GS_BASE"])};
    c.reply(DONE);
    c.send(base, sizeof(base));
  }

  void set_segments(Client &c)
  {
    uint32_t lwpid, length;
    uint64_t base[2];
    if (!c.need(lwpid, length))
      return;
    if (length != sizeof(base))
      return c.reply(FAILED);

    c.reply(DONE);
    if (c.receive(base, sizeof(base)))
      run_and_reply(c, "/debug_set_segments",
                    {{"thread", lwpid}, {"FS_BASE", to_hex(base[0])}, {"GS_BASE", to_hex(base[1])}});
  }

  void on_thread(Client &c, const char *path)
  {
    uint32_t lwpid;
    if (c.need(lwpid))
      run_and_reply(c, path, {{"thread", lwpid}});
  }

  void stop_or_go(Client &c, const Session &s)
  {
    uint32_t state;
    if (!c.need(state))
      return;

    switch (state)
    {
    case 0:
      run_and_reply(c, "/debug_continue", {{"signal", 0}});
      break;
    case 1:
      run_and_reply(c, "/debug_stop", json::object());
      break;
    case 2:
      if (run_and_reply(c, "/kill_process", {{"pid", s.pid}}))
        end_session();
      break;
    default:
      c.reply(FAILED);
    }
  }

  void stop_or_go_any(Client &c)
  {
    uint32_t pid;
    uint8_t state;
    if (!c.need(pid, state))
      return;
    if ((int32_t)pid <= 0 || state > 2)
      return c.reply(FAILED);

    static constexpr const char *PATHS[3] = {"/resume_process", "/suspend_process", "/kill_process"};
    run_and_reply(c, PATHS[state], {{"pid", pid}});
  }
}

namespace ps4debug
{
  void client_left(const Client &c)
  {
    const std::shared_ptr<Session> s = current_session();
    if (!s || s->owner != c.fd)
      return;

    end_session();
    run("/debug_detach", json::object());
  }

  bool debug_command(Client &c, uint32_t command)
  {
    if (command == 0xBDBB0001)
      return attach(c), true;
    if (command == 0xBDBB0500)
      return stop_or_go_any(c), true;
    if (command >> 16 != 0xBDBB)
      return false;

    const std::shared_ptr<Session> held = current_session();
    if (!held)
      return c.reply(FAILED), true;

    Session &s = *held;

    switch (command)
    {
    case 0xBDBB0002: detach(c); break;
    case 0xBDBB0003: breakpoint(c, s); break;
    case 0xBDBB0004: watchpoint(c); break;
    case 0xBDBB0005: list_threads(c, s); break;
    case 0xBDBB0006: on_thread(c, "/debug_suspend_thread"); break;
    case 0xBDBB0007: on_thread(c, "/debug_resume_thread"); break;
    case 0xBDBB0008: get_registers(c, "/debug_get_regs", GPR_AREA); break;
    case 0xBDBB0009: set_registers(c, "/debug_set_regs", GPR_AREA); break;
    case 0xBDBB000A: get_registers(c, "/debug_get_fpregs", FPU_AREA); break;
    case 0xBDBB000B: set_registers(c, "/debug_set_fpregs", FPU_LEGACY); break;
    case 0xBDBB000C: get_registers(c, "/debug_get_dbregs", DEBUG_AREA); break;
    case 0xBDBB000D: set_registers(c, "/debug_set_dbregs", DEBUG_AREA); break;
    case 0xBDBB000E: get_segments(c); break;
    case 0xBDBB000F: set_segments(c); break;
    case 0xBDBB0010: stop_or_go(c, s); break;
    case 0xBDBB0011: thread_info(c, s); break;
    case 0xBDBB0012: run_and_reply(c, "/debug_step", json::object()); break;
    case 0xBDBB0013: on_thread(c, "/debug_step"); break;
    default: c.reply(FAILED);
    }

    return true;
  }
}
