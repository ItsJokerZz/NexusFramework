#include "headers.hpp"
#include "wire/client.hpp"
#include "wire/compare.hpp"

namespace
{
  using namespace ps4debug;

  constexpr uint32_t MAX_CHUNK = 0x40000;
  constexpr uint64_t NEAR = 0x4000;
  constexpr uint32_t STOP_CHUNK = 0xFFFFFFFF;

  void scan_process(Client &c)
  {
    uint32_t pid, length;
    Spec s;
    s.simple = true;

    if (!c.need(pid, s.type, s.compare, length))
      return;
    if (!length || length > MAX_BODY)
      return c.reply(NO_DATA);

    c.reply(DONE);
    if (!receive_value(c, s, length))
      return;

    const proc_vm_maps maps = get_vm_maps((pid_t)pid);
    if (maps.entries.empty())
      return c.reply(FAILED);

    c.reply(DONE);
    Stream<uint64_t> found(c);

    for (const proc_vm_map_entry &m : maps.entries)
      if (m.prot & PROT_READ && c.alive)
        scan_range((pid_t)pid, m.start, m.end, s, s.length, [&](uint64_t address, const uint8_t *)
                   { return found.add(address); });

    found.flush();
    c.put(END_OF_LIST);
  }

  void scan_start(Client &c)
  {
    uint32_t pid, length, value_length;
    uint64_t address;
    uint8_t alignment;
    Spec s;

    if (!c.need(pid, address, length, s.type, s.compare, alignment, value_length) ||
        !prepare(c, s, value_length))
      return;

    c.reply(DONE);
    Results results(c);

    scan_range((pid_t)pid, address, address + length, s, alignment ? alignment : s.length,
               [&](uint64_t at, const uint8_t *value)
               { return results.add((uint32_t)(at - address), value, s.length); });

    results.finish();
    c.reply(DONE);
  }

  void check_chunk(pid_t pid, uint64_t base, const Spec &s, const std::vector<uint8_t> &entries,
                   size_t entry, Results &results)
  {
    const size_t count = entries.size() / entry;
    std::vector<uint8_t> buf;

    auto offset_of = [&](size_t i)
    { return load<uint32_t>(entries.data() + i * entry); };

    for (size_t i = 0; i < count && results.client.alive;)
    {
      const uint32_t first = offset_of(i);
      size_t stop = i + 1;
      uint64_t end = (uint64_t)first + s.length;

      while (stop < count && offset_of(stop) >= first && offset_of(stop) < end + NEAR &&
             offset_of(stop) + s.length - first <= BLOCK)
      {
        end = std::max<uint64_t>(end, (uint64_t)offset_of(stop) + s.length);
        stop++;
      }

      buf.resize(end - first);
      read_padded(pid, base + first, buf.data(), buf.size());

      for (; i < stop; i++)
      {
        const uint8_t *now = buf.data() + (offset_of(i) - first);
        const uint8_t *before = needs_previous(s.compare) ? entries.data() + i * entry + 4 : nullptr;

        compare_block(s, now, before, 1, s.length, s.length, [&](size_t)
                      { return results.add(offset_of(i), now, s.length); });
      }
    }
  }

}

namespace ps4debug
{
  void count_candidates(Client &c, uint32_t float_flags)
  {
    uint32_t pid, value_length;
    uint64_t base;
    Spec s;

    if (!c.need(pid, base, s.type, s.compare, value_length) ||
        !prepare(c, s, value_length, true))
      return;

    float_policy(s, float_flags);

    c.reply(DONE);
    Results results(c);
    const size_t entry = 4 + (needs_previous(s.compare) ? s.length : 0);

    for (uint32_t size = 0; c.receive(&size, sizeof(size)) && size != STOP_CHUNK;)
    {
      if (size > MAX_CHUNK)
        break;

      const std::vector<uint8_t> entries = c.receive_bytes(size);
      if (!c.alive)
        return;

      check_chunk((pid_t)pid, base, s, entries, entry, results);
      results.finish();
    }

    c.reply(DONE);
  }
}

