#include "headers.hpp"

#include <cmath>

namespace
{
  constexpr size_t CHUNK_SIZE = 256 * 1024;
  constexpr size_t WINDOW_SIZE = 64 * 1024;

  constexpr uint64_t AOB_DEFAULT_RESULTS = 100;
  constexpr uint64_t AOB_MAX_RESULTS = 100000;
  constexpr uint64_t XREF_DEFAULT_RESULTS = 500;
  constexpr uint64_t XREF_MAX_RESULTS = 10000;
  constexpr uint64_t SCAN_MAX_RESULTS = 1000000;
  constexpr uint64_t PAGE_MAX_RESULTS = 10000;

  constexpr uint64_t SNAPSHOT_MAX = 256ull * 1024 * 1024;
  constexpr uint64_t SPILL_MAX = 16ull * 1024 * 1024 * 1024;
  constexpr uint64_t SPILL_SPARE = 1024ull * 1024 * 1024;
  constexpr const char *SPILL_FILE = DATA_DIR "scan-copy.bin";
  constexpr size_t MAX_PATTERNS = 256;

  std::atomic<bool> g_cancel{false};

  bool halted() { return unloaded || g_cancel; }
  constexpr size_t MAX_PATTERN = 4096;

  struct Region
  {
    uintptr_t start;
    uintptr_t end;
  };

  struct Scope
  {
    bool ranged = false;
    uint64_t start = 0, end = 0;

    bool clip(uintptr_t &s, uintptr_t &e) const
    {
      if (!ranged)
        return true;

      s = std::max<uintptr_t>(s, start);
      e = std::min<uintptr_t>(e, end);
      return s < e;
    }
  };

  bool read_scope(Scope &scope, std::string &error)
  {
    scope.ranged = param_number("start", scope.start, 16);
    const bool ended = param_number("end", scope.end, 16);

    if (scope.ranged != ended)
      error = "give both start= and end=";
    else if (scope.ranged && scope.end <= scope.start)
      error = "end must be above start";
    else
      return true;

    return false;
  }

  bool narrow_to_module(pid_t pid, const std::string &module, const proc_vm_maps &maps,
                        Scope &scope, std::string &error)
  {
    uintptr_t mod_start = 0, mod_end = 0;

    if (!find_module_range(pid, module, maps, mod_start, mod_end))
    {
      error = "no loaded module named like '" + module + "'";
      return false;
    }

    scope.start = scope.ranged ? std::max<uint64_t>(scope.start, mod_start) : mod_start;
    scope.end = scope.ranged ? std::min<uint64_t>(scope.end, mod_end) : mod_end;
    scope.ranged = true;

    if (scope.end <= scope.start)
    {
      error = "the range does not overlap that module";
      return false;
    }

    return true;
  }

  void add_region(std::vector<Region> &out, uintptr_t s, uintptr_t e)
  {
    if (!out.empty() && out.back().end == s)
      out.back().end = e;
    else
      out.push_back({s, e});
  }

  bool select_regions(pid_t pid, uint32_t default_prot, bool prot_any,
                      std::vector<Region> &out, std::string &error)
  {
    out.clear();

    Scope scope;
    uint64_t prot = default_prot;
    const bool custom_prot = param_number("prot", prot);
    const std::string module = to_lower(param("module"));

    if (!read_scope(scope, error))
      return false;

    const bool any = prot_any && !custom_prot;

    const proc_vm_maps maps = cached_vm_maps(pid, true);

    if (maps.entries.empty())
    {
      if (!scope.ranged)
      {
        error = "could not read the process memory map";
        return false;
      }

      out.push_back({(uintptr_t)scope.start, (uintptr_t)scope.end});
      return true;
    }

    if (!module.empty() && !narrow_to_module(pid, module, maps, scope, error))
      return false;

    for (const auto &m : maps.entries)
    {
      if (!m.prot)
        continue;

      if (!scope.ranged)
      {
        const bool match = any ? (m.prot & prot) != 0 : (m.prot & prot) == prot;
        if (!match)
          continue;
      }
      else if (custom_prot && (m.prot & prot) != prot)
        continue;

      uintptr_t s = m.start, e = m.end;
      if (scope.clip(s, e))
        add_region(out, s, e);
    }

    if (out.empty())
    {
      error = "no mapped memory matches";
      return false;
    }

    return true;
  }

  bool read_chunk(pid_t pid, uintptr_t addr, uint8_t *buf, size_t len)
  {
    if (!proc_read(pid, addr, buf, len))
      return false;

    dbg::mask_breakpoints(pid, addr, buf, len);
    return true;
  }

  struct Pattern
  {
    std::vector<uint8_t> bytes;
    std::vector<uint8_t> mask;
    size_t anchor = 0;
  };

  int nibble(char c)
  {
    if (c >= '0' && c <= '9')
      return c - '0';
    if (c >= 'a' && c <= 'f')
      return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
      return c - 'A' + 10;
    return -1;
  }

  bool parse_pattern(const std::string &text, Pattern &p, std::string &error)
  {
    std::vector<std::string> tokens;
    std::string current;

    for (char c : text)
    {
      if (c == ' ' || c == ',' || c == '\t')
      {
        if (!current.empty())
          tokens.push_back(current);
        current.clear();
      }
      else
        current += c;
    }

    if (!current.empty())
      tokens.push_back(current);

    if (tokens.size() == 1 && tokens[0].size() > 2)
    {
      const std::string packed = tokens[0];
      tokens.clear();

      if (packed.size() % 2)
      {
        error = "packed pattern needs an even number of characters";
        return false;
      }

      for (size_t i = 0; i < packed.size(); i += 2)
        tokens.push_back(packed.substr(i, 2));
    }

    if (tokens.empty() || tokens.size() > MAX_PATTERN)
    {
      error = "pattern is empty or too long";
      return false;
    }

    for (const auto &t : tokens)
    {
      if (t == "?" || t == "??" || t == "*" || t == "**")
      {
        p.bytes.push_back(0);
        p.mask.push_back(0);
        continue;
      }

      if (t.size() != 2)
      {
        error = "bad pattern token '" + t + "'";
        return false;
      }

      uint8_t value = 0, mask = 0;

      for (int i = 0; i < 2; i++)
      {
        if (t[i] == '?')
          continue;

        const int n = nibble(t[i]);
        if (n < 0)
        {
          error = "bad pattern token '" + t + "'";
          return false;
        }

        const int shift = i == 0 ? 4 : 0;
        value |= (uint8_t)(n << shift);
        mask |= (uint8_t)(0xF << shift);
      }

      p.bytes.push_back(value);
      p.mask.push_back(mask);
    }

    p.anchor = SIZE_MAX;
    for (size_t i = 0; i < p.mask.size(); i++)
      if (p.mask[i] == 0xFF)
      {
        p.anchor = i;
        break;
      }

    if (p.anchor == SIZE_MAX)
    {
      error = "pattern needs at least one fully known byte";
      return false;
    }

    return true;
  }

