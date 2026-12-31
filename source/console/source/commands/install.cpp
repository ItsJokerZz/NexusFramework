#include "headers.hpp"

namespace cmds
{
  namespace install
  {
    namespace
    {
      constexpr size_t MAX_INSTALLS = 32;

      struct Install
      {
        int id = 0;
        std::string source, uri, name, content_id;
        std::string title, version, version_before;
        time_t started = 0;
        int task = -1;
        int missed = 0;
        bool overwrite = false, paused = false, moving = false;
        std::string final_state, final_error;
        uint64_t done = 0, total = 0;
      };

      enum class Control
      {
        pause,
        resume,
        cancel
      };

      struct Progress
      {
        const char *state = "installing";
        uint64_t done = 0, total = 0;
        bool missed = false;
        std::string error;
      };

      pthread_mutex_t install_mutex = PTHREAD_MUTEX_INITIALIZER;
      std::deque<Install> g_installs;
      int g_next_id = 1;

      std::string sce_failure(const std::string &what, int code)
      {
        return what + " failed (" + to_hex((uint32_t)code) + ")";
      }

      const char *explain(uint32_t code)
      {
        switch (code)
        {
        case 0x80990088:
          return "it conflicts with the copy that is installed";
        case 0x80990015:
          return "the console already has a download task for it";
        case 0x80990086:
          return "it is already in the console's Downloads";
        case 0x80990019:
          return "the console no longer has this task";
        default:
          return (code & 0xFFFF0000) == 0x80B20000 ? "the console could not read the package from its source" : nullptr;
        }
      }

      std::string install_failure(const std::string &what, int code)
      {
        const char *reason = explain((uint32_t)code);
        return reason ? what + " failed: " + reason + " (" + to_hex((uint32_t)code) + ")" : sce_failure(what, code);
      }

      template <typename Fn>
      void want_symbol(int handle, const char *name, Fn &fn)
      {
        fn = reinterpret_cast<Fn>(system_symbol(handle, name));
      }

      template <typename Fn>
      void need_symbol(int handle, const char *name, Fn &fn)
      {
        want_symbol(handle, name, fn);
        if (!fn)
          throw request_error(OPERATION_FAILED, std::string(name) + " is not available on this firmware");
      }

      int need_module(const char *path)
      {
        const int handle = sceKernelLoadStartModule(path, 0, 0, 0, 0, 0);
        if (handle <= 0)
          throw request_error(OPERATION_FAILED, sce_failure(std::string("loading ") + path, handle));
        return handle;
      }

      constexpr const char *APP_INST_UTIL = "/system/common/lib/libSceAppInstUtil.sprx";

      std::string installer_path(const std::string &path)
      {
        return path.starts_with("/data/") ? "/user" + path : path;
      }

      bool is_url(const std::string &source)
      {
        return source.starts_with("http://") || source.starts_with("https://");
      }

#ifdef __PROSPERO__
      constexpr uint64_t SYSTEM_AUTH_ID = 0x4801000000000013, SHELLCORE_AUTH_ID = 0x3800000000000010;
      constexpr time_t QUIET_REINSTALL_S = 15, QUIET_UPDATE_S = 30 * 60;
      constexpr uint64_t SIZE_SLACK = 16ull << 20;

      uint64_t g_auth_id = SYSTEM_AUTH_ID;

      struct InstallerAuth
      {
        const uint64_t own = kernel_get_ucred_authid(getpid());
        const bool raised = own && own != g_auth_id && kernel_set_ucred_authid(getpid(), g_auth_id) == 0;

        InstallerAuth() = default;
        ~InstallerAuth()
        {
          if (raised)
            kernel_set_ucred_authid(getpid(), own);
        }

        InstallerAuth(const InstallerAuth &) = delete;
        InstallerAuth &operator=(const InstallerAuth &) = delete;
      };

      struct Installer
      {
        int (*initialize)() = nullptr;
        int (*install)(const app_install_meta *, app_install_package *, app_install_playgo *) = nullptr;
        int (*status)(const char *, app_install_status *) = nullptr;
        int (*pause)(const char *) = nullptr;
        int (*resume)(const char *) = nullptr;
        int (*cancel)(const char *) = nullptr;
        bool ready = false;

