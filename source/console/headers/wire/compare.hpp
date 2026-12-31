#pragma once

#include <bit>
#include <limits>

#include "wire/client.hpp"

namespace ps4debug
{
  constexpr uint8_t TYPE_BYTES = 10, TYPE_TEXT = 11;
  constexpr size_t RESULT_BLOCK = 0x3FFE8;
  constexpr double SAME_FLOAT = 1e-6;

  enum Compare : uint8_t
  {
    EXACT,
    FUZZY,
    BIGGER,
    SMALLER,
    BETWEEN,
    INCREASED,
    INCREASED_BY,
    DECREASED,
    DECREASED_BY,
    CHANGED,
    UNCHANGED,
    UNKNOWN,
    UNKNOWN_LOW
  };

  inline bool needs_value(uint8_t compare) { return compare <= UNKNOWN_LOW && (0x114F >> compare & 1 || compare == BETWEEN); }
  inline bool needs_previous(uint8_t compare) { return compare >= INCREASED && compare <= UNCHANGED; }

  struct Spec
  {
    uint8_t type = 0;
    uint8_t compare = 0;
    bool simple = false;
    bool has_second = false;
    bool exact_float = false;
    unsigned float_range = 0;
    size_t length = 0;
    std::vector<uint8_t> value;
    std::vector<uint8_t> mask;
  };

  inline size_t type_length(uint8_t type, size_t fallback)
  {
    static constexpr uint8_t SIZES[10] = {1, 1, 2, 2, 4, 4, 8, 8, 4, 8};
    return type < std::size(SIZES) ? SIZES[type] : fallback;
  }

  template <typename T>
  T load(const uint8_t *at)
  {
    T value;
    memcpy(&value, at, sizeof(value));
    return value;
  }

  template <typename T>
  T moved(T from, T by, bool down)
  {
    if constexpr (std::is_floating_point_v<T>)
      return down ? from - by : from + by;
    else
      return (T)(down ? (uint64_t)from - (uint64_t)by : (uint64_t)from + (uint64_t)by);
  }

  template <typename T>
  bool same(T now, T value, bool exact)
  {
    if (now == value)
      return true;

    if constexpr (std::is_floating_point_v<T>)
      if (!exact && value != 0 && now != 0)
        return std::fabs((double)now - (double)value) <
               SAME_FLOAT * (std::fabs((double)now) + std::fabs((double)value));

    return false;
  }

  template <typename T>
  bool matches(const Spec &s, T now, T value, T other)
  {
    switch (s.compare)
    {
    case EXACT:
      return same(now, value, s.simple || s.exact_float);
    case FUZZY:
      if constexpr (std::is_floating_point_v<T>)
        return std::fabs(value - now) < 1;
      return false;
    case BIGGER:
      return now > value;
    case SMALLER:
      return now < value;
    case BETWEEN:
      return s.simple ? now > std::min(value, other) && now < std::max(value, other)
                      : now >= std::min(value, other) && now <= std::max(value, other);
    case INCREASED:
      return now > other;
    case INCREASED_BY:
      return now == moved(other, value, false);
    case DECREASED:
      return now < other;
    case DECREASED_BY:
      return now == moved(other, value, true);
    case CHANGED:
      return now != other;
    case UNCHANGED:
      return now == other;
    case UNKNOWN:
      return s.simple || now != 0;
    case UNKNOWN_LOW:
      if (s.simple)
        return true;
      if constexpr (std::is_floating_point_v<T>)
        return now != 0 && std::fabs(now) <= value;
      else
        return now != 0 && (uint64_t)now <= (uint64_t)value;
    }

    return false;
  }

  inline bool matches_bytes(const Spec &s, const uint8_t *now)
  {
    if (s.simple && s.compare >= UNKNOWN)
      return true;
    if (s.compare != EXACT)
      return false;
    if (s.mask.empty())
      return !memcmp(now, s.value.data(), s.length);

    for (size_t i = 0; i < s.length; i++)
      if (s.mask[i] == 1 && now[i] != s.value[i])
        return false;

    return true;
  }

  constexpr size_t LANES = 64;

  template <typename T>
  bool any_equal(const uint8_t *at, T value)
  {
    T lanes[LANES];
    memcpy(lanes, at, sizeof(lanes));

    uint8_t any = 0;
    for (size_t i = 0; i < LANES; i++)
      any |= (uint8_t)(lanes[i] == value);

    return any != 0;
  }

  template <typename T>
  bool in_float_range(T value, unsigned range)
  {
    if constexpr (std::is_floating_point_v<T>)
    {
      if (!range || (value == 0 && !std::signbit(value)))
        return true;

      using Bits = std::conditional_t<sizeof(T) == 4, uint32_t, uint64_t>;
      constexpr int FRACTION = std::numeric_limits<T>::digits - 1;
      constexpr int BIAS = std::numeric_limits<T>::max_exponent - 1;
      constexpr int EXPONENTS = 2 * BIAS + 1;

      const int exponent = (int)(std::bit_cast<Bits>(value) >> FRACTION & (Bits)EXPONENTS);
      return std::abs(exponent - BIAS) <= (int)range;
    }

    return true;
  }