  template <typename F>
  void find_all(const uint8_t *buf, size_t len, const Pattern &p, F &&hit)
  {
    const size_t plen = p.bytes.size();
    if (len < plen)
      return;

    const uint8_t first = p.bytes[p.anchor];
    const size_t last_start = len - plen;

    size_t pos = p.anchor;

    while (pos <= last_start + p.anchor)
    {
      const void *found = memchr(buf + pos, first, last_start + p.anchor - pos + 1);
      if (!found)
        return;

      const size_t at = (size_t)((const uint8_t *)found - buf) - p.anchor;

      bool match = true;
      for (size_t i = 0; i < plen; i++)
        if ((buf[at + i] & p.mask[i]) != p.bytes[i])
        {
          match = false;
          break;
        }

      if (match && !hit(at))
        return;

      pos = at + p.anchor + 1;
    }
  }

  template <typename F>
  void scan_pattern(pid_t pid, const std::vector<Region> &regions,
                    const Pattern &p, uint64_t align, uint64_t &scanned,
                    uint64_t &unreadable, F &&hit)
  {
    const size_t plen = p.bytes.size();
    std::vector<uint8_t> buf(CHUNK_SIZE + plen);
    bool stop = false;

    for (const auto &region : regions)
    {
      for (uintptr_t at = region.start; at < region.end && !stop && !halted();)
      {
        const size_t want = (size_t)std::min<uint64_t>(CHUNK_SIZE + plen - 1, region.end - at);

        if (want < plen)
          break;

        if (!read_chunk(pid, at, buf.data(), want))
        {
          unreadable += std::min<uint64_t>(CHUNK_SIZE, region.end - at);
          at += CHUNK_SIZE;
          continue;
        }

        scanned += std::min<uint64_t>(CHUNK_SIZE, want);

        find_all(buf.data(), want, p,
                 [&](size_t offset)
                 {
                   if (offset >= CHUNK_SIZE)
                     return true;

                   const uintptr_t address = at + offset;
                   if (align > 1 && address % align)
                     return true;

                   if (!hit(address, buf.data() + offset))
                     stop = true;

                   return !stop;
                 });

        at += CHUNK_SIZE;
      }

      if (stop)
        break;
    }
  }

  std::vector<std::vector<uint64_t>> find_patterns(pid_t pid, const std::vector<Region> &regions,
                                                   const std::vector<Pattern> &patterns, size_t max,
                                                   uint64_t &scanned, uint64_t &unreadable)
  {
    std::vector<std::vector<uint64_t>> found(patterns.size());
    size_t longest = 1, open = patterns.size();

    for (const Pattern &p : patterns)
      longest = std::max(longest, p.bytes.size());

    std::vector<uint8_t> buf(CHUNK_SIZE + longest);

    for (const Region &region : regions)
      for (uintptr_t at = region.start; at < region.end && open && !unloaded; at += CHUNK_SIZE)
      {
        const size_t want = (size_t)std::min<uint64_t>(CHUNK_SIZE + longest - 1, region.end - at);

        if (!read_chunk(pid, at, buf.data(), want))
        {
          unreadable += std::min<uint64_t>(CHUNK_SIZE, want);
          continue;
        }

        scanned += std::min<uint64_t>(CHUNK_SIZE, want);

        for (size_t i = 0; i < patterns.size(); i++)
        {
          if (found[i].size() >= max || patterns[i].bytes.size() > want)
            continue;

          find_all(buf.data(), want, patterns[i],
                   [&](size_t offset)
                   {
                     if (offset < CHUNK_SIZE)
                       found[i].push_back(at + offset);

                     return found[i].size() < max;
                   });

          if (found[i].size() >= max)
            open--;
        }
      }

    return found;
  }

  enum class ValueType
  {
    U8,
    U16,
    U32,
    U64,
    I8,
    I16,
    I32,
    I64,
    F32,
    F64,
    Bytes,
    String
  };

  enum class Compare
  {
    Exact,
    NotEqual,
    Bigger,
    Smaller,
    Between,
    Increased,
    Decreased,
    Changed,
    Unchanged,
    IncreasedBy,
    DecreasedBy,
    Unknown
  };

  bool parse_type(const std::string &text, ValueType &out)
  {
    static const std::pair<const char *, ValueType> names[] = {
        {"u8", ValueType::U8},       {"byte", ValueType::U8},
        {"u16", ValueType::U16},     {"ushort", ValueType::U16},
        {"u32", ValueType::U32},     {"uint", ValueType::U32},
        {"u64", ValueType::U64},     {"ulong", ValueType::U64},
        {"i8", ValueType::I8},       {"sbyte", ValueType::I8},
        {"i16", ValueType::I16},     {"short", ValueType::I16},
        {"i32", ValueType::I32},     {"int", ValueType::I32},
        {"i64", ValueType::I64},     {"long", ValueType::I64},
        {"f32", ValueType::F32},     {"float", ValueType::F32},
        {"f64", ValueType::F64},     {"double", ValueType::F64},
        {"bytes", ValueType::Bytes}, {"aob", ValueType::Bytes},
        {"string", ValueType::String},
    };

    const std::string t = to_lower(text.empty() ? "i32" : text);

    for (const auto &n : names)
      if (t == n.first)
      {
        out = n.second;
        return true;
      }

    return false;
  }

  const char *type_name(ValueType t)
  {
    switch (t)
    {
    case ValueType::U8:
      return "u8";
    case ValueType::U16:
      return "u16";
    case ValueType::U32:
      return "u32";
    case ValueType::U64:
      return "u64";
    case ValueType::I8:
      return "i8";
    case ValueType::I16:
      return "i16";
    case ValueType::I32:
      return "i32";
    case ValueType::I64:
      return "i64";
    case ValueType::F32:
      return "f32";
    case ValueType::F64:
      return "f64";
    case ValueType::Bytes:
      return "bytes";
    case ValueType::String:
      return "string";
    }

    return "string";
  }

  size_t type_size(ValueType t)
  {
    switch (t)
    {
    case ValueType::U8:
    case ValueType::I8:
      return 1;
    case ValueType::U16:
    case ValueType::I16:
      return 2;
    case ValueType::U32:
    case ValueType::I32:
    case ValueType::F32:
      return 4;
    case ValueType::U64:
    case ValueType::I64:
    case ValueType::F64:
      return 8;
    default:
      return 0;
    }
  }

  bool is_blob(ValueType t) { return t == ValueType::Bytes || t == ValueType::String; }

