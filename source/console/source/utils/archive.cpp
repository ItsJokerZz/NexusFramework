#include "headers.hpp"

namespace
{
  constexpr size_t BUFFER = 1 << 20;
  constexpr uint32_t LOCAL_HEADER = 0x04034B50;
  constexpr uint32_t CENTRAL_HEADER = 0x02014B50;
  constexpr uint32_t END_HEADER = 0x06054B50;
  constexpr uint32_t END64_LOCATOR = 0x07064B50;
  constexpr uint32_t END64_HEADER = 0x06064B50;
  constexpr uint16_t ZIP64_EXTRA = 1;
  constexpr uint16_t STORED = 0, DEFLATED = 8;
  constexpr uint16_t ENCRYPTED = 1;
  constexpr uint64_t MAX_DIRECTORY = 64 * 1024 * 1024;

  struct Entry
  {
    std::string name;
    uint16_t flags = 0, method = 0;
    uint32_t crc = 0;
    uint64_t packed = 0, size = 0, offset = 0;
    bool folder = false, link = false;
  };

  template <typename T>
  T field(const uint8_t *at)
  {
    T value;
    memcpy(&value, at, sizeof(value));
    return value;
  }

  void read_at(int fd, uint64_t offset, uint8_t *data, size_t len)
  {
    if (pread(fd, data, len, (off_t)offset) != (ssize_t)len)
      throw std::runtime_error("the zip file is damaged or cut short");
  }

  void find_directory(int fd, uint64_t size, uint64_t &offset, uint64_t &length, uint64_t &count)
  {
    constexpr size_t END_SIZE = 22, LOCATOR_SIZE = 20, END64_SIZE = 56, MAX_COMMENT = 0xFFFF;

    const size_t tail = (size_t)std::min<uint64_t>(size, END_SIZE + MAX_COMMENT + LOCATOR_SIZE);
    std::vector<uint8_t> buf(tail);
    if (tail >= END_SIZE)
      read_at(fd, size - tail, buf.data(), tail);

    for (size_t at = tail >= END_SIZE ? tail - END_SIZE + 1 : 0; at-- > 0;)
    {
      if (field<uint32_t>(&buf[at]) != END_HEADER)
        continue;

      count = field<uint16_t>(&buf[at + 10]);
      length = field<uint32_t>(&buf[at + 12]);
      offset = field<uint32_t>(&buf[at + 16]);

      if (at >= LOCATOR_SIZE && field<uint32_t>(&buf[at - LOCATOR_SIZE]) == END64_LOCATOR)
      {
        uint8_t end[END64_SIZE];
        read_at(fd, field<uint64_t>(&buf[at - LOCATOR_SIZE + 8]), end, sizeof(end));
        if (field<uint32_t>(end) == END64_HEADER)
        {
          count = field<uint64_t>(end + 32);
          length = field<uint64_t>(end + 40);
          offset = field<uint64_t>(end + 48);
        }
      }

      if (length > MAX_DIRECTORY || offset > size || length > size - offset)
        break;
      return;
    }

    throw std::runtime_error("this is not a zip file, or it is damaged");
  }

  std::vector<Entry> read_directory(int fd, uint64_t size)
  {
    constexpr size_t HEADER = 46;
    constexpr uint32_t WIDE = 0xFFFFFFFF;

    uint64_t offset = 0, length = 0, count = 0;
    find_directory(fd, size, offset, length, count);

    std::vector<uint8_t> buf(length);
    read_at(fd, offset, buf.data(), buf.size());

    std::vector<Entry> entries;
    for (size_t at = 0; at + HEADER <= buf.size() && entries.size() < count;)
    {
      const uint8_t *head = &buf[at];
      const size_t name = field<uint16_t>(head + 28), extra = field<uint16_t>(head + 30),
                   comment = field<uint16_t>(head + 32);

      if (field<uint32_t>(head) != CENTRAL_HEADER || at + HEADER + name + extra + comment > buf.size())
        throw std::runtime_error("the zip file's list of files is damaged");

      Entry e;
      e.flags = field<uint16_t>(head + 8);
      e.method = field<uint16_t>(head + 10);
      e.crc = field<uint32_t>(head + 16);
      e.packed = field<uint32_t>(head + 20);
      e.size = field<uint32_t>(head + 24);
      e.offset = field<uint32_t>(head + 42);
      e.name.assign(reinterpret_cast<const char *>(head + HEADER), name);
      std::replace(e.name.begin(), e.name.end(), '\\', '/');

      const bool unix_made = head[5] == 3;
      e.link = unix_made && S_ISLNK(field<uint32_t>(head + 38) >> 16);

      const uint8_t *more = head + HEADER + name, *end = more + extra;
      while (more + 4 <= end)
      {
        const uint16_t kind = field<uint16_t>(more), len = field<uint16_t>(more + 2);
        const uint8_t *value = more + 4, *stop = value + len;
        if (stop > end)
          break;

        if (kind == ZIP64_EXTRA)
          for (uint64_t *wide : {&e.size, &e.packed, &e.offset})
            if (*wide == WIDE && value + 8 <= stop)
            {
              *wide = field<uint64_t>(value);
              value += 8;
            }
        more = stop;
      }

      e.folder = !e.name.empty() && e.name.back() == '/';
      while (!e.name.empty() && e.name.back() == '/')
        e.name.pop_back();

      entries.push_back(std::move(e));
      at += HEADER + name + extra + comment;
    }

    return entries;
  }

