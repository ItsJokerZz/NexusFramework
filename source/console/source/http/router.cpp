#include "headers.hpp"

namespace
{
  using Handler = void (*)();

  enum Method : uint8_t
  {
    GET = 1 << 0,
    POST = 1 << 1,
    ANY = GET | POST,
  };

  enum Flag : uint8_t
  {
    NONE = 0,

    TARGET = 1 << 0,

    OPEN = 1 << 1,
  };

  struct Route
  {
    std::string_view path;
    Handler handler;
    uint8_t flags;
    uint8_t methods = ANY;
  };

  using namespace cmds;

  constexpr Route routes[] = {
      {"/status", connection::status, OPEN},
      {"/version", connection::version, OPEN},
      {"/connect", connection::connect, OPEN},
      {"/disconnect", connection::disconnect, OPEN | TARGET},
      {"/unload", connection::unload, OPEN | TARGET},
      {"/metrics", connection::metrics, OPEN},
      {"/ps4debug_server", connection::ps4debug_server, NONE},
      {"/access_list", automation::access_list, NONE},
      {"/startup_commands", automation::startup_commands, NONE},
      {"/find_consoles", discovery::find_consoles, OPEN},

      {"/get_sys_info", sys::get_all, NONE},
      {"/get_sys_ids", sys::get_ids, NONE},
      {"/get_console_name", sys::get_name, NONE},
      {"/get_fw_version", sys::get_fw, NONE},
      {"/get_sys_type", sys::get_type, NONE},
      {"/get_sys_model", sys::get_model, NONE},
      {"/get_disk_info", sys::get_disk_info, NONE},
      {"/get_temperature", sys::get_temp, NONE},
      {"/get_username", sys::get_user, NONE},
      {"/get_sys_uptime", sys::get_uptime, NONE},
      {"/get_sys_freq", sys::get_cpu_freq, NONE},
      {"/get_sys_ip", sys::get_ip, NONE},
      {"/get_sys_stats", sys::get_stats, NONE},
      {"/get_app_list", sys::get_app_list, NONE},
      {"/get_app_icon", sys::get_app_icon, NONE},
      {"/get_net_info", sys::get_net_info, NONE},
      {"/get_storage", sys::get_storage, NONE},
      {"/get_users", sys::get_users, NONE},

      {"/fan_threshold", sys::fan_threshold, NONE},
      {"/ring_buzzer", sys::ring_buzzer, NONE},
      {"/set_led", sys::set_led, NONE},
      {"/send_notify", sys::send_notify, NONE},
      {"/launch_app", sys::launch_app, NONE},
      {"/launch_uri", sys::launch_uri, NONE},
      {"/system_state", sys::system_state, NONE},
      {"/exit_app", sys::exit_app, TARGET},
      {"/registry", sys::registry, NONE},
      {"/log_message", sys::log_message, NONE},
      {"/clear_web_cache", sys::clear_web_cache, NONE},

      {"/list_dir", files::list_dir, NONE},
      {"/download_file", files::download_file, NONE},
      {"/upload_file", files::upload_file, NONE},
      {"/delete_path", files::delete_path, NONE},
      {"/rename_path", files::rename_path, NONE},
      {"/make_dir", files::make_dir, NONE},
      {"/copy_path", files::copy_path, NONE},
      {"/copy_status", files::copy_status, NONE},
      {"/copy_cancel", files::copy_cancel, NONE},
      {"/hash_file", files::hash_file, NONE},
      {"/extract_zip", files::extract_zip, NONE},
      {"/fetch_url", files::fetch_url, NONE},
      {"/find_files", files::find_files, NONE},
      {"/path_size", files::path_size, NONE},
      {"/set_mode", files::set_mode, NONE},

      {"/send_payload", install::send_payload, NONE},
      {"/install_pkg", install::install_pkg, NONE},
      {"/install_status", install::install_status, NONE},
      {"/install_control", install::install_control, NONE},
      {"/uninstall_app", install::uninstall_app, NONE},

      {"/get_kern_base", kernel::get_kern_base, NONE},
      {"/get_kern_layout", kernel::get_kern_layout, NONE},
      {"/read_kern_memory", kernel::read_kern_memory, NONE},
      {"/write_kern_memory", kernel::write_kern_memory, NONE},
      {"/dump_kernel", kernel::dump_kernel, TARGET},
      {"/get_kern_maps", kernel::get_kern_maps, NONE},
      {"/read_phys_memory", kernel::read_phys_memory, NONE},
      {"/write_phys_memory", kernel::write_phys_memory, NONE},
      {"/find_kern_memory", scanner::find_kern_memory, NONE},
      {"/read_msr", kernel::read_msr, NONE},

      {"/get_proc_list", process::get_list, NONE},
      {"/get_proc_info", process::get_info, NONE},
      {"/get_proc_details", process::get_details, NONE},
      {"/get_base_address", process::get_base_address, NONE},
      {"/get_proc_threads", process::get_threads, NONE},
      {"/get_vm_maps", process::get_vm_maps, NONE},
      {"/kill_process", process::kill_process, NONE},
      {"/suspend_process", process::suspend_process, TARGET},
      {"/resume_process", process::resume_process, TARGET},

      {"/read_memory", memory::read_memory, NONE},
      {"/write_memory", memory::write_memory, NONE},
      {"/read_many", memory::read_many, NONE},
      {"/write_many", memory::write_many, NONE},
      {"/allocate_memory", memory::allocate_memory, TARGET},
      {"/free_memory", memory::free_memory, TARGET},
      {"/memory_protection", memory::memory_protection, TARGET},
      {"/list_allocations", memory::list_allocations, NONE},
      {"/dump_module", memory::dump_module, NONE},

      {"/load_elf", injection::load_elf, TARGET},
      {"/unload_elf", injection::unload_elf, TARGET},
      {"/load_module", injection::load_module, TARGET},
      {"/unload_module", injection::unload_module, TARGET},
      {"/get_module_handle", injection::get_module_handle, TARGET},
      {"/get_all_modules", injection::get_all_modules, TARGET},
      {"/resolve_symbol", injection::resolve_symbol, NONE},
      {"/rpc_call", injection::rpc_call, TARGET},
      {"/install_shellcode", injection::install_shellcode, TARGET},
      {"/detour_method", injection::detour_method, TARGET},
      {"/install_hooks", injection::install_hooks, TARGET},
      {"/remove_detour", injection::remove_detour, TARGET},
      {"/uninstall_hooks", injection::uninstall_hooks, TARGET},
      {"/list_hooks", injection::list_hooks, NONE},

      {"/aob_scan", scanner::aob_scan, NONE},
      {"/find_xrefs", scanner::find_xrefs, NONE},
      {"/scan_start", scanner::scan_start, NONE},
      {"/scan_next", scanner::scan_next, NONE},
      {"/scan_results", scanner::scan_results, NONE},
      {"/scan_status", scanner::scan_status, NONE},
      {"/scan_clear", scanner::scan_clear, NONE},
      {"/scan_cancel", scanner::scan_cancel, NONE},

      {"/debug_attach", debugger::attach, TARGET},
      {"/debug_detach", debugger::detach, TARGET},
      {"/debug_status", debugger::status, TARGET},
      {"/debug_events", debugger::events, NONE},
      {"/debug_stop", debugger::stop, TARGET},
      {"/debug_resume", debugger::resume, TARGET},
      {"/debug_continue", debugger::resume, TARGET},
      {"/debug_step", debugger::step, TARGET},
      {"/debug_threads", debugger::threads, TARGET},
      {"/debug_suspend_thread", debugger::suspend_thread, TARGET},
      {"/debug_resume_thread", debugger::resume_thread, TARGET},
      {"/debug_get_regs", debugger::get_regs, TARGET},
      {"/debug_set_regs", debugger::set_regs, TARGET},
      {"/debug_get_fpregs", debugger::get_fpregs, TARGET},
      {"/debug_set_fpregs", debugger::set_fpregs, TARGET},
      {"/debug_get_dbregs", debugger::get_dbregs, TARGET},
      {"/debug_set_dbregs", debugger::set_dbregs, TARGET},
      {"/debug_get_segments", debugger::get_segments, TARGET},
      {"/debug_set_segments", debugger::set_segments, TARGET},
      {"/debug_bp_add", debugger::bp_add, TARGET},
      {"/debug_bp_remove", debugger::bp_remove, TARGET},
      {"/debug_bp_enable", debugger::bp_enable, TARGET},
      {"/debug_bp_list", debugger::bp_list, NONE},
      {"/debug_wp_set", debugger::wp_set, TARGET},
      {"/debug_wp_clear", debugger::wp_clear, TARGET},
      {"/debug_wp_list", debugger::wp_list, TARGET},
      {"/debug_backtrace", debugger::backtrace, TARGET},
      {"/decode_insn", code::decode_insn, NONE},
      {"/assemble", code::assemble, NONE},
      {"/debug_dump", debugger::dump, TARGET},
      {"/debug_crash_dumps", debugger::crash_dumps, NONE},
  };

