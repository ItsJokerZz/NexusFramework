#include "headers.hpp"
#include "web.hpp"

namespace
{
  constexpr useconds_t RETRY_SHORT_US = 50'000;
  constexpr useconds_t RETRY_LONG_US = 100'000;
  constexpr int MAX_ACCEPT_FAILURES = 20;

  void set_nonblocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }

  int open_listener(uint16_t port, bool shared = true)
  {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
      return -1;

    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (shared)
      setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));

    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0 ||
        listen(fd, SOMAXCONN) < 0)
    {
      const int error = errno;
      close(fd);
      errno = error;
      return -1;
    }

    return fd;
  }

  bool accept_error_is_transient(int error)
  {
    return error == EINTR || error == EAGAIN || error == EWOULDBLOCK ||
           error == ECONNABORTED || error == EMFILE || error == ENFILE ||
           error == ENOBUFS;
  }
}

namespace
{
  struct klog_server
  {
    static constexpr int MAX_CLIENTS = 3;

    struct Extra
    {
      uint16_t port;
      int fd = -1;
    };

    int raw = -1, http = -1;
    int accept_failures = 0;
    Extra extras[2] = {{ps4debug::KLOG_PORT}, {ps4debug::FRAME4_KLOG_PORT}};
    uint64_t next_try = 0;
    int clients[MAX_CLIENTS] = {-1, -1, -1};
    bool sent_all[MAX_CLIENTS] = {};
    int klog = -1;

    bool has_clients() const
    {
      for (int fd : clients)
        if (fd >= 0)
          return true;
      return false;
    }

    void drop(int &fd)
    {
      close(fd);
      fd = -1;

      if (klog >= 0 && !has_clients())
      {
        close(klog);
        klog = -1;
      }
    }

    void close_all()
    {
      for (int &fd : clients)
        if (fd >= 0)
          drop(fd);

      for (int *fd : {&raw, &http, &extras[0].fd, &extras[1].fd})
        if (*fd >= 0)
        {
          close(*fd);
          *fd = -1;
        }
    }

    void open_extras()
    {
      const bool wanted = ps4debug::enabled();
      const bool due = monotonic_ms() >= next_try;

      for (Extra &extra : extras)
        if (!wanted && extra.fd >= 0)
        {
          close(extra.fd);
          extra.fd = -1;
        }
        else if (wanted && extra.fd < 0 && due)
        {
          extra.fd = open_listener(extra.port, false);
          if (extra.fd >= 0)
            set_nonblocking(extra.fd);
        }

      if (due)
        next_try = monotonic_ms() + 5000;
    }

    bool accept_client(int listener)
    {
      struct sockaddr_in from = {};
      socklen_t from_len = sizeof(from);
      const int fd = accept(listener, reinterpret_cast<sockaddr *>(&from), &from_len);
      if (fd < 0)
      {
        if (!accept_error_is_transient(errno) || ++accept_failures >= MAX_ACCEPT_FAILURES)
          return false;

        usleep(RETRY_SHORT_US);
        return true;
      }
      accept_failures = 0;

      if (!access_allowed(from.sin_addr))
      {
        close(fd);
        return true;
      }

      int *slot = nullptr;
      for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i] < 0)
        {
          slot = &clients[i];
          sent_all[i] = false;
          break;
        }

      if (!slot)
      {
        close(fd);
        return true;
      }

      if (klog < 0)
        klog = open("/dev/klog", O_RDONLY | O_NONBLOCK);

      if (klog < 0)
      {
        if (listener == http)
        {
          static constexpr char busy[] = "HTTP/1.1 503 Service Unavailable\r\n"
                                         "Access-Control-Allow-Origin: *\r\n"
                                         "Content-Type: text/plain\r\n"
                                         "Connection: close\r\n\r\n"
                                         "/dev/klog is open in another program (another klog server?)\n";
          send(fd, busy, sizeof(busy) - 1, MSG_NOSIGNAL);
        }
        close(fd);
        return true;
      }

      set_nonblocking(fd);

      if (listener == http)
      {
        static constexpr char header[] = "HTTP/1.1 200 OK\r\n"
                                         "Access-Control-Allow-Origin: *\r\n"
                                         "Content-Type: text/plain\r\n"
                                         "Connection: close\r\n\r\n";
        send(fd, header, sizeof(header) - 1, MSG_NOSIGNAL);
      }

