#include "headers.hpp"

namespace cmds
{
  namespace sys
  {
    namespace
    {
      json temps_json()
      {
        const auto temps = g_system_info.get_temperatures();
        return {{"CPU", temps.second}, {"SOC", temps.first}};
      }

      json disk_json()
      {
        return {{"%", g_system_info.get_disk_info(disk_info::PERCENT_USED)},
                {"TOTAL", g_system_info.get_disk_info(disk_info::TOTAL_SPACE)},
                {"USED", g_system_info.get_disk_info(disk_info::USED_SPACE)},
                {"FREE", g_system_info.get_disk_info(disk_info::FREE_SPACE)}};
      }
    }

    namespace
    {
      struct registry_api
      {
        int (*get_int)(uint32_t, int32_t *) = nullptr;
        int (*set_int)(uint32_t, int32_t) = nullptr;
        int (*get_text)(uint32_t, char *, uint32_t) = nullptr;
        int (*set_text)(uint32_t, const char *, uint32_t) = nullptr;

        registry_api()
        {
          for (const char *path : {"/system/common/lib/libSceRegMgr.sprx", "/system/priv/lib/libSceRegMgr.sprx"})
          {
            const int handle = sceKernelLoadStartModule(path, 0, nullptr, 0, 0, 0);
            if (handle <= 0)
              continue;

            get_int = reinterpret_cast<decltype(get_int)>(system_symbol(handle, "sceRegMgrGetInt"));
            set_int = reinterpret_cast<decltype(set_int)>(system_symbol(handle, "sceRegMgrSetInt"));
            get_text = reinterpret_cast<decltype(get_text)>(system_symbol(handle, "sceRegMgrGetStr"));
            set_text = reinterpret_cast<decltype(set_text)>(system_symbol(handle, "sceRegMgrSetStr"));
            break;
          }
        }

        bool ready() const { return get_int && set_int && get_text && set_text; }
      };

      bool private_key(uint32_t key, bool number)
      {
        constexpr uint32_t USERS = 0x07800000, USERS_END = 0x08000000;
        constexpr uint32_t PASSCODE = 0x0300, PASSCODE_END = 0x0500;
        const uint32_t category = key >> 24;

        if (key >= USERS && key < USERS_END)
          return !number || ((key & 0xFFFF) >= PASSCODE && (key & 0xFFFF) < PASSCODE_END);
        if (category == 0x38 || (category >= 0x41 && category <= 0x43) || category == 0x4F)
          return true;
        if (number)
          return false;

        for (const uint32_t open : {0x01, 0x02, 0x05, 0x07, 0x09, 0x0A, 0x0B, 0x0C})
          if (category == open)
            return false;
        return true;
      }
    }

    void get_ids()
    {
      send_response({{"IDPS", g_system_info.idps()},
                     {"PSID", g_system_info.psid()}});
    }

    void get_name() { send_response(g_system_info.name()); }

    void get_fw() { send_response(g_system_info.firmware_str()); }

    void get_type() { send_response(g_system_info.type()); }

    void get_model() { send_response(g_system_info.model()); }

    void get_temp() { send_response(temps_json()); }

    void get_user() { send_response(g_system_info.get_username()); }

    void get_uptime() { send_response(g_system_info.get_uptime()); }

    void get_ip() { send_response(g_system_info.get_ip_address()); }

    void get_cpu_freq() { send_response(g_system_info.get_cpu_frequency()); }

    void get_disk_info() { send_response(disk_json()); }

    void get_all()
    {
      json info;

      info["IDPS"] = g_system_info.idps();
      info["PSID"] = g_system_info.psid();
      info["NAME"] = g_system_info.name();
      info["FW"] = g_system_info.firmware_str();
      info["TYPE"] = g_system_info.type();
      info["MODEL"] = g_system_info.model();
      info["USER"] = g_system_info.get_username();
      info["UPTIME"] = g_system_info.get_uptime();
      info["IP"] = g_system_info.get_ip_address();
      info["CPU_FREQ"] = g_system_info.get_cpu_frequency();
      info["TEMPS"] = temps_json();
      info["DISK"] = disk_json();

      send_response(info);
    }