  const Route *find_route(std::string_view path)
  {
    for (const auto &route : routes)
      if (route.path == path)
        return &route;

    return nullptr;
  }

  uint8_t method_bit(std::string_view method)
  {
    if (method == "GET" || method == "HEAD")
      return GET;
    if (method == "POST")
      return POST;
    return 0;
  }

  pthread_mutex_t target_mutex = PTHREAD_MUTEX_INITIALIZER;

  std::atomic<const char *> target_holder{nullptr};

  struct TargetGuard
  {
    explicit TargetGuard(const Route &route) { target_holder = route.path.data(); }
    ~TargetGuard()
    {
      target_holder = nullptr;
      target_lock_release();
    }

    TargetGuard(const TargetGuard &) = delete;
    TargetGuard &operator=(const TargetGuard &) = delete;
  };

  void fail(const char *where, ErrorCode code, const char *prefix, const char *what,
            bool log) noexcept
  {
    try
    {
      send_error_response(code, std::string(prefix) + what);

      if (log)
        log_message("[http] %s: %s%s", where, prefix, what);
    }
    catch (...)
    {
      close_client_socket();
    }
  }

  void run(Handler handler, std::string_view path) noexcept
  {
    const char *const where = path.data();

    try
    {
      handler();
    }
    catch (const request_error &e)
    {
      fail(where, e.code, "", e.what(), false);
    }
    catch (const std::bad_alloc &)
    {
      fail(where, OPERATION_FAILED,
           "out of memory: the console could not allocate what the command needed; ",
           "ask for less (a smaller length=, count= or max=)", true);
    }
    catch (const std::length_error &e)
    {
      fail(where, OPERATION_FAILED, "out of memory: a buffer would be too large: ", e.what(),
           true);
    }
    catch (const std::system_error &e)
    {
      fail(where, OPERATION_FAILED, "", e.what(), true);
    }
    catch (const std::invalid_argument &e)
    {
      fail(where, INVALID_ARGS, "a parameter is not a valid number: ", e.what(), true);
    }
    catch (const std::out_of_range &e)
    {
      fail(where, INVALID_ARGS, "a parameter is out of range: ", e.what(), true);
    }
    catch (const std::exception &e)
    {
      fail(where, UNKNOWN_ERROR, "internal error: ", e.what(), true);
    }
    catch (...)
    {
      fail(where, UNKNOWN_ERROR, "internal error: ", "the command threw an unknown exception",
           true);
    }
  }