  bool parse_compare(const std::string &text, Compare &out)
  {
    static const std::pair<const char *, Compare> names[] = {
        {"exact", Compare::Exact},
        {"eq", Compare::Exact},
        {"not", Compare::NotEqual},
        {"ne", Compare::NotEqual},
        {"bigger", Compare::Bigger},
        {"gt", Compare::Bigger},
        {"smaller", Compare::Smaller},
        {"lt", Compare::Smaller},
        {"between", Compare::Between},
        {"increased", Compare::Increased},
        {"decreased", Compare::Decreased},
        {"changed", Compare::Changed},
        {"unchanged", Compare::Unchanged},
        {"increased_by", Compare::IncreasedBy},
        {"decreased_by", Compare::DecreasedBy},
        {"unknown", Compare::Unknown},
        {"any", Compare::Unknown},
    };

    const std::string t = to_lower(text.empty() ? "exact" : text);

    for (const auto &n : names)
      if (t == n.first)
      {
        out = n.second;
        return true;
      }

    return false;
  }

  bool needs_previous(Compare c)
  {
    return c == Compare::Increased || c == Compare::Decreased ||
           c == Compare::Changed || c == Compare::Unchanged ||
           c == Compare::IncreasedBy || c == Compare::DecreasedBy;
  }

  bool needs_value(Compare c)
  {
    return c == Compare::Exact || c == Compare::NotEqual ||
           c == Compare::Bigger || c == Compare::Smaller ||
           c == Compare::Between || c == Compare::IncreasedBy ||
           c == Compare::DecreasedBy;
  }

  template <typename T>
  T from_bits(uint64_t bits)
  {
    T value;
    memcpy(&value, &bits, sizeof(T));
    return value;
  }

  template <typename T>
  uint64_t to_bits(T value)
  {
    uint64_t bits = 0;
    memcpy(&bits, &value, sizeof(T));
    return bits;
  }

  template <typename T>
  bool parse_as(const std::string &text, uint64_t &bits)
  {
    if (text.empty())
      return false;

    char *end = nullptr;
    errno = 0;

    if constexpr (std::is_floating_point_v<T>)
    {
      const double v = strtod(text.c_str(), &end);
      if (errno || *end)
        return false;
      bits = to_bits<T>((T)v);
    }
    else if constexpr (std::is_signed_v<T>)
    {
      const long long v = strtoll(text.c_str(), &end, 0);
      if (errno || *end)
        return false;
      bits = to_bits<T>((T)v);
    }
    else
    {
      if (text[0] == '-')
        return false;
      const unsigned long long v = strtoull(text.c_str(), &end, 0);
      if (errno || *end)
        return false;
      bits = to_bits<T>((T)v);
    }

    return true;
  }

  template <typename T>
  bool matches(Compare c, T cur, T prev, T a, T b, double epsilon)
  {
    if constexpr (std::is_floating_point_v<T>)
    {
      if (c == Compare::Exact)
        return std::fabs((double)cur - (double)a) <= epsilon;
      if (c == Compare::NotEqual)
        return std::fabs((double)cur - (double)a) > epsilon;
      if (c == Compare::IncreasedBy)
        return std::fabs((double)cur - ((double)prev + (double)a)) <= epsilon;
      if (c == Compare::DecreasedBy)
        return std::fabs((double)cur - ((double)prev - (double)a)) <= epsilon;
    }

    switch (c)
    {
    case Compare::Exact:
      return cur == a;
    case Compare::NotEqual:
      return cur != a;
    case Compare::Bigger:
      return cur > a;
    case Compare::Smaller:
      return cur < a;
    case Compare::Between:
      return a <= cur && cur <= b;
    case Compare::Increased:
      return cur > prev;
    case Compare::Decreased:
      return cur < prev;
    case Compare::Changed:
      return cur != prev;
    case Compare::Unchanged:
      return cur == prev;
    case Compare::IncreasedBy:
      return cur == (T)(prev + a);
    case Compare::DecreasedBy:
      return cur == (T)(prev - a);
    case Compare::Unknown:
      return true;
    }

    return false;
  }

  template <typename T>
  bool plain_number(T value)
  {
    if constexpr (std::is_floating_point_v<T>)
    {
      const double size = std::fabs((double)value);
      return size == 0 || (size >= 1e-6 && size <= 1e9);
    }

    return true;
  }

  template <typename F>
  bool with_type(ValueType t, F &&f)
  {
    switch (t)
    {
    case ValueType::U8:
      f(uint8_t{});
      return true;
    case ValueType::U16:
      f(uint16_t{});
      return true;
    case ValueType::U32:
      f(uint32_t{});
      return true;
    case ValueType::U64:
      f(uint64_t{});
      return true;
    case ValueType::I8:
      f(int8_t{});
      return true;
    case ValueType::I16:
      f(int16_t{});
      return true;
    case ValueType::I32:
      f(int32_t{});
      return true;
    case ValueType::I64:
      f(int64_t{});
      return true;
    case ValueType::F32:
      f(float{});
      return true;
    case ValueType::F64:
      f(double{});
      return true;
    default:
      return false;
    }
  }

  std::string format_value(ValueType t, uint64_t bits)
  {
    std::string out;

    const bool numeric = with_type(t,
                                   [&](auto tag)
                                   {
                                     using T = decltype(tag);
                                     const T v = from_bits<T>(bits);

                                     if constexpr (std::is_floating_point_v<T>)
                                     {
                                       char buf[48];
                                       snprintf(buf, sizeof(buf), "%.9g", (double)v);
                                       out = buf;
                                     }
                                     else if constexpr (std::is_signed_v<T>)
                                       out = std::to_string((long long)v);
                                     else
                                       out = std::to_string((unsigned long long)v);
                                   });

    return numeric ? out : to_hex(bits);
  }

  struct Operands
  {
    uint64_t a = 0, b = 0;
    double epsilon = 0;
    bool simple = false;
    Pattern pattern;
  };

  bool read_operands(ValueType type, Compare compare, Operands &ops,
                     std::string &error)
  {
    const std::string value = param("value");
    const std::string value2 = param("value2");

    ops.simple = param_bool("simple", false);

    const std::string eps = param("epsilon");
    if (!eps.empty())
    {
      char *end = nullptr;
      errno = 0;
      const double v = strtod(eps.c_str(), &end);
      if (errno || end == eps.c_str() || *end || !std::isfinite(v))
      {
        error = "epsilon= must be a number";
        return false;
      }
      ops.epsilon = std::fabs(v);
    }

    if (is_blob(type))
    {
      if (compare != Compare::Exact)
      {
        error = "bytes and string scans only support exact";
        return false;
      }

      if (type == ValueType::Bytes)
        return parse_pattern(value, ops.pattern, error);

      if (value.empty())
      {
        error = "value= is required";
        return false;
      }

      if (value.size() > MAX_PATTERN)
      {
        error = "value= is too long";
        return false;
      }

      const bool wide = param_bool("utf16", false);

      for (unsigned char c : value)
      {
        ops.pattern.bytes.push_back(c);
        ops.pattern.mask.push_back(0xFF);

        if (wide)
        {
          ops.pattern.bytes.push_back(0);
          ops.pattern.mask.push_back(0xFF);
        }
      }

      ops.pattern.anchor = 0;
      return true;
    }

    if (!needs_value(compare))
      return true;

    bool ok = true;
    with_type(type,
              [&](auto tag)
              {
                using T = decltype(tag);
                ok = parse_as<T>(value, ops.a) &&
                     (compare != Compare::Between || parse_as<T>(value2, ops.b));
              });

    if (!ok)
      error = compare == Compare::Between
                  ? "value= and value2= must both be valid " +
                        std::string(type_name(type)) + " numbers"
                  : "value= must be a valid " + std::string(type_name(type)) +
                        " number";

    return ok;
  }