    void get_stats()
    {
      sys_stats s = get_sys_stats();

      json cores = json::array();
      for (float c : s.cores)
        cores.push_back(c);

      json info;
      info["CPU"] = {{"AVERAGE", s.average}, {"CORES", cores}};
      info["THREADS"] = s.threads;
      info["RAM"] = {{"USED", s.ram_used}, {"TOTAL", s.ram_total}};
      info["VRAM"] = {{"USED", s.vram_used}, {"TOTAL", s.vram_total}};
      info["TEMPS"] = temps_json();

      send_response(info);
    }

    constexpr unsigned long ICC_FAN_SET = 0xC01C8F07;
    constexpr unsigned long ICC_FAN_GET = 0xC01C8F08;
    constexpr size_t ICC_FAN_SIZE = 0x1C;
    constexpr size_t ICC_FAN_THRESHOLD = 5;

    static bool fan_read(int fd, uint8_t (&data)[ICC_FAN_SIZE])
    {
      memset(data, 0, sizeof(data));
      return ioctl(fd, ICC_FAN_GET, data) == 0 && data[0] == 0 && data[1] == 0;
    }

    static std::string fan_hex(const uint8_t (&data)[ICC_FAN_SIZE])
    {
      std::string out;
      char byte[4];
      for (uint8_t b : data)
      {
        snprintf(byte, sizeof(byte), "%02X", b);
        out += byte;
      }
      return out;
    }

    void fan_threshold()
    {
#ifdef __PROSPERO__
      constexpr int fan_default = 91, fan_min = 50, fan_max = 95;
#else
      constexpr int fan_default = 79, fan_min = 40, fan_max = 79;
#endif
      constexpr const char *FAN_FILE = DATA_DIR "fan.txt";
      constexpr int64_t SAME_BOOT_SECONDS = 120;

      auto booted_at = []() -> int64_t
      {
        timespec up{};
        clock_gettime(CLOCK_MONOTONIC, &up);
        return (int64_t)time(nullptr) - up.tv_sec;
      };

      auto remembered = [&]() -> int
      {
        int value = 0;
        long long boot = 0;
        if (FILE *f = fopen(FAN_FILE, "r"))
        {
          if (fscanf(f, "%d %lld", &value, &boot) != 2 || llabs(boot - booted_at()) > SAME_BOOT_SECONDS)
            value = 0;
          fclose(f);
        }
        return value >= fan_min && value <= fan_max ? value : 0;
      };

      int fd = open("/dev/icc_fan", O_RDONLY, 0);
      if (fd < 0)
      {
        const int err = errno;
        return send_error_response(OPERATION_FAILED,
                                   errno_text("could not open /dev/icc_fan", err));
      }

      uint8_t data[ICC_FAN_SIZE];
      bool read = fan_read(fd, data);

      auto answer = [&]()
      {
        const int last = remembered();
        json out{{"CURRENT", read ? data[ICC_FAN_THRESHOLD] : last ? last : fan_default},
                 {"DEFAULT", fan_default},
                 {"MIN", fan_min},
                 {"MAX", fan_max},
                 {"READ", read}};
        if (read)
          out["SETTINGS"] = fan_hex(data);
        return out;
      };

      const std::string limit_str = param("limit");
      if (limit_str.empty())
      {
        close(fd);
        return send_response(answer());
      }

      char *end = nullptr;
      errno = 0;
      const long parsed = strtol(limit_str.c_str(), &end, 10);
      if (errno || end == limit_str.c_str() || *end)
      {
        close(fd);
        return send_error_response(INVALID_ARGS,
                                   "limit= is a whole temperature in °C (" + std::to_string(fan_min) +
                                       "-" + std::to_string(fan_max) + "), got \"" +
                                       limit_str.substr(0, 32) + "\"");
      }
      const int limit = (int)std::clamp<long>(parsed, fan_min, fan_max);

      if (!read)
        memset(data, 0, sizeof(data));
      data[0] = data[1] = 0;
      data[ICC_FAN_THRESHOLD] = static_cast<uint8_t>(limit);

      const int result = ioctl(fd, ICC_FAN_SET, data);
      const int error = errno;
      const int status = data[0] | data[1] << 8;
      read = fan_read(fd, data);
      close(fd);

      if (result < 0 || status)
        return send_error_response(OPERATION_FAILED,
                                   result < 0
                                       ? errno_text("the console refused the fan threshold "
                                                    "(ioctl ICC_FAN_SET)",
                                                    error)
                                       : "the console refused the fan threshold (ICC result " +
                                             std::to_string(status) + ")");

      if (FILE *f = fopen(FAN_FILE, "w"))
      {
        fprintf(f, "%d %lld\n", limit, (long long)booted_at());
        fclose(f);
      }

      send_response(answer());
    }