  pthread_mutex_t metrics_mutex = PTHREAD_MUTEX_INITIALIZER;
  uint64_t g_requests = 0;
  double g_latency_us = 0.0;
  const auto g_metrics_start = std::chrono::steady_clock::now();
}

void route_request()
{
  requestContext &ctx = req();

  if (ctx.method == "OPTIONS")
    return send_options_response();

  const std::string path = ctx.path == "/" ? "/status" : ctx.path;

  const Route *route = find_route(path);
  if (!route)
    return send_error_response(INVALID_CMD, "no command " + path);

  if (!(route->methods & method_bit(ctx.method)))
    return send_error_response(INVALID_CMD,
                               ctx.method + " is not accepted by " + path);

  if (ctx.is_library && !connected && !(route->flags & OPEN))
    return send_error_response(NOT_CONNECTED,
                               "call /connect first: a library caller must claim the payload, "
                               "and the claim is gone after the payload restarts or a "
                               "/disconnect");

  if (!ctx.binary_body && ctx.declared_length > (int64_t)raw_body().size())
    return send_error_response(INVALID_ARGS,
                               "the request body is incomplete or over 64MB: got " +
                                   std::to_string(raw_body().size()) + " of the " +
                                   std::to_string(ctx.declared_length) +
                                   " bytes its Content-Length announced");

  const auto start = std::chrono::steady_clock::now();

  if (route->flags & TARGET)
  {
    if (!target_lock_acquire(TARGET_LOCK_TIMEOUT_MS))
      return send_error_response(TARGET_BUSY, target_busy_detail());

    TargetGuard guard(*route);
    run(route->handler, route->path);
  }
  else
    run(route->handler, route->path);

  if (ctx.client >= 0)
    fail(route->path.data(), UNKNOWN_ERROR, "internal error: ",
         "the command finished without answering", true);

  api_metrics_record(std::chrono::duration<double, std::micro>(
                         std::chrono::steady_clock::now() - start)
                         .count());
}

