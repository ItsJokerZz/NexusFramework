#include "headers.hpp"

namespace
{
  constexpr uint32_t CNT_MAGIC = 0x7F434E54, FIH_MAGIC = 0x7F464948, LIH_MAGIC = 0x7F4C4948;
  constexpr uint32_t ENTRY_NAMES = 0x200, ENTRY_SFO = 0x1000, ENTRY_JSON = 0x2000;
  constexpr size_t WRAPPER_SIZE = 0x100, ENTRY_SIZE = 32, ENTRY_LIMIT = 8192;
  constexpr size_t NAMES_LIMIT = 0x10000, DATA_LIMIT = 4 * 1024 * 1024;

  struct PackageReader
  {
    const int fd;
    uint8_t header[WRAPPER_SIZE] = {};
    uint64_t base = 0;
    bool found = false;

    explicit PackageReader(const std::string &path) : fd(open(path.c_str(), O_RDONLY))
    {
      if (fd >= 0 && read(header, sizeof(header), 0))
        found = find_base();
    }

    ~PackageReader()
    {
      if (fd >= 0)
        close(fd);
    }

    PackageReader(const PackageReader &) = delete;
    PackageReader &operator=(const PackageReader &) = delete;

    static uint32_t big32(const uint8_t *at) { return (uint32_t)at[0] << 24 | at[1] << 16 | at[2] << 8 | at[3]; }
    static uint64_t big64(const uint8_t *at) { return (uint64_t)big32(at) << 32 | big32(at + 4); }

    static uint64_t little64(const uint8_t *at)
    {
      uint64_t value;
      memcpy(&value, at, sizeof(value));
      return value;
    }

    static uint64_t end_of(uint64_t start, uint64_t length)
    {
      uint64_t end;
      return __builtin_add_overflow(start, length, &end) ? 0 : end;
    }

    bool read(void *out, size_t size, uint64_t at) const
    {
      return at <= (uint64_t)INT64_MAX && pread(fd, out, size, (off_t)at) == (ssize_t)size;
    }

    bool content_at(uint64_t at) const
    {
      uint8_t magic[4];
      return at && read(magic, sizeof(magic), at) && big32(magic) == CNT_MAGIC;
    }

    bool find_base()
    {
      const uint32_t magic = big32(header);
      if (magic == CNT_MAGIC)
        return true;

      std::vector<uint64_t> places;
      if (magic == FIH_MAGIC)
        places.push_back(little64(header + 0x58));
      else if (magic == LIH_MAGIC)
      {
        places.push_back(little64(header + 0x30));

        uint8_t inner[WRAPPER_SIZE];
        const uint64_t at = little64(header + 0x20);
        if (at && read(inner, sizeof(inner), at) && big32(inner) == FIH_MAGIC)
          places.push_back(little64(inner + 0x58));
      }
      else
        return false;

      for (size_t at = 0x10; at + sizeof(uint64_t) <= sizeof(header); at += sizeof(uint64_t))
        if (const uint64_t place = little64(header + at); !(place & 0xFFFF))
          places.push_back(place);

      for (const uint64_t place : places)
        if (content_at(place))
        {
          base = place;
          return true;
        }
      return false;
    }

    std::string entry(uint32_t wanted, std::string_view name) const
    {
      uint8_t top[0x20];
      if (!found || !read(top, sizeof(top), base))
        return "";

      const uint32_t count = big32(top + 0x10);
      if (!count || count > ENTRY_LIMIT)
        return "";

      std::vector<uint8_t> table(count * ENTRY_SIZE);
      if (!read(table.data(), table.size(), base + big32(top + 0x18)))
        return "";

      const auto load = [&](const uint8_t *item, size_t limit) -> std::string
      {
        const uint32_t size = big32(item + 0x14);
        if (!size || size > limit)
          return "";
        std::string data(size, '\0');
        return read(data.data(), size, base + big32(item + 0x10)) ? data : "";
      };

      std::string names;
      for (uint32_t i = 0; i < count && names.empty(); i++)
        if (const uint8_t *item = table.data() + i * ENTRY_SIZE; big32(item) == ENTRY_NAMES)
          names = load(item, NAMES_LIMIT);

      for (uint32_t i = 0; i < count; i++)
      {
        const uint8_t *item = table.data() + i * ENTRY_SIZE;
        const uint32_t name_at = big32(item + 4);
        if (big32(item) == wanted || (name_at < names.size() && name == names.c_str() + name_at))
          return load(item, DATA_LIMIT);
      }
      return "";
    }

