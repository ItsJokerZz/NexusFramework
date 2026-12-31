#pragma once

extern const char *const payload_version;

std::string string_to_hex(const uint8_t *src, size_t len);

std::string get_filename_from_path(const std::string &full_path);

bool path_exists(const char *path);

void write_file(const std::filesystem::path &path, std::string_view content,
                bool overwrite = false);

bool make_dirs(const std::string &path);

void *system_symbol(int handle, const char *name);

size_t remove_tree(const std::string &path, std::vector<std::string> *failed = nullptr);

std::string sfo_text(const std::string &data, const std::string &key);

std::string parse_param_file(std::string_view key,
                             const std::string &title_id = "");

void log_message(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

struct notification
{
  std::string message;
  std::string sub;
  std::string icon;
  std::string action;
  std::string uri;
};

int notify(const notification &n);

void notify_debug(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

void prepare_data_dir();

void install_notify_icon();

const std::string &notify_icon_path();

enum class disk_info : uint8_t
{
  PERCENT_USED,
  TOTAL_SPACE,
  USED_SPACE,
  FREE_SPACE
};

struct system_info
{
  struct init_info
  {
    const bool is_ps5 =
        path_exists("/system/common/lib/libSceNotification.sprx");
    const uint32_t firmware_int = init_firmware_int();
    const std::string firmware_str = init_firmware_str();
    const std::string hen_name = init_hen_name(is_ps5);
    const std::string model = init_model();
    const std::string type = init_type();
    const std::string name = init_system_name();
    const std::string psid = init_psid();
    const std::string idps = init_idps();

    static uint32_t init_firmware_int();
    static std::string init_firmware_str();
    static std::string init_hen_name(bool ps5);
    static std::string init_model();
    static std::string init_type();
    static std::string init_system_name();
    static std::string init_psid();
    static std::string init_idps();
  };

  const init_info init;

  bool is_ps5() const { return init.is_ps5; }
  uint32_t firmware_int() const { return init.firmware_int; }
  const std::string &firmware_str() const { return init.firmware_str; }
  const std::string &hen_name() const { return init.hen_name; }
  const std::string &model() const { return init.model; }
  const std::string &type() const { return init.type; }
  const std::string &name() const { return init.name; }
  const std::string &psid() const { return init.psid; }
  const std::string &idps() const { return init.idps; }

  uint32_t get_temperature(bool soc) const;
  std::pair<uint32_t, uint32_t> get_temperatures() const;

  std::string get_uptime() const;
  std::string get_disk_info(disk_info type, std::string_view path = "/user") const;
  std::string get_username() const;
  std::string get_hw_serial() const;
  std::string get_cpu_frequency() const;
  std::string get_ip_address() const;
  std::string get_mac_string() const;

  void summary() const;
};

inline const system_info g_system_info{};

void ring_buzzer(int type);

struct sys_stats
{
  float cores[8];
  float average;
  int threads;
  int ram_used, ram_total;
  int vram_used, vram_total;
};

sys_stats get_sys_stats();
void log_all_stats();
