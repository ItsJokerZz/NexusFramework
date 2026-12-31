#include "headers.hpp"

#ifndef P_TRACED
#define P_TRACED 0x00800
#endif

namespace cmds
{
  namespace process
  {
    namespace
    {
      const char *title_type(const std::string &tid)
      {
        static const std::regex ps1(
            R"(^(SLES|SCES|SCED|SLUS|SCUS|SLPS|SLPM|SCPS|SCPM|PAPX|PBPX)\d*$)");

        static const std::regex ps2(
            R"(^(SCAJ|SLKA|CF00|SCKA|ALCH|CPCS|SLAJ|KOEI|ARZE|TCPS|SCCS|SRPM|GUST|WLFD|ULKS|VUGJ|HAKU|ROSE|CZP2|ARP2|PKP2|SLPN|NMP2|MTP2)\d*$)");

        if (tid.rfind("CUSA", 0) == 0)
          return "PS4";
        if (tid.rfind("PPSA", 0) == 0)
          return "PS5";
        if (std::regex_match(tid, ps1))
          return "PS1";
        if (std::regex_match(tid, ps2))
          return "PS2";
        return "HOMEBREW";
      }

      std::string lower_hex(uint64_t value)
      {
        char buf[24];
        snprintf(buf, sizeof(buf), "0x%" PRIx64, value);
        return buf;
      }
    }

    void get_list()
    {
      const std::vector<process_info> list = get_proc_list();
      json array = json::array();

      for (const auto &entry : list)
        array.push_back({{"AID", entry.app_id},
                         {"TID", entry.tid},
                         {"EXEC", entry.exec},
                         {"PID", entry.process_id},
                         {"PPID", entry.parent_id},
                         {"THREADS", entry.threads},
                         {"STATE", proc_state_name(entry.state)},
                         {"VSIZE", entry.vm_size},
                         {"RSS_PAGES", entry.rss_pages},
                         {"DEBUGGED", dbg::is_attached_to(entry.process_id)}});

      send_response({{"COUNT", list.size()}, {"LIST", array}});
    }

    void get_info()
    {
      const pid_t app_pid = get_running_app_pid();
      const std::string app_tid = get_running_app_tid();

      std::string tid = app_tid;
      std::string exec = get_running_app_exec();

      const bool is_home = is_daemon_process() || tid == SHELLUI_TID;

      if (is_home)
      {
        tid = SHELLUI_TID;

#ifndef __PROSPERO__
        exec = g_system_info.firmware_int() <= 0x05050000 ? "libSceVsh_aot.sprx"
                                                          : "app.exe.sprx";
#endif
      }

      json info;
      info["AID"] = std::to_string(get_running_app_id());
      info["TID"] = tid;
      info["EXEC"] = exec;
      info["PID"] = std::to_string(app_pid);
      info["NAME"] = get_name_by_tid(app_tid);
      info["VER"] = get_app_version();
      info["SDK"] = get_app_sdk();
      info["REGION"] = get_app_region();
      info["type"] = is_home ? "DAEMON" : title_type(tid);
      info["icon0"] = is_home ? "" : "/user/appmeta/" + tid + "/icon0.png";

      if (!is_home && app_pid > 0)
      {
        const std::vector<ModuleInfo> modules = list_proc_modules(app_pid);
        info["MODULES"] = modules.size();

        for (const auto &m : modules)
          if (m.handle == 0 && m.base)
            info["BASE"] = to_hex(m.base);
      }

      send_response(info);
    }

    void get_base_address()
    {
      const pid_t pid = target_pid();
      if (pid <= 0)
        return send_error_response(INVALID_ARGS, "the kernel's base is get_kern_base");

      std::string module = param("module");
      if (module.empty())
        module = "main";

      const proc_vm_maps maps = cached_vm_maps(pid);
      ModuleInfo found{};
      uintptr_t start = 0, end = 0;

      if (!find_module_range(pid, module, maps, start, end, &found))
      {
        bool listed = false;
        for (const auto &m : list_proc_modules(pid))
          if ((module == "main" && m.handle == 0) || to_lower(m.name) == to_lower(module))
          {
            found = m;
            listed = m.base != 0;
            break;
          }

        if (!listed)
          return send_error_response(NOT_FOUND, "no loaded module named like '" + module + "'");

        start = end = found.base;
      }

      json info;
      info["PID"] = pid;
      info["MODULE"] = std::string(found.name);
      info["HANDLE"] = found.handle;
      info["BASE"] = to_hex(start);
      if (end > start)
      {
        info["END"] = to_hex(end);
        info["SIZE"] = (uint64_t)(end - start);
      }
      if (found.entry)
        info["ENTRY"] = to_hex(found.entry);

      send_response(info);
    }

