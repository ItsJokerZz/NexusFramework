#include "headers.hpp"

namespace cmds
{
  namespace discovery
  {
    namespace
    {
      struct Protocol
      {
        const char *type;
        uint16_t port;
        const char *version;
      };

      constexpr Protocol protocols[] = {{"PS4", 987, "00020020"}, {"PS5", 9302, "00030010"}};

      constexpr uint64_t DEFAULT_WAIT_MS = 1500;
      constexpr uint64_t MAX_WAIT_MS = 10'000;
      constexpr int PROBE_TIMEOUT_MS = 800;
      constexpr int STANDBY_STATUS = 620;

      struct Console
      {
        std::string type, id, name, firmware, ip;
        int status = 0;
        bool nexus = false;
      };

      struct Socket
      {
        const int fd;

        explicit Socket(int type) : fd(socket(AF_INET, type, 0)) {}
        ~Socket()
        {
          if (fd >= 0)
            close(fd);
        }

        Socket(const Socket &) = delete;
        Socket &operator=(const Socket &) = delete;
      };

      bool wait_for(int fd, bool writable, int timeout_ms)
      {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(fd, &fds);

        struct timeval timeout = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
        return select(fd + 1, writable ? nullptr : &fds, writable ? &fds : nullptr, nullptr,
                      &timeout) > 0;
      }

      std::vector<in_addr_t> broadcast_addresses(const std::string &own_ip)
      {
        std::vector<in_addr_t> addresses = {INADDR_BROADCAST};

        SceNetCtlInfo info{};
        if (sceNetCtlGetInfo(NET_CTL_INFO_NETMASK, &info) < 0)
          return addresses;

        info.ip_address[sizeof(info.ip_address) - 1] = '\0';

        const in_addr_t mask = inet_addr(info.ip_address);
        const in_addr_t own = inet_addr(own_ip.c_str());

        if (mask != INADDR_NONE && own != INADDR_NONE)
          addresses.push_back(own | ~mask);

        return addresses;
      }

      bool parse_reply(std::string_view text, Console &console)
      {
        if (sscanf(std::string(text.substr(0, 32)).c_str(), "HTTP/1.1 %d", &console.status) != 1)
          return false;

        for (size_t at = text.find('\n'); at != std::string_view::npos;)
        {
          const size_t start = at + 1;
          at = text.find('\n', start);

          std::string_view line = text.substr(start, at == std::string_view::npos ? at : at - start);
          if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);

          const size_t colon = line.find(':');
          if (colon == std::string_view::npos)
            continue;

          const std::string_view key = line.substr(0, colon);
          const std::string value = printable(line.data() + colon + 1, line.size() - colon - 1);

          if (key == "host-type")
            console.type = value;
          else if (key == "host-id")
            console.id = value;
          else if (key == "host-name")
            console.name = value;
          else if (key == "system-version")
            console.firmware = value;
        }

        return !console.id.empty() && (console.type == "PS4" || console.type == "PS5");
      }

      bool nexus_running(const std::string &ip)
      {
        const Socket probe(SOCK_STREAM);
        if (probe.fd < 0)
          return false;

        struct sockaddr_in address = {};
        address.sin_family = AF_INET;
        address.sin_port = htons(DAEMON_PORT);
        address.sin_addr.s_addr = inet_addr(ip.c_str());

        fcntl(probe.fd, F_SETFL, fcntl(probe.fd, F_GETFL, 0) | O_NONBLOCK);

        if (::connect(probe.fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0)
          return true;
        if (errno != EINPROGRESS || !wait_for(probe.fd, true, PROBE_TIMEOUT_MS))
          return false;

        int error = 0;
        socklen_t length = sizeof(error);
        return getsockopt(probe.fd, SOL_SOCKET, SO_ERROR, &error, &length) == 0 && error == 0;
      }
    }

    void find_consoles()
    {
      uint64_t wait_ms = DEFAULT_WAIT_MS;
      param_number("wait", wait_ms);
      wait_ms = std::min(wait_ms, MAX_WAIT_MS);

      const Socket udp(SOCK_DGRAM);
      int one = 1;
      if (udp.fd < 0 || setsockopt(udp.fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one)) != 0)
      {
        const int err = errno;
        return send_error_response(OPERATION_FAILED, errno_text("cannot open a broadcast socket", err));
      }

      const std::string own_ip = g_system_info.get_ip_address();
      const std::vector<in_addr_t> targets = broadcast_addresses(own_ip);

      for (int repeat = 0; repeat < 2; repeat++)
        for (const Protocol &protocol : protocols)
        {
          const std::string request = std::string("SRCH * HTTP/1.1\ndevice-discovery-protocol-version:") +
                                      protocol.version + "\n";

          for (const in_addr_t target : targets)
          {
            struct sockaddr_in address = {};
            address.sin_family = AF_INET;
            address.sin_port = htons(protocol.port);
            address.sin_addr.s_addr = target;

            sendto(udp.fd, request.data(), request.size(), 0,
                   reinterpret_cast<sockaddr *>(&address), sizeof(address));
          }
        }

      std::vector<Console> consoles;

      for (const uint64_t deadline = monotonic_ms() + wait_ms;;)
      {
        const uint64_t now = monotonic_ms();
        if (now >= deadline || !wait_for(udp.fd, false, (int)(deadline - now)))
          break;

        char reply[1024];
        struct sockaddr_in from = {};
        socklen_t from_length = sizeof(from);
        const ssize_t received = recvfrom(udp.fd, reply, sizeof(reply), 0,
                                          reinterpret_cast<sockaddr *>(&from), &from_length);

        Console console;
        if (received <= 0 || !parse_reply({reply, (size_t)received}, console))
          continue;

        const bool known = std::any_of(consoles.begin(), consoles.end(),
                                       [&](const Console &c) { return c.id == console.id; });
        if (known)
          continue;

        char ip[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
        console.ip = ip;
        consoles.push_back(std::move(console));
      }

      json list = json::array();

      for (const Console &console : consoles)
      {
        const bool self = console.ip == own_ip;
        const bool standby = console.status == STANDBY_STATUS;

        list.push_back({{"TYPE", console.type},
                        {"ID", console.id},
                        {"NAME", console.name},
                        {"IP", console.ip},
                        {"SYSTEM_VERSION", console.firmware},
                        {"STANDBY", standby},
                        {"SELF", self},
                        {"NEXUS", self || (!standby && nexus_running(console.ip))}});
      }

      send_response({{"COUNT", list.size()}, {"LIST", list}});
    }
  }
}