    void ring_buzzer()
    {
      constexpr int64_t MAX_BEEPS = 10;
      constexpr int64_t DEFAULT_GAP_MS = 120, MIN_GAP_MS = 50, MAX_GAP_MS = 1000;
      constexpr int BEEP = 1, TRIPLE_BEEP = 2, CONTINUOUS = 6;

      if (!has_param("type"))
        return send_error_response(INVALID_ARGS, "type= is required");

      int64_t type = 0;
      if (!param_i64("type", type) || type < -1 || type > MAX_BEEPS)
        return send_error_response(INVALID_ARGS,
                                   "type= is -1 (continuous), 0 (stop) or 1-" +
                                       std::to_string(MAX_BEEPS) + " beeps");

      int64_t gap = DEFAULT_GAP_MS;
      if (has_param("gap") && (!param_i64("gap", gap) || gap < MIN_GAP_MS || gap > MAX_GAP_MS))
        return send_error_response(INVALID_ARGS, "gap= is " + std::to_string(MIN_GAP_MS) + " to " +
                                                     std::to_string(MAX_GAP_MS) + " milliseconds");

      if (type == -1)
        ::ring_buzzer(CONTINUOUS);
      else if (type == 0)
        ::ring_buzzer(0);
      else if (type == 3 && !has_param("gap"))
        ::ring_buzzer(TRIPLE_BEEP);
      else
        for (int64_t i = 0; i < type; ++i)
        {
          ::ring_buzzer(BEEP);
          if (i + 1 < type)
            usleep((useconds_t)gap * 1000);
        }

      send_response(SUCCESS_MESSAGE);
    }

    void set_led()
    {
      static const struct
      {
        const char *name;
        int (*show)();
      } states[] = {
          {"on", [] { return sceKernelIccIndicatorBootDone(); }},
          {"standby", [] { return sceKernelIccIndicatorStandby(); }},
          {"standby_boot", [] { return sceKernelIccIndicatorStandbyBoot(); }},
          {"standby_shutdown", [] { return sceKernelIccIndicatorStandbyShutdown(); }},
          {"shutdown", [] { return sceKernelIccIndicatorShutdown(); }},
      };

      const std::string wanted = to_lower(param_text("state"));

      for (const auto &state : states)
        if (wanted == state.name)
        {
          if (const int ret = state.show())
            return send_error_response(OPERATION_FAILED,
                                       "the console refused (" + to_hex((uint32_t)ret) + ")");
          return send_response(SUCCESS_MESSAGE);
        }

      send_error_response(INVALID_ARGS,
                          "state= is on, standby, standby_boot, standby_shutdown or shutdown");
    }

    void send_notify()
    {
      notification n;
      n.message = param_text("msg");
      if (n.message.empty())
        return send_error_response(INVALID_ARGS, "msg= is required");

      n.sub = param_text("sub");
      n.icon = param_text("icon");
      n.action = param_text("action");
      n.uri = param_text("uri");

      if (n.action.empty() != n.uri.empty())
        return send_error_response(INVALID_ARGS,
                                   "action= and uri= go together");

      if (const int result = notify(n); result < 0)
        return send_error_response(OPERATION_FAILED,
                                   "the console refused the notification (" + to_hex((uint32_t)result) +
                                       ")");

      send_response(SUCCESS_MESSAGE);
    }