  void extract_entry(file_job &job, int fd, const Entry &e, const std::string &to, std::vector<uint8_t> &buffer)
  {
    constexpr size_t HEADER = 30;

    uint8_t head[HEADER];
    read_at(fd, e.offset, head, sizeof(head));
    if (field<uint32_t>(head) != LOCAL_HEADER)
      throw std::runtime_error("the zip file is damaged at " + e.name);

    if (lseek(fd, (off_t)(e.offset + HEADER + field<uint16_t>(head + 26) + field<uint16_t>(head + 28)), SEEK_SET) < 0)
      file_failed("reading " + job.from, errno);

    open_file out(open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0777));
    if (out.fd < 0)
      file_failed("cannot create " + to, errno);

    uint64_t left = e.packed, written = 0;
    uint32_t crc = 0;

    const auto put = [&](const uint8_t *data, size_t len)
    {
      job.check();
      if (written + len > e.size)
        return false;

      crc = crc32(crc, data, len);
      write_all(out.fd, data, len, to);
      written += len;
      job.done += len;
      return true;
    };

    const auto get = [&](uint8_t *data, size_t len)
    {
      const size_t got = read_some(fd, data, (size_t)std::min<uint64_t>(len, left), job.from);
      left -= got;
      return got;
    };

    try
    {
      bool ok = true;

      if (e.method == DEFLATED)
        ok = inflate(get, put);
      else
        while (ok && left)
        {
          const size_t got = get(buffer.data(), buffer.size());
          ok = got && put(buffer.data(), got);
        }

      if (!ok || written != e.size || crc != e.crc)
        throw std::runtime_error(e.name + " is damaged in the zip file");
      if (const int err = out.finish())
        file_failed("closing " + to, err);
    }
    catch (...)
    {
      unlink(to.c_str());
      throw;
    }

    chmod(to.c_str(), 0777);
    job.files++;
  }
}

bool safe_entry_name(const std::string &name)
{
  if (name.empty() || name[0] == '/' || name.find('\0') != std::string::npos)
    return false;

  for (size_t at = 0; at <= name.size();)
  {
    const size_t end = std::min(name.find('/', at), name.size());
    const std::string_view part(name.data() + at, end - at);
    if (part.empty() || part == "." || part == "..")
      return false;
    at = end + 1;
  }
  return true;
}

void hash_file(file_job &job)
{
  open_file in(open(job.from.c_str(), O_RDONLY));
  if (in.fd < 0)
    file_failed("cannot read " + job.from, errno);

  std::vector<uint8_t> buffer(BUFFER);
  uint32_t crc = 0;
  Md5 md5;
  Sha256 sha256;

  while (const size_t got = read_some(in.fd, buffer.data(), buffer.size(), job.from))
  {
    job.check();
    crc = crc32(crc, buffer.data(), got);
    md5.add(buffer.data(), got);
    sha256.add(buffer.data(), got);
    job.done += got;
  }

  job.files = 1;

  char text[9];
  snprintf(text, sizeof(text), "%08" PRIx32, crc);
  job.result = {{"CRC32", text}, {"MD5", md5.finish()}, {"SHA256", sha256.finish()}};
}

void extract_zip(file_job &job, bool overwrite)
{
  open_file in(open(job.from.c_str(), O_RDONLY));
  struct stat st;
  if (in.fd < 0 || fstat(in.fd, &st) != 0)
    file_failed("cannot read " + job.from, errno);

  const std::vector<Entry> entries = read_directory(in.fd, (uint64_t)st.st_size);
  uint64_t total = 0;

  for (const Entry &e : entries)
  {
    if (!safe_entry_name(e.name))
      throw std::runtime_error("the zip file names a path outside its folder: " +
                               printable(e.name.c_str(), e.name.size()));
    if (e.folder || e.link)
      continue;
    if (e.flags & ENCRYPTED)
      throw std::runtime_error("the zip file has a password");
    if (e.method != STORED && e.method != DEFLATED)
      throw std::runtime_error(e.name + " is packed in a way that is not supported (method " +
                               std::to_string(e.method) + ")");

    struct stat there;
    if (!overwrite && lstat((job.to + "/" + e.name).c_str(), &there) == 0)
      throw std::runtime_error(job.to + "/" + e.name + " already exists");
    total += e.size;
  }

  job.total = total;
  if (!make_dirs(job.to))
    file_failed("cannot make " + job.to, errno);
  need_space(job.to + "/", total);

  std::vector<uint8_t> buffer(BUFFER);
  unsigned skipped = 0;

  for (const Entry &e : entries)
  {
    job.check();

    const std::string to = job.to + "/" + e.name;
    const std::string folder = e.folder ? to : to.substr(0, to.rfind('/'));
    if (!make_dirs(folder))
      file_failed("cannot make " + folder, errno);

    if (e.link)
      skipped++;
    else if (!e.folder)
      extract_entry(job, in.fd, e, to, buffer);
  }

  job.result = {{"LINKS_SKIPPED", skipped}};
}

void download_url(file_job &job)
{
  const std::string part = job.to + ".part";
  open_file out(open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0777));
  if (out.fd < 0)
    file_failed("cannot create " + part, errno);

  try
  {
    http_get(
        job.from,
        [&](uint64_t length)
        {
          job.total = length;
          need_space(job.to, length);
        },
        [&](const uint8_t *data, size_t len)
        {
          job.check();
          write_all(out.fd, data, len, part);
          job.done += len;
        });

    if (job.total && job.done != job.total)
      throw std::runtime_error("the download stopped early");
    if (const int err = out.finish())
      file_failed("closing " + part, err);
    if (rename(part.c_str(), job.to.c_str()) != 0)
      file_failed("cannot create " + job.to, errno);
  }
  catch (...)
  {
    unlink(part.c_str());
    throw;
  }

  job.files = 1;
}