      *slot = fd;
      return true;
    }

    void service_client(int i)
    {
      char scratch[256];
      const ssize_t n = recv(clients[i], scratch, sizeof(scratch), 0);

      if (n == 0)
        sent_all[i] = true;
      else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
        drop(clients[i]);
    }

    void broadcast(const char *data, size_t len)
    {
      for (int &fd : clients)
      {
        size_t sent = 0;

        while (fd >= 0 && sent < len)
        {
          const ssize_t n = send(fd, data + sent, len - sent, MSG_NOSIGNAL);

          if (n > 0)
            sent += (size_t)n;
          else if (n < 0 && errno == EINTR)
            continue;
          else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            break;
          else
            drop(fd);
        }
      }
    }

    void forward_log()
    {
      char buf[512];
      const ssize_t n = read(klog, buf, sizeof(buf));

      if (n > 0)
        return broadcast(buf, (size_t)n);

      if (n == 0 || errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        return;

      close(klog);
      klog = open("/dev/klog", O_RDONLY | O_NONBLOCK);

      if (klog < 0)
        for (int &fd : clients)
          if (fd >= 0)
            drop(fd);
    }

    void serve()
    {
      while (!unloaded)
      {
        fd_set readfds;
        FD_ZERO(&readfds);

        int maxfd = -1;
        auto watch = [&](int fd)
        {
          if (fd < 0)
            return;
          FD_SET(fd, &readfds);
          maxfd = std::max(maxfd, fd);
        };

        open_extras();
        watch(raw);
        watch(http);
        for (const Extra &extra : extras)
          watch(extra.fd);
        watch(klog);
        for (int i = 0; i < MAX_CLIENTS; i++)
          if (!sent_all[i])
            watch(clients[i]);

        struct timeval timeout = {0, 50'000};
        const int ready = select(maxfd + 1, &readfds, nullptr, nullptr, &timeout);

        if (ready < 0 && errno != EINTR)
          usleep(RETRY_SHORT_US);
        if (ready <= 0)
          continue;

        for (int listener : {raw, http})
          if (FD_ISSET(listener, &readfds) && !accept_client(listener))
            return;

        for (const Extra &extra : extras)
          if (extra.fd >= 0 && FD_ISSET(extra.fd, &readfds) && !accept_client(extra.fd))
            return;

        for (int i = 0; i < MAX_CLIENTS; i++)
          if (clients[i] >= 0 && !sent_all[i] && FD_ISSET(clients[i], &readfds))
            service_client(i);

        if (klog >= 0 && FD_ISSET(klog, &readfds))
          forward_log();
      }
    }
  };
}

namespace threads
{
  void *KLOG(void *)
  {
    while (!unloaded)
    {
      klog_server server;
      server.raw = open_listener(UART_PORT);
      server.http = server.raw >= 0 ? open_listener(UART_PORT + 1) : -1;

      if (server.raw < 0 || server.http < 0)
      {
        server.close_all();
        usleep(RETRY_LONG_US);
        continue;
      }

      set_nonblocking(server.raw);
      set_nonblocking(server.http);

      log_message("KLOG server started on port %d/%d.", UART_PORT, UART_PORT + 1);

      server.serve();
      server.close_all();
      usleep(RETRY_LONG_US);
    }

    return nullptr;
  }
}

namespace
{
  constexpr int MAX_CONCURRENT_CLIENTS = 16;

  constexpr long IO_TIMEOUT_SECONDS = 30;

  constexpr size_t MAX_HEAD_SIZE = 64 * 1024;
  constexpr uint64_t HEAD_DEADLINE_MS = IO_TIMEOUT_SECONDS * 1000;

  using Dispatch = void (*)();

  std::atomic<int> api_listener{-1}, web_listener{-1};

  pthread_mutex_t client_count_mutex = PTHREAD_MUTEX_INITIALIZER;
  int active_clients = 0;

  bool reserve_client_slot()
  {
    MutexLock lock(client_count_mutex);

    if (active_clients >= MAX_CONCURRENT_CLIENTS)
      return false;

    active_clients++;
    return true;
  }

  void release_client_slot()
  {
    MutexLock lock(client_count_mutex);

    if (active_clients > 0)
      active_clients--;
  }

