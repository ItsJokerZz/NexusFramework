#include "headers.hpp"
#include "web.hpp"

extern "C"
{
  extern const char nexus_copy_start[];
  extern const char nexus_copy_end[];
}

const web::asset *web::find(std::string_view path)
{
  for (size_t i = 0; i < asset_count; i++)
    if (path == assets[i].path)
      return &assets[i];

  return nullptr;
}

namespace
{
  constexpr const char *PAYLOAD_DIR = DATA_DIR "payloads";
  constexpr const char *OWN_COPY_FILE = DATA_DIR "nexus.elf.gz";

  constexpr const char *MANIFEST_URL = "/cache.manifest";
  constexpr const char *PAYLOAD_LIST_URL = "/payloads.json";
  constexpr std::string_view PAYLOAD_URL = "/payloads/";
  constexpr const char *OWN_COPY_URL = "/nexus.elf";

  constexpr const char *BINARY_TYPE = "application/octet-stream";

  struct Payload
  {
    std::string name;
    uint64_t size = 0;
    int64_t time = 0;
  };

  std::string g_own_copy_file;
  std::string_view g_own_copy;
  std::string g_own_copy_tag;

  std::string tag_header(const std::string &tag) { return "\"" + tag + "\""; }

  std::string payload_tag(const Payload &payload)
  {
    return std::to_string(payload.size) + "-" + std::to_string(payload.time);
  }

  std::string encode_url(std::string_view text)
  {
    static constexpr char DIGITS[] = "0123456789ABCDEF";

    std::string out;
    for (const unsigned char c : text)
    {
      if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
      {
        out += (char)c;
        continue;
      }
      out += '%';
      out += DIGITS[c >> 4];
      out += DIGITS[c & 15];
    }
    return out;
  }

  bool offered(std::string_view name)
  {
    return !name.empty() && name[0] != '.' && !name.ends_with(".part") &&
           name.find('/') == std::string_view::npos;
  }

  bool find_payload(const std::string &name, Payload &payload)
  {
    struct stat st;
    if (!offered(name) || stat((std::string(PAYLOAD_DIR) + "/" + name).c_str(), &st) != 0 || !S_ISREG(st.st_mode))
      return false;

    payload = {name, (uint64_t)st.st_size, (int64_t)st.st_mtime};
    return true;
  }

  std::vector<Payload> saved_payloads()
  {
    std::vector<Payload> list;

    DIR *dir = opendir(PAYLOAD_DIR);
    if (!dir)
      return list;

    Payload payload;
    while (const struct dirent *entry = readdir(dir))
      if (find_payload(entry->d_name, payload))
        list.push_back(payload);

    closedir(dir);

    std::sort(list.begin(), list.end(), [](const Payload &a, const Payload &b) { return a.name < b.name; });
    return list;
  }