namespace
{
  struct Hunt
  {
    std::vector<uint8_t> pattern, mask;
    uint32_t wanted = 1;
    bool unique = false;

    uint32_t count = 0;
    uint64_t address = 0;
    bool finished = false;

    bool valid() const { return !pattern.empty() && pattern.size() == mask.size(); }

    bool hit(const uint8_t *at) const
    {
      for (size_t i = 0; i < pattern.size(); i++)
        if (mask[i] == 1 && at[i] != pattern[i])
          return false;
      return true;
    }

    void search(const uint8_t *buf, size_t len, size_t starts, uint64_t base)
    {
      if (finished || len < pattern.size())
        return;

      starts = std::min(starts, len - pattern.size() + 1);
      const size_t anchor = std::find(mask.begin(), mask.end(), 1) - mask.begin();
      const bool any = anchor == mask.size();

      for (size_t i = 0; i < starts; i++)
      {
        if (!any)
        {
          const void *next = memchr(buf + i + anchor, pattern[anchor], starts - i);
          if (!next)
            return;
          i = (size_t)(static_cast<const uint8_t *>(next) - buf) - anchor;
        }

        if (!hit(buf + i))
          continue;

        if (++count == wanted)
        {
          address = base + i;
          finished = !unique;
        }
        else if (count > wanted)
        {
          address = 0;
          finished = true;
        }

        if (finished)
          return;
      }
    }
  };

  void hunt(pid_t pid, uint64_t start, uint64_t length, std::vector<Hunt> &hunts)
  {
    size_t longest = 1;
    for (const Hunt &h : hunts)
      longest = std::max(longest, h.pattern.size());

    std::vector<uint8_t> buf(BLOCK + longest);

    for (uint64_t at = 0; at < length && !unloaded; at += BLOCK)
    {
      if (std::all_of(hunts.begin(), hunts.end(), [](const Hunt &h)
                      { return h.finished; }))
        return;

      const size_t have = (size_t)std::min<uint64_t>(BLOCK + longest - 1, length - at);
      read_padded(pid, start + at, buf.data(), have);

      for (Hunt &h : hunts)
        h.search(buf.data(), have, BLOCK, start + at);
    }
  }

  void find_pattern(Client &c)
  {
    uint32_t pid, length, pattern_length;
    uint64_t address;
    uint8_t wanted, unique;

    if (!c.need(pid, address, length, wanted, unique, pattern_length))
      return;
    if (!pattern_length || pattern_length > MAX_BODY)
      return c.reply(NO_DATA);

    c.reply(DONE);

    std::vector<Hunt> hunts(1);
    hunts[0].pattern = c.receive_bytes(pattern_length);
    hunts[0].mask = c.receive_bytes(pattern_length);
    hunts[0].wanted = wanted;
    hunts[0].unique = unique == 1;
    if (!c.alive)
      return;

    c.reply(DONE);
    hunt((pid_t)pid, address, length, hunts);
    c.put(hunts[0].address);
    c.reply(DONE);
  }

  void find_patterns(Client &c)
  {
    uint32_t pid, length, blob_length;
    uint64_t address;
    uint8_t unique;

    if (!c.need(pid, address, length, unique, blob_length))
      return;
    if (!blob_length || blob_length > 16 * MAX_BODY)
      return c.reply(NO_DATA);

    c.reply(DONE);
    const std::vector<uint8_t> blob = c.receive_bytes(blob_length);
    if (!c.alive)
      return;

    std::vector<Hunt> hunts;

    for (size_t at = 0; at + 5 <= blob.size();)
    {
      Hunt h;
      h.wanted = blob[at];
      h.unique = unique == 1;
      const size_t len = load<uint32_t>(blob.data() + at + 1);
      at += 5;

      if (len > blob.size() || at + 2 * len > blob.size())
        break;

      h.pattern.assign(blob.begin() + at, blob.begin() + at + len);
      h.mask.assign(blob.begin() + at + len, blob.begin() + at + 2 * len);
      h.finished = !h.valid();
      at += 2 * len;
      hunts.push_back(std::move(h));
    }

    c.reply(DONE);
    hunt((pid_t)pid, address, length, hunts);

    for (const Hunt &h : hunts)
      c.put(h.address);

    c.reply(DONE);
  }

