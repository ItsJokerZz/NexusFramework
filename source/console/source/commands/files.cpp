#include "headers.hpp"

namespace cmds
{
  namespace files
  {
    namespace
    {
      bool valid_path(const std::string &path)
      {
        if (path.empty() || path[0] != '/' || path.find('\0') != std::string::npos)
          return false;
        if (path == "/")
          return true;

        for (size_t at = 1; at <= path.size();)
        {
          size_t end = path.find('/', at);
          if (end == std::string::npos)
            end = path.size();

          const std::string_view part(path.data() + at, end - at);
          if (part.empty() || part == "." || part == "..")
            return false;

          at = end + 1;
        }
        return true;
      }

      std::string path_param(const char *key = "path")
      {
        std::string path = param_text(key);
        while (path.size() > 1 && path.back() == '/')
          path.pop_back();
        return path;
      }

      void send_errno(int err, const std::string &what)
      {
        send_error_response(err == ENOENT ? NOT_FOUND : OPERATION_FAILED,
                            errno_text(what, err));
      }

      bool protected_path(const std::string &path)
      {
        if (path.find('/', 1) == std::string::npos)
          return true;

        static const char *const keep[] = {"/user/data", "/user/app", "/user/home", "/user/system",
                                           "/user/appmeta", "/user/license", "/user/patch",
                                           "/system_data/priv", "/system_data/settings"};
        for (const char *k : keep)
          if (path == k)
            return true;

        return false;
      }

      const char *type_name(mode_t mode)
      {
        return S_ISDIR(mode) ? "dir" : S_ISREG(mode) ? "file" : S_ISLNK(mode) ? "link" : "other";
      }

      std::string join(const std::string &dir, const std::string &name)
      {
        return (dir == "/" ? "" : dir) + "/" + name;
      }

      constexpr int WALK_DEPTH_MAX = 64;

      template <typename Visit>
      bool walk(const std::string &path, const struct stat &st, Visit &&visit, int depth = 0)
      {
        if (!visit(path, st))
          return false;
        if (!S_ISDIR(st.st_mode) || depth >= WALK_DEPTH_MAX)
          return true;

        DIR *dir = opendir(path.c_str());
        if (!dir)
          return true;

        std::vector<std::string> names;
        while (struct dirent *entry = readdir(dir))
        {
          const std::string name = entry->d_name;
          if (name != "." && name != "..")
            names.push_back(name);
        }
        closedir(dir);

        for (const std::string &name : names)
        {
          const std::string full = join(path, name);
          struct stat child;
          if (lstat(full.c_str(), &child) == 0 && !walk(full, child, visit, depth + 1))
            return false;
        }
        return true;
      }

      constexpr uint64_t WALK_TIME_MS = 15000;

      struct Deadline
      {
        const uint64_t end = monotonic_ms() + WALK_TIME_MS;
        unsigned calls = 0;
        bool hit = false;

        bool passed()
        {
          if (!hit && ++calls % 64 == 0)
            hit = unloaded || monotonic_ms() > end;
          return hit;
        }
      };

      bool name_matches(const char *pattern, const char *name)
      {
        const char *star = nullptr, *retry = nullptr;

        while (*name)
        {
          if (*pattern == '*')
          {
            star = pattern++;
            retry = name;
          }
          else if (*pattern == '?' || *pattern == *name)
          {
            pattern++;
            name++;
          }
          else if (star)
          {
            pattern = star + 1;
            name = ++retry;
          }
          else
            return false;
        }

        while (*pattern == '*')
          pattern++;
        return !*pattern;
      }

      constexpr size_t COPY_BUFFER = 1 << 20;

      void copy_file(file_job &job, const std::string &from, const std::string &to,
                     const struct stat &st, std::vector<uint8_t> &buffer)
      {
        open_file in(open(from.c_str(), O_RDONLY));
        if (in.fd < 0)
          file_failed("cannot read " + from, errno);

        open_file out(open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0777));
        if (out.fd < 0)
          file_failed("cannot create " + to, errno);