        void prepare()
        {
          if (ready)
            return;

          const int handle = need_module(APP_INST_UTIL);
          need_symbol(handle, "sceAppInstUtilInitialize", initialize);
          need_symbol(handle, "sceAppInstUtilInstallByPackage", install);
          need_symbol(handle, "sceAppInstUtilGetInstallStatus", status);
          want_symbol(handle, "sceAppInstUtilPauseInstall", pause);
          want_symbol(handle, "sceAppInstUtilResumeInstall", resume);
          want_symbol(handle, "sceAppInstUtilCancelInstall", cancel);

          if (const int ret = initialize())
            throw request_error(OPERATION_FAILED, sce_failure("sceAppInstUtilInitialize", ret));

          ready = true;
        }
      } installer;

      bool refused(int code)
      {
        return code == -1 || (uint32_t)code == 0x80B22404 || (uint32_t)code == 0x80B21106;
      }

      int request_install(Install &job)
      {
        const InstallerAuth auth;
        installer.prepare();

        app_install_meta meta{};
        meta.uri = job.uri.c_str();
        meta.ex_uri = "";
        meta.playgo_scenario_id = "";
        meta.content_id = "";
        meta.content_name = job.name.c_str();
        meta.icon_url = "";

        app_install_package package{};
        const auto playgo = std::make_unique<app_install_playgo>();
        const int ret = installer.install(&meta, &package, playgo.get());

        if (ret == 0)
          job.content_id.assign(package.content_id, strnlen(package.content_id, sizeof(package.content_id)));
        return ret;
      }

      void start(Install &job)
      {
        package_file package;

        if (!is_url(job.source))
        {
          package = read_package_file(job.source);
          if (package.declared > package.actual && package.declared - package.actual > SIZE_SLACK)
            throw request_error(INVALID_ARGS, job.source + " is incomplete: " + std::to_string(package.actual) +
                                                  " of " + std::to_string(package.declared) + " bytes");
          job.version = package.version;
          job.title = package.title();
          job.version_before = installed_title_version(job.title);
        }

        int ret = request_install(job);
        if (refused(ret))
        {
          const uint64_t before = g_auth_id;
          g_auth_id = before == SYSTEM_AUTH_ID ? SHELLCORE_AUTH_ID : SYSTEM_AUTH_ID;
          if (const int again = request_install(job); again == 0 || !refused(again))
            ret = again;
          else
            g_auth_id = before;
        }

        if (ret)
          throw request_error(OPERATION_FAILED, install_failure("starting the install of " + job.name, ret));

        if (job.title.empty())
        {
          package.content_id = job.content_id;
          job.title = package.title();
          job.version_before = installed_title_version(job.title);
        }
      }

      void settle_installed(Install &job, Progress &progress)
      {
        if (job.version_before.empty())
        {
          progress.state = "done";
          return;
        }

        const std::vector<int> before = version_parts(job.version_before), wanted = version_parts(job.version);
        const time_t quiet = time(nullptr) - job.started;

        if (wanted > before)
        {
          const std::vector<int> now = version_parts(installed_title_version(job.title));
          if (now >= wanted)
            progress.state = "done";
          else if (job.moving || quiet > QUIET_UPDATE_S)
          {
            progress.state = "error";
            progress.error = job.moving ? "the console finished, but " + job.title + " is still at version " +
                                              job.version_before + " instead of " + job.version
                                        : "the console never started this update; look in its Downloads";
          }
        }
        else if (job.moving)
          progress.state = "done";
        else if (quiet > QUIET_REINSTALL_S)
        {
          progress.state = "unknown";
          progress.error = "handed to the console, which reports no progress for a title that is already "
                           "installed; look in its Downloads";
        }
      }

