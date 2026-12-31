#pragma once

constexpr size_t MAX_TRANSFER = 64 * 1024 * 1024;

inline std::string to_hex(uint64_t value)
{
  char buf[24];
  snprintf(buf, sizeof(buf), "0x%" PRIX64, value);
  return buf;
}

inline std::string to_lower(std::string text)
{
  for (char &c : text)
    c = (char)std::tolower((unsigned char)c);
  return text;
}

inline uint64_t monotonic_ms()
{
  struct timespec ts = {};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

inline bool decode_hex(std::string_view text, std::vector<uint8_t> &out)
{
  out.clear();

  if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
    text.remove_prefix(2);

  auto nibble = [](char c) -> int
  {
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
  };

  int high = -1;

  for (char c : text)
  {
    if (c == ' ')
      continue;

    int n = nibble(c);
    if (n < 0)
      return false;

    if (high < 0)
      high = n;
    else
    {
      out.push_back((uint8_t)(high << 4 | n));
      high = -1;
    }
  }

  return high < 0 && !out.empty();
}

struct MutexLock
{
  pthread_mutex_t &mutex;

  explicit MutexLock(pthread_mutex_t &m) : mutex(m) { pthread_mutex_lock(&mutex); }
  ~MutexLock() { pthread_mutex_unlock(&mutex); }

  MutexLock(const MutexLock &) = delete;
  MutexLock &operator=(const MutexLock &) = delete;
};