  struct SpillFile
  {
    const int fd = open(SPILL_FILE, O_RDWR | O_CREAT | O_TRUNC, 0600);

    SpillFile() { unlink(SPILL_FILE); }
    ~SpillFile()
    {
      if (fd >= 0)
        close(fd);
    }

    SpillFile(const SpillFile &) = delete;
    SpillFile &operator=(const SpillFile &) = delete;
  };

  struct ScanSession
  {
    bool active = false;
    pid_t pid = 0;
    ValueType type = ValueType::I32;
    size_t size = 4;
    uint64_t align = 4;
    uint32_t passes = 0;
    bool truncated = false;

    std::vector<uint64_t> addresses;
    std::vector<uint64_t> values;
    std::vector<uint64_t> previous;

    bool snapshot = false;
    uint64_t candidates = 0;
    std::vector<std::vector<uint8_t>> copies;
    std::shared_ptr<SpillFile> spill;
    std::vector<uint64_t> spill_offsets;

    std::vector<Region> regions;

    uint64_t scanned = 0, unreadable = 0;
  };

  ScanSession g_scan;

  pthread_mutex_t scan_mutex = PTHREAD_MUTEX_INITIALIZER;

  struct ScanLock
  {
    const bool held;

    ScanLock() : held(pthread_mutex_trylock(&scan_mutex) == 0) {}
    ~ScanLock()
    {
      if (held)
        pthread_mutex_unlock(&scan_mutex);
    }

    ScanLock(const ScanLock &) = delete;
    ScanLock &operator=(const ScanLock &) = delete;
  };

  struct DropScanOnThrow
  {
    bool armed = true;

    DropScanOnThrow() = default;
    ~DropScanOnThrow()
    {
      if (armed)
        g_scan = ScanSession{};
    }

    DropScanOnThrow(const DropScanOnThrow &) = delete;
    DropScanOnThrow &operator=(const DropScanOnThrow &) = delete;
  };

  json session_json(uint64_t elapsed_ms)
  {
    json out;
    out["ACTIVE"] = g_scan.active;
    out["PID"] = g_scan.pid;
    out["TYPE"] = type_name(g_scan.type);
    out["SIZE"] = g_scan.size;
    out["PASSES"] = g_scan.passes;
    out["COUNT"] = g_scan.snapshot ? g_scan.candidates : (uint64_t)g_scan.addresses.size();
    out["UNKNOWN"] = g_scan.snapshot;
    out["TRUNCATED"] = g_scan.truncated;
    out["TIME_MS"] = elapsed_ms;
    out["SCANNED"] = g_scan.scanned;
    out["UNREADABLE"] = g_scan.unreadable;
    out["REGIONS"] = g_scan.regions.size();
    out["CANCELLED"] = g_cancel.load();
    return out;
  }

  bool take_snapshot(pid_t pid, const std::vector<Region> &regions, uint64_t align,
                     uint64_t &scanned, uint64_t &unreadable)
  {
    try
    {
      g_scan.copies.reserve(regions.size());

      for (const auto &r : regions)
      {
        std::vector<uint8_t> &copy = g_scan.copies.emplace_back((size_t)(r.end - r.start));

        for (uintptr_t at = r.start; at < r.end && !halted(); at += CHUNK_SIZE)
        {
          const size_t n = (size_t)std::min<uint64_t>(CHUNK_SIZE, r.end - at);
          if (read_chunk(pid, at, copy.data() + (at - r.start), n))
            scanned += n;
          else
            unreadable += n;
        }

        g_scan.candidates += (r.end - r.start) / align;
      }
    }
    catch (const std::bad_alloc &)
    {
      return false;
    }

    g_scan.snapshot = true;
    return true;
  }

  bool spill_snapshot(pid_t pid, const std::vector<Region> &regions, uint64_t align,
                      uint64_t &scanned, uint64_t &unreadable, std::string &error)
  {
    uint64_t total = 0;
    for (const Region &r : regions)
      total += r.end - r.start;

    make_dirs(DATA_DIR);

    struct statfs disk;
    if (statfs(DATA_DIR, &disk) == 0 &&
        (uint64_t)std::max<int64_t>(0, disk.f_bavail) * disk.f_bsize < total + SPILL_SPARE)
    {
      error = "the copy needs " + std::to_string(total >> 20) +
              " MB of free space on the console's drive, plus 1 GB to spare; narrow the scan "
              "with module= or start=/end=";
      return false;
    }

    auto spill = std::make_shared<SpillFile>();
    if (spill->fd < 0)
    {
      error = errno_text(std::string("cannot create ") + SPILL_FILE, errno);
      return false;
    }

    std::vector<uint8_t> buf(CHUNK_SIZE);
    uint64_t at_file = 0;

    for (const Region &r : regions)
    {
      g_scan.spill_offsets.push_back(at_file);

      for (uintptr_t at = r.start; at < r.end && !halted(); at += CHUNK_SIZE)
      {
        const size_t n = (size_t)std::min<uint64_t>(CHUNK_SIZE, r.end - at);

        if (read_chunk(pid, at, buf.data(), n))
          scanned += n;
        else
        {
          memset(buf.data(), 0, n);
          unreadable += n;
        }

        if (pwrite(spill->fd, buf.data(), n, (off_t)(at_file + (at - r.start))) != (ssize_t)n)
        {
          error = errno_text(std::string("writing ") + SPILL_FILE, errno);
          return false;
        }
      }

      at_file += r.end - r.start;
      g_scan.candidates += (r.end - r.start) / align;
    }

    g_scan.spill = spill;
    g_scan.snapshot = true;
    return true;
  }

  const uint8_t *copied(size_t region, size_t offset, size_t len, std::vector<uint8_t> &buf)
  {
    if (!g_scan.spill)
      return g_scan.copies[region].data() + offset;

    const off_t at = (off_t)(g_scan.spill_offsets[region] + offset);
    return pread(g_scan.spill->fd, buf.data(), len, at) == (ssize_t)len ? buf.data() : nullptr;
  }