    void launch_app()
    {
      const std::string tid = param("tid");

      if (tid.empty())
        return send_error_response(INVALID_ARGS, "tid= (the title id, e.g. CUSA00000) is required");

      launch_app_params params{};
      params.size = sizeof(params);
      params.enable_crash_report = 1;
      params.check_flag = LAUNCH_SKIP_SYSTEM_UPDATE_CHECK;

      sceUserServiceGetForegroundUser(&params.user_id);

      const char *argv[] = {nullptr};

#ifdef __ORBIS__
      const int ret = sceLncUtilLaunchApp(tid.c_str(), argv, &params);
#else
      const int ret = sceSystemServiceLaunchApp(tid.c_str(), argv, &params);
#endif

      if (ret < 0)
        return send_error_response(OPERATION_FAILED,
                                   "the console refused to launch " + tid + " (" +
                                       to_hex((uint32_t)ret) + "; is it installed?)");

      send_response(SUCCESS_MESSAGE);
    }

    void launch_uri()
    {
      const std::string uri = param_text("uri");

      if (uri.empty())
        return send_error_response(INVALID_ARGS, "uri= is required");

      if (!sceShellUIUtilLaunchByUri)
        return send_error_response(OPERATION_FAILED,
                                   "sceShellUIUtilLaunchByUri is not available on this firmware");

      launch_uri_params params{};
      params.size = sizeof(params);
      sceUserServiceGetForegroundUser(&params.user_id);

      if (const int ret = sceShellUIUtilLaunchByUri(uri.data(), &params); ret < 0)
        return send_error_response(OPERATION_FAILED, "the console refused the URI (" +
                                                         to_hex((uint32_t)ret) + ")");

      send_response(SUCCESS_MESSAGE);
    }

    void registry()
    {
      constexpr size_t MAX_TEXT = 1024;
      static const registry_api api;

      if (!api.ready())
        return send_error_response(OPERATION_FAILED, "this console's registry library did not load");

      const uint64_t key = need_number("key", 16);
      if (key > 0xFFFFFFFF)
        return send_error_response(INVALID_ARGS, "key= is a 32-bit number, such as 0x02000000");

      const std::string type = param_text("type").empty() ? "int" : to_lower(param_text("type"));
      if (type != "int" && type != "string")
        return send_error_response(INVALID_ARGS, "type= must be int or string");

      if (private_key((uint32_t)key, type == "int"))
        return send_error_response(INVALID_ARGS, "that key can hold an account, passcode or network secret");

      const bool change = has_param("value");
      std::string text = change ? param_text("value") : std::string();
      int ret = 0;
      json value;

      if (type == "int")
      {
        int64_t number = 0;
        if (change && (!param_i64("value", number) || number < INT32_MIN || number > UINT32_MAX))
          return send_error_response(INVALID_ARGS, "value= must be a 32-bit number");

        int32_t now = (int32_t)number;
        if (change)
          ret = api.set_int((uint32_t)key, now);
        if (ret == 0)
          ret = api.get_int((uint32_t)key, &now);
        value = now;
      }
      else
      {
        if (text.size() >= MAX_TEXT)
          return send_error_response(INVALID_ARGS, "value= is too long");

        std::vector<char> now(MAX_TEXT + 1);
        if (change)
          ret = api.set_text((uint32_t)key, text.c_str(), (uint32_t)text.size() + 1);
        if (ret == 0)
          ret = api.get_text((uint32_t)key, now.data(), MAX_TEXT);
        value = printable(now.data(), MAX_TEXT);
      }

      if (ret != 0)
        return send_error_response(ret < 0 && !change ? NOT_FOUND : OPERATION_FAILED,
                                   "the registry refused " + to_hex(key) + " as " + type + " (" +
                                       to_hex((uint32_t)ret) + ")");

      send_response({{"KEY", to_hex(key)}, {"TYPE", type}, {"VALUE", value}});
    }