    void get_details()
    {
      const pid_t pid = target_pid();

      struct kinfo_proc ki;
      if (!get_kinfo(pid, ki))
        return send_error_response(NOT_FOUND, "no process with that pid");

      app_info app = {};
      sceKernelGetAppInfo(pid, &app);
      char title[sizeof(app.TitleId) + 1] = {};
      memcpy(title, app.TitleId, sizeof(app.TitleId));

      json info;
      info["PID"] = pid;
      info["PPID"] = ki.ki_ppid;
      info["NAME"] = process_name(ki);
      info["TID"] = printable(title, sizeof(title));
      info["AID"] = app.AppId;

      if (pid > 0)
      {
        char path[1024] = {};
        if (kernel_dynlib_path(pid, 0, path, sizeof(path) - 1) == 0 && path[0])
          info["PATH"] = printable(path, sizeof(path));
      }

      info["STATE"] = proc_state_name(ki.ki_stat);
      info["THREADS"] = ki.ki_numthreads;
      info["UID"] = ki.ki_uid;
      info["FLAGS"] = to_hex((uint64_t)ki.ki_flag);
      info["NICE"] = ki.ki_nice;
      info["VSIZE"] = (uint64_t)ki.ki_size;
      info["RSS_PAGES"] = (uint64_t)ki.ki_rssize;
      info["RUNTIME_US"] = (uint64_t)ki.ki_runtime;
      info["START"] = (uint64_t)ki.ki_start.tv_sec;
      info["DEBUGGED"] = dbg::is_attached_to(pid);

      if (pid == 0)
        return send_response(info);

      info["AUTHID"] = to_hex(kernel_get_ucred_authid(pid));

      if (const std::string content = get_content_id(pid, info["TID"]); !content.empty())
        info["CONTENT_ID"] = content;

      const std::vector<ModuleInfo> modules = list_proc_modules(pid);
      info["MODULES"] = modules.size();
      for (const auto &m : modules)
        if (m.handle == 0 && m.base)
        {
          info["BASE"] = to_hex(m.base);
          info["EXECUTABLE"] = std::string(m.name);
        }

      const proc_vm_maps maps = ::get_vm_maps(pid);
      uint64_t mapped = 0;
      for (const auto &m : maps.entries)
        mapped += m.size;

      info["MAPS"] = maps.entries.size();
      info["MAPPED"] = mapped;

      send_response(info);
    }

    void get_threads()
    {
      const pid_t pid = target_pid();

      const std::vector<thread_entry> list = get_thread_list(pid);
      if (list.empty())
        return send_error_response(NOT_FOUND, "no threads for that pid");

      json array = json::array();

      for (const auto &t : list)
      {
        json entry;
        entry["ID"] = t.tid;
        entry["NAME"] = t.name;
        entry["RUNTIME_US"] = t.runtime_us;
        entry["USER_US"] = t.user_us;
        entry["SYSTEM_US"] = t.system_us;

        if (t.detailed)
        {
          entry["STATE"] = proc_state_name(t.state);
          entry["PRIORITY"] = t.priority;
          entry["PRIORITY_CLASS"] = t.priority_class;
          entry["NICE"] = t.nice;
          entry["CPU"] = t.last_cpu;
          entry["WAIT"] = t.wait_channel;
        }

        array.push_back(entry);
      }

      send_response({{"PID", pid},
                     {"COUNT", array.size()},
                     {"DETAILED", list.front().detailed},
                     {"THREADS", array}});
    }