  template <typename T>
  bool first_pass(pid_t pid, const std::vector<Region> &regions, Compare compare,
                  const Operands &ops, uint64_t align, uint64_t max,
                  uint64_t &scanned, uint64_t &unreadable)
  {
    const T a = from_bits<T>(ops.a), b = from_bits<T>(ops.b);
    std::vector<uint8_t> buf(CHUNK_SIZE + sizeof(T));

    const size_t stride = CHUNK_SIZE - (CHUNK_SIZE % align);

    for (const auto &region : regions)
    {
      uintptr_t at = region.start + (align - region.start % align) % align;

      while (at + sizeof(T) <= region.end && !halted())
      {
        const size_t want = (size_t)std::min<uint64_t>(stride + sizeof(T) - 1, region.end - at);

        if (!read_chunk(pid, at, buf.data(), want))
        {
          unreadable += std::min<uint64_t>(stride, want);
          at += stride;
          continue;
        }

        scanned += std::min<uint64_t>(stride, want);

        for (size_t off = 0; off < stride && off + sizeof(T) <= want; off += align)
        {
          T cur;
          memcpy(&cur, buf.data() + off, sizeof(T));

          if (!matches<T>(compare, cur, T{}, a, b, ops.epsilon) ||
              (ops.simple && !plain_number(cur)))
            continue;

          g_scan.addresses.push_back(at + off);
          g_scan.values.push_back(to_bits<T>(cur));

          if (g_scan.addresses.size() >= max)
            return true;
        }

        at += stride;
      }
    }

    return false;
  }

  template <typename T>
  bool snapshot_pass(Compare compare, const Operands &ops, uint64_t max)
  {
    const T a = from_bits<T>(ops.a), b = from_bits<T>(ops.b);
    const uint64_t align = g_scan.align;
    const pid_t pid = g_scan.pid;
    std::vector<uint8_t> buf(CHUNK_SIZE + sizeof(T)), old(g_scan.spill ? buf.size() : 0);

    for (size_t r = 0; r < g_scan.regions.size() && !halted(); r++)
    {
      const Region &region = g_scan.regions[r];

      for (uintptr_t at = region.start; at < region.end && !halted(); at += CHUNK_SIZE)
      {
        const size_t want = (size_t)std::min<uint64_t>(CHUNK_SIZE + sizeof(T) - 1, region.end - at);
        const uint64_t chunk = std::min<uint64_t>(CHUNK_SIZE, region.end - at);

        const uint8_t *const copy = copied(r, (size_t)(at - region.start), want, old);

        if (!copy || !read_chunk(pid, at, buf.data(), want))
        {
          g_scan.unreadable += chunk;
          continue;
        }

        g_scan.scanned += chunk;

        for (size_t off = (size_t)((align - (at % align)) % align);
             off < CHUNK_SIZE && off + sizeof(T) <= want; off += align)
        {
          T cur, prev;
          memcpy(&cur, buf.data() + off, sizeof(T));
          memcpy(&prev, copy + off, sizeof(T));

          if (!matches<T>(compare, cur, prev, a, b, ops.epsilon) ||
              (ops.simple && !plain_number(cur)))
            continue;

          g_scan.previous.push_back(to_bits<T>(prev));
          g_scan.addresses.push_back(at + off);
          g_scan.values.push_back(to_bits<T>(cur));

          if (g_scan.addresses.size() >= max)
            return true;
        }
      }
    }

    return false;
  }

  void list_pass(Compare compare, const Operands &ops)
  {
    const ValueType type = g_scan.type;
    const bool blob = is_blob(type);
    const pid_t pid = g_scan.pid;
    const size_t size = g_scan.size;

    std::vector<uint64_t> &addrs = g_scan.addresses;
    std::vector<uint64_t> &vals = g_scan.values;
    std::vector<uint64_t> &prevs = g_scan.previous;
    prevs = vals;

    std::vector<uint8_t> window(WINDOW_SIZE + 64);
    size_t kept = 0;

    size_t i = 0;
    while (i < addrs.size() && !halted())
    {
      const uintptr_t base = addrs[i];
      size_t j = i;

      uintptr_t limit = base + WINDOW_SIZE;
      auto region = std::upper_bound(
          g_scan.regions.begin(), g_scan.regions.end(), base,
          [](uintptr_t a, const Region &r) { return a < r.start; });

      if (region != g_scan.regions.begin() && (region - 1)->end > base)
        limit = std::min<uintptr_t>(limit, (region - 1)->end);

      while (j < addrs.size() && addrs[j] + size <= limit)
        j++;

      if (j == i)
        j = i + 1;

      const size_t span = (size_t)(addrs[j - 1] + size - base);
      std::vector<uint8_t> big;
      uint8_t *data = window.data();

      if (span > window.size())
      {
        big.resize(span);
        data = big.data();
      }

      const bool whole = read_chunk(pid, base, data, span);
      if (whole)
        g_scan.scanned += span;

      for (size_t k = i; k < j; k++)
      {
        const uintptr_t address = addrs[k];
        uint8_t local[8] = {};
        const uint8_t *cur_bytes = nullptr;

        if (whole)
          cur_bytes = data + (address - base);
        else if (!blob && read_chunk(pid, address, local, size))
          cur_bytes = local;

        if (!whole)
          (cur_bytes ? g_scan.scanned : g_scan.unreadable) += size;

        bool keep = false;
        uint64_t now_bits = vals[k];

        if (blob)
        {
          if (cur_bytes)
          {
            uint64_t head = 0;
            memcpy(&head, cur_bytes, std::min<size_t>(8, size));

            const bool same = head == vals[k];
            keep = compare == Compare::Unchanged ? same : !same;
            now_bits = head;
          }
        }
        else if (cur_bytes)
        {
          with_type(type,
                    [&](auto tag)
                    {
                      using T = decltype(tag);
                      T cur;
                      memcpy(&cur, cur_bytes, sizeof(T));

                      keep = matches<T>(compare, cur, from_bits<T>(vals[k]),
                                        from_bits<T>(ops.a), from_bits<T>(ops.b),
                                        ops.epsilon) &&
                             (!ops.simple || plain_number(cur));
                      now_bits = to_bits<T>(cur);
                    });
        }

        if (keep)
        {
          prevs[kept] = vals[k];
          addrs[kept] = address;
          vals[kept] = now_bits;
          kept++;
        }
      }

      i = j;
    }

    for (; i < addrs.size(); i++, kept++)
    {
      addrs[kept] = addrs[i];
      vals[kept] = vals[i];
      prevs[kept] = prevs[i];
    }

    for (std::vector<uint64_t> *list : {&addrs, &vals, &prevs})
    {
      list->resize(kept);
      list->shrink_to_fit();
    }
  }
}