    void system_state()
    {
      const std::string action = param("action");

      if (action.empty())
        return send_error_response(INVALID_ARGS, "action= is required: standby, reboot, turnoff or eject");

      int ret = 0;
      if (action == "standby")
        ret = sceSystemStateMgrEnterStandby();
      else if (action == "reboot")
        ret = sceSystemStateMgrReboot();
      else if (action == "turnoff")
        ret = sceSystemStateMgrTurnOff();
      else if (action == "eject")
        ret = sceShellCoreUtilRequestEjectDevice("/dev/cd0");
      else
        return send_error_response(INVALID_ARGS, "action= must be standby, reboot, turnoff or eject, got \"" +
                                                     action.substr(0, 32) + "\"");

      if (ret < 0)
        return send_error_response(OPERATION_FAILED, "the console refused " + action + " (" +
                                                         to_hex((uint32_t)ret) + ")");

      send_response(SUCCESS_MESSAGE);
    }

    void exit_app()
    {
      pid_t pid = get_running_app_pid();

      if (pid <= 0 || is_daemon_process())
        return send_error_response(NO_OPEN_APP,
                                   "no game or app is running (the home screen is not closed)");

      if (kill(pid, SIGKILL) != 0)
      {
        const int err = errno;
        return send_error_response(err == ESRCH ? NO_OPEN_APP : OPERATION_FAILED,
                                   errno_text("kill(" + std::to_string(pid) + ", SIGKILL) refused",
                                              err));
      }

      if (dbg::is_attached_to(pid))
        dbg::shutdown();
      else
        resume_target(pid);

      send_response(SUCCESS_MESSAGE);
    }

    void log_message()
    {
      const std::string msg = param_text("msg");

      if (msg.empty())
        return send_error_response(INVALID_ARGS, "msg= is required");

      ::log_message("%s", msg.c_str());

      send_response(SUCCESS_MESSAGE);
    }

    static bool valid_title_id(const std::string &tid)
    {
      return !tid.empty() && tid.size() <= 32 &&
             std::all_of(tid.begin(), tid.end(), [](char c)
                         { return std::isalnum((unsigned char)c) || c == '_'; });
    }

    static constexpr const char *APPMETA = "/user/appmeta/";

    void get_app_list()
    {
      const bool details = param_bool("details", true);

      DIR *dir = opendir(APPMETA);
      if (!dir)
      {
        const int err = errno;
        return send_error_response(OPERATION_FAILED,
                                   errno_text(std::string("cannot open ") + APPMETA, err));
      }

      std::vector<std::string> titles;

      while (struct dirent *entry = readdir(dir))
      {
        std::string tid = entry->d_name;

        if (tid == "addcont" || tid == "external" || !valid_title_id(tid))
          continue;

        struct stat st;
        if (stat((APPMETA + tid).c_str(), &st) == 0 && S_ISDIR(st.st_mode))
          titles.push_back(tid);
      }

      closedir(dir);
      std::sort(titles.begin(), titles.end());

      json list = json::array();

      for (const auto &tid : titles)
      {
        json app;
        app["TID"] = tid;
        app["ICON"] = path_exists((APPMETA + tid + "/icon0.png").c_str());

        if (details)
        {
#ifdef __PROSPERO__
          std::string name = parse_param_file("titleName", tid);
          std::string version = parse_param_file("contentVersion", tid);
          if (name.empty())
            name = parse_param_file("TITLE", tid);
          if (version.empty())
            version = parse_param_file("VERSION", tid);
#else
          std::string name = parse_param_file("TITLE", tid);
          std::string version = parse_param_file("APP_VER", tid);
          if (version.empty())
            version = parse_param_file("VERSION", tid);
#endif
          app["NAME"] = printable(name.c_str(), name.size());
          app["VERSION"] = printable(version.c_str(), version.size());
        }

        list.push_back(app);
      }

      send_response({{"COUNT", list.size()}, {"LIST", list}});
    }

    void get_app_icon()
    {
      std::string tid = param("tid");
      if (tid.empty())
        tid = param("titleId");
      if (tid.empty())
        tid = get_running_app_tid();

      for (char &c : tid)
        c = (char)std::toupper((unsigned char)c);

      if (!valid_title_id(tid))
        return send_error_response(INVALID_ARGS, "tid= is not a title id");

      const std::string path = APPMETA + tid + "/icon0.png";
      std::ifstream file(path, std::ios::binary);

      if (!file)
        return send_error_response(NOT_FOUND, "no icon for " + tid);

      std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),
                                 std::istreambuf_iterator<char>());

