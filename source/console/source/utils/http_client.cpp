#include "headers.hpp"

#include <dlfcn.h>

#ifdef __ORBIS__
extern "C" int sceSysmoduleLoadModuleInternal(uint32_t id);
#endif

namespace
{
  constexpr int NET_MEMORY = 128 * 1024;
  constexpr size_t SSL_MEMORY = 512 * 1024;
  constexpr size_t HTTP_MEMORY = 512 * 1024;
  constexpr size_t HEADER_MAX = 0x10000;
  constexpr size_t READ_SIZE = 0x40000;
  constexpr int HTTP_1_1 = 2;
  constexpr int GET = 0, HEAD = 2;
  constexpr int LENGTH_KNOWN = 0;
  constexpr unsigned TIMEOUT_US = 20 * 1000 * 1000;

  struct Api
  {
    int (*net_init)() = nullptr;
    int (*net_pool_create)(const char *, int, int) = nullptr;
    int (*net_pool_destroy)(int) = nullptr;
    int (*ssl_init)(size_t) = nullptr;
    int (*ssl_term)(int) = nullptr;
    int (*http_init)(int, int, size_t) = nullptr;
    int (*http_term)(int) = nullptr;
    int (*set_ssl_callback)(int, void *, void *) = nullptr;
    int (*set_header_max)(int, size_t) = nullptr;
    int (*set_connect_timeout)(int, unsigned) = nullptr;
    int (*set_receive_timeout)(int, unsigned) = nullptr;
    int (*create_template)(int, const char *, int, int) = nullptr;
    int (*delete_template)(int) = nullptr;
    int (*create_connection)(int, const char *, int) = nullptr;
    int (*delete_connection)(int) = nullptr;
    int (*create_request)(int, int, const char *, uint64_t) = nullptr;
    int (*delete_request)(int) = nullptr;
    int (*send_request)(int, const void *, size_t) = nullptr;
    int (*get_status)(int, int *) = nullptr;
    int (*get_length)(int, int *, uint64_t *) = nullptr;
    int (*read_data)(int, void *, size_t) = nullptr;
    int (*set_auto_redirect)(int, int) = nullptr;
    int (*get_headers)(int, char **, size_t *) = nullptr;
    int (*parse_header)(const char *, size_t, const char *, const char **, size_t *) = nullptr;
  };

  void *find_symbol(const char *name)
  {
#ifdef __PROSPERO__
    static void *const modules[] = {dlopen("libSceNet.sprx", RTLD_LAZY), dlopen("libSceSsl.sprx", RTLD_LAZY),
                                    dlopen("libSceHttp.sprx", RTLD_LAZY)};
    for (void *module : modules)
      if (void *at = module ? dlsym(module, name) : nullptr)
        return at;
#else
    constexpr int MAX_HANDLE = 200;
    void *at = nullptr;
    for (int handle = 1; handle < MAX_HANDLE; handle++)
      if (sceKernelDlsym(handle, name, &at) == 0 && at)
        return at;
#endif
    return nullptr;
  }

  const Api &load()
  {
    static const Api api = []()
    {
#ifdef __ORBIS__
      constexpr uint32_t NET = 0x8000001C, NET_CTL = 0x80000009, SSL = 0x8000000B, HTTP = 0x8000000A;
      for (const uint32_t id : {NET, NET_CTL, SSL, HTTP})
        sceSysmoduleLoadModuleInternal(id);
#endif
      Api a;
      const auto want = [](auto &function, const char *name)
      {
        function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(find_symbol(name));
      };
      const auto need = [&](auto &function, const char *name)
      {
        want(function, name);
        if (!function)
          throw std::runtime_error(std::string("this console's HTTP library has no ") + name);
      };

      need(a.net_init, "sceNetInit");
      need(a.net_pool_create, "sceNetPoolCreate");
      need(a.net_pool_destroy, "sceNetPoolDestroy");
      need(a.ssl_init, "sceSslInit");
      need(a.ssl_term, "sceSslTerm");
      need(a.http_init, "sceHttpInit");
      need(a.http_term, "sceHttpTerm");
      need(a.set_ssl_callback, "sceHttpsSetSslCallback");
      need(a.set_header_max, "sceHttpSetResponseHeaderMaxSize");
      need(a.set_connect_timeout, "sceHttpSetConnectTimeOut");
      need(a.set_receive_timeout, "sceHttpSetRecvTimeOut");
      need(a.create_template, "sceHttpCreateTemplate");
      need(a.delete_template, "sceHttpDeleteTemplate");
      need(a.create_connection, "sceHttpCreateConnectionWithURL");
      need(a.delete_connection, "sceHttpDeleteConnection");
      need(a.create_request, "sceHttpCreateRequestWithURL");
      need(a.delete_request, "sceHttpDeleteRequest");
      need(a.send_request, "sceHttpSendRequest");
      need(a.get_status, "sceHttpGetStatusCode");
      need(a.get_length, "sceHttpGetResponseContentLength");
      need(a.read_data, "sceHttpReadData");
      want(a.set_auto_redirect, "sceHttpSetAutoRedirect");
      want(a.get_headers, "sceHttpGetAllResponseHeaders");
      want(a.parse_header, "sceHttpParseResponseHeader");
      return a;
    }();
    return api;
  }