namespace cmds
{
  namespace scanner
  {
    static void scan_patterns(pid_t pid, const json &texts)
    {
      std::vector<Pattern> patterns;
      std::string error;

      if (!texts.is_array() || texts.empty() || texts.size() > MAX_PATTERNS)
        return send_error_response(INVALID_ARGS, "patterns must be an array of 1 to " +
                                                     std::to_string(MAX_PATTERNS) + " patterns");

      for (const json &text : texts)
      {
        Pattern p;
        if (!parse_pattern(text.is_string() ? text.get<std::string>() : "", p, error))
          return send_error_response(INVALID_ARGS, "pattern " + std::to_string(patterns.size()) +
                                                       ": " + error);
        patterns.push_back(std::move(p));
      }

      uint64_t max = 1;
      param_number("max", max);
      max = std::max<uint64_t>(1, std::min<uint64_t>(max, 1000));

      std::vector<Region> regions;
      if (!select_regions(pid, PROT_READ | PROT_EXEC, true, regions, error))
        return send_error_response(INVALID_ARGS, error);

      const uint64_t started = monotonic_ms();
      uint64_t scanned = 0, unreadable = 0;
      const std::vector<std::vector<uint64_t>> found =
          find_patterns(pid, regions, patterns, max, scanned, unreadable);

      json results = json::array();
      size_t missing = 0;

      for (const auto &hits : found)
      {
        json list = json::array();
        for (const uint64_t address : hits)
          list.push_back(to_hex(address));

        missing += hits.empty() ? 1 : 0;
        results.push_back(list);
      }

      send_response({{"COUNT", patterns.size()},
                     {"MISSING", missing},
                     {"RESULTS", results},
                     {"REGIONS", regions.size()},
                     {"SCANNED", scanned},
                     {"UNREADABLE", unreadable},
                     {"TIME_MS", monotonic_ms() - started}});
    }

    void aob_scan()
    {
      const pid_t pid = target_pid();
      if (pid <= 0)
        return send_error_response(INVALID_ARGS, "pid 0 is the kernel; scans need a process");

      if (const json &body = req().body; body.is_object() && body.contains("patterns"))
        return scan_patterns(pid, body["patterns"]);

      std::string pattern_text = param("pattern");
      if (pattern_text.empty())
        pattern_text = param("sig");

      Pattern pattern;
      std::string error;

      if (!parse_pattern(pattern_text, pattern, error))
        return send_error_response(INVALID_ARGS, error);

      uint64_t max = AOB_DEFAULT_RESULTS, align = 1;
      param_number("max", max);
      param_number("align", align);

      if (param_bool("first", false))
        max = 1;

      max = std::max<uint64_t>(1, std::min(max, AOB_MAX_RESULTS));

      std::vector<Region> regions;
      if (!select_regions(pid, PROT_READ | PROT_EXEC, true, regions, error))
        return send_error_response(INVALID_ARGS, error);

      const uint64_t started = monotonic_ms();
      uint64_t scanned = 0, unreadable = 0;
      json results = json::array();

      scan_pattern(pid, regions, pattern, align, scanned, unreadable,
                   [&](uintptr_t address, const uint8_t *)
                   {
                     results.push_back(to_hex(address));
                     return results.size() < max;
                   });

      json out;
      out["COUNT"] = results.size();
      out["RESULTS"] = results;
      out["REGIONS"] = regions.size();
      out["SCANNED"] = scanned;
      out["UNREADABLE"] = unreadable;
      out["TRUNCATED"] = results.size() >= max;
      out["TIME_MS"] = monotonic_ms() - started;

      send_response(out);
    }

    void find_kern_memory()
    {
      constexpr size_t CHUNK = 0x10000;
      constexpr uint64_t MAX_LENGTH = 1ull << 30;

      Pattern pattern;
      std::string error;
      if (!parse_pattern(param("pattern"), pattern, error))
        return send_error_response(INVALID_ARGS, error);

      const kmem::layout layout = kmem::get_layout();
      uint64_t address = layout.data, length = 0, max = AOB_DEFAULT_RESULTS;
      param_number("address", address, 16);
      if (!param_number("length", length))
        length = address >= layout.data && address < layout.data_end ? layout.data_end - address : 0;
      param_number("max", max);
      max = std::max<uint64_t>(1, std::min(max, AOB_MAX_RESULTS));

      if (!address || !length || length > MAX_LENGTH)
        return send_error_response(INVALID_ARGS, "address= and length= (up to 1 GB) say where in the kernel to look");

      const uint64_t started = monotonic_ms();
      const size_t size = pattern.bytes.size();
      std::vector<uint8_t> buf(CHUNK + size);
      uint64_t scanned = 0, skipped = 0;
      json results = json::array();

      for (uint64_t at = 0; at < length && results.size() < max && !unloaded; at += CHUNK)
      {
        const size_t len = (size_t)std::min<uint64_t>(CHUNK + size - 1, length - at);
        const uintptr_t from = (uintptr_t)(address + at);

        if (!kmem::refusal(from, len).empty() || kernel_copyout((intptr_t)from, buf.data(), len) != 0)
        {
          skipped += std::min<uint64_t>(CHUNK, length - at);
          continue;
        }
        scanned += std::min<uint64_t>(CHUNK, length - at);

        for (size_t i = 0; i < CHUNK && i + size <= len && results.size() < max; i++)
        {
          size_t same = 0;
          while (same < size && ((buf[i + same] ^ pattern.bytes[same]) & pattern.mask[same]) == 0)
            same++;
          if (same == size)
            results.push_back(to_hex(from + i));
        }
      }

      if (!scanned)
        return send_error_response(OPERATION_FAILED, "none of that memory can be read safely: " +
                                                         kmem::refusal((uintptr_t)address, 1));

      send_response({{"COUNT", results.size()},
                     {"RESULTS", results},
                     {"SCANNED", scanned},
                     {"SKIPPED", skipped},
                     {"TRUNCATED", results.size() >= max},
                     {"TIME_MS", monotonic_ms() - started}});
    }

