#include "headers.hpp"

namespace
{
  constexpr const char *ACCESS_FILE = DATA_DIR "access.json";
  constexpr const char *STARTUP_FILE = DATA_DIR "startup.json";
  constexpr size_t MAX_ADDRESSES = 64;
  constexpr size_t MAX_COMMANDS = 64;
  constexpr uint64_t MAX_WAIT = 600;
  constexpr unsigned GAME_POLL_S = 3;

  std::mutex g_access_lock;
  bool g_access_loaded = false;
  std::vector<uint32_t> g_allowed;

  std::mutex g_startup_lock;

  json read_list(const char *path)
  {
    std::ifstream file(path);
    const json list = json::parse(file, nullptr, false);
    return list.is_array() ? list : json::array();
  }

  std::string save_list(const char *path, const json &list)
  {
    if (list.empty())
      return unlink(path) == 0 || errno == ENOENT ? "" : errno_text(std::string("cannot remove ") + path, errno);

    make_dirs(DATA_DIR);
    const std::string part = std::string(path) + ".part";
    std::ofstream file(part, std::ios::trunc);
    file << list.dump(2);
    file.close();

    if (file.fail() || rename(part.c_str(), path) != 0)
      return errno_text(std::string("cannot write ") + path, errno);
    return "";
  }

  std::string text_of(uint32_t address)
  {
    char text[INET_ADDRSTRLEN] = {};
    struct in_addr in = {address};
    inet_ntop(AF_INET, &in, text, sizeof(text));
    return text;
  }

  bool parse_addresses(const json &list, std::vector<uint32_t> &out)
  {
    for (const json &item : list)
    {
      struct in_addr in;
      if (!item.is_string() || inet_pton(AF_INET, item.get<std::string>().c_str(), &in) != 1)
        return false;
      if (std::find(out.begin(), out.end(), in.s_addr) == out.end())
        out.push_back(in.s_addr);
    }
    return out.size() <= MAX_ADDRESSES;
  }

  void load_access()
  {
    if (g_access_loaded)
      return;

    g_access_loaded = true;
    if (!parse_addresses(read_list(ACCESS_FILE), g_allowed))
      g_allowed.clear();
  }

  bool valid_commands(const json &list, std::string &error)
  {
    if (!list.is_array() || list.size() > MAX_COMMANDS)
    {
      error = "commands= is a list of up to " + std::to_string(MAX_COMMANDS) + " commands";
      return false;
    }

    for (const json &item : list)
    {
      const std::string path = item.is_object() && item.contains("path") && item["path"].is_string()
                                   ? item["path"].get<std::string>()
                                   : "";
      if (path.empty() || !has_route(path))
      {
        error = "each command needs a path= that exists, got \"" + path.substr(0, 64) + "\"";
        return false;
      }
      if (path == "/unload" || path == "/startup_commands" || path == "/system_state")
      {
        error = path + " cannot run at startup";
        return false;
      }
      if (item.contains("params") && !item["params"].is_object())
      {
        error = "params of " + path + " must be an object";
        return false;
      }
      if (item.contains("title") && !item["title"].is_string())
      {
        error = "title of " + path + " must be a title ID";
        return false;
      }
      if (item.contains("wait") && (!item["wait"].is_number_unsigned() || item["wait"].get<uint64_t>() > MAX_WAIT))
      {
        error = "wait of " + path + " is a number of seconds up to " + std::to_string(MAX_WAIT);
        return false;
      }
    }
    return true;
  }