      Progress progress_of(Install &job)
      {
        const InstallerAuth auth;
        alignas(16) uint8_t room[4096] = {};
        auto &status = *reinterpret_cast<app_install_status *>(room);

        Progress progress;

        if (const int ret = installer.status(job.content_id.c_str(), &status))
        {
          progress.missed = true;
          progress.error = install_failure("reading the install status", ret);
          return progress;
        }

        progress.done = status.downloaded_size;
        progress.total = status.total_size;

        const std::string_view state(status.status, strnlen(status.status, sizeof(status.status)));

        if (status.error.code || state == "error")
        {
          const std::string reason(status.error.description,
                                   strnlen(status.error.description, sizeof(status.error.description)));
          progress.state = "error";
          progress.error = install_failure("the install", status.error.code);
          if (!reason.empty() && !explain((uint32_t)status.error.code))
            progress.error += ": " + printable(reason.c_str(), reason.size());
        }
        else if (state == "playable")
          settle_installed(job, progress);
        else
          job.moving = true;

        return progress;
      }

      void finished(Install &) {}

      void control(Install &job, Control action)
      {
        const InstallerAuth auth;
        int (*const call)(const char *) = action == Control::pause    ? installer.pause
                                          : action == Control::resume ? installer.resume
                                                                      : installer.cancel;
        if (!call)
          throw request_error(OPERATION_FAILED, "this firmware has no call for that");
        if (const int ret = call(job.content_id.c_str()))
          throw request_error(OPERATION_FAILED, install_failure("the console's installer", ret));
      }
#else
      constexpr uint32_t BGFT_SYSMODULE = 0x8000002A;
      constexpr size_t BGFT_HEAP_SIZE = 1024 * 1024;
      constexpr uint32_t BGFT_TASK_DUPLICATE = 0x80990015;
      constexpr uint32_t BGFT_TASK_QUEUED = 0x80990086;
      constexpr uint32_t BGFT_ALREADY_INSTALLED = 0x80990088;
      constexpr int BGFT_SUBTYPES[] = {6, 7, 8, 9};

      constexpr size_t PKG_CONTENT_ID = 0x40, PKG_CONTENT_TYPE = 0x74, PKG_CONTENT_FLAGS = 0x78,
                       PKG_SIZE = 0x430, PKG_HEADER_SIZE = 0x438;

      struct Installer
      {
        int (*initialize)(bgft_heap *) = nullptr;
        int (*register_local)(bgft_param_ex *, int *) = nullptr;
        int (*register_url)(bgft_param *, int *) = nullptr;
        int (*start)(int) = nullptr;
        int (*progress)(int, bgft_progress *) = nullptr;
        int (*unregister)(int) = nullptr;
        int (*pause)(int) = nullptr;
        int (*resume)(int) = nullptr;
        int (*stop)(int) = nullptr;
        int (*find)(const char *, int, int *) = nullptr;
        std::vector<uint8_t> memory;
        bool ready = false;

        void prepare()
        {
          if (ready)
            return;

          uint32_t handle = 0;
          if (kernel_dynlib_handle(getpid(), "libSceBgft.sprx", &handle) != 0)
          {
            const int ret = sceSysmoduleLoadModuleInternal(BGFT_SYSMODULE);
            if (kernel_dynlib_handle(getpid(), "libSceBgft.sprx", &handle) != 0)
              throw request_error(OPERATION_FAILED, sce_failure("loading libSceBgft.sprx", ret));
          }

          need_symbol(handle, "sceBgftServiceInit", initialize);
          need_symbol(handle, "sceBgftServiceIntDownloadRegisterTaskByStorageEx", register_local);
          need_symbol(handle, "sceBgftServiceIntDebugDownloadRegisterPkg", register_url);
          need_symbol(handle, "sceBgftServiceDownloadStartTask", start);
          need_symbol(handle, "sceBgftServiceDownloadGetProgress", progress);
          need_symbol(handle, "sceBgftServiceIntDownloadUnregisterTask", unregister);
          want_symbol(handle, "sceBgftServiceDownloadPauseTask", pause);
          want_symbol(handle, "sceBgftServiceDownloadResumeTask", resume);
          want_symbol(handle, "sceBgftServiceDownloadStopTask", stop);
          want_symbol(handle, "sceBgftServiceDownloadFindTaskByContentId", find);

          memory.assign(BGFT_HEAP_SIZE, 0);
          bgft_heap heap{memory.data(), memory.size()};

          if (const int ret = initialize(&heap))
            throw request_error(OPERATION_FAILED, sce_failure("sceBgftServiceInit", ret));

          ready = true;
        }
      } installer;