        for (;;)
        {
          job.check();

          const size_t got = read_some(in.fd, buffer.data(), buffer.size(), from);
          if (!got)
            break;

          write_all(out.fd, buffer.data(), got, to);
          job.done += got;
        }

        if (const int err = out.finish())
          file_failed("closing " + to, err);

        chmod(to.c_str(), st.st_mode & 07777);
        job.files++;
      }

      void copy_link(const std::string &from, const std::string &to)
      {
        char target[1024];
        const ssize_t length = readlink(from.c_str(), target, sizeof(target) - 1);
        if (length < 0)
          file_failed("cannot read the link " + from, errno);
        target[length] = 0;

        if (symlink(target, to.c_str()) != 0)
          file_failed("cannot create the link " + to, errno);
      }

      void copy_tree(file_job &job)
      {
        struct stat top;
        if (lstat(job.from.c_str(), &top) != 0)
          file_failed("cannot read " + job.from, errno);

        std::vector<std::pair<std::string, struct stat>> items;
        uint64_t total = 0;

        walk(job.from, top, [&](const std::string &path, const struct stat &st)
             {
               if (S_ISREG(st.st_mode))
                 total += (uint64_t)st.st_size;
               items.push_back({path, st});
               return !job.cancel && !unloaded; });
        job.check();
        job.total = total;

        need_space(job.to, total);

        std::vector<uint8_t> buffer(COPY_BUFFER);

        for (const auto &[path, st] : items)
        {
          const std::string to = job.to + path.substr(job.from.size());

          if (S_ISDIR(st.st_mode))
          {
            if (mkdir(to.c_str(), 0777) != 0)
              file_failed("cannot make " + to, errno);
          }
          else if (S_ISLNK(st.st_mode))
            copy_link(path, to);
          else if (S_ISREG(st.st_mode))
            copy_file(job, path, to, st, buffer);
        }

        for (auto item = items.rbegin(); item != items.rend(); ++item)
          if (S_ISDIR(item->second.st_mode))
            chmod((job.to + item->first.substr(job.from.size())).c_str(), item->second.st_mode & 07777);
      }

      bool parse_mode(const std::string &text, mode_t &mode)
      {
        if (text.empty() || text.size() > 5)
          return false;

        unsigned value = 0;
        for (const char c : text)
        {
          if (c < '0' || c > '7')
            return false;
          value = value << 3 | (unsigned)(c - '0');
        }

        mode = (mode_t)value;
        return value <= 07777;
      }

      void start(const std::shared_ptr<file_job> &job, file_work work)
      {
        std::string error;
        const json out = start_file_job(job, std::move(work), error);
        if (!error.empty())
          return send_error_response(LIMIT_REACHED, error);
        send_response(out);
      }
    }

