#include "headers.hpp"

namespace
{
  constexpr size_t MAX_JOBS = 16;
  constexpr size_t MAX_RUNNING = 2;

  pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
  std::deque<std::shared_ptr<file_job>> g_jobs;
  int g_next_id = 1;

  struct Task
  {
    std::shared_ptr<file_job> job;
    file_work work;
    std::string running;
  };

  bool is_running(const file_job &job) { return job.state == "running" || job.state == "copying"; }

  json describe(const file_job &job)
  {
    json out = {{"ID", job.id},
                {"KIND", job.kind},
                {"FROM", job.from},
                {"TO", job.to},
                {"STATE", job.state},
                {"DONE", job.done.load()},
                {"TOTAL", job.total.load()},
                {"FILES", job.files.load()}};

    if (!job.error.empty())
      out["ERROR_TEXT"] = job.error;
    if (job.result.is_object())
      out.update(job.result);
    return out;
  }

  void *run(void *arg)
  {
    const std::unique_ptr<Task> task(static_cast<Task *>(arg));
    file_job &job = *task->job;

    std::string state = "done", error;

    try
    {
      task->work(job);
    }
    catch (const job_cancelled &)
    {
      state = "cancelled";
    }
    catch (const std::exception &e)
    {
      state = "error";
      error = e.what();
    }

    log_message("[files] %s %d %s (%u files)%s%s", job.kind.c_str(), job.id, state.c_str(), job.files.load(),
                error.empty() ? "" : ": ", error.c_str());

    MutexLock lock(g_mutex);
    job.error = error;
    job.state = state;
    return nullptr;
  }
}

void file_job::check() const
{
  if (cancel || unloaded)
    throw job_cancelled{};
}

json start_file_job(const std::shared_ptr<file_job> &job, file_work work, std::string &error)
{
  MutexLock lock(g_mutex);

  size_t running = 0;
  for (const auto &other : g_jobs)
    if (is_running(*other))
    {
      running++;
      if (!job->to.empty() && other->to == job->to)
      {
        error = "a job writing to " + job->to + " is already running";
        return {};
      }
    }

  if (running >= MAX_RUNNING)
  {
    error = std::to_string(MAX_RUNNING) + " file jobs are already running";
    return {};
  }

  job->id = g_next_id++;

  auto task = std::make_unique<Task>(Task{job, std::move(work), job->state});
  pthread_t thread;
  if (const int err = pthread_create(&thread, nullptr, run, task.get()))
  {
    error = errno_text("cannot start the job", err);
    return {};
  }
  task.release();
  pthread_detach(thread);

  g_jobs.push_back(job);
  if (g_jobs.size() > MAX_JOBS)
    if (const auto old = std::find_if(g_jobs.begin(), g_jobs.end(), [](const auto &j)
                                      { return !is_running(*j); });
        old != g_jobs.end())
      g_jobs.erase(old);

  return describe(*job);
}

json list_file_jobs()
{
  MutexLock lock(g_mutex);
  json list = json::array();
  for (const auto &job : g_jobs)
    list.push_back(describe(*job));
  return list;
}

bool find_file_job(uint64_t id, bool cancel, json &out)
{
  MutexLock lock(g_mutex);

  for (const auto &job : g_jobs)
    if ((uint64_t)job->id == id)
    {
      if (cancel)
        job->cancel = true;
      out = describe(*job);
      return true;
    }

  return false;
}

open_file::~open_file()
{
  if (fd >= 0)
    close(fd);
}

int open_file::finish()
{
  const int descriptor = std::exchange(fd, -1);
  return close(descriptor) == 0 ? 0 : errno;
}

void file_failed(const std::string &what, int err) { throw std::runtime_error(errno_text(what, err)); }

size_t read_some(int fd, uint8_t *data, size_t len, const std::string &path)
{
  for (;;)
  {
    const ssize_t got = read(fd, data, len);
    if (got >= 0)
      return (size_t)got;
    if (errno != EINTR)
      file_failed("reading " + path, errno);
  }
}

void write_all(int fd, const uint8_t *data, size_t len, const std::string &path)
{
  for (size_t at = 0; at < len;)
  {
    const ssize_t put = write(fd, data + at, len - at);
    if (put < 0 && errno == EINTR)
      continue;
    if (put <= 0)
      file_failed("writing " + path, put < 0 ? errno : ENOSPC);
    at += (size_t)put;
  }
}

void need_space(const std::string &path, uint64_t bytes)
{
  const size_t slash = path.rfind('/');
  const std::string parent = slash ? path.substr(0, slash) : "/";

  struct statfs disk;
  if (statfs(parent.c_str(), &disk) != 0)
    return;

  const uint64_t free = disk.f_bavail > 0 ? (uint64_t)disk.f_bavail * disk.f_bsize : 0;
  if (free < bytes)
    throw std::runtime_error("not enough space: " + std::to_string(bytes) + " bytes needed, " +
                             std::to_string(free) + " free");
}