      struct Package
      {
        std::string content_id;
        uint64_t size = 0;
        bool patch = false;
      };

      template <typename T>
      T big_endian(const uint8_t *bytes)
      {
        T value = 0;
        for (size_t i = 0; i < sizeof(T); i++)
          value = value << 8 | bytes[i];
        return value;
      }

      Package read_package(const std::string &path)
      {
        uint8_t header[PKG_HEADER_SIZE] = {};
        std::ifstream file(path, std::ios::binary);
        std::error_code error;
        const uint64_t actual = fs::file_size(path, error);

        if (!file.read(reinterpret_cast<char *>(header), sizeof(header)) || error)
          throw request_error(NOT_FOUND, "cannot read " + path);

        if (memcmp(header, "\x7F" "CNT", 4) != 0)
          throw request_error(INVALID_ARGS, path + " is not a PS4 package");

        Package package;
        package.size = big_endian<uint64_t>(header + PKG_SIZE);
        if (package.size != actual)
          throw request_error(INVALID_ARGS, path + " is incomplete: " + std::to_string(actual) + " of " +
                                                std::to_string(package.size) + " bytes");

        const char *id = reinterpret_cast<const char *>(header + PKG_CONTENT_ID);
        package.content_id.assign(id, strnlen(id, 36));

        const bool named = package.content_id.size() == 36 &&
                           std::all_of(package.content_id.begin(), package.content_id.end(), [](unsigned char c)
                                       { return std::isalnum(c) || c == '-' || c == '_'; });
        if (!named)
          throw request_error(INVALID_ARGS, path + " has no valid content ID");

        const uint32_t type = big_endian<uint32_t>(header + PKG_CONTENT_TYPE);
        const uint32_t flags = big_endian<uint32_t>(header + PKG_CONTENT_FLAGS);
        package.patch = type == 0x1E || (type == 0x1A && (flags & 0x40100000));

        return package;
      }

      template <typename Fn>
      void need_app_util(const char *name, Fn &fn)
      {
        int (*initialize)() = nullptr;
        const int handle = need_module(APP_INST_UTIL);
        need_symbol(handle, "sceAppInstUtilInitialize", initialize);
        need_symbol(handle, name, fn);
        initialize();
      }

      uint32_t app_slot(const std::string &content_id)
      {
        int (*primary_slot)(const char *, uint32_t *) = nullptr;
        need_app_util("sceAppInstUtilGetPrimaryAppSlot", primary_slot);

        uint32_t slot = 0;
        const std::string tid = content_id.substr(7, 9);

        if (const int ret = primary_slot(tid.c_str(), &slot))
          throw request_error(OPERATION_FAILED,
                              sce_failure("finding " + tid + ", which this package updates,", ret));

        return slot;
      }

      void remove_installed(const std::string &path)
      {
        int (*prepare)(const char *) = nullptr;
        need_app_util("sceAppInstUtilAppPrepareOverwritePkg", prepare);

        if (const int ret = prepare(path.c_str()))
          throw request_error(OPERATION_FAILED, sce_failure("removing the installed copy", ret));
      }

      void drop_task(int task)
      {
        if (installer.stop)
          installer.stop(task);
        installer.unregister(task);
      }

      bool drop_failed_task(const std::string &content_id)
      {
        if (!installer.find)
          return false;

        for (const int subtype : BGFT_SUBTYPES)
        {
          int task = -1;
          bgft_progress state{};
          if (installer.find(content_id.c_str(), subtype, &task) == 0 && task >= 0 &&
              installer.progress(task, &state) == 0 && state.error)
          {
            ::log_message("[install] dropped failed task %d for %s", task, content_id.c_str());
            return installer.unregister(task) == 0;
          }
        }
        return false;
      }

      int foreground_user()
      {
        int user = 0;
        if (const int ret = sceUserServiceGetForegroundUser(&user); ret < 0)
          throw request_error(OPERATION_FAILED, sce_failure("finding the signed-in user", ret));
        return user;
      }