  void send_busy_and_close(int fd, const char *detail)
  {
    char body[384];
    const int body_len = snprintf(body, sizeof(body),
                                  "{\"RESPONSE\":{\"ERROR\":%d,\"MESSAGE\":\"%s\",\"DETAIL\":\"%s\"}}",
                                  TARGET_BUSY, error_messages[TARGET_BUSY], detail);

    char response[640];
    const int len = snprintf(response, sizeof(response),
                             "HTTP/1.1 503 Service Unavailable\r\n"
                             "Content-Type: application/json\r\n"
                             "Content-Length: %d\r\n"
                             "Access-Control-Allow-Origin: *\r\n"
                             "Connection: close\r\n\r\n"
                             "%s",
                             body_len, body);

    if (len > 0 && (size_t)len < sizeof(response))
      send(fd, response, (size_t)len, MSG_NOSIGNAL);

    shutdown(fd, SHUT_WR);

    char drain[512];
    for (int i = 0; i < 8; i++)
      if (recv(fd, drain, sizeof(drain), MSG_DONTWAIT) <= 0)
        break;

    close(fd);
  }

  ssize_t receive(int fd, char *buf, size_t len)
  {
    ssize_t n;

    do
      n = recv(fd, buf, len, 0);
    while (n < 0 && errno == EINTR);

    return n;
  }

  enum class ReadResult
  {
    request,
    nothing,
    timed_out,
    too_large,
  };

  ReadResult read_request(requestContext &ctx)
  {
    ctx.buffer.clear();
    ctx.declared_length = -1;

    char chunk[4096];
    ssize_t received = 0;
    int recv_error = 0;
    size_t head_end = std::string::npos;
    const uint64_t deadline = monotonic_ms() + HEAD_DEADLINE_MS;

    while (head_end == std::string::npos)
    {
      if (ctx.buffer.size() > MAX_HEAD_SIZE)
        return ReadResult::too_large;
      if (monotonic_ms() > deadline)
        return ReadResult::timed_out;

      received = receive(ctx.client, chunk, sizeof(chunk));
      if (received <= 0)
      {
        recv_error = received < 0 ? errno : 0;
        break;
      }

      const size_t from = ctx.buffer.size() >= 3 ? ctx.buffer.size() - 3 : 0;
      ctx.buffer.append(chunk, (size_t)received);
      head_end = ctx.buffer.find("\r\n\r\n", from);
    }

    if (head_end == std::string::npos)
    {
      if (ctx.buffer.empty())
        return ReadResult::nothing;
      if (received == 0)
        return ReadResult::request;
      return recv_error == EAGAIN || recv_error == EWOULDBLOCK ? ReadResult::timed_out
                                                               : ReadResult::nothing;
    }

    std::string_view value;
    uint64_t declared = 0;
    size_t content_length = 0;

    if (find_header(std::string_view(ctx.buffer).substr(0, head_end),
                    "content-length", value) &&
        parse_u64(std::string(value), declared, 10))
    {
      ctx.declared_length = (int64_t)std::min<uint64_t>(declared, INT64_MAX);

      if (declared <= MAX_TRANSFER)
        content_length = (size_t)declared;
    }

    const size_t body_start = head_end + 4;

    while (ctx.buffer.size() - body_start < content_length)
    {
      const size_t missing = content_length - (ctx.buffer.size() - body_start);

      received = receive(ctx.client, chunk, std::min(sizeof(chunk), missing));
      if (received <= 0)
        break;

      ctx.buffer.append(chunk, (size_t)received);
    }

    return ReadResult::request;
  }

  void reject_request(const char *status, const char *detail)
  {
    const int fd = req().client;
    if (fd < 0)
      return;

    const std::string body =
        nlohmann::json{{"RESPONSE",
                        {{"ERROR", INVALID_ARGS},
                         {"MESSAGE", error_messages[INVALID_ARGS]},
                         {"DETAIL", detail}}}}
            .dump();

    const std::string head = std::string("HTTP/1.1 ") + status +
                             "\r\n"
                             "Content-Type: application/json\r\n"
                             "Content-Length: " +
                             std::to_string(body.size()) +
                             "\r\n"
                             "Access-Control-Allow-Origin: *\r\n"
                             "Connection: close\r\n\r\n";

    if (send_all(fd, head.data(), head.size()))
      send_all(fd, body.data(), body.size());

    close_client_socket();
  }