  int accept_certificate() { return 0; }

  int need(int result, const char *step)
  {
    if (result < 0)
      throw std::runtime_error(std::string(step) + " failed (" + to_hex((uint32_t)result) + ")");
    return result;
  }

  struct Handle
  {
    int id;
    int (*release)(int);

    ~Handle() { release(id); }
  };

  std::mutex g_one_at_a_time;

  struct Session
  {
    const std::lock_guard<std::mutex> lock{g_one_at_a_time};
    const Api &api = load();
    const Handle pool{(api.net_init(), need(api.net_pool_create(NAME, NET_MEMORY, 0), "network setup")),
                      api.net_pool_destroy};
    const Handle ssl{need(api.ssl_init(SSL_MEMORY), "HTTPS setup"), api.ssl_term};
    const Handle http{need(api.http_init(pool.id, ssl.id, HTTP_MEMORY), "HTTP setup"), api.http_term};
    const Handle form{need(api.create_template(http.id, NAME, HTTP_1_1, 1), "HTTP template"), api.delete_template};

    Session()
    {
      api.set_header_max(form.id, HEADER_MAX);
      api.set_connect_timeout(form.id, TIMEOUT_US);
      api.set_receive_timeout(form.id, TIMEOUT_US);
      api.set_ssl_callback(form.id, reinterpret_cast<void *>(accept_certificate), nullptr);
    }
  };

  struct Request
  {
    const Api &api;
    const Handle connection, request;
    int status = 0;

    Request(const Session &session, int method, const std::string &url)
        : api(session.api),
          connection{need(api.create_connection(session.form.id, url.c_str(), 0), "connecting"),
                     api.delete_connection},
          request{need(api.create_request(connection.id, method, url.c_str(), 0), "the request"),
                  api.delete_request}
    {
      need(api.send_request(request.id, nullptr, 0), "sending the request");
      need(api.get_status(request.id, &status), "reading the answer");
    }
  };

  std::string redirect_target(const std::string &from, const std::string &to)
  {
    if (to.starts_with("http://") || to.starts_with("https://"))
      return to;

    const size_t scheme = from.find("://");
    if (scheme == std::string::npos)
      return to;
    if (to.starts_with("//"))
      return from.substr(0, scheme + 1) + to;

    const size_t path = from.find('/', scheme + 3);
    const std::string origin = from.substr(0, path);
    if (to.starts_with("/"))
      return origin + to;

    const std::string folder = path == std::string::npos ? "/" : from.substr(path, from.find('?', path) - path);
    return origin + folder.substr(0, folder.rfind('/') + 1) + to;
  }
}

std::string http_final_url(const std::string &url)
{
  constexpr int MAX_REDIRECTS = 10;

  const Session session;
  const Api &api = session.api;
  if (!api.set_auto_redirect || !api.get_headers || !api.parse_header)
    return url;

  api.set_auto_redirect(session.form.id, 0);
  std::string at = url;

  for (int hop = 0; hop < MAX_REDIRECTS; hop++)
  {
    const Request request(session, HEAD, at);
    if (request.status < 300 || request.status >= 400)
      return at;

    char *headers = nullptr;
    size_t size = 0, length = 0;
    const char *value = nullptr;
    if (api.get_headers(request.request.id, &headers, &size) < 0 || !headers ||
        api.parse_header(headers, size, "Location", &value, &length) < 0 || !value || !length)
      return at;

    at = redirect_target(at, std::string(value, strnlen(value, length)));
  }

  throw std::runtime_error("the link redirects too many times");
}

void http_get(const std::string &url, const http_length &on_length, const http_body &on_body)
{
  const Session session;
  const Api &api = session.api;
  const Request answer(session, GET, url);
  const Handle &request = answer.request;

  if (answer.status != 200)
    throw std::runtime_error("the server answered " + std::to_string(answer.status));

  int kind = -1;
  uint64_t length = 0;
  if (api.get_length(request.id, &kind, &length) >= 0 && kind == LENGTH_KNOWN)
    on_length(length);

  std::vector<uint8_t> buffer(READ_SIZE);
  while (const int got = need(api.read_data(request.id, buffer.data(), buffer.size()), "the download"))
    on_body(buffer.data(), (size_t)got);
}