      void start(Install &job)
      {
        const bool remote = is_url(job.source);
        const Package package = remote ? Package{} : read_package(job.source);

        installer.prepare();

        bgft_param_ex params{};
        if (package.patch)
          params.slot = app_slot(package.content_id);

        bgft_param &param = params.param;
        param.user_id = foreground_user();
        param.entitlement_type = 5;
        param.id = param.extra_url = param.icon = param.sku = param.release = param.type = param.subtype = "";
        param.url = job.uri.c_str();
        param.name = job.name.c_str();
        param.option = 0x10000;
        param.scenario = "0";
        param.size = package.size;

        int task = -1;
        const auto enlist = [&]
        {
          task = -1;
          return remote ? installer.register_url(&param, &task) : installer.register_local(&params, &task);
        };

        int ret = enlist();
        if (((uint32_t)ret == BGFT_TASK_QUEUED || (uint32_t)ret == BGFT_TASK_DUPLICATE) && !remote &&
            drop_failed_task(package.content_id))
          ret = enlist();

        if ((uint32_t)ret == BGFT_ALREADY_INSTALLED && !remote)
        {
          if (!job.overwrite)
            throw request_error(OPERATION_FAILED,
                                job.name + " is already installed; overwrite=1 removes that copy and installs this one");
          remove_installed(job.uri);
          ret = enlist();
        }

        if (ret || task < 0)
          throw request_error(OPERATION_FAILED, install_failure("registering " + job.name, ret));

        if (const int started = installer.start(task))
        {
          drop_task(task);
          throw request_error(OPERATION_FAILED, install_failure("starting the install of " + job.name, started));
        }

        job.task = task;
        job.content_id = package.content_id;
      }

      Progress progress_of(Install &job)
      {
        Progress progress;
        bgft_progress state{};

        if (const int ret = installer.progress(job.task, &state))
        {
          progress.missed = true;
          progress.error = install_failure("reading the install status", ret);
          return progress;
        }

        progress.total = state.length_total ? state.length_total : state.length;
        progress.done = state.length_total ? state.transferred_total : state.transferred;

        if (state.error)
        {
          progress.state = "error";
          progress.error = install_failure("the install", state.error);
        }
        else if (progress.total && progress.done >= progress.total && state.copying == 100 &&
                 (!state.count || state.index + 1 >= state.count))
          progress.state = "done";

        return progress;
      }

      void finished(Install &job)
      {
        if (job.final_state == "error")
          drop_task(job.task);
      }

      void control(Install &job, Control action)
      {
        if (action == Control::cancel)
          return drop_task(job.task);

        int (*const call)(int) = action == Control::pause ? installer.pause : installer.resume;
        if (!call)
          throw request_error(OPERATION_FAILED, "this firmware has no call for that");
        if (const int ret = call(job.task))
          throw request_error(OPERATION_FAILED, install_failure("the console's installer", ret));
      }
#endif

      std::string install_uri(const std::string &source)
      {
        if (!is_url(source))
        {
          std::error_code error;
          const fs::path real = fs::canonical(source, error);
          return installer_path(error ? source : real.string());
        }

        std::string url = source;
        try
        {
          url = http_final_url(source);
        }
        catch (const std::exception &e)
        {
          ::log_message("[install] could not follow the link: %s", e.what());
        }

        if (!to_lower(url).ends_with(".pkg"))
          url += url.find('?') == std::string::npos ? "?.pkg" : "&.pkg";
        return url;
      }

      json describe(Install &job)
      {
        constexpr int MAX_MISSED = 15;

        Progress progress;

        if (job.final_state.empty())
        {
          progress = progress_of(job);

          if (!progress.missed)
          {
            job.missed = 0;
            job.done = progress.done;
            job.total = progress.total;
          }
          else if (++job.missed >= MAX_MISSED)
            progress.state = "error";
          else
            progress.error.clear();

          if (std::string_view state = progress.state; state == "done" || state == "error")
          {
            job.final_state = state;
            job.final_error = progress.error;
            finished(job);
          }
          else if (job.paused)
            progress.state = "paused";
        }

        const bool over = !job.final_state.empty();
        const std::string &error = over ? job.final_error : progress.error;

        json out = {{"ID", job.id},
                    {"NAME", job.name},
                    {"SOURCE", job.source},
                    {"CONTENT_ID", job.content_id},
                    {"STATE", over ? job.final_state : progress.state},
                    {"DONE", job.done},
                    {"TOTAL", job.total}};

        if (!error.empty())
          out["ERROR_TEXT"] = error;

        return out;
      }