bool has_route(std::string_view path) { return find_route(path) != nullptr; }

nlohmann::json call_command(const std::string &path, nlohmann::json params)
{
  struct ScopedRequest
  {
    requestContext &ctx = req();
    requestContext saved = std::exchange(ctx, requestContext{});

    ~ScopedRequest() { ctx = std::move(saved); }
  } request;

  nlohmann::json answer;
  request.ctx.method = "POST";
  request.ctx.path = path;
  request.ctx.body = std::move(params);
  request.ctx.capture = &answer;

  route_request();

  if (request.ctx.capture)
    answer = {{"ERROR", UNKNOWN_ERROR}, {"MESSAGE", path + " gave no answer"}};

  return answer;
}

bool command_failed(const nlohmann::json &answer)
{
  return answer.is_object() && answer.contains("ERROR") && answer.contains("MESSAGE");
}

std::string command_error(const nlohmann::json &answer)
{
  if (!command_failed(answer))
    return "";

  return answer.value("DETAIL", answer.value("MESSAGE", ""));
}

bool target_lock_acquire(unsigned timeout_ms)
{
  constexpr useconds_t POLL_US = 1000;
  const uint64_t limit_us = (uint64_t)timeout_ms * 1000u;

  for (uint64_t waited_us = 0; pthread_mutex_trylock(&target_mutex) != 0;
       waited_us += POLL_US)
  {
    if (waited_us >= limit_us)
      return false;

    usleep(POLL_US);
  }

  return true;
}

void target_lock_release() { pthread_mutex_unlock(&target_mutex); }

std::string target_busy_detail()
{
  const char *holder = target_holder.load();

  return std::string(holder ? holder : "another command") + " has held the target for over " +
         std::to_string(TARGET_LOCK_TIMEOUT_MS / 1000) +
         " s (ptrace commands run one at a time); retry when it finishes";
}

void api_metrics_record(double latency_us)
{
  MutexLock lock(metrics_mutex);
  g_requests++;
  g_latency_us += latency_us;
}

void api_metrics_snapshot(uint64_t *requests, double *latency_us,
                          double *uptime_s)
{
  MutexLock lock(metrics_mutex);
  *requests = g_requests;
  *latency_us = g_latency_us;
  *uptime_s = std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                            g_metrics_start)
                  .count();
}