    void get_vm_maps()
    {
      const pid_t pid = target_pid();

      const proc_vm_maps maps = ::get_vm_maps(pid);
      if (maps.entries.empty())
        return send_error_response(OPERATION_FAILED,
                                   "could not read the memory map of pid " + std::to_string(pid) +
                                       " from the kernel (the process may have exited)");

      if (param_bool("list", false))
      {
        json list = json::array();

        for (const auto &m : maps.entries)
          list.push_back({{"NAME", m.name},
                          {"START", to_hex(m.start)},
                          {"END", to_hex(m.end)},
                          {"SIZE", to_hex(m.size)},
                          {"OFFSET", to_hex(m.offset)},
                          {"PROT", m.prot}});

        return send_response({{"COUNT", list.size()}, {"MAPS", list}});
      }

      json vm_maps = json::object();

      for (size_t i = 0; i < maps.entries.size(); i++)
      {
        const auto &m = maps.entries[i];

        std::string name = m.name[0] ? m.name : "(NoName)" + std::to_string(i);
        if (vm_maps.contains(name))
          name += "_" + std::to_string(i);

        vm_maps[name] = {{"START", lower_hex(m.start)},
                         {"END", lower_hex(m.end)},
                         {"SIZE", lower_hex(m.size)},
                         {"OFFSET", lower_hex(m.offset)},
                         {"PROT", m.prot}};
      }

      send_response(vm_maps);
    }

    static bool process_gone(pid_t pid)
    {
      struct kinfo_proc ki;
      return !get_kinfo(pid, ki) || ki.ki_stat == SZOMB;
    }

    static void release_for_kill(pid_t pid)
    {
      if (adopt_suspended(pid))
      {
        pt_detach(pid, 0);
        return;
      }

      if (!dbg::is_attached_to(pid))
        return;

      if (target_lock_acquire(3'000))
      {
        if (dbg::is_attached_to(pid))
          dbg::shutdown();
        target_lock_release();
        return;
      }

      log_message("[kill] target lock busy (%s); detaching from pid %d directly",
                  target_busy_detail().c_str(), pid);
      pt_detach(pid, 0);
    }

    void kill_process()
    {
      if (!has_target_selector())
        return send_error_response(INVALID_ARGS, "give pid=, exec=, tid= or aid=");

      const pid_t pid = target_pid();

      if (pid <= 0 || pid == getpid())
        return send_error_response(INVALID_ARGS, "refusing to kill the kernel or the payload");

      if (kill(pid, SIGKILL) != 0)
      {
        const int err = errno;
        return send_error_response(err == ESRCH ? NOT_FOUND : OPERATION_FAILED,
                                   errno_text("kill(" + std::to_string(pid) + ", SIGKILL) refused",
                                              err));
      }

      release_for_kill(pid);

      for (int waited = 0; waited < 3'000 && !process_gone(pid); waited += 50)
        usleep(50'000);

      if (process_gone(pid))
        return send_response(SUCCESS_MESSAGE);

      kill(pid, SIGCONT);
      usleep(500'000);
      if (process_gone(pid))
        return send_response(SUCCESS_MESSAGE);

      struct kinfo_proc ki;
      std::string detail = "SIGKILL sent, but pid " + std::to_string(pid) + " is still alive after 3.5s";
      if (get_kinfo(pid, ki))
      {
        detail += std::string(" (state ") + proc_state_name(ki.ki_stat);
        if (ki.ki_flag & P_TRACED)
          detail += ", traced by another program - it dies once that tracer detaches";
        detail += ")";
      }

      send_error_response(OPERATION_FAILED, detail);
    }

    void suspend_process()
    {
      const pid_t pid = target_pid();
      if (pid <= 0)
        return send_error_response(INVALID_ARGS, "pid 0 is the kernel; it cannot be suspended");

      const bool debugged = dbg::is_attached_to(pid);

      errno = 0;
      if (!suspend_target(pid))
      {
        const int err = errno;
        if (debugged)
          return send_error_response(OPERATION_FAILED,
                                     "the debugger traces pid " + std::to_string(pid) +
                                         " and could not stop it");
        return send_error_response(
            OPERATION_FAILED,
            errno_text("could not attach to pid " + std::to_string(pid) + " to suspend it", err) +
                (err == EBUSY ? "; something else already traces it" : ""));
      }

      send_response(SUCCESS_MESSAGE);
    }

    void resume_process()
    {
      const pid_t pid = target_pid();

      if (pid <= 0)
        return send_error_response(INVALID_ARGS, "pid 0 is the kernel; it cannot be resumed");

      const bool debugged = dbg::is_attached_to(pid);
      const bool trace_released = resume_target(pid);
      const bool continued = debugged ? trace_released : kill(pid, SIGCONT) == 0;

      log_message("[pt] resume of pid %d: trace=%s continue=%s", pid,
                  trace_released ? "released" : "none", continued ? "sent" : "failed");

      send_response({{"PID", pid},
                     {"TRACE_RELEASED", trace_released},
                     {"CONTINUED", continued}});
    }
  }
}