      constexpr uint16_t ELF_LOADER_PORT = 9021;
#ifdef __ORBIS__
      constexpr uint16_t BIN_LOADER_PORT = 9090;
#endif

      enum class PayloadKind
      {
        elf,
        self,
        raw
      };

      PayloadKind payload_kind(std::string_view data)
      {
        if (data.starts_with("\x7F" "ELF"))
          return PayloadKind::elf;
        if (data.starts_with("\x4F\x15\x3D\x1D") || data.starts_with("\x54\x14\xF5\xEE"))
          return PayloadKind::self;
        return PayloadKind::raw;
      }

      int connect_loader(uint16_t port)
      {
        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0)
          return -1;

        struct sockaddr_in address = {};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        if (::connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0)
          return fd;

        close(fd);
        return -1;
      }

      uint16_t loader_port(PayloadKind kind)
      {
        uint64_t chosen = 0;
        if (param_number("port", chosen))
        {
          if (chosen == 0 || chosen > UINT16_MAX)
            throw request_error(INVALID_ARGS, "port= must be between 1 and 65535");
          return (uint16_t)chosen;
        }

        if (kind != PayloadKind::raw)
          return ELF_LOADER_PORT;

#ifdef __ORBIS__
        return BIN_LOADER_PORT;
#else
        throw request_error(INVALID_ARGS, "BIN payloads only run on the PS4; the PS5 takes ELF files");
#endif
      }
    }

    void send_payload()
    {
      const std::string path = param_text("path");
      std::string file;
      std::string_view data = raw_body();

      if (!path.empty())
      {
        std::error_code error;
        const uint64_t size = fs::file_size(path, error);

        if (error)
          return send_error_response(NOT_FOUND, "cannot read " + path + ": " + error.message());
        if (size > MAX_TRANSFER)
          return send_error_response(INVALID_ARGS, path + " is over 64MB");

        file.resize((size_t)size);
        std::ifstream stream(path, std::ios::binary);
        if (!stream.read(file.data(), (std::streamsize)file.size()))
          return send_error_response(OPERATION_FAILED, "cannot read " + path);

        data = file;
      }
      else if (!req().binary_body || req().declared_length != (int64_t)data.size())
        return send_error_response(INVALID_ARGS, "path=, or the whole payload (64MB at most) as an "
                                                 "application/octet-stream body, is required");

      if (data.empty())
        return send_error_response(INVALID_ARGS, "the payload is empty");

      const uint16_t port = loader_port(payload_kind(data));
      const int fd = connect_loader(port);
      if (fd < 0)
        return send_error_response(NOT_FOUND, "no payload loader is listening on port " + std::to_string(port));

      const bool sent = send_all(fd, data.data(), data.size());
      close(fd);

      if (!sent)
        return send_error_response(OPERATION_FAILED,
                                   "the loader on port " + std::to_string(port) + " hung up part way");

      ::log_message("[payload] sent %zu bytes to port %u", data.size(), port);
      send_response({{"PORT", port}, {"SIZE", data.size()}});
    }

    void install_pkg()
    {
      Install job;
      job.source = param_text("url");

      if (job.source.empty())
      {
        job.source = param_text("path");
        if (job.source.empty() || job.source[0] != '/')
          return send_error_response(INVALID_ARGS, "url= (http or https) or path= (absolute) is required");
        if (!path_exists(job.source.c_str()))
          return send_error_response(NOT_FOUND, "no file at " + job.source);
      }
      else if (!is_url(job.source))
        return send_error_response(INVALID_ARGS, "url= must start with http:// or https://");

      job.name = param_text("name");
      if (job.name.empty())
        job.name = get_filename_from_path(job.source.substr(0, job.source.find('?')));
      if (job.name.empty())
        job.name = "Package";
      job.name.resize(std::min<size_t>(job.name.size(), 255));
      job.overwrite = param_bool("overwrite", false);
      job.uri = install_uri(job.source);

      MutexLock lock(install_mutex);

      job.started = time(nullptr);
      start(job);
      job.id = g_next_id++;

      ::log_message("[install] started %s (%s)", job.name.c_str(), job.content_id.c_str());

      g_installs.push_back(job);
      if (g_installs.size() > MAX_INSTALLS)
        g_installs.pop_front();

      send_response(describe(g_installs.back()));
    }

