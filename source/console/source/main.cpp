#include "headers.hpp"
#include "web.hpp"

namespace
{
  void init_shell_ui_util()
  {
#ifdef __PROSPERO__
    const char *path = "/system_ex/common_ex/lib/libSceShellUIUtil.sprx";
#else
    const char *path = "/system/common/lib/libSceShellUIUtil.sprx";
#endif

    const int handle = sceKernelLoadStartModule(path, 0, 0, 0, 0, 0);
    if (handle <= 0)
    {
      log_message("[init] %s did not load (0x%X); launch_uri unavailable.", path,
                  handle);
      return;
    }

    auto initialize = (int (*)())system_symbol(handle, "sceShellUIUtilInitialize");

    sceShellUIUtilLaunchByUri = (decltype(sceShellUIUtilLaunchByUri))system_symbol(
        handle, "sceShellUIUtilLaunchByUri");

    if (!sceShellUIUtilLaunchByUri)
      log_message("[init] sceShellUIUtilLaunchByUri unresolved; "
                  "launch_uri unavailable.");

    if (!initialize)
    {
      log_message("[init] sceShellUIUtilInitialize unresolved; skipping.");
      return;
    }

    initialize();

    log_message("[init] launch_uri is available.");
  }

  void kill_other_instances()
  {
    const pid_t self = getpid();

    for (const auto &proc : get_proc_list())
      if (proc.exec == NAME && proc.process_id != self)
      {
        log_message("Killing duplicate process PID: %d", proc.process_id);
        kill(proc.process_id, SIGKILL);
      }
  }

  void initialize()
  {
    prepare_data_dir();

    signal(SIGPIPE, SIG_IGN);

    sceKernelSetProcessName(NAME);

    sceKernelLoadStartModule("/system/common/lib/libSceUserService.sprx", 0, 0, 0, 0, 0);

    sceNetCtlInit();
    init_shell_ui_util();

    user_service_init_params user_service_params{};
    user_service_params.priority = KERNEL_PRIO_FIFO_HIGHEST;
    sceUserServiceInitialize(&user_service_params);

    set_logger([](const char *line)
               { log_message("%.*s", (int)strcspn(line, "\n"), line); });

#ifdef __ORBIS__
    if (patch_ps4_ptrace())
      log_message("[init] patch_ps4_ptrace failed (errno %d)", errno);
#endif

    install_notify_icon();
    web::prepare_own_copy();

    kill_other_instances();
  }

  void start_thread(void *(*entry)(void *), const char *name)
  {
    pthread_t thread;

    if (pthread_create(&thread, nullptr, entry, nullptr) != 0)
    {
      log_message("[init] could not start the %s thread", name);
      return;
    }

    pthread_detach(thread);
  }
}

int main(void)
{
  kernel_lock_init();
  initialize();

  start_thread(threads::KLOG, "KLOG");
  start_thread(threads::API, "API");
  start_thread(threads::WEB, "Web");
  start_thread(threads::PS4DEBUG, "ps4debug");
  start_thread(threads::STARTUP, "startup");

  g_system_info.summary();
  log_all_stats();
  log_message("Successfully started! (PID: %d)", getpid());

  notify_debug(NAME " has loaded!");

  while (!unloaded)
    sleep(1);

  raise(SIGKILL);

  return EXIT_FAILURE;
}