  void run_commands(const std::string &title, pid_t pid)
  {
    json list;
    {
      std::lock_guard<std::mutex> lock(g_startup_lock);
      list = read_list(STARTUP_FILE);
    }

    std::string error;
    if (!valid_commands(list, error))
      return;

    for (const json &item : list)
    {
      const std::string wanted = item.value("title", "");
      if (wanted != title && !(wanted == "*" && !title.empty()))
        continue;

      for (uint64_t left = item.value("wait", (uint64_t)0); left && !unloaded; left--)
        sleep(1);
      if (unloaded || (pid > 0 && kill(pid, 0) != 0 && errno == ESRCH))
        return;

      const std::string path = item["path"];
      json params = item.value("params", json::object());
      if (pid > 0 && !params.contains("pid"))
        params["pid"] = pid;

      const json answer = call_command(path, std::move(params));
      log_message("[startup] %s%s%s", path.c_str(), command_failed(answer) ? ": " : " done",
                  command_error(answer).c_str());
    }
  }

  bool waits_for_games()
  {
    std::lock_guard<std::mutex> lock(g_startup_lock);
    if (!path_exists(STARTUP_FILE))
      return false;

    for (const json &item : read_list(STARTUP_FILE))
      if (item.is_object() && !item.value("title", "").empty())
        return true;
    return false;
  }
}

bool access_allowed(struct in_addr from)
{
  if (from.s_addr == htonl(INADDR_LOOPBACK))
    return true;

  std::lock_guard<std::mutex> lock(g_access_lock);
  load_access();
  return g_allowed.empty() || std::find(g_allowed.begin(), g_allowed.end(), from.s_addr) != g_allowed.end();
}

namespace threads
{
  void *STARTUP(void *)
  {
    run_commands("", 0);

    pid_t last = -1;
    while (!unloaded)
    {
      sleep(GAME_POLL_S);
      if (!waits_for_games())
        continue;

      pid_t running = 0;
      std::string title;
      for (const process_info &p : get_proc_list())
        if (p.app_id && !p.tid.empty() && !p.tid.starts_with("NPXS"))
        {
          running = p.process_id;
          title = p.tid;
          break;
        }

      if (running && running != last)
        run_commands(title, running);
      last = running;
    }
    return nullptr;
  }
}

namespace cmds
{
  namespace automation
  {
    void access_list()
    {
      const json &body = req().body;
      const bool change = body.is_object() && body.contains("addresses");
      std::vector<uint32_t> wanted;

      if (change && (!body["addresses"].is_array() || !parse_addresses(body["addresses"], wanted)))
        return send_error_response(INVALID_ARGS, "addresses= is a list of up to " + std::to_string(MAX_ADDRESSES) +
                                                     " IPv4 addresses, or an empty list to allow everyone");

      const uint32_t mine = req().client_addr.sin_addr.s_addr;
      std::lock_guard<std::mutex> lock(g_access_lock);
      load_access();

      if (change)
      {
        if (!wanted.empty() && mine && mine != htonl(INADDR_LOOPBACK) &&
            std::find(wanted.begin(), wanted.end(), mine) == wanted.end())
          wanted.push_back(mine);

        json list = json::array();
        for (const uint32_t address : wanted)
          list.push_back(text_of(address));

        if (const std::string error = save_list(ACCESS_FILE, list); !error.empty())
          return send_error_response(OPERATION_FAILED, error);
        g_allowed = wanted;
      }

      json list = json::array();
      for (const uint32_t address : g_allowed)
        list.push_back(text_of(address));

      send_response({{"RESTRICTED", !g_allowed.empty()}, {"ADDRESSES", list}, {"YOU", text_of(mine)}});
    }

    void startup_commands()
    {
      const json &body = req().body;
      std::lock_guard<std::mutex> lock(g_startup_lock);

      if (body.is_object() && body.contains("commands"))
      {
        std::string error;
        if (!valid_commands(body["commands"], error))
          return send_error_response(INVALID_ARGS, error);
        if (error = save_list(STARTUP_FILE, body["commands"]); !error.empty())
          return send_error_response(OPERATION_FAILED, error);
      }

      const json list = read_list(STARTUP_FILE);
      send_response({{"COUNT", list.size()}, {"COMMANDS", list}});
    }
  }
}