  void find_frame4_pattern(Client &c)
  {
    uint32_t pid, length, pattern_length;
    uint64_t address;

    if (!c.need(pid, address, length, pattern_length))
      return;
    if (!pattern_length || pattern_length > 0x1000)
      return c.reply(FAILED);

    c.reply(DONE);

    std::vector<Hunt> hunts(1);
    hunts[0].pattern = c.receive_bytes(pattern_length);
    hunts[0].mask = c.receive_bytes(pattern_length);
    for (uint8_t &m : hunts[0].mask)
      m = m ? 1 : 0;
    if (!c.alive)
      return;

    c.reply(DONE);
    hunt((pid_t)pid, address, length, hunts);
    c.put(hunts[0].address);
  }

  struct StoredScan
  {
    static constexpr const char *FILE_PATH = DATA_DIR "frame4-scan.bin";
    static constexpr uint64_t SPARE = 1024ull * 1024 * 1024;

    struct Range
    {
      uint64_t start = 0, end = 0;
      uint64_t file_at = 0;
      std::vector<uint8_t> bits;
    };

    pid_t pid = 0;
    uint8_t type = 0;
    size_t length = 0;
    int fd = -1;
    uint64_t count = 0;
    std::vector<Range> ranges;

    ~StoredScan()
    {
      if (fd >= 0)
        close(fd);
    }

    void open_copy(uint64_t total)
    {
      make_dirs(DATA_DIR);

      struct statfs disk;
      if (statfs(DATA_DIR, &disk) == 0 &&
          (uint64_t)std::max<int64_t>(0, disk.f_bavail) * disk.f_bsize < total + SPARE)
        return;

      fd = open(FILE_PATH, O_RDWR | O_CREAT | O_TRUNC, 0600);
      if (fd >= 0)
        unlink(FILE_PATH);
    }
  };

  std::mutex g_stored_lock;
  std::unique_ptr<StoredScan> g_stored;

  bool pass(StoredScan &scan, const Spec &s, bool first)
  {
    const size_t block = std::max<size_t>(1, BLOCK / scan.length) * scan.length;
    std::vector<uint8_t> now(block), before(needs_previous(s.compare) && !first ? block : 0);
    scan.count = 0;

    if (!before.empty() && scan.fd < 0)
      return false;

    for (StoredScan::Range &r : scan.ranges)
      for (uint64_t at = r.start; at < r.end && !unloaded; at += block)
      {
        const size_t have = (size_t)std::min<uint64_t>(block, r.end - at);
        const size_t slots = have / scan.length, base = (size_t)((at - r.start) / scan.length);
        auto bit = [&](size_t i) -> uint8_t &
        { return r.bits[(base + i) / 8]; };
        auto flag = [&](size_t i)
        { return (uint8_t)(1u << ((base + i) & 7)); };

        if (!first)
        {
          bool any = false;
          for (size_t i = base / 8; i <= (base + slots) / 8 && i < r.bits.size() && !any; i++)
            any = r.bits[i] != 0;
          if (!any)
            continue;
        }

        const off_t copy_at = (off_t)(r.file_at + (at - r.start));
        read_padded(scan.pid, at, now.data(), have);

        if (!before.empty() && pread(scan.fd, before.data(), have, copy_at) != (ssize_t)have)
          return false;

        std::vector<bool> hits(slots);
        compare_block(s, now.data(), before.empty() ? nullptr : before.data(), slots, scan.length,
                      scan.length, [&](size_t i)
                      { hits[i] = true; return true; });

        for (size_t i = 0; i < slots; i++)
          if (hits[i] && (first || bit(i) & flag(i)))
          {
            bit(i) |= flag(i);
            scan.count++;
          }
          else
            bit(i) &= (uint8_t)~flag(i);

        if (scan.fd >= 0 && pwrite(scan.fd, now.data(), have, copy_at) != (ssize_t)have)
        {
          close(scan.fd);
          scan.fd = -1;
        }
      }

    return true;
  }