  std::string payload_list()
  {
    nlohmann::json list = nlohmann::json::array();
    for (const auto &payload : saved_payloads())
      list.push_back({{"NAME", payload.name}, {"SIZE", payload.size}, {"TIME", payload.time}});

    return nlohmann::json{{"LIST", list}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
  }

  std::string manifest(const web::asset &page)
  {
    std::string text(reinterpret_cast<const char *>(page.data), page.size);
    text += "\nCACHE:\n";

    if (!g_own_copy.empty())
      text += std::string(OWN_COPY_URL + 1) + " #" + g_own_copy_tag + "\n";

    text += std::string(PAYLOAD_LIST_URL + 1) + "\n";

    for (const auto &payload : saved_payloads())
      text += std::string(PAYLOAD_URL.substr(1)) + encode_url(payload.name) + " #" + payload_tag(payload) + "\n";

    return text;
  }

  struct Answer
  {
    const char *status = "200 OK";
    const char *content_type = nullptr;
    std::string etag;
    bool gzip = false;
    bool varies = false;
    uint64_t length = 0;
  };

  bool send_head(const Answer &answer)
  {
    const int fd = req().client;
    if (fd < 0)
      return false;

    std::string head = std::string("HTTP/1.1 ") + answer.status + "\r\n";

    if (answer.content_type)
      head += std::string("Content-Type: ") + answer.content_type + "\r\n";
    if (!answer.etag.empty())
      head += "ETag: " + answer.etag + "\r\n";
    if (answer.varies)
      head += "Vary: Accept-Encoding\r\n";
    if (answer.gzip)
      head += "Content-Encoding: gzip\r\n";
    if (answer.content_type)
      head += "Cache-Control: no-cache\r\n";

    head += "Content-Length: " + std::to_string(answer.length) + "\r\n";
    head += "Connection: close\r\n\r\n";

    return send_all(fd, head.data(), head.size());
  }

  void refuse(const char *status)
  {
    Answer answer;
    answer.status = status;
    send_head(answer);
    close_client_socket();
  }

  bool start(Answer &answer)
  {
    std::string_view known;
    const bool unchanged = !answer.etag.empty() &&
                           find_header(req().head(), "if-none-match", known) && known == answer.etag;

    if (unchanged)
    {
      answer.status = "304 Not Modified";
      answer.length = 0;
    }

    return send_head(answer) && !unchanged && req().method != "HEAD";
  }

  void send_bytes(Answer answer, std::string_view body)
  {
    answer.length = body.size();
    if (start(answer))
      send_all(req().client, body.data(), body.size());
    close_client_socket();
  }

  void send_text(const char *content_type, const std::string &body)
  {
    Answer answer;
    answer.content_type = content_type;
    send_bytes(answer, body);
  }

  void send_asset(const web::asset &page)
  {
    std::string_view accepts;
    Answer answer;
    answer.content_type = page.content_type;
    answer.etag = page.etag;
    answer.varies = page.gz;
    answer.gzip = page.gz && find_header(req().head(), "accept-encoding", accepts) &&
                  accepts.find("gzip") != std::string_view::npos;

    if (answer.gzip)
      answer.etag.insert(answer.etag.size() - 1, "-gz");

    send_bytes(answer, {reinterpret_cast<const char *>(answer.gzip ? page.gz : page.data),
                        answer.gzip ? page.gz_size : page.size});
  }

  void send_own_copy()
  {
    if (g_own_copy.empty())
      return refuse("404 Not Found");

    Answer answer;
    answer.content_type = BINARY_TYPE;
    answer.etag = tag_header(g_own_copy_tag);
    answer.gzip = true;
    send_bytes(answer, g_own_copy);
  }

  void send_payload_file(const std::string &name)
  {
    Payload payload;
    if (!find_payload(name, payload))
      return refuse("404 Not Found");

    const int file = open((std::string(PAYLOAD_DIR) + "/" + name).c_str(), O_RDONLY);
    if (file < 0)
      return refuse("404 Not Found");

    Answer answer;
    answer.content_type = BINARY_TYPE;
    answer.etag = tag_header(payload_tag(payload));
    answer.length = payload.size;

    if (start(answer))
    {
      std::vector<char> buffer(256 * 1024);
      uint64_t left = payload.size;

      while (left)
      {
        const ssize_t n = read(file, buffer.data(), (size_t)std::min<uint64_t>(buffer.size(), left));
        if (n < 0 && errno == EINTR)
          continue;
        if (n <= 0 || !send_all(req().client, buffer.data(), (size_t)n))
          break;
        left -= (uint64_t)n;
      }
    }

    close(file);
    close_client_socket();
  }

  std::string read_own_copy_file()
  {
    std::ifstream file(OWN_COPY_FILE, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
  }
}

namespace web
{
  void prepare_own_copy()
  {
    g_own_copy = std::string_view(nexus_copy_start, (size_t)(nexus_copy_end - nexus_copy_start));

    if (g_own_copy.empty())
    {
      g_own_copy_file = read_own_copy_file();
      g_own_copy = g_own_copy_file;
    }
    else if (read_own_copy_file() != g_own_copy)
    {
      const std::string temp = std::string(OWN_COPY_FILE) + ".part";

      mkdir(DATA_DIR, 0777);
      write_file(temp, g_own_copy, true);

      struct stat st;
      if (stat(temp.c_str(), &st) != 0 || (uint64_t)st.st_size != g_own_copy.size() ||
          rename(temp.c_str(), OWN_COPY_FILE) != 0)
        log_message("[web] could not keep %s (errno %d)", OWN_COPY_FILE, errno);
    }

    if (!g_own_copy.empty())
      g_own_copy_tag = to_hex((uint64_t)std::hash<std::string_view>{}(g_own_copy));
  }

  void serve_request()
  {
    const requestContext &ctx = req();

    if (ctx.method != "GET" && ctx.method != "HEAD")
      return refuse("405 Method Not Allowed");

    if (ctx.path == PAYLOAD_LIST_URL)
      return send_text("application/json", payload_list());

    if (ctx.path == OWN_COPY_URL)
      return send_own_copy();

    if (ctx.path.starts_with(PAYLOAD_URL))
      return send_payload_file(ctx.path.substr(PAYLOAD_URL.size()));

    const asset *page = find(ctx.path == "/" ? "/index.html" : std::string_view(ctx.path));
    if (!page)
      return refuse("404 Not Found");

    if (ctx.path == MANIFEST_URL)
      return send_text(page->content_type, manifest(*page));

    send_asset(*page);
  }
}