      if (bytes.empty() || bytes.size() > MAX_TRANSFER)
        return send_error_response(OPERATION_FAILED, "unreadable icon for " + tid);

      send_raw_file_response(bytes.data(), bytes.size(), tid + "_icon0.png",
                             "image/png");
    }

    static void remove_app_cache(const std::string &dir, int depth,
                                 json &removed, json &failed)
    {
      if (depth > 6)
        return;

      DIR *d = opendir(dir.c_str());
      if (!d)
        return;

      while (struct dirent *entry = readdir(d))
      {
        const std::string name = entry->d_name;
        if (name == "." || name == "..")
          continue;

        const std::string path = dir + "/" + name;
        struct stat st;
        if (lstat(path.c_str(), &st) != 0)
          continue;

        if (S_ISDIR(st.st_mode))
          remove_app_cache(path, depth + 1, removed, failed);
        else if (name.rfind("ApplicationCache.db", 0) == 0)
        {
          if (unlink(path.c_str()) == 0)
            removed.push_back(path);
          else
            failed.push_back(path + ": " + strerror(errno));
        }
      }

      closedir(d);
    }

    void clear_web_cache()
    {
      static constexpr const char *HOME = "/user/home";

      DIR *home = opendir(HOME);
      if (!home)
      {
        const int err = errno;
        return send_error_response(OPERATION_FAILED,
                                   errno_text(std::string("cannot open ") + HOME, err));
      }

      json removed = json::array();
      json failed = json::array();
      size_t count = 0;

      while (struct dirent *entry = readdir(home))
      {
        if (entry->d_name[0] == '.')
          continue;

        const std::string user = std::string(HOME) + "/" + entry->d_name;
        const size_t before = removed.size();
        remove_app_cache(user + "/webkit", 0, removed, failed);
        remove_app_cache(user + "/browser", 0, removed, failed);
        count += removed.size() - before;

#ifdef __PROSPERO__
        const std::string shell = user + "/webkit/shell";
        struct stat st;
        if (lstat(shell.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
        {
          std::vector<std::string> errors;
          size_t files = remove_tree(shell, &errors);
          for (const auto &e : errors)
            failed.push_back(e);
          if (files)
            removed.push_back(shell + " (" + std::to_string(files) + " files)");
          count += files;
        }
#endif
      }

      closedir(home);

      ::log_message("[web] cleared %zu offline cache file(s), %zu failed",
                    count, failed.size());

      send_response({{"COUNT", count},
                     {"REMOVED", removed},
                     {"FAILED", failed}});
    }

    void get_net_info()
    {
      enum : int
      {
        DEVICE = 1, ETHER_ADDR = 2, MTU = 3, LINK = 4, BSSID = 5, SSID = 6,
        WIFI_SECURITY = 7, RSSI_DBM = 8, RSSI_PERCENT = 9, CHANNEL = 10,
        IP_CONFIG = 11, DHCP_HOSTNAME = 12, IP_ADDRESS = 14, NETMASK = 15,
        DEFAULT_ROUTE = 16, PRIMARY_DNS = 17, SECONDARY_DNS = 18
      };

      auto get = [](int code, SceNetCtlInfo &info)
      {
        memset(&info, 0, sizeof(info));
        return sceNetCtlGetInfo(code, &info) == 0;
      };

      auto mac = [](const uint8_t *b)
      {
        char out[18];
        snprintf(out, sizeof(out), "%02X:%02X:%02X:%02X:%02X:%02X", b[0], b[1], b[2], b[3], b[4], b[5]);
        return std::string(out);
      };

      auto text = [](const SceNetCtlInfo &info)
      {
        const char *s = reinterpret_cast<const char *>(info._pad);
        return printable(s, strnlen(s, sizeof(info._pad)));
      };

      auto number = [](const SceNetCtlInfo &info)
      {
        uint32_t v;
        memcpy(&v, info._pad, sizeof(v));
        return v;
      };

      json out;
      SceNetCtlInfo info;

      if (get(DEVICE, info))
        out["DEVICE"] = number(info) == 1 ? "wireless" : "wired";
      if (get(LINK, info))
        out["CONNECTED"] = number(info) != 0;
      if (get(ETHER_ADDR, info))
        out["MAC"] = mac(info._pad);
      if (get(MTU, info))
        out["MTU"] = number(info);
      if (get(IP_CONFIG, info))
        out["IP_CONFIG"] = number(info) == 0 ? "dhcp" : number(info) == 1 ? "static" : "pppoe";

      static const std::pair<int, const char *> texts[] = {
          {IP_ADDRESS, "IP"}, {NETMASK, "NETMASK"}, {DEFAULT_ROUTE, "GATEWAY"},
          {PRIMARY_DNS, "DNS1"}, {SECONDARY_DNS, "DNS2"}, {DHCP_HOSTNAME, "HOSTNAME"}};
      for (const auto &t : texts)
        if (get(t.first, info) && info._pad[0])
          out[t.second] = text(info);

      if (out.value("DEVICE", "") == "wireless")
      {
        if (get(SSID, info))
          out["SSID"] = text(info);
        if (get(BSSID, info))
          out["BSSID"] = mac(info._pad);
        if (get(RSSI_DBM, info))
          out["RSSI_DBM"] = (int32_t)number(info);
        if (get(RSSI_PERCENT, info))
          out["SIGNAL"] = number(info);
        if (get(CHANNEL, info))
          out["CHANNEL"] = number(info);
      }

      send_response(out);
    }

    void get_storage()
    {
      const int count = getfsstat(nullptr, 0, MNT_NOWAIT);
      if (count <= 0)
      {
        const int err = count < 0 ? errno : 0;
        return send_error_response(OPERATION_FAILED,
                                   errno_text("getfsstat could not count the mounts", err));
      }

      std::vector<struct statfs> mounts((size_t)count + 4);
      const int got = getfsstat(mounts.data(), (long)(mounts.size() * sizeof(struct statfs)), MNT_NOWAIT);
      if (got <= 0)
      {
        const int err = got < 0 ? errno : 0;
        return send_error_response(OPERATION_FAILED,
                                   errno_text("getfsstat could not list the mounts", err));
      }

      const bool all = param_bool("all", false);

      json list = json::array();
      for (int i = 0; i < got; i++)
      {
        const struct statfs &m = mounts[(size_t)i];
        const uint64_t block = (uint64_t)m.f_bsize;

        if (!all && strncmp(m.f_mntonname, "/mnt/sandbox/", 13) == 0)
          continue;

        list.push_back({{"MOUNT", printable(m.f_mntonname, sizeof(m.f_mntonname))},
                        {"DEVICE", printable(m.f_mntfromname, sizeof(m.f_mntfromname))},
                        {"TYPE", printable(m.f_fstypename, sizeof(m.f_fstypename))},
                        {"TOTAL", block * (uint64_t)m.f_blocks},
                        {"FREE", block * (uint64_t)m.f_bavail},
                        {"READ_ONLY", (m.f_flags & MNT_RDONLY) != 0}});
      }

      send_response({{"COUNT", list.size()}, {"LIST", list}});
    }

    void get_users()
    {
      int32_t ids[4] = {-1, -1, -1, -1};
      if (const int ret = sceUserServiceGetLoginUserIdList(ids); ret != 0)
        return send_error_response(OPERATION_FAILED,
                                   "sceUserServiceGetLoginUserIdList failed (" +
                                       to_hex((uint32_t)ret) + ")");

      int foreground = -1;
      sceUserServiceGetForegroundUser(&foreground);

      json list = json::array();
      for (int32_t id : ids)
      {
        if (id == -1)
          continue;

        char name[32] = {};
        sceUserServiceGetUserName(id, name, sizeof(name));

        char hex[16];
        snprintf(hex, sizeof(hex), "%08X", (uint32_t)id);

        list.push_back({{"ID", (int64_t)id},
                        {"ID_HEX", hex},
                        {"NAME", printable(name, sizeof(name))},
                        {"FOREGROUND", id == foreground}});
      }

      send_response({{"COUNT", list.size()}, {"LIST", list}});
    }
  }
}