  template <typename F>
  void with_type(uint8_t type, F &&f)
  {
    switch (type)
    {
    case 0: return f(uint8_t{});
    case 1: return f(int8_t{});
    case 2: return f(uint16_t{});
    case 3: return f(int16_t{});
    case 4: return f(uint32_t{});
    case 5: return f(int32_t{});
    case 6: return f(uint64_t{});
    case 7: return f(int64_t{});
    case 8: return f(float{});
    case 9: return f(double{});
    }
  }

  template <typename F>
  void compare_block(const Spec &s, const uint8_t *now, const uint8_t *before, size_t count, size_t step,
                     size_t before_step, F &&hit)
  {
    if (needs_previous(s.compare) && !before && !(s.simple && s.has_second))
      return;

    if (s.type >= TYPE_BYTES)
    {
      for (size_t i = 0; i < count; i++)
        if (matches_bytes(s, now + i * step) && !hit(i))
          return;
      return;
    }

    with_type(s.type, [&](auto kind)
              {
                using T = decltype(kind);
                const T value = load<T>(s.value.data());
                const T second = load<T>(s.value.data() + sizeof(T));

                const bool skippable = s.compare == EXACT && std::is_integral_v<T> && step == sizeof(T);

                for (size_t i = 0; i < count; i++)
                {
                  if (skippable && i % LANES == 0)
                    while (i + LANES <= count && !any_equal<T>(now + i * step, value))
                      i += LANES;

                  if (i >= count)
                    return;

                  const T here = load<T>(now + i * step);

                  if (matches<T>(s, here, value, before ? load<T>(before + i * before_step) : second) &&
                      in_float_range(here, s.float_range) && !hit(i))
                    return;
                } });
  }

  template <typename F>
  void scan_range(pid_t pid, uint64_t start, uint64_t end, const Spec &s, size_t step, F &&hit)
  {
    const size_t block = std::max<size_t>(1, BLOCK / step) * step;
    std::vector<uint8_t> buf(block + s.length);

    for (uint64_t at = start; at + s.length <= end && !unloaded; at += block)
    {
      const size_t have = (size_t)std::min<uint64_t>(block + s.length - 1, end - at);
      read_padded(pid, at, buf.data(), have);

      const size_t count = std::min(block / step, (have - s.length) / step + 1);
      bool go = true;

      compare_block(s, buf.data(), nullptr, count, step, 0, [&](size_t i)
                    { return go = hit(at + i * step, buf.data() + i * step); });

      if (!go)
        return;
    }
  }

  inline bool receive_value(Client &c, Spec &s, uint32_t length)
  {
    s.length = type_length(s.type, length);
    s.has_second = length >= 2 * s.length;
    s.value = length ? c.receive_bytes(length) : std::vector<uint8_t>();
    s.value.resize(std::max<size_t>(s.value.size(), 2 * std::max<size_t>(s.length, 8)));
    return c.alive;
  }

  struct Results
  {
    Client &client;
    std::vector<uint8_t> bytes;

    explicit Results(Client &c) : client(c), bytes(sizeof(uint64_t)) { bytes.reserve(RESULT_BLOCK + 64); }

    bool add(uint32_t offset, const uint8_t *value, size_t len)
    {
      if (bytes.size() + sizeof(offset) + len > RESULT_BLOCK)
        flush();

      const uint8_t *at = reinterpret_cast<const uint8_t *>(&offset);
      bytes.insert(bytes.end(), at, at + sizeof(offset));
      bytes.insert(bytes.end(), value, value + len);
      return client.alive;
    }

    void flush()
    {
      const uint64_t len = bytes.size() - sizeof(uint64_t);
      if (!len)
        return;

      memcpy(bytes.data(), &len, sizeof(len));
      client.send(bytes.data(), bytes.size());
      bytes.resize(sizeof(uint64_t));
    }

    void finish()
    {
      flush();
      client.put(END_OF_LIST);
    }
  };

  inline bool prepare(Client &c, Spec &s, uint32_t length, bool may_be_empty = false)
  {
    if (s.compare > UNKNOWN_LOW || length > MAX_BODY || !type_length(s.type, length) ||
        (!length && !may_be_empty))
    {
      c.reply(NO_DATA);
      return false;
    }

    c.reply(DONE);
    s.length = type_length(s.type, length);

    if (!receive_value(c, s, needs_value(s.compare) ? length : 0))
      return false;

    s.length = type_length(s.type, length);
    if (s.type == TYPE_BYTES)
      s.mask = c.receive_bytes(s.length);

    s.value.resize(std::max(s.value.size(), 2 * s.length));
    return c.alive;
  }

  enum FloatFlag : uint32_t
  {
    FLOAT_SIMPLE = 0x200,
    FLOAT_EXACT = 0x400
  };

  inline void float_policy(Spec &s, uint32_t flags)
  {
    constexpr unsigned DEFAULT_RANGE = 11;

    s.exact_float = flags & FLOAT_EXACT;

    if (flags & FLOAT_SIMPLE)
    {
      const unsigned range = flags >> 16 & 0x7F;
      s.float_range = range ? range : DEFAULT_RANGE;
    }
  }

  void count_candidates(Client &c, uint32_t float_flags);
}