    void install_control()
    {
      const uint64_t id = need_number("id");
      const std::string action = param_text("action");

      if (action != "pause" && action != "resume" && action != "cancel")
        return send_error_response(INVALID_ARGS, "action= must be pause, resume or cancel");

      MutexLock lock(install_mutex);

      const auto job = std::find_if(g_installs.begin(), g_installs.end(),
                                    [&](const Install &one) { return (uint64_t)one.id == id; });
      if (job == g_installs.end())
        return send_error_response(NOT_FOUND, "no install with id " + std::to_string(id));
      if (!job->final_state.empty())
        return send_error_response(INVALID_ARGS, job->name + " is not installing any more");

      control(*job, action == "pause" ? Control::pause : action == "resume" ? Control::resume : Control::cancel);

      job->paused = action == "pause";
      if (action == "cancel")
        job->final_state = "cancelled";

      ::log_message("[install] %s %s", action.c_str(), job->name.c_str());
      send_response(describe(*job));
    }

    void install_status()
    {
      uint64_t id = 0;
      const bool one = param_number("id", id);

      MutexLock lock(install_mutex);
      json list = json::array();

      for (Install &job : g_installs)
        if (!one || (uint64_t)job.id == id)
          list.push_back(describe(job));

      if (one && list.empty())
        return send_error_response(NOT_FOUND, "no install with id " + std::to_string(id));

      if (one)
        return send_response(list[0]);

      send_response({{"COUNT", list.size()}, {"LIST", list}});
    }

    void uninstall_app()
    {
      std::string tid = param_text("tid");
      for (char &c : tid)
        c = (char)std::toupper((unsigned char)c);

      const bool valid = tid.size() == 9 &&
                         std::all_of(tid.begin(), tid.begin() + 4, [](unsigned char c) { return std::isalpha(c); }) &&
                         std::all_of(tid.begin() + 4, tid.end(), [](unsigned char c) { return std::isdigit(c); });

      if (!valid)
        return send_error_response(INVALID_ARGS, "tid= must be a title ID, such as CUSA00001");
      if (tid.starts_with("NPXS"))
        return send_error_response(INVALID_ARGS, tid + " is part of the system");
      if (get_running_app_tid() == tid)
        return send_error_response(INVALID_ARGS, tid + " is running; close it first");

      const bool update = param_bool("update", false);

      int (*initialize)() = nullptr;
      int (*exists)(const char *, int *) = nullptr;
      int (*uninstall)(const char *) = nullptr;

      MutexLock lock(install_mutex);
#ifdef __PROSPERO__
      const InstallerAuth auth;
#endif

      const int handle = need_module(APP_INST_UTIL);
      need_symbol(handle, "sceAppInstUtilInitialize", initialize);
      need_symbol(handle, "sceAppInstUtilAppExists", exists);
      need_symbol(handle, update ? "sceAppInstUtilAppUnInstallPat" : "sceAppInstUtilAppUnInstall", uninstall);
      initialize();

      int found = 0;
      if (const int ret = exists(tid.c_str(), &found))
        return send_error_response(OPERATION_FAILED, sce_failure("looking up " + tid, ret));
      if (!found)
        return send_error_response(NOT_FOUND, tid + " is not installed");

      if (const int ret = uninstall(tid.c_str()))
        return send_error_response(OPERATION_FAILED,
                                   sce_failure("uninstalling " + std::string(update ? "the update of " : "") + tid, ret));

      ::log_message("[install] uninstalled %s%s", tid.c_str(), update ? " (update only)" : "");
      send_response({{"TID", tid}, {"UPDATE_ONLY", update}});
    }
  }
}
