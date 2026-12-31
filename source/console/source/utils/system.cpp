#include "headers.hpp"
#include "assets.hpp"

std::string string_to_hex(const uint8_t *src, size_t len)
{
  static constexpr char hex_chars[] = "0123456789ABCDEF";
  std::string result;
  result.reserve(len * 2);

  for (size_t i = 0; i < len; i++)
  {
    result.push_back(hex_chars[src[i] >> 4]);
    result.push_back(hex_chars[src[i] & 0x0F]);
  }

  return result;
}

std::string get_filename_from_path(const std::string &full_path)
{
  const size_t last_slash = full_path.find_last_of("/\\");
  return (last_slash == std::string::npos) ? full_path
                                           : full_path.substr(last_slash + 1);
}

bool path_exists(const char *path)
{
  struct stat st;
  return stat(path, &st) == 0;
}

bool make_dirs(const std::string &path)
{
  int failure = 0;

  for (size_t at = path.find('/', 1);; at = path.find('/', at + 1))
  {
    if (mkdir(path.substr(0, at).c_str(), 0777) != 0 && errno != EEXIST)
      failure = errno;
    if (at == std::string::npos)
      break;
  }

  struct stat st;
  if (stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
    return true;

  errno = failure ? failure : ENOTDIR;
  return false;
}

static constexpr int REMOVE_DEPTH_MAX = 32;

static size_t remove_tree_at(const std::string &path, std::vector<std::string> *failed,
                             int depth)
{
  struct stat st;
  if (lstat(path.c_str(), &st) != 0)
    return 0;

  if (!S_ISDIR(st.st_mode))
  {
    if (unlink(path.c_str()) == 0)
      return 1;
    if (failed)
      failed->push_back(path + ": " + strerror(errno));
    return 0;
  }

  size_t count = 0;

  if (depth < REMOVE_DEPTH_MAX)
    if (DIR *dir = opendir(path.c_str()))
    {
      while (struct dirent *entry = readdir(dir))
      {
        const std::string name = entry->d_name;
        if (name != "." && name != "..")
          count += remove_tree_at(path + "/" + name, failed, depth + 1);
      }
      closedir(dir);
    }

  if (rmdir(path.c_str()) != 0 && errno != ENOENT && failed)
    failed->push_back(path + ": " + strerror(errno));

  return count;
}

size_t remove_tree(const std::string &path, std::vector<std::string> *failed)
{
  return remove_tree_at(path, failed, 0);
}

void write_file(const std::filesystem::path &path, std::string_view content,
                bool overwrite)
{
  if (std::ofstream file{path, std::ios::binary | (overwrite ? std::ios::trunc
                                                             : std::ios::app)})
    file.write(content.data(), content.size());
}

static bool read_small_file(const std::string &path, std::string &out,
                            size_t max = 4 * 1024 * 1024)
{
  FILE *file = fopen(path.c_str(), "rb");
  if (!file)
    return false;

  bool ok = false;

  if (fseek(file, 0, SEEK_END) == 0)
  {
    const long size = ftell(file);

    if (size > 0 && (size_t)size <= max && fseek(file, 0, SEEK_SET) == 0)
    {
      out.resize((size_t)size);
      ok = fread(out.data(), 1, out.size(), file) == out.size();
    }
  }

  fclose(file);
  return ok;
}

static bool sfo_plausible(const std::string &data)
{
  if (data.size() < sizeof(SfoHeader))
    return false;

  SfoHeader header;
  memcpy(&header, data.data(), sizeof(header));

  constexpr uint32_t SFO_MAGIC = 0x46535000;

  return header.magic == SFO_MAGIC &&
         header.entryCount <= (data.size() - sizeof(SfoHeader)) / sizeof(SfoEntry) &&
         header.keyTabOffs <= data.size() && header.dataTabOffs <= data.size();
}

#ifdef __PROSPERO__
static std::string rtrim_copy(const std::string &s)
{
  size_t end = s.find_last_not_of(" \t\r\n");
  return end == std::string::npos ? "" : s.substr(0, end + 1);
}

static const json *json_get_dotted(const json &j, std::string_view dotted)
{
  const json *cur = &j;
  size_t start = 0;
  while (start <= dotted.size())
  {
    size_t dot = dotted.find('.', start);
    std::string key = dot == std::string::npos
                          ? std::string(dotted.substr(start))
                          : std::string(dotted.substr(start, dot - start));
    if (!cur->is_object())
      return nullptr;
    auto it = cur->find(key);
    if (it == cur->end())
      return nullptr;
    cur = &(*it);
    if (dot == std::string::npos)
      break;
    start = dot + 1;
  }
  return cur;
}

static bool json_find_key_anywhere(const json &j, std::string_view key,
                                   const json *&out)
{
  if (j.is_object())
  {
    for (auto it = j.begin(); it != j.end(); ++it)
    {
      if (it.key() == key)
      {
        out = &(*it);
        return true;
      }
      if (json_find_key_anywhere(it.value(), key, out))
        return true;
    }
    return false;
  }
  if (j.is_array())
  {
    for (const auto &el : j)
      if (json_find_key_anywhere(el, key, out))
        return true;
    return false;
  }
  return false;
}

static std::string json_to_string_trim(const json &v)
{
  if (v.is_string())
    return rtrim_copy(v.get<std::string>());
  return v.dump();
}
#endif

std::string sfo_text(const std::string &data, const std::string &key)
{
  if (!sfo_plausible(data))
    return "";
  return SfoReader(reinterpret_cast<const u8 *>(data.data()), data.size()).GetValueFor<std::string>(key);
}

std::string parse_param_file(std::string_view key, const std::string &title_id)
{
  const std::string tid = title_id.empty() ? get_running_app_tid() : title_id;
  const std::string key_text(key);

  const std::string dirs[] = {
      "/system_data/priv/appmeta/" + tid + "/",
      "/system/vsh/app/" + tid + "/sce_sys/",
      "/system_ex/app/" + tid + "/sce_sys/",
      "/user/appmeta/" + tid + "/"};

  std::string data;

  for (const auto &dir : dirs)
  {
    if (!read_small_file(dir + "param.sfo", data) || !sfo_plausible(data))
      continue;

    SfoReader sfo(reinterpret_cast<const u8 *>(data.data()), data.size());

    std::string text = sfo.GetValueFor<std::string>(key_text);
    if (!text.empty())
      return text;

    uint32_t number = sfo.GetValueFor<uint32_t>(key_text);
    if (number != 0)
      return std::to_string(number);
  }

#ifdef __PROSPERO__
  for (const auto &dir : dirs)
  {
    if (!read_small_file(dir + "param.json", data))
      continue;

    json j = json::parse(data, nullptr, false);
    if (j.is_discarded())
      continue;

    if (key.find('.') != std::string_view::npos)
      if (const json *node = json_get_dotted(j, key))
        return json_to_string_trim(*node);

    const json *hit = nullptr;
    if (json_find_key_anywhere(j, key, hit))
      return json_to_string_trim(*hit);
  }
#endif

  return "";
}

void log_message(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  int len = std::vsnprintf(nullptr, 0, fmt, args);
  va_end(args);

  if (len <= 0)
    return;

  std::string line(len + 2, '\0');
  va_start(args, fmt);
  std::vsnprintf(line.data(), len + 1, fmt, args);
  va_end(args);

  line[len] = '\r';
  line[len + 1] = '\n';

  klog_printf("%s", line.c_str());
  write_file(LOG_FILE, line);
}

template <size_t N> static void copy_text(char (&dst)[N], const std::string &src)
{
  const size_t len = std::min(src.size(), N - 1);
  memcpy(dst, src.data(), len);
  dst[len] = '\0';
}

struct notify_icon_pair
{
  const char *ps4;
  const char *ps5;
};

static constexpr notify_icon_pair NOTIFY_ICONS[] = {
    {"tex_icon_system", "system"},
    {"tex_icon_ban", "no_operation_allowed"},
    {"tex_default_icon_notification", "notification"},
    {"tex_default_icon_message", "messages"},
    {"tex_default_icon_friend", "friend"},
    {"tex_default_icon_trophy", "trophies"},
    {"tex_default_icon_download", "download"},
    {"tex_default_icon_upload_16_9", "upload"},
    {"tex_default_icon_cloud_client", "online_storage"},
    {"tex_default_icon_activity", "history"},
    {"tex_default_icon_shareplay", "share_play"},
    {"tex_default_icon_share_screen", "share_screen"},
    {"tex_default_icon_tips", "information"},
    {"tex_default_icon_events", "date"},
    {"tex_default_icon_community", "people"},
    {"tex_default_icon_team", "people"},
    {"tex_default_icon_tournament", "tournament"},
    {"tex_default_icon_game", "game"},
    {"tex_default_icon_psplus", "ps_plus"},
    {"tex_default_avatar", "person"},
    {"tex_icon_capture", "capture_still"},
    {"tex_icon_start_rec", "video"},
    {"tex_icon_broadcast", "broadcast"},
    {"tex_icon_live_start", "broadcast_live"},
    {"tex_icon_party", "party"},
    {"tex_icon_family", "family"},
    {"tex_icon_shareplay", "share_play"},
    {"tex_icon_connect", "network"},
    {"tex_icon_psnow_toast", "ps_now"},
    {"tex_icon_psplus_toast", "ps_plus"},
    {"tex_audio_device_mic", "mic"},
    {"tex_audio_device_morpheus", "psvr"},
    {"tex_device_mic", "mic"},
    {"tex_device_morpheus", "psvr"},
    {"tex_device_battery_0", "battery_empty"},
    {"tex_device_battery_1", "battery_low"},
    {"tex_device_battery_2", "battery_half"},
    {"tex_device_battery_3", "battery_full"},
    {"tex_device_battery_nocharge", "battery_unknown"},
    {"tex_device_controller", "ps5_wireless_controller"},
    {"tex_device_keyboard", "keyboard"},
    {"tex_device_move", "psmove"},
    {"tex_device_blaster", "psvr_aimcontroller"},
    {"tex_device_remote", "remote_controller"},
    {"tex_device_comp_app", "smartphone_tablet"},
    {"tex_morpheus_trophy_bronze", "trophy_grade4_bronze"},
    {"tex_morpheus_trophy_silver", "trophy_grade3_silver"},
    {"tex_morpheus_trophy_gold", "trophy_grade2_gold"},
    {"tex_morpheus_trophy_platinum", "trophy_grade1_platinum"},
};

struct notify_icon
{
  std::string uri;
  std::string name;
};

static notify_icon resolve_notify_icon(const std::string &icon)
{
  const std::string logo = path_exists(notify_icon_path().c_str()) ? notify_icon_path() : "";
  const std::string file = icon.rfind("file://", 0) == 0 ? icon.substr(7) : icon;

  if (icon.empty())
    return {logo, ""};

  if (file[0] == '/')
    return {path_exists(file.c_str()) ? file : "", ""};

  if (icon.rfind("http://", 0) == 0 || icon.rfind("https://", 0) == 0)
    return {icon, ""};

  const size_t slash = icon.rfind('/');
  const std::string name = slash == std::string::npos ? icon : icon.substr(slash + 1);
  const bool texture = name.rfind("tex_", 0) == 0;

#ifdef __PROSPERO__
  if (!texture)
    return {"", name};

  for (const notify_icon_pair &pair : NOTIFY_ICONS)
    if (name == pair.ps4)
      return {"", pair.ps5};
#else
  if (icon.rfind("cxml://", 0) == 0)
    return {icon, ""};

  if (texture)
    return {"cxml://psnotification/" + name, ""};

  for (const notify_icon_pair &pair : NOTIFY_ICONS)
    if (name == pair.ps5)
      return {std::string("cxml://psnotification/") + pair.ps4, ""};
#endif

  return {logo, ""};
}

#ifdef __PROSPERO__
static std::string toast_time(const struct timespec &now, int later)
{
  const time_t at = now.tv_sec + later;
  struct tm parts{};
  gmtime_r(&at, &parts);

  char out[32];
  snprintf(out, sizeof(out), "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ",
           parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday,
           parts.tm_hour, parts.tm_min, parts.tm_sec,
           (long)(now.tv_nsec / 1000000));
  return out;
}

static int send_toast(const notification &n, const notify_icon &icon)
{
  const std::string upper = n.sub.empty()
                                ? std::string(NAME " v") + payload_version + " by ItsJokerZz"
                                : n.message;
  const std::string &lower = n.sub.empty() ? n.message : n.sub;

  const bool button = !n.action.empty() && !n.uri.empty();

  struct timespec now{};
  clock_gettime(CLOCK_REALTIME, &now);

  json toast;
  json &raw = toast["rawData"];
  json &view = raw["viewData"];
  json &summary = raw["platformViews"]["previewDisabled"]["viewData"];

  raw["viewTemplateType"] = button ? "InteractiveToastTemplateB" : "ToastTemplateB";
  raw["channelType"] = "Downloads";
  raw["useCaseId"] = nullptr;
  raw["toastOverwriteType"] = "No";
  raw["isImmediate"] = true;
  raw["priority"] = 100;

  if (!icon.uri.empty())
    view["icon"] = {{"type", "Url"}, {"parameters", {{"url", icon.uri}}}};
  else
    view["icon"] = {{"type", "Predefined"},
                    {"parameters", {{"icon", icon.name.empty() ? "notification" : icon.name}}}};

  view["subMessage"]["body"] = upper;
  view["message"]["body"] = lower;

  if (button)
  {
    json &action = view["actions"].emplace_back();
    action["actionName"] = n.action;
    action["actionType"] = "DeepLink";
    action["defaultFocus"] = true;
    action["parameters"]["actionUrl"] = n.uri;
  }

  summary["icon"] = {{"type", "Predefined"}, {"parameters", {{"icon", "download"}}}};
  summary["message"]["body"] = std::string(NAME) + " Notification";

  const std::string created = toast_time(now, 0);
  toast["createdDateTime"] = created;
  toast["updatedDateTime"] = created;
  toast["expirationDateTime"] = toast_time(now, 30);
  toast["localNotificationId"] =
      std::to_string(0x05F5E100 + arc4random_uniform(0x3B9AC9FF));

  return sceNotificationSend(SCE_NOTIFICATION_LOCAL_USER_ID_SYSTEM, true,
                             toast.dump().c_str());
}
#endif

int notify(const notification &n)
{
  const notify_icon icon = resolve_notify_icon(n.icon);

  notify_request request{};

#ifdef __PROSPERO__
  if (send_toast(n, icon) == 0)
    return 0;

  copy_text(request.message, n.sub.empty() ? n.message : n.message + "\n" + n.sub);
#else
  request.target_id = -1;
  copy_text(request.message, n.sub.empty() ? n.message : n.message + "\n" + n.sub);

  if (!icon.uri.empty())
  {
    request.use_icon = true;
    copy_text(request.icon_uri, icon.uri[0] == '/' ? "file://" + icon.uri : icon.uri);
  }
#endif

  return sceKernelSendNotificationRequest(0, &request, sizeof(request), false);
}

void notify_debug(const char *fmt, ...)
{
  char message[1024];

  va_list args;
  va_start(args, fmt);
  vsnprintf(message, sizeof(message), fmt, args);
  va_end(args);

  notify({message});
}

void prepare_data_dir()
{
  make_dirs(DATA_DIR);
  rename("/data/" NAME "-hooks.json", HOOKS_FILE);
  rename("/data/" NAME "-modules.json", MODULES_FILE);

  for (const char *old : {LOG_FILE, "/data/" NAME ".log", DATA_DIR "NF-logo.png", "/system_tmp/NF-fan.txt"})
    unlink(old);
}

static std::string g_notify_icon;

const std::string &notify_icon_path() { return g_notify_icon; }

void install_notify_icon()
{
  g_notify_icon = "/user" DATA_DIR "logo.png";

  struct stat st{};
  if (!stat(g_notify_icon.c_str(), &st) && (size_t)st.st_size == embedded::nexus_icon_size)
    return;

  write_file(g_notify_icon,
             std::string_view(reinterpret_cast<const char *>(embedded::nexus_icon),
                              embedded::nexus_icon_size),
             true);
  chmod(g_notify_icon.c_str(), 0777);
}

static kernel_sw_info read_sw_version()
{
  kernel_sw_info info{};
#ifdef __PROSPERO__
  sceKernelGetProsperoSystemSwVersion(&info);
#else
  sceKernelGetSystemSwVersion(&info);
#endif
  return info;
}

uint32_t system_info::init_info::init_firmware_int()
{
  return read_sw_version().version;
}

std::string system_info::init_info::init_firmware_str()
{
  const kernel_sw_info info = read_sw_version();
  const std::string_view text(info.version_string,
                              strnlen(info.version_string, sizeof(info.version_string)));

  auto digit = [](char c) { return c >= '0' && c <= '9'; };

  size_t at = 0;
  while (at < text.size() && (text[at] == ' ' || text[at] == '\t'))
    at++;

  size_t dot = at;
  while (dot < text.size() && digit(text[dot]))
    dot++;

  if (dot > at && dot + 2 < text.size() && text[dot] == '.' && digit(text[dot + 1]) &&
      digit(text[dot + 2]))
    return std::string(text.substr(at, dot - at)) + "." + std::string(text.substr(dot + 1, 2));

  if (info.version)
  {
    char buf[16];
    snprintf(buf, sizeof(buf), "%x.%02x", (unsigned)(info.version >> 24),
             (unsigned)((info.version >> 16) & 0xFF));
    return buf;
  }

  return std::string(text.substr(at));
}

namespace
{
  bool port_in_use(uint16_t port)
  {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
      return false;

    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    const bool taken = bind(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0 &&
                       errno == EADDRINUSE;
    close(fd);
    return taken;
  }

  bool is_dir(const char *path)
  {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
  }
}

std::string system_info::init_info::init_hen_name(bool ps5)
{
  if (ps5)
  {
    if (find_pid_by_exec("etaHEN Utility Daemon") > 0)
      return "etaHEN";
    if (find_pid_by_exec("nexHEN Daemon") > 0)
      return "nexHEN";
    return "N/A";
  }

  if (find_pid_by_exec("nexHEN Daemon") > 0)
    return "nexHEN";

  const bool ps4hen = path_exists("/user/temp/hen.installed");

  if (port_in_use(9090) || (!ps4hen && is_dir("/data/GoldHEN")))
    return "GoldHEN";

  if (ps4hen)
    return "PS4HEN";

  return "N/A";
}

std::string system_info::init_info::init_type()
{
  if (path_exists("/system/priv/lib/libSceDeci5Dtracep.sprx"))
    return "DEX";
  if (path_exists("/system/priv/lib/libSceDeci5Ttyp.sprx"))
    return "TEST";
  return "CEX";
}

std::string system_info::init_info::init_model()
{
  char model[64]{};
  sceKernelGetHwModelName(model);
  return std::string(model, strnlen(model, sizeof(model))).substr(0, 9);
}

std::string system_info::init_info::init_system_name()
{
  char name[65]{};
  sceSystemServiceParamGetString(SYSTEM_SERVICE_PARAM_ID_SYSTEM_NAME, name,
                                 sizeof(name));
  return std::string(name, strnlen(name, sizeof(name)));
}

std::string system_info::init_info::init_psid()
{
  uint8_t psid[32]{};
  sceKernelGetOpenPsIdForSystem(psid);
  return string_to_hex(psid, 16);
}

std::string system_info::init_info::init_idps()
{
  uint8_t idps[32]{};
  sceKernelGetIdPs(idps);
  return string_to_hex(idps, 16);
}

uint32_t system_info::get_temperature(bool soc) const
{
  int32_t temp = 0;
  if (soc)
    sceKernelGetSocSensorTemperature(0, &temp);
  else
    sceKernelGetCpuTemperature(&temp);
  return temp;
}

std::pair<uint32_t, uint32_t> system_info::get_temperatures() const
{
  return {get_temperature(true), get_temperature(false)};
}

std::string system_info::get_uptime() const
{
  struct timespec ts{};
  sceKernelClockGettime(SCE_MONOTONIC, &ts);

  const uint64_t total = ts.tv_sec;
  const uint64_t d = total / 86400;
  const uint64_t h = (total % 86400) / 3600;
  const uint64_t m = (total % 3600) / 60;
  const uint64_t s = total % 60;

  char buf[64];
  std::snprintf(buf, sizeof(buf), "%luD %luH %luM %luS", d, h, m, s);
  return buf;
}

std::string system_info::get_disk_info(disk_info type, std::string_view path) const
{
  struct statfs s{};
  if (statfs(std::string(path).c_str(), &s) != 0)
    return {};

  const uint64_t total = s.f_blocks * static_cast<uint64_t>(s.f_bsize);
  const uint64_t free_space = s.f_bavail * static_cast<uint64_t>(s.f_bsize);
  const uint64_t used = total - free_space;
  const long percent =
      total ? static_cast<long>((used * 100 + total / 2) / total) : 0;

  auto format_size = [](uint64_t bytes) -> std::string
  {
    constexpr const char *units[] = {"B", "KB", "MB", "GB", "TB"};
    int idx = 0;
    double size = static_cast<double>(bytes);
    while (size >= 1024.0 && idx < 4)
    {
      size /= 1024.0;
      ++idx;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f %s", size, units[idx]);
    return buf;
  };

  switch (type)
  {
  case disk_info::PERCENT_USED:
    return std::to_string(percent);
  case disk_info::TOTAL_SPACE:
    return format_size(total);
  case disk_info::USED_SPACE:
    return format_size(used);
  case disk_info::FREE_SPACE:
    return format_size(free_space);
  }
  return {};
}

std::string system_info::get_username() const
{
  int32_t user_id = 0;
  char username[USER_SERVICE_MAX_USER_NAME_LENGTH + 1]{};

  sceUserServiceGetForegroundUser(&user_id);
  if (user_id > 0)
    sceUserServiceGetUserName(user_id, username, sizeof(username));

  const std::string name(username, strnlen(username, sizeof(username)));
  return name.empty() ? "UNKNOWN" : name;
}

std::string system_info::get_hw_serial() const
{
  char serial[128]{};
  sceKernelGetHwSerialNumber(serial);
  return std::string(serial, strnlen(serial, sizeof(serial)));
}

std::string system_info::get_cpu_frequency() const
{
  const uint64_t hz = static_cast<uint32_t>(sceKernelGetCpuFrequency());

  char buf[16];
  std::snprintf(buf, sizeof(buf), "%.2f", hz / 1'000'000'000.0);
  return buf;
}

std::string system_info::get_ip_address() const
{
  SceNetCtlInfo info{};
  if (sceNetCtlGetInfo(NET_CTL_INFO_IP_ADDRESS, &info) < 0)
    return "IP NOT FOUND";

  return std::string(info.ip_address, strnlen(info.ip_address, sizeof(info.ip_address)));
}

std::string system_info::get_mac_string() const
{
  SceNetCtlInfo info{};
  if (sceNetCtlGetInfo(NET_CTL_INFO_ETHER_ADDR, &info) < 0)
    return "MAC NOT FOUND";

  const uint8_t *mac = info.ether_addr.data;
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0],
                mac[1], mac[2], mac[3], mac[4], mac[5]);
  return buf;
}

void system_info::summary() const
{
  log_message("=== System Summary ===");

  log_message("IP Address : %s", get_ip_address().c_str());
  log_message("MAC Address : %s", get_mac_string().c_str());

  log_message("Console : %s", is_ps5() ? "PS5" : "PS4");
  log_message("Firmware : %s (0x%08X)", firmware_str().c_str(), firmware_int());
  log_message("HEN : %s", hen_name().c_str());

  log_message("HW Serial : %s", get_hw_serial().c_str());
  log_message("Model : %s", model().c_str());
  log_message("Type : %s", type().c_str());
  log_message("Name : %s", name().c_str());

  log_message("PSID : %s", psid().c_str());
  log_message("IDPS : %s", idps().c_str());

  log_message("Username : %s", get_username().c_str());

  log_message("CPU Frequency : %s", get_cpu_frequency().c_str());

  auto [soc, cpu] = get_temperatures();
  log_message("Temperatures : SOC %u°C | CPU %u°C", soc, cpu);

  log_message("Uptime : %s", get_uptime().c_str());

  static constexpr std::pair<disk_info, const char *> disks[] = {
      {disk_info::TOTAL_SPACE, "Total"},
      {disk_info::USED_SPACE, "Used"},
      {disk_info::FREE_SPACE, "Free"},
      {disk_info::PERCENT_USED, "Usage"}};

  for (const auto &[kind, label] : disks)
    log_message("Disk %s : %s", label, get_disk_info(kind).c_str());

  log_message("=======================");
}

void ring_buzzer(int type) { sceKernelIccSetBuzzer(type); }

namespace
{
  struct cpu_snapshot
  {
    timespec time;
    int count;
    process_stats threads[CPU_USAGE_MAX_ENTRIES];
  };

  cpu_snapshot g_prev = {}, g_curr = {};
  pthread_mutex_t g_stats_mutex = PTHREAD_MUTEX_INITIALIZER;

  constexpr int CORES = 8;

  uint32_t g_idle_tid[CORES] = {};

  const process_stats *find_tid(const cpu_snapshot &snap, uint32_t tid)
  {
    for (int i = 0; tid && i < snap.count; i++)
      if (snap.threads[i].td_tid == tid)
        return &snap.threads[i];
    return nullptr;
  }

  void refresh_idle_tids(const cpu_snapshot &snap)
  {
    bool known = true;
    for (uint32_t tid : g_idle_tid)
      known = known && find_tid(snap, tid);
    if (known)
      return;

    for (int i = 0; i < snap.count; i++)
    {
      char name[64] = {};
      if (sceKernelGetThreadName(snap.threads[i].td_tid, name) != 0 ||
          strncmp(name, "SceIdleCpu", 10) != 0)
        continue;

      const int core = atoi(name + 10);
      if (core >= 0 && core < CORES && name[10] >= '0' && name[10] <= '9')
        g_idle_tid[core] = snap.threads[i].td_tid;
    }
  }

  void update_cpu(sys_stats &out)
  {
    g_curr.count = CPU_USAGE_MAX_ENTRIES;
    if (sceKernelGetCpuUsage(g_curr.threads, &g_curr.count) != 0)
      return;

    g_curr.count = std::clamp(g_curr.count, 0, CPU_USAGE_MAX_ENTRIES);
    sceKernelClockGettime(SCE_MONOTONIC, &g_curr.time);
    out.threads = g_curr.count;

    refresh_idle_tids(g_curr);

    const double dt = (g_curr.time.tv_sec - g_prev.time.tv_sec) +
                      (g_curr.time.tv_nsec - g_prev.time.tv_nsec) / 1e9;

    if (g_prev.count > 0 && dt > 0)
    {
      int measured = 0;

      for (int core = 0; core < CORES; core++)
      {
        const process_stats *cur = find_tid(g_curr, g_idle_tid[core]);
        const process_stats *prev = find_tid(g_prev, g_idle_tid[core]);

        if (!cur || !prev)
          continue;

        const double idle =
            (cur->system_cpu_usage_time.tv_sec -
             prev->system_cpu_usage_time.tv_sec) +
            (cur->system_cpu_usage_time.tv_usec -
             prev->system_cpu_usage_time.tv_usec) /
                1e6;

        const float usage = std::clamp((1.0f - (float)(idle / dt)) * 100.0f, 0.0f, 100.0f);

        out.cores[core] = usage;
        out.average += usage;
        measured++;
      }

      if (measured)
        out.average /= measured;
    }

    g_prev = g_curr;
  }

  int game_memory_mb()
  {
    static int state = 0;
    static int direct[CTL_MAXNAME], flexible[CTL_MAXNAME];
    static size_t length = 0;
    static int last_app = -2;
    static pid_t game = -1;

    if (!state)
    {
      size_t direct_length = CTL_MAXNAME, flexible_length = CTL_MAXNAME;

      state = !sysctlnametomib("kern.app.dmem_size_pid", direct, &direct_length) &&
                      !sysctlnametomib("kern.app.fmem_size_pid", flexible, &flexible_length) &&
                      direct_length == flexible_length && direct_length < CTL_MAXNAME
                  ? 1
                  : -1;
      length = direct_length;
    }

    const int app = big_app_id();

    if (app != last_app)
    {
      last_app = app;
      game = app > 0 ? get_running_app_pid() : -1;
    }

    if (state < 0 || game <= 0)
      return 0;

    uint64_t direct_size = 0, flexible_size = 0;
    size_t size = sizeof(uint64_t);

    direct[length] = game;
    flexible[length] = game;

    if (sysctl(direct, length + 1, &direct_size, &size, nullptr, 0) || size != sizeof(uint64_t) ||
        sysctl(flexible, length + 1, &flexible_size, &size, nullptr, 0) ||
        size != sizeof(uint64_t) || !flexible_size)
      return 0;

    return (int)((direct_size + flexible_size) >> 20);
  }

  void read_memory_pool(int type, int game_mb, int &used, int &total)
  {
    int all = 0, free_pages = 0;

    if (get_page_table_stats(1, type, &all, &free_pages) != -1)
    {
      used = all - free_pages;
      total = game_mb > used ? game_mb : all;
    }
  }
}

sys_stats get_sys_stats()
{
  sys_stats out{};
  int game_mb = 0;

  {
    MutexLock lock(g_stats_mutex);
    update_cpu(out);
    game_mb = game_memory_mb();
  }

  read_memory_pool(1, game_mb, out.ram_used, out.ram_total);
  read_memory_pool(2, game_mb, out.vram_used, out.vram_total);

  return out;
}

void log_all_stats()
{
  const sys_stats s = get_sys_stats();

  log_message("--- System Status ---");
  log_message("Threads: %d | CPU Avg: %.2f%%", s.threads, s.average);
  log_message("RAM Usage:  %d / %d MB", s.ram_used, s.ram_total);
  log_message("VRAM Usage: %d / %d MB", s.vram_used, s.vram_total);
}

void *system_symbol(int handle, const char *name)
{
  void *address = nullptr;
  sceKernelDlsym(handle, name, &address);

  if (!address)
    address = reinterpret_cast<void *>(kernel_dynlib_dlsym(getpid(), (uint32_t)handle, name));

  if (!address || address == reinterpret_cast<void *>(-1))
  {
    log_message("[init] %s did not resolve", name);
    return nullptr;
  }

  return address;
}