    uint64_t content_end(uint64_t start) const
    {
      uint8_t top[0x30];
      if (!read(top, sizeof(top), start) || big32(top) != CNT_MAGIC)
        return 0;
      return end_of(end_of(start, big64(top + 0x20)), big64(top + 0x28));
    }

    uint64_t declared_size() const
    {
      const uint32_t magic = fd >= 0 ? big32(header) : 0;

      if (magic == CNT_MAGIC)
      {
        uint64_t size = content_end(0);
        const uint32_t type = big32(header + 0x74);
        uint8_t image[0x38];

        if (type != 0x20 && type != 0x21 && type != 0x26 && read(image, sizeof(image), 0x400))
        {
          if (big32(image))
            size = std::max(size, end_of(big64(image + 0x10), big64(image + 0x18)));
          size = std::max(size, big64(image + 0x30));
        }
        return size;
      }

      if (magic == FIH_MAGIC)
      {
        uint64_t size = found ? content_end(base) : 0;
        if (header[5] == 0)
          size = std::max(size, end_of(little64(header + 0x10), little64(header + 0x18)));
        return size;
      }

      if (magic == LIH_MAGIC)
        return std::max(little64(header + 0x18), found ? content_end(base) : 0);

      return 0;
    }
  };

  std::string json_text(const json &from, const char *key)
  {
    return from.is_object() && from.contains(key) && from[key].is_string() ? from[key].get<std::string>() : "";
  }
}

std::string package_file::title() const
{
  const size_t dash = content_id.find('-');
  const size_t end = dash == std::string::npos ? dash : content_id.find('_', dash);
  return end == std::string::npos ? "" : content_id.substr(dash + 1, end - dash - 1);
}

package_file read_package_file(const std::string &path)
{
  package_file package;
  std::error_code error;
  package.actual = fs::file_size(path, error);
  if (error)
    package.actual = 0;

  const PackageReader reader(path);
  package.declared = reader.declared_size();

  const std::string sfo = reader.entry(ENTRY_SFO, "param.sfo");
  package.content_id = sfo_text(sfo, "CONTENT_ID");
  package.version = sfo_text(sfo, sfo_text(sfo, "CATEGORY") == "ac" ? "VERSION" : "APP_VER");

  const json param = json::parse(reader.entry(ENTRY_JSON, "param.json"), nullptr, false);
  if (const std::string id = json_text(param, "contentId"); !id.empty())
    package.content_id = id;
  if (package.version.empty())
    package.version = json_text(param, "contentVersion");

  return package;
}

std::vector<int> version_parts(const std::string &text)
{
  std::vector<int> parts;
  size_t at = 0;

  while (at < text.size() && isdigit((unsigned char)text[at]))
  {
    int value = 0;
    for (; at < text.size() && isdigit((unsigned char)text[at]); at++)
      value = value * 10 + (text[at] - '0');
    parts.push_back(value);

    if (at >= text.size() || text[at] != '.')
      break;
    at++;
  }
  return parts;
}

std::string installed_title_version(const std::string &title)
{
  for (const std::string &place : {title, "external/" + title})
    for (const char *key : {"APP_VER", "VERSION", "contentVersion"})
      if (const std::string version = parse_param_file(key, place); !version.empty())
        return version;
  return "";
}
