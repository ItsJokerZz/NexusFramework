#pragma once

namespace ps4debug
{
  enum Status : uint32_t
  {
    DONE = 0x80000000,
    FAILED = 0xF0000001,
    TOO_MUCH_DATA = 0xF0000002,
    NO_DATA = 0xF0000003,
    ALREADY_DEBUGGING = 0xF0000004,
    BAD_INDEX = 0xF0000005
  };

  constexpr uint32_t PACKET_MAGIC = 0xFFAABBCC;
  constexpr uint64_t END_OF_LIST = ~0ull;
  constexpr size_t BLOCK = 0x100000;
  constexpr size_t MAX_BODY = 0x100000;

  struct Client
  {
    int fd = -1;
    bool frame4 = false;
    struct in_addr peer = {};
    bool alive = true;
    std::vector<uint8_t> body;

    bool send(const void *data, size_t len);
    bool receive(void *data, size_t len);

    void reply(Status status) { put(status); }

    template <typename T>
    void put(const T &value)
    {
      static_assert(std::is_trivially_copyable_v<T>);
      send(&value, sizeof(value));
    }

    void put(Status status)
    {
      const uint32_t word = status;
      send(&word, sizeof(word));
    }

    std::vector<uint8_t> receive_bytes(size_t len);

    template <typename... T>
    bool read(T &...out) const
    {
      size_t at = 0;

      auto take = [&](auto &value)
      {
        if (at + sizeof(value) > body.size())
          return false;

        memcpy(&value, body.data() + at, sizeof(value));
        at += sizeof(value);
        return true;
      };

      return (take(out) && ...);
    }

    template <typename... T>
    bool need(T &...out)
    {
      if (read(out...))
        return true;

      reply(NO_DATA);
      return false;
    }
  };

  template <typename T>
  struct Stream
  {
    Client &client;
    size_t limit;
    std::vector<T> items;

    explicit Stream(Client &c, size_t most = 0x2000) : client(c), limit(most) { items.reserve(limit); }

    bool add(const T &item)
    {
      items.push_back(item);
      return items.size() < limit || flush();
    }

    bool flush()
    {
      if (!items.empty())
        client.send(items.data(), items.size() * sizeof(T));
      items.clear();
      return client.alive;
    }
  };

  bool run(const char *path, json params, json *answer = nullptr);
  bool run_and_reply(Client &c, const char *path, json params);

  uint64_t answer_number(const json &answer);
  std::vector<uint8_t> hex_field(const json &answer, const char *key);
  std::string to_digits(const std::vector<uint8_t> &bytes);

  void read_padded(pid_t pid, uint64_t address, uint8_t *out, size_t len);

  struct Section
  {
    uint64_t start;
    uint64_t end;
    uint32_t prot;
  };

  std::vector<Section> last_sections(pid_t pid);

  bool scan_command(Client &c, uint32_t command);
  bool turbo_command(Client &c, uint32_t command);
  void end_turbo(const Client &c);
  bool debug_command(Client &c, uint32_t command);
  void client_left(const Client &c);
}