  struct accepted_client
  {
    int fd;
    struct sockaddr_in addr;
    socklen_t addr_len;
    Dispatch dispatch;
  };

  void *serve_client(void *arg)
  {
    accepted_client *conn = static_cast<accepted_client *>(arg);
    const int fd = conn->fd;
    requestContext *ctx = nullptr;

    try
    {
      ctx = &req();
      ctx->client = fd;
      ctx->client_addr = conn->addr;
      ctx->client_addr_len = conn->addr_len;

      const Dispatch dispatch = conn->dispatch;
      delete conn;
      conn = nullptr;

      switch (read_request(*ctx))
      {
      case ReadResult::request:
        if (parse_request(*ctx))
          dispatch();
        else
          reject_request("400 Bad Request",
                         "not an HTTP request: the first line must be METHOD /path");
        break;
      case ReadResult::timed_out:
        reject_request("400 Bad Request", "the request headers never ended");
        break;
      case ReadResult::too_large:
        reject_request("431 Request Header Fields Too Large",
                       "the request headers are over 64KB");
        break;
      case ReadResult::nothing:
        break;
      }

      close_client_socket();
    }
    catch (...)
    {
      delete conn;

      if (ctx && ctx->client >= 0)
        try
        {
          send_error_response(UNKNOWN_ERROR,
                              "internal error: the payload failed while handling the request");
        }
        catch (...)
        {
        }

      if (!ctx)
        close(fd);
      else if (ctx->client >= 0)
      {
        close(ctx->client);
        ctx->client = -1;
      }
    }

    release_client_slot();
    return nullptr;
  }

  void listen_on(uint16_t port, std::atomic<int> &slot, Dispatch dispatch,
                 const char *name)
  {
    bool reported = false;

    while (!unloaded)
    {
      const int fd = open_listener(port);
      if (fd < 0)
      {
        if (!reported)
          log_message("%s server cannot listen on port %d (errno %d); retrying.",
                      name, port, errno);
        reported = true;

        usleep(RETRY_LONG_US * 10);
        continue;
      }

      slot = fd;
      reported = false;
      log_message("%s server started on port %d.", name, port);

      int failures = 0;
      while (!unloaded && slot == fd)
      {
        struct sockaddr_in peer = {};
        socklen_t peer_len = sizeof(peer);

        const int client_fd = accept(fd, reinterpret_cast<sockaddr *>(&peer), &peer_len);

        if (client_fd < 0)
        {
          if (!accept_error_is_transient(errno) || ++failures >= MAX_ACCEPT_FAILURES)
            break;

          usleep(RETRY_SHORT_US);
          continue;
        }

        failures = 0;

        if (unloaded || slot != fd)
        {
          close(client_fd);
          break;
        }

        if (!access_allowed(peer.sin_addr))
        {
          close(client_fd);
          continue;
        }

        int one = 1;
        setsockopt(client_fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

        struct timeval io_timeout = {IO_TIMEOUT_SECONDS, 0};
        setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &io_timeout, sizeof(io_timeout));
        setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &io_timeout, sizeof(io_timeout));

        if (!reserve_client_slot())
        {
          send_busy_and_close(client_fd, "every request worker is busy (too many requests at once); retry shortly");
          continue;
        }

        accepted_client *conn =
            new (std::nothrow) accepted_client{client_fd, peer, peer_len, dispatch};

        pthread_t worker;
        if (!conn || pthread_create(&worker, nullptr, serve_client, conn) != 0)
        {
          send_busy_and_close(client_fd, "the console could not start a worker thread for the request; retry shortly");

          delete conn;
          release_client_slot();
          continue;
        }

        pthread_detach(worker);
      }

      int mine = fd;
      slot.compare_exchange_strong(mine, -1);

      close(fd);
      usleep(RETRY_LONG_US);
    }
  }
}

namespace threads
{
  void *API(void *)
  {
    listen_on(DAEMON_PORT, api_listener, route_request, "API");
    return nullptr;
  }

  void *WEB(void *)
  {
    listen_on(WEB_PORT, web_listener, web::serve_request, "Web");
    return nullptr;
  }
}

void stop_listeners()
{
  for (std::atomic<int> *slot : {&api_listener, &web_listener})
  {
    const int fd = slot->exchange(-1);

    if (fd >= 0)
      shutdown(fd, SHUT_RDWR);
  }
}