    void find_xrefs()
    {
      const pid_t pid = target_pid();
      if (pid <= 0)
        return send_error_response(INVALID_ARGS, "pid 0 is the kernel; scans need a process");

      uint64_t target = 0, size = 1, max = XREF_DEFAULT_RESULTS;
      if (!param_number("address", target, 16) || !target)
        return send_error_response(INVALID_ARGS, "address= is required");
      param_number("size", size, 0);
      size = std::max<uint64_t>(1, std::min<uint64_t>(size, 1ull << 30));
      param_number("max", max);
      max = std::max<uint64_t>(1, std::min<uint64_t>(max, XREF_MAX_RESULTS));
      const bool want_data = param_bool("data", true);

      std::string module = to_lower(param("module"));
      if (module.empty())
        module = "main";
      const bool everything = module == "all" || module == "*";

      Scope scope;
      std::string error;
      if (!read_scope(scope, error))
        return send_error_response(INVALID_ARGS, error);

      const proc_vm_maps maps = cached_vm_maps(pid, true);
      if (maps.entries.empty())
        return send_error_response(OPERATION_FAILED, "could not read the process memory map");

      if (!everything && !narrow_to_module(pid, module, maps, scope, error))
        return send_error_response(INVALID_ARGS, error);

      std::vector<Region> code, data;
      for (const auto &m : maps.entries)
      {
        if (!m.prot)
          continue;

        const bool exec = (m.prot & PROT_EXEC) != 0;
        if (!exec && (!scope.ranged || !want_data))
          continue;

        uintptr_t s = m.start, e = m.end;
        if (scope.clip(s, e))
          add_region(exec ? code : data, s, e);
      }

      const uint64_t lo = target;
      const uint64_t hi = size > UINT64_MAX - target ? UINT64_MAX : target + size;
      auto hit = [&](uint64_t v) { return v >= lo && v < hi; };

      const uint64_t started = monotonic_ms();
      uint64_t code_scanned = 0, data_scanned = 0, unreadable = 0;
      json results = json::array();
      bool full = false;

      auto add = [&](uint64_t at, const char *kind, const uint8_t *bytes, unsigned len)
      {
        json item;
        item["ADDRESS"] = to_hex(at);
        item["KIND"] = kind;
        if (bytes)
          item["BYTES"] = string_to_hex(bytes, len);
        results.push_back(item);
        full = results.size() >= max;
      };

      std::vector<uint8_t> buf(CHUNK_SIZE + 32, 0);

      for (const Region &r : code)
      {
        uintptr_t pos = r.start;

        while (pos < r.end && !full && !unloaded)
        {
          const size_t want = std::min<uintptr_t>(CHUNK_SIZE, r.end - pos);
          std::fill(buf.begin(), buf.end(), 0);

          if (!read_chunk(pid, pos, buf.data(), want))
          {
            unreadable += want;
            pos += want;
            continue;
          }

          const size_t extra = std::min<uintptr_t>(16, r.end - pos - want);
          if (extra && !read_chunk(pid, pos + want, buf.data() + want, extra))
            memset(buf.data() + want, 0, extra);

          code_scanned += want;
          size_t off = 0;

          while (off < want && !full)
          {
            hde64s hs;
            const unsigned len = hde64_disasm(buf.data() + off, &hs);

            if (!len || (hs.flags & F_ERROR))
            {
              off++;
              continue;
            }

            const uint64_t at = pos + off;
            const uint64_t next = at + len;
            const uint8_t op = hs.opcode;
            const char *kind = nullptr;

            if (hs.flags & F_RELATIVE)
            {
              int64_t rel = 0;
              if (hs.flags & F_IMM8)
                rel = (int8_t)hs.imm.imm8;
              else if (hs.flags & F_IMM16)
                rel = (int16_t)hs.imm.imm16;
              else if (hs.flags & F_IMM32)
                rel = (int32_t)hs.imm.imm32;

              if (hit(next + rel))
                kind = op == 0xE8 ? "call" : "jump";
            }
            else
            {
              if ((hs.flags & F_MODRM) && (hs.flags & F_DISP32))
              {
                const bool rip = hs.modrm_mod == 0 && hs.modrm_rm == 5;
                const uint64_t dest = rip ? next + (int32_t)hs.disp.disp32
                                          : (uint64_t)(int64_t)(int32_t)hs.disp.disp32;

                if (hit(dest))
                {
                  if (op == 0x8D)
                    kind = "lea";
                  else if (op == 0xFF && (hs.modrm_reg == 2 || hs.modrm_reg == 3))
                    kind = "call";
                  else if (op == 0xFF && (hs.modrm_reg == 4 || hs.modrm_reg == 5))
                    kind = "jump";
                  else
                    kind = "data";
                }
              }

              if (!kind && (hs.flags & F_IMM64) && hit(hs.imm.imm64))
                kind = "imm";

              if (!kind && (hs.flags & F_IMM32) &&
                  (hit(hs.imm.imm32) || hit((uint64_t)(int64_t)(int32_t)hs.imm.imm32)))
                kind = "imm";
            }

            if (kind)
              add(at, kind, buf.data() + off, len);

            off += len;
          }

          pos += std::max<size_t>(off, 1);
        }
      }

      for (const Region &r : data)
      {
        uintptr_t pos = (r.start + 7) & ~(uintptr_t)7;

        while (pos + 8 <= r.end && !full && !unloaded)
        {
          const size_t want = std::min<uintptr_t>(CHUNK_SIZE, (r.end - pos) & ~(uintptr_t)7);
          if (!want)
            break;

          if (!read_chunk(pid, pos, buf.data(), want))
          {
            unreadable += want;
            pos += want;
            continue;
          }

          data_scanned += want;

          for (size_t i = 0; i + 8 <= want && !full; i += 8)
          {
            uint64_t v;
            memcpy(&v, buf.data() + i, sizeof(v));
            if (hit(v))
              add(pos + i, "pointer", nullptr, 0);
          }

          pos += want;
        }
      }

      json out;
      out["COUNT"] = results.size();
      out["RESULTS"] = results;
      out["TRUNCATED"] = full;
      out["CODE_SCANNED"] = code_scanned;
      out["DATA_SCANNED"] = data_scanned;
      out["DATA_SEARCHED"] = scope.ranged && want_data;
      out["UNREADABLE"] = unreadable;
      out["TIME_MS"] = monotonic_ms() - started;

      send_response(out);
    }