  void stored_scan(Client &c)
  {
    uint32_t pid, first, length;
    Spec s;
    s.simple = true;

    if (!c.need(pid, first, s.type, s.compare, length))
      return;
    if (!length || length > MAX_BODY)
      return c.reply(NO_DATA);

    c.reply(DONE);
    if (!receive_value(c, s, length))
      return;

    std::lock_guard<std::mutex> lock(g_stored_lock);

    if (first == 1)
    {
      const std::vector<Section> sections = last_sections((pid_t)pid);
      if (sections.empty())
        return c.reply(FAILED);

      c.reply(DONE);
      const std::vector<uint8_t> chosen = c.receive_bytes(sections.size() - 1);
      if (!c.alive)
        return;

      g_stored = std::make_unique<StoredScan>();
      g_stored->pid = (pid_t)pid;
      g_stored->type = s.type;
      g_stored->length = s.length;

      uint64_t total = 0;
      for (size_t i = 1; i < sections.size(); i++)
        if (chosen[i - 1] && sections[i].prot & PROT_READ)
        {
          StoredScan::Range r;
          r.start = sections[i].start;
          r.end = sections[i].end;
          r.file_at = total;
          r.bits.resize((r.end - r.start) / s.length / 8 + 1);
          total += r.end - r.start;
          g_stored->ranges.push_back(std::move(r));
        }

      g_stored->open_copy(total);
    }
    else if (!g_stored || g_stored->pid != (pid_t)pid || g_stored->length != s.length)
      return c.reply(FAILED);
    else if (needs_previous(s.compare) && s.type < TYPE_BYTES && length >= 2 * s.length)
      memmove(s.value.data(), s.value.data() + s.length, s.length);

    c.reply(pass(*g_stored, s, first == 1) ? DONE : FAILED);
  }

  void stored_results(Client &c)
  {
    std::lock_guard<std::mutex> lock(g_stored_lock);
    if (!g_stored)
      return c.reply(NO_DATA);

    c.reply(DONE);
    Stream<uint64_t> found(c);

    for (const StoredScan::Range &r : g_stored->ranges)
      for (size_t i = 0; i < r.bits.size() && c.alive; i++)
        for (int b = 0; r.bits[i] >> b; b++)
          if (r.bits[i] >> b & 1)
            found.add(r.start + (i * 8 + b) * g_stored->length);

    found.flush();
  }

  void stored_count(Client &c)
  {
    std::lock_guard<std::mutex> lock(g_stored_lock);
    c.reply(DONE);
    c.put(g_stored ? g_stored->count : (uint64_t)0);
  }
}

namespace ps4debug
{
  bool scan_command(Client &c, uint32_t command)
  {
    if (c.frame4)
      switch (command)
      {
      case 0xBDAA0009: return stored_scan(c), true;
      case 0xBDAA000D: return stored_results(c), true;
      case 0xBDAA000E: return stored_count(c), true;
      case 0xBDAA0012: return find_frame4_pattern(c), true;
      }

    switch (command)
    {
    case 0xBDAA0009: return scan_process(c), true;
    case 0xBDAA0501: return find_pattern(c), true;
    case 0xBDAA0502: return find_patterns(c), true;
    case 0xBDAACC01: return scan_start(c), true;
    case 0xBDAACC02: return count_candidates(c, 0), true;
    }

    return turbo_command(c, command);
  }
}
