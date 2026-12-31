#pragma once

struct file_job
{
  int id = 0;
  std::string kind, from, to;
  std::atomic<uint64_t> total{0}, done{0};
  std::atomic<unsigned> files{0};
  std::atomic<bool> cancel{false};

  std::string state = "running";
  std::string error;
  nlohmann::json result;

  void check() const;
};

struct job_cancelled
{
};

using file_work = std::function<void(file_job &)>;

nlohmann::json start_file_job(const std::shared_ptr<file_job> &job, file_work work, std::string &error);
nlohmann::json list_file_jobs();
bool find_file_job(uint64_t id, bool cancel, nlohmann::json &out);

struct open_file
{
  int fd = -1;

  explicit open_file(int descriptor) : fd(descriptor) {}
  ~open_file();

  open_file(const open_file &) = delete;
  open_file &operator=(const open_file &) = delete;

  int finish();
};

[[noreturn]] void file_failed(const std::string &what, int err);
size_t read_some(int fd, uint8_t *data, size_t len, const std::string &path);
void write_all(int fd, const uint8_t *data, size_t len, const std::string &path);
void need_space(const std::string &path, uint64_t bytes);