    void scan_start()
    {
      ScanLock lock;
      if (!lock.held)
        return send_error_response(TARGET_BUSY, "a scan is already running");

      const pid_t pid = target_pid();
      if (pid <= 0)
        return send_error_response(INVALID_ARGS, "pid 0 is the kernel; scans need a process");

      ValueType type;
      if (!parse_type(param("type"), type))
        return send_error_response(INVALID_ARGS, "unknown type=\"" + param("type").substr(0, 32) +
                                                     "\"; use u8-u64, i8-i64, f32, f64, bytes or string");

      Compare compare;
      if (!parse_compare(param("compare"), compare))
        return send_error_response(INVALID_ARGS, "unknown compare=\"" + param("compare").substr(0, 32) +
                                                     "\"; use exact, not, bigger, smaller, between, increased, decreased, changed, unchanged, increased_by, decreased_by or unknown");

      if (needs_previous(compare))
        return send_error_response(INVALID_ARGS, "a first scan has no previous values to compare");

      Operands ops;
      std::string error;
      if (!read_operands(type, compare, ops, error))
        return send_error_response(INVALID_ARGS, error);

      const bool blob = is_blob(type);
      const size_t size = blob ? ops.pattern.bytes.size() : type_size(type);

      if (compare == Compare::Unknown && blob)
        return send_error_response(INVALID_ARGS, "an unknown-value scan needs a number type");

      uint64_t align = blob ? 1 : size, max = SCAN_MAX_RESULTS;
      param_number("align", align);
      param_number("max", max);
      align = std::max<uint64_t>(1, align);
      max = std::max<uint64_t>(1, std::min(max, SCAN_MAX_RESULTS));

      if (align > CHUNK_SIZE)
        return send_error_response(INVALID_ARGS, "align must be at most " + std::to_string(CHUNK_SIZE));

      std::vector<Region> regions;
      if (!select_regions(pid, PROT_READ | PROT_WRITE, false, regions, error))
        return send_error_response(INVALID_ARGS, error);

      g_scan = ScanSession{};
      g_cancel = false;

      DropScanOnThrow drop;

      g_scan.pid = pid;
      g_scan.type = type;
      g_scan.size = size;
      g_scan.align = align;
      g_scan.regions = regions;

      const uint64_t started = monotonic_ms();
      uint64_t scanned = 0, unreadable = 0;

      if (compare == Compare::Unknown)
      {
        uint64_t total = 0;
        for (const auto &r : regions)
          total += r.end - r.start;

        if (total > SPILL_MAX)
        {
          g_scan = ScanSession{};
          return send_error_response(
              INVALID_ARGS, "an unknown-value scan would copy " + std::to_string(total >> 20) +
                                " MB; the limit is " + std::to_string(SPILL_MAX >> 20) +
                                " MB. Narrow it with module= or start=/end=");
        }

        bool copied = total <= SNAPSHOT_MAX && take_snapshot(pid, regions, align, scanned, unreadable);

        if (!copied)
        {
          g_scan.copies.clear();
          g_scan.candidates = scanned = unreadable = 0;
          copied = spill_snapshot(pid, regions, align, scanned, unreadable, error);
        }

        if (!copied || g_cancel)
        {
          g_scan = ScanSession{};
          return send_error_response(OPERATION_FAILED, g_cancel ? "the scan was cancelled" : error);
        }
      }
      else if (blob)
      {
        scan_pattern(pid, regions, ops.pattern, align, scanned, unreadable,
                     [&](uintptr_t address, const uint8_t *bytes)
                     {
                       uint64_t head = 0;
                       memcpy(&head, bytes, std::min<size_t>(8, size));

                       g_scan.addresses.push_back(address);
                       g_scan.values.push_back(head);
                       return g_scan.addresses.size() < max;
                     });
      }
      else
      {
        with_type(type,
                  [&](auto tag)
                  {
                    using T = decltype(tag);
                    g_scan.truncated = first_pass<T>(pid, regions, compare, ops, align, max,
                                                     scanned, unreadable);
                  });
      }

      if (g_scan.addresses.size() >= max)
        g_scan.truncated = true;

      g_scan.active = true;
      g_scan.passes = 1;
      g_scan.scanned = scanned;
      g_scan.unreadable = unreadable;

      drop.armed = false;
      send_response(session_json(monotonic_ms() - started));
    }

    void scan_next()
    {
      ScanLock lock;
      if (!lock.held)
        return send_error_response(TARGET_BUSY, "a scan is already running");

      if (!g_scan.active)
        return send_error_response(NOT_FOUND, "no scan in progress; start one");

      Compare compare;
      if (!parse_compare(param("compare"), compare))
        return send_error_response(INVALID_ARGS, "unknown compare=\"" + param("compare").substr(0, 32) +
                                                     "\"; use exact, not, bigger, smaller, between, increased, decreased, changed, unchanged, increased_by, decreased_by or unknown");

      Operands ops;
      std::string error;

      if (is_blob(g_scan.type))
      {
        if (compare != Compare::Unchanged && compare != Compare::Changed)
          return send_error_response(INVALID_ARGS, "bytes/string next scans support changed or unchanged only");
      }
      else if (!read_operands(g_scan.type, compare, ops, error))
        return send_error_response(INVALID_ARGS, error);

      uint64_t max = SCAN_MAX_RESULTS;
      if (g_scan.snapshot)
      {
        if (compare == Compare::Unknown)
          return send_error_response(INVALID_ARGS, "compare the values now: increased, decreased, changed, unchanged or a value");

        param_number("max", max);
        max = std::max<uint64_t>(1, std::min(max, SCAN_MAX_RESULTS));
      }

      const uint64_t started = monotonic_ms();
      g_cancel = false;

      DropScanOnThrow drop;

      if (g_scan.snapshot)
      {
        g_scan.scanned = g_scan.unreadable = 0;

        with_type(g_scan.type,
                  [&](auto tag)
                  {
                    using T = decltype(tag);
                    g_scan.truncated = snapshot_pass<T>(compare, ops, max);
                  });

        g_scan.snapshot = false;
        g_scan.candidates = 0;
        std::vector<std::vector<uint8_t>>().swap(g_scan.copies);
        std::vector<uint64_t>().swap(g_scan.spill_offsets);
        g_scan.spill.reset();
      }
      else
      {
        g_scan.scanned = g_scan.unreadable = 0;
        list_pass(compare, ops);
      }

      g_scan.passes++;
      drop.armed = false;
      send_response(session_json(monotonic_ms() - started));
    }

    void scan_results()
    {
      ScanLock lock;
      if (!lock.held)
        return send_error_response(TARGET_BUSY, "a scan is already running");

      if (!g_scan.active)
        return send_error_response(NOT_FOUND, "no scan in progress; start one");

      uint64_t offset = 0, count = 100;
      param_number("offset", offset);
      param_number("count", count);
      count = std::min(count, PAGE_MAX_RESULTS);

      const bool live = param_bool("live", false);
      const bool blob = is_blob(g_scan.type);
      const uint64_t total = g_scan.addresses.size();
      const uint64_t last = offset < total ? std::min(total, offset + count) : offset;

      json list = json::array();

      for (uint64_t i = offset; i < last; i++)
      {
        uint64_t bits = g_scan.values[i];

        if (live && !blob)
        {
          uint8_t buf[8] = {};
          if (read_chunk(g_scan.pid, g_scan.addresses[i], buf, g_scan.size))
            memcpy(&bits, buf, sizeof(bits));
        }

        json entry;
        entry["ADDRESS"] = to_hex(g_scan.addresses[i]);

        if (!blob)
        {
          entry["VALUE"] = format_value(g_scan.type, bits);

          if (i < g_scan.previous.size())
            entry["PREVIOUS"] = format_value(g_scan.type, g_scan.previous[i]);
        }

        list.push_back(entry);
      }

      json out = session_json(0);
      out["OFFSET"] = offset;
      out["RESULTS"] = list;

      send_response(out);
    }

    void scan_status()
    {
      ScanLock lock;
      if (!lock.held)
        return send_response({{"ACTIVE", true}, {"BUSY", true}});

      send_response(session_json(0));
    }

    void scan_cancel()
    {
      ScanLock lock;
      if (lock.held)
        return send_response({{"CANCELLED", false}});

      g_cancel = true;
      send_response({{"CANCELLED", true}});
    }

    void scan_clear()
    {
      ScanLock lock;
      if (!lock.held)
        return send_error_response(TARGET_BUSY, "a scan is already running");

      g_scan = ScanSession{};
      send_response(SUCCESS_MESSAGE);
    }
  }
}