    void list_dir()
    {
      std::string path = path_param();
      if (path.empty())
        path = "/";
      if (!valid_path(path))
        return send_error_response(INVALID_ARGS, "path= must be an absolute path");

      DIR *dir = opendir(path.c_str());
      if (!dir)
      {
        const int err = errno;
        return send_errno(err, "cannot open " + path);
      }

      struct Entry
      {
        bool is_dir;
        std::string sort_key;
        json item;
      };
      std::vector<Entry> entries;

      while (struct dirent *entry = readdir(dir))
      {
        const std::string name = entry->d_name;
        if (name == "." || name == "..")
          continue;

        const std::string full = (path == "/" ? "" : path) + "/" + name;
        const std::string shown = printable(name.c_str(), name.size());
        json item;
        item["NAME"] = shown;

        struct stat st;
        if (lstat(full.c_str(), &st) == 0)
        {
          struct stat target;
          const bool link = S_ISLNK(st.st_mode);
          const bool to_dir = link && stat(full.c_str(), &target) == 0 && S_ISDIR(target.st_mode);

          item["TYPE"] = to_dir ? "dir" : type_name(st.st_mode);
          item["SIZE"] = (uint64_t)st.st_size;
          item["MTIME"] = (int64_t)st.st_mtime;
          item["MODE"] = (unsigned)(st.st_mode & 07777);
          if (link)
            item["LINK"] = true;
        }
        else
          item["TYPE"] = entry->d_type == DT_DIR ? "dir" : "file";

        const bool is_dir = item["TYPE"] == "dir";
        entries.push_back({is_dir, to_lower(shown), std::move(item)});
      }

      closedir(dir);

      std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b)
                { return a.is_dir != b.is_dir ? a.is_dir : a.sort_key < b.sort_key; });

      json list = json::array();
      for (Entry &e : entries)
        list.push_back(std::move(e.item));

      send_response({{"PATH", path}, {"COUNT", list.size()}, {"ENTRIES", list}});
    }

    void download_file()
    {
      const std::string path = path_param();
      if (!valid_path(path))
        return send_error_response(INVALID_ARGS, "path= must be an absolute path");

      uint64_t offset = 0, want = 0, tail = 0;
      param_number("offset", offset);
      const bool limited = param_number("length", want);
      const bool tailed = param_number("tail", tail);

      std::vector<char> buf(1 << 20);

      const int fd = open(path.c_str(), O_RDONLY);
      if (fd < 0)
      {
        const int err = errno;
        return send_errno(err, "cannot open " + path);
      }

      struct stat st;
      if (fstat(fd, &st) != 0)
      {
        const int err = errno;
        close(fd);
        return send_error_response(OPERATION_FAILED, errno_text("cannot stat " + path, err));
      }
      if (S_ISDIR(st.st_mode))
      {
        close(fd);
        return send_error_response(INVALID_ARGS, path + " is a folder");
      }

      const uint64_t size = (uint64_t)st.st_size;

      offset = std::min(offset, size);
      uint64_t length = size - offset;

      if (limited)
        length = std::min(length, want);

      if (tailed && tail < size)
      {
        offset = size - tail;
        length = tail;
      }

      if (offset && lseek(fd, (off_t)offset, SEEK_SET) < 0)
      {
        const int err = errno;
        close(fd);
        return send_error_response(OPERATION_FAILED, errno_text("cannot seek " + path, err));
      }

      if (!begin_download(length, get_filename_from_path(path)))
      {
        close(fd);
        return end_download();
      }

      uint64_t left = length;
      const char *stopped = nullptr;
      int read_error = 0;

      while (left)
      {
        const ssize_t n = read(fd, buf.data(), (size_t)std::min<uint64_t>(buf.size(), left));

        if (n < 0 && errno == EINTR)
          continue;

        if (n <= 0)
        {
          read_error = n < 0 ? errno : 0;
          stopped = n < 0 ? "the read failed" : "the file shrank";
          break;
        }

        if (!send_chunk(buf.data(), (size_t)n))
        {
          stopped = "the client went away";
          break;
        }

        left -= (uint64_t)n;
      }

      close(fd);

      if (left)
        log_message("[files] %s: sent %llu of %llu bytes, %s%s%s", path.c_str(),
                    (unsigned long long)(length - left), (unsigned long long)length,
                    stopped ? stopped : "stopped",
                    read_error ? ": " : "", read_error ? strerror(read_error) : "");

      end_download();
    }

    void upload_file()
    {
      const std::string path = path_param();
      if (!valid_path(path) || path == "/")
        return send_error_response(INVALID_ARGS, "path= must be an absolute file path");

      const int64_t declared = req().declared_length;
      const std::string_view data = raw_body();

      if (declared < 0)
        return send_error_response(INVALID_ARGS, "send the file as the request body, with its Content-Length");
      if ((uint64_t)declared > MAX_TRANSFER)
        return send_error_response(INVALID_ARGS, "files over 64MB cannot be uploaded");
      if (data.size() != (uint64_t)declared)
        return send_error_response(OPERATION_FAILED,
                                   "upload incomplete: got " + std::to_string(data.size()) + " of " +
                                       std::to_string(declared) + " bytes");

      const size_t slash = path.rfind('/');
      if (slash > 0)
        make_dirs(path.substr(0, slash));

      const std::string temp = path + ".part";
      const int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0777);
      if (fd < 0)
      {
        const int err = errno;
        return send_error_response(OPERATION_FAILED, errno_text("cannot create " + path, err));
      }

      const char *failed = nullptr;
      int err = 0;

      size_t done = 0;
      while (done < data.size())
      {
        const ssize_t n = write(fd, data.data() + done, data.size() - done);
        if (n < 0 && errno == EINTR)
          continue;
        if (n <= 0)
        {
          err = n < 0 ? errno : ENOSPC;
          failed = "writing";
          break;
        }
        done += (size_t)n;
      }

      if (close(fd) != 0 && !failed)
      {
        err = errno;
        failed = "closing";
      }

      if (!failed && rename(temp.c_str(), path.c_str()) != 0)
      {
        err = errno;
        failed = "renaming the finished upload onto";
      }

      if (failed)
      {
        unlink(temp.c_str());
        return send_error_response(OPERATION_FAILED,
                                   errno_text(std::string(failed) + " " + path + " failed after " +
                                                  std::to_string(done) + " of " +
                                                  std::to_string(data.size()) + " bytes",
                                              err));
      }

      chmod(path.c_str(), 0777);
      log_message("[files] uploaded %s (%zu bytes)", path.c_str(), data.size());

      send_response({{"PATH", path}, {"SIZE", data.size()}});
    }

    void delete_path()
    {
      const std::string path = path_param();
      if (!valid_path(path))
        return send_error_response(INVALID_ARGS, "path= must be an absolute path");
      if (protected_path(path))
        return send_error_response(INVALID_ARGS, path + " is protected");

      struct stat st;
      if (lstat(path.c_str(), &st) != 0)
      {
        const int err = errno;
        return send_errno(err, "cannot delete " + path);
      }

      std::vector<std::string> failed;
      const size_t files = remove_tree(path, &failed);

      log_message("[files] deleted %s (%zu files, %zu failed)", path.c_str(), files,
                  failed.size());

      if (!failed.empty())
        return send_error_response(OPERATION_FAILED,
                                   std::to_string(failed.size()) + " could not be removed, first " +
                                       failed.front());

      send_response({{"PATH", path}, {"FILES", files}});
    }

    void rename_path()
    {
      const std::string from = path_param("from");
      const std::string to = path_param("to");

      if (!valid_path(from) || !valid_path(to))
        return send_error_response(INVALID_ARGS, "from= and to= must be absolute paths");
      if (protected_path(from))
        return send_error_response(INVALID_ARGS, from + " is protected");

      struct stat st;

      if (lstat(from.c_str(), &st) == 0 && S_ISREG(st.st_mode))
      {
        if (link(from.c_str(), to.c_str()) == 0)
        {
          if (unlink(from.c_str()) == 0)
            return send_response({{"FROM", from}, {"TO", to}});

          const int err = errno;
          unlink(to.c_str());
          return send_errno(err, "cannot rename " + from);
        }

        const int err = errno;
        if (err == EEXIST)
          return send_error_response(INVALID_ARGS, to + " already exists");
        if (err != EPERM && err != EOPNOTSUPP && err != EMLINK)
          return send_errno(err, "cannot rename " + from);
      }

      if (lstat(to.c_str(), &st) == 0)
        return send_error_response(INVALID_ARGS, to + " already exists");

      if (rename(from.c_str(), to.c_str()) != 0)
      {
        const int err = errno;
        return send_errno(err, "cannot rename " + from);
      }

      send_response({{"FROM", from}, {"TO", to}});
    }

    void make_dir()
    {
      const std::string path = path_param();
      if (!valid_path(path) || path == "/")
        return send_error_response(INVALID_ARGS, "path= must be an absolute path");

      if (!make_dirs(path))
      {
        const int err = errno;
        return send_error_response(OPERATION_FAILED, errno_text("cannot make " + path, err));
      }

      send_response({{"PATH", path}});
    }

    void copy_path()
    {
      const std::string from = path_param("from");
      const std::string to = path_param("to");

      if (!valid_path(from) || !valid_path(to) || from == "/" || to == "/")
        return send_error_response(INVALID_ARGS, "from= and to= must be absolute paths");
      if (to == from || to.starts_with(from + "/"))
        return send_error_response(INVALID_ARGS, "a folder cannot be copied into itself");

      struct stat st;
      if (lstat(from.c_str(), &st) != 0)
      {
        const int err = errno;
        return send_errno(err, "cannot copy " + from);
      }
      if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode))
        return send_error_response(INVALID_ARGS, from + " is not a file or a folder");
      if (lstat(to.c_str(), &st) == 0)
        return send_error_response(INVALID_ARGS, to + " already exists");

      const size_t slash = to.rfind('/');
      if (slash > 0 && !make_dirs(to.substr(0, slash)))
      {
        const int err = errno;
        return send_error_response(OPERATION_FAILED, errno_text("cannot make the folder for " + to, err));
      }

      const auto job = std::make_shared<file_job>();
      job->kind = "copy";
      job->state = "copying";
      job->from = from;
      job->to = to;

      start(job, [](file_job &j)
            {
              try
              {
                copy_tree(j);
              }
              catch (...)
              {
                remove_tree(j.to);
                throw;
              } });
    }

    void copy_status()
    {
      uint64_t id = 0;
      json out;

      if (!param_number("id", id))
      {
        out = list_file_jobs();
        return send_response({{"COUNT", out.size()}, {"LIST", out}});
      }

      if (!find_file_job(id, false, out))
        return send_error_response(NOT_FOUND, "no file job with id " + std::to_string(id));
      send_response(out);
    }

    void copy_cancel()
    {
      uint64_t id = 0;
      if (!param_number("id", id))
        return send_error_response(INVALID_ARGS, "id= is required");

      json out;
      if (!find_file_job(id, true, out))
        return send_error_response(NOT_FOUND, "no file job with id " + std::to_string(id));
      send_response(out);
    }

    void hash_file()
    {
      const std::string path = path_param();
      struct stat st;
      if (!valid_path(path))
        return send_error_response(INVALID_ARGS, "path= must be an absolute path");
      if (stat(path.c_str(), &st) != 0)
      {
        const int err = errno;
        return send_errno(err, "cannot read " + path);
      }
      if (!S_ISREG(st.st_mode))
        return send_error_response(INVALID_ARGS, path + " is not a file");

      const auto job = std::make_shared<file_job>();
      job->kind = "checksum";
      job->from = path;
      job->total = (uint64_t)st.st_size;
      start(job, ::hash_file);
    }

    void extract_zip()
    {
      const std::string from = path_param("from");
      const std::string to = path_param("to");
      if (!valid_path(from) || !valid_path(to) || to == "/")
        return send_error_response(INVALID_ARGS, "from= and to= must be absolute paths");

      struct stat st;
      if (stat(from.c_str(), &st) != 0)
      {
        const int err = errno;
        return send_errno(err, "cannot read " + from);
      }
      if (!S_ISREG(st.st_mode))
        return send_error_response(INVALID_ARGS, from + " is not a file");

      const auto job = std::make_shared<file_job>();
      job->kind = "extract";
      job->from = from;
      job->to = to;
      start(job, [overwrite = param_bool("overwrite", false)](file_job &j)
            { ::extract_zip(j, overwrite); });
    }

    void fetch_url()
    {
      const std::string url = param_text("url");
      const std::string to = path_param("to");

      if (!url.starts_with("http://") && !url.starts_with("https://"))
        return send_error_response(INVALID_ARGS, "url= must start with http:// or https://");
      if (!valid_path(to) || to == "/")
        return send_error_response(INVALID_ARGS, "to= must be the absolute path of the new file");

      struct stat st;
      if (lstat(to.c_str(), &st) == 0 && (!param_bool("overwrite", false) || !S_ISREG(st.st_mode)))
        return send_error_response(INVALID_ARGS, to + " already exists");
      if (!make_dirs(to.substr(0, to.rfind('/'))))
      {
        const int err = errno;
        return send_error_response(OPERATION_FAILED, errno_text("cannot make the folder for " + to, err));
      }

      const auto job = std::make_shared<file_job>();
      job->kind = "download";
      job->from = url;
      job->to = to;
      start(job, download_url);
    }

    void find_files()
    {
      constexpr uint64_t DEFAULT_RESULTS = 200, MAX_RESULTS = 1000;

      std::string path = path_param();
      if (path.empty())
        path = "/";
      if (!valid_path(path))
        return send_error_response(INVALID_ARGS, "path= must be an absolute path");

      std::string pattern = to_lower(param_text("name"));
      if (pattern.empty())
        return send_error_response(INVALID_ARGS, "name= is required");
      if (pattern.find_first_of("*?") == std::string::npos)
        pattern = "*" + pattern + "*";

      uint64_t max = DEFAULT_RESULTS;
      param_number("max", max);
      max = std::max<uint64_t>(1, std::min(max, MAX_RESULTS));

      struct stat top;
      if (stat(path.c_str(), &top) != 0)
      {
        const int err = errno;
        return send_errno(err, "cannot search " + path);
      }

      Deadline deadline;
      json list = json::array();
      uint64_t looked = 0;
      bool more = false;

      walk(path, top, [&](const std::string &full, const struct stat &st)
           {
             if (deadline.passed())
               return false;
             if (full == path)
               return true;

             looked++;
             const std::string name = full.substr(full.rfind('/') + 1);
             if (!name_matches(pattern.c_str(), to_lower(name).c_str()))
               return true;

             if (list.size() >= max)
             {
               more = true;
               return false;
             }

             list.push_back({{"PATH", printable(full.c_str(), full.size())},
                             {"TYPE", type_name(st.st_mode)},
                             {"SIZE", (uint64_t)st.st_size},
                             {"MTIME", (int64_t)st.st_mtime},
                             {"MODE", (unsigned)(st.st_mode & 07777)}});
             return true; });

      send_response({{"PATH", path},
                     {"COUNT", list.size()},
                     {"SEARCHED", looked},
                     {"COMPLETE", !more && !deadline.hit},
                     {"LIST", list}});
    }

    void path_size()
    {
      const std::string path = path_param();
      if (!valid_path(path))
        return send_error_response(INVALID_ARGS, "path= must be an absolute path");

      struct stat top;
      if (stat(path.c_str(), &top) != 0)
      {
        const int err = errno;
        return send_errno(err, "cannot measure " + path);
      }

      Deadline deadline;
      uint64_t size = 0, files = 0, folders = 0;

      walk(path, top, [&](const std::string &full, const struct stat &st)
           {
             if (deadline.passed())
               return false;

             if (S_ISDIR(st.st_mode))
               folders += full != path;
             else
             {
               files++;
               if (S_ISREG(st.st_mode))
                 size += (uint64_t)st.st_size;
             }
             return true; });

      send_response({{"PATH", path},
                     {"SIZE", size},
                     {"FILES", files},
                     {"FOLDERS", folders},
                     {"COMPLETE", !deadline.hit}});
    }

    void set_mode()
    {
      const std::string path = path_param();
      if (!valid_path(path))
        return send_error_response(INVALID_ARGS, "path= must be an absolute path");
      if (protected_path(path))
        return send_error_response(INVALID_ARGS, path + " is protected");

      mode_t mode = 0;
      if (!parse_mode(param_text("mode"), mode))
        return send_error_response(INVALID_ARGS, "mode= must be octal, such as 0777 or 644");

      struct stat top;
      if (lstat(path.c_str(), &top) != 0)
      {
        const int err = errno;
        return send_errno(err, "cannot change " + path);
      }
      if (S_ISLNK(top.st_mode))
        return send_error_response(INVALID_ARGS, path + " is a link; change what it points at");

      uint64_t changed = 0, failed = 0;
      std::string first;

      auto apply = [&](const std::string &full, const struct stat &st)
      {
        if (S_ISLNK(st.st_mode))
          return true;

        if (chmod(full.c_str(), mode) == 0)
          changed++;
        else if (!failed++)
          first = errno_text("cannot change " + full, errno);
        return !unloaded;
      };

      if (param_bool("recursive", false))
        walk(path, top, apply);
      else
        apply(path, top);

      if (failed)
        return send_error_response(OPERATION_FAILED,
                                   std::to_string(failed) + " could not be changed (" +
                                       std::to_string(changed) + " were), first: " + first);

      send_response({{"PATH", path}, {"MODE", (unsigned)mode}, {"CHANGED", changed}});
    }
  }
}
