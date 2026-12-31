#include "headers.hpp"
#include "wire/client.hpp"
#include "wire/compare.hpp"

#include <map>

namespace
{
  using namespace ps4debug;

  enum Engine : uint32_t
  {
    SIMD_COMPARE = 0x01,
    SERVER_RESIDENT = 0x04,
    SNAPSHOT = 0x08,
    SNAPSHOT_SEGMENTS = 0x10,
    SNAPSHOT_CONFIG = 0x20,
    SNAPSHOT_FIRST = 0x40,
    SNAPSHOT_PREVIOUS = 0x80,
    FLOAT_POLICY = 0x400
  };

  enum Flag : uint32_t
  {
    ON_SERVER = 0x02,
    TAKE_SNAPSHOT = 0x04,
    KEEP_ZEROS = 0x08,
    SEGMENTS = 0x10,
    KEEP_FIRST = 0x20,
    KEEP_PREVIOUS = 0x40
  };

  constexpr uint32_t VERSION = 1;
  constexpr uint32_t THREE_VALUES = 0x80000000;
  constexpr uint32_t MAX_SEGMENTS = 0x100000;
  constexpr uint64_t MEGABYTE = 1024 * 1024;
  constexpr uint32_t DEFAULT_MEMORY_MB = 128;
  constexpr uint64_t SPARE_DISK = 1024 * MEGABYTE;
  constexpr uint64_t MAX_BITMAP = 128 * MEGABYTE;
  constexpr uint64_t MAX_LIST = 128 * MEGABYTE;
  constexpr uint64_t PROGRESS_RECORDS = 256;
  constexpr uint64_t WINDOW = 0x10000;
  constexpr uint32_t MAX_PATH_LENGTH = 63;

  struct __attribute__((packed)) Segment
  {
    uint64_t address;
    uint32_t length;
  };

  static_assert(sizeof(Segment) == 12);

  std::mutex g_lock;
  uint32_t g_memory_mb = DEFAULT_MEMORY_MB;
  std::string g_spill_dir = DATA_DIR;
  std::atomic<uint32_t> g_cancelled{0};

  struct Store
  {
    uint64_t size = 0, kept = 0;
    uint8_t *memory = nullptr;
    int fd = -1;

    Store() = default;
    Store(const Store &) = delete;
    Store &operator=(const Store &) = delete;

    ~Store()
    {
      if (memory)
        munmap(memory, kept);
      if (fd >= 0)
        close(fd);
    }

    bool open(uint64_t bytes, uint64_t memory_limit, const std::string &dir)
    {
      size = bytes;
      kept = std::min(bytes, memory_limit) & ~(WINDOW - 1);
      if (bytes <= memory_limit)
        kept = bytes;

      if (kept)
      {
        void *at = mmap(nullptr, kept, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (at == MAP_FAILED)
          kept = 0;
        else
          memory = static_cast<uint8_t *>(at);
      }

      if (kept == size)
        return true;

      struct statfs disk;
      if (statfs(dir.c_str(), &disk) ||
          (uint64_t)std::max<int64_t>(0, disk.f_bavail) * disk.f_bsize < size - kept + SPARE_DISK)
        return false;

      static std::atomic<unsigned> number{0};
      const std::string path = dir + "/turbo-scan-" + std::to_string(number++) + ".bin";

      fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600);
      if (fd < 0)
        return false;

      unlink(path.c_str());
      return true;
    }

    bool write(uint64_t at, const uint8_t *data, size_t len)
    {
      const size_t head = at < kept ? (size_t)std::min<uint64_t>(len, kept - at) : 0;
      if (head)
        memcpy(memory + at, data, head);

      return head == len ||
             pwrite(fd, data + head, len - head, (off_t)(at + head - kept)) == (ssize_t)(len - head);
    }

    bool read(uint64_t at, uint8_t *data, size_t len) const
    {
      const size_t head = at < kept ? (size_t)std::min<uint64_t>(len, kept - at) : 0;
      if (head)
        memcpy(data, memory + at, head);

      return head == len ||
             pread(fd, data + head, len - head, (off_t)(at + head - kept)) == (ssize_t)(len - head);
    }
  };

  struct Window
  {
    const Store *store = nullptr;
    uint64_t start = 0;
    std::vector<uint8_t> bytes;

    const uint8_t *at(uint64_t offset, size_t len)
    {
      if (offset < start || offset + len > start + bytes.size())
      {
        start = offset;
        bytes.resize((size_t)std::min(WINDOW, store->size - offset));
        if (!store->read(start, bytes.data(), bytes.size()))
          std::fill(bytes.begin(), bytes.end(), 0);
      }

      return bytes.data() + (offset - start);
    }
  };

  struct Range
  {
    uint64_t address = 0, length = 0;
    uint64_t store_at = 0;
    uint64_t slots = 0, first_slot = 0;
    std::vector<uint64_t> bits;

    bool get(uint64_t slot) const { return bits[slot / 64] >> (slot % 64) & 1; }

    void put(uint64_t slot, bool on)
    {
      const uint64_t bit = 1ull << (slot % 64);
      bits[slot / 64] = on ? bits[slot / 64] | bit : bits[slot / 64] & ~bit;
    }

    bool any(uint64_t from, uint64_t to) const
    {
      for (uint64_t i = from / 64; i <= (to - 1) / 64; i++)
        if (bits[i])
          return true;
      return false;
    }
  };

  struct Turbo
  {
    pid_t pid = 0;
    uint8_t type = 0;
    size_t length = 0, step = 0;
    uint64_t count = 0, total_slots = 0;
    bool snapshot = false;

    std::vector<Range> ranges;
    std::unique_ptr<Store> current, first, previous;

    std::vector<uint64_t> addresses;
    std::vector<uint8_t> values, earlier;
  };

  std::map<int, std::shared_ptr<Turbo>> g_sessions;

  std::shared_ptr<Turbo> session_of(const Client &c)
  {
    std::lock_guard<std::mutex> lock(g_lock);
    const auto found = g_sessions.find(c.fd);
    return found == g_sessions.end() ? nullptr : found->second;
  }

  void keep_session(const Client &c, std::shared_ptr<Turbo> session)
  {
    std::shared_ptr<Turbo> old;
    std::lock_guard<std::mutex> lock(g_lock);
    old = std::exchange(g_sessions[c.fd], std::move(session));
    if (!g_sessions[c.fd])
      g_sessions.erase(c.fd);
  }

  bool stopped(const Client &c, uint32_t pid) { return !c.alive || unloaded || g_cancelled == pid; }

  void begin(uint32_t pid)
  {
    uint32_t stale = pid;
    g_cancelled.compare_exchange_strong(stale, 0);
  }

  struct Progress
  {
    Client &client;
    uint64_t every, sent = 0;

    Progress(Client &c, uint64_t total) : client(c), every(total / PROGRESS_RECORDS + 1) {}

    void reach(uint64_t done)
    {
      if (done < sent + every)
        return;

      sent = done;
      client.put(done);
    }

    void finish() { client.put(END_OF_LIST); }
  };

  bool receive_segments(Client &c, std::vector<Segment> &out)
  {
    uint32_t count = 0;
    if (!c.receive(&count, sizeof(count)) || !count || count > MAX_SEGMENTS)
      return false;

    out.resize(count);
    return c.receive(out.data(), out.size() * sizeof(Segment));
  }

  bool plan(Turbo &t, const std::vector<Segment> &segments, uint32_t flags, uint64_t &total)
  {
    total = 0;
    uint64_t bitmap = 0;

    for (const Segment &segment : segments)
    {
      Range r;
      r.address = segment.address;
      r.length = segment.length;
      r.store_at = total;
      r.first_slot = t.total_slots;
      r.slots = r.length < t.length ? 0 : (r.length - t.length) / t.step + 1;
      total += r.length;
      t.total_slots += r.slots;
      bitmap += (r.slots / 64 + 1) * 8;

      if (r.slots)
        t.ranges.push_back(std::move(r));
    }

    if (bitmap > MAX_BITMAP)
      return false;

    for (Range &r : t.ranges)
      r.bits.resize(r.slots / 64 + 1);

    uint64_t memory = 0;
    std::string dir;
    {
      std::lock_guard<std::mutex> lock(g_lock);
      memory = g_memory_mb * MEGABYTE;
      dir = g_spill_dir;
    }

    make_dirs(dir);

    auto make = [&](std::unique_ptr<Store> &store, uint64_t limit)
    {
      store = std::make_unique<Store>();
      if (store->open(total, limit, dir))
        return true;

      store.reset();
      return false;
    };

    if (!make(t.current, memory))
      return false;
    if (flags & KEEP_FIRST)
      make(t.first, 0);
    if (flags & KEEP_PREVIOUS)
      make(t.previous, 0);

    return true;
  }

  size_t block_slots(const Turbo &t) { return std::max<size_t>(64, BLOCK / t.step / 64 * 64); }

  bool seed(Client &c, Turbo &t, const Spec &s, bool keep_zeros)
  {
    const size_t slots = block_slots(t);
    std::vector<uint8_t> now(slots * t.step + t.length);
    Progress progress(c, t.ranges.empty() ? 0 : t.ranges.back().store_at + t.ranges.back().length);

    Spec every = s;
    every.compare = UNKNOWN;
    every.simple = keep_zeros;

    for (Range &r : t.ranges)
      for (uint64_t slot = 0; slot < r.slots; slot += slots)
      {
        if (stopped(c, (uint32_t)t.pid))
          return false;

        const size_t count = (size_t)std::min<uint64_t>(slots, r.slots - slot);
        const uint64_t offset = slot * t.step;
        const size_t have = (size_t)std::min<uint64_t>(slots * t.step + t.length - 1, r.length - offset);
        read_padded(t.pid, r.address + offset, now.data(), have);

        compare_block(every, now.data(), nullptr, count, t.step, 0, [&](size_t i)
                      { r.put(slot + i, true); t.count++; return true; });

        if (!t.current->write(r.store_at + offset, now.data(), have))
          return false;
        if (t.first && !t.first->write(r.store_at + offset, now.data(), have))
          t.first.reset();
        if (t.previous && !t.previous->write(r.store_at + offset, now.data(), have))
          t.previous.reset();

        progress.reach(r.store_at + offset + have);
      }

    return true;
  }

  void start_snapshot(Client &c, const std::shared_ptr<Turbo> &t, const Spec &s, const std::vector<Segment> &segments,
                      bool valid, uint32_t flags)
  {
    uint64_t total = 0;
    t->snapshot = true;

    bool ok = valid && t->length <= sizeof(uint64_t) && s.type < TYPE_BYTES;
    if (ok)
    {
      try
      {
        ok = plan(*t, segments, flags, total);
      }
      catch (const std::bad_alloc &)
      {
        ok = false;
      }
    }

    c.put(ok ? t->total_slots : (uint64_t)0);
    c.put(ok ? total : (uint64_t)0);

    ok = ok && seed(c, *t, s, flags & KEEP_ZEROS);
    c.put(END_OF_LIST);

    c.put((uint32_t)ok);
    c.put(ok ? t->count : (uint64_t)0);

    if (ok)
      keep_session(c, t);
  }

  bool collect(Client &c, Turbo &t, const Spec &s, const std::vector<Segment> &segments)
  {
    const size_t entry = sizeof(uint64_t) + 2 * t.length;
    bool fits = true;

    for (const Segment &segment : segments)
      scan_range(t.pid, segment.address, segment.address + segment.length, s, t.step,
                 [&](uint64_t at, const uint8_t *value)
                 {
                   if ((t.addresses.size() + 1) * entry > MAX_LIST)
                     return fits = false;

                   t.addresses.push_back(at);
                   t.values.insert(t.values.end(), value, value + t.length);
                   return !stopped(c, (uint32_t)t.pid);
                 });

    t.earlier = t.values;
    t.count = t.addresses.size();
    return fits;
  }

  void stream(Client &c, uint32_t pid, uint64_t address, uint32_t length, const Spec &s, size_t step)
  {
    Results results(c);

    scan_range((pid_t)pid, address, address + length, s, step, [&](uint64_t at, const uint8_t *value)
               { return results.add((uint32_t)(at - address), value, s.length) && !stopped(c, pid); });

    results.finish();
  }

  void start(Client &c)
  {
    uint32_t pid, length, value_length, flags;
    uint64_t address;
    uint8_t alignment;
    Spec s;

    if (!c.need(pid, address, length, s.type, s.compare, alignment, value_length, flags))
      return;

    begin(pid);
    keep_session(c, nullptr);

    if (!value_length && !(flags & TAKE_SNAPSHOT))
      return c.reply(NO_DATA);
    if (!prepare(c, s, value_length, true))
      return;

    float_policy(s, flags);
    c.reply(DONE);

    const bool listed = flags & SEGMENTS && flags & (TAKE_SNAPSHOT | ON_SERVER);
    std::vector<Segment> segments;
    bool valid = true;

    if (listed)
      valid = receive_segments(c, segments);
    else
      segments.push_back({address, length});

    if (!c.alive)
      return;

    const auto t = std::make_shared<Turbo>();
    t->pid = (pid_t)pid;
    t->type = s.type;
    t->length = s.length;
    t->step = alignment ? alignment : s.length;

    if (flags & TAKE_SNAPSHOT)
      start_snapshot(c, t, s, segments, valid, flags);
    else if (flags & ON_SERVER)
    {
      const bool stored = valid && collect(c, *t, s, segments);
      c.put((uint32_t)stored);
      c.put(stored ? t->count : (uint64_t)0);

      if (stored)
        keep_session(c, t);
      else if (listed)
        c.put(END_OF_LIST);
      else
        stream(c, pid, address, length, s, t->step);
    }
    else
      stream(c, pid, address, length, s, t->step);

    c.reply(DONE);
  }

  void narrow_snapshot(Client &c, Turbo &t, const Spec &s)
  {
    const size_t slots = block_slots(t);
    std::vector<uint8_t> now(slots * t.step + t.length), before(now.size());
    Progress progress(c, t.total_slots);
    uint64_t left = 0;

    struct Tail
    {
      uint64_t at = 0;
      std::vector<uint8_t> now, before;
    } tail;

    auto keep_tail = [&]()
    {
      if (tail.now.empty())
        return;

      t.current->write(tail.at, tail.now.data(), tail.now.size());
      if (t.previous && !t.previous->write(tail.at, tail.before.data(), tail.before.size()))
        t.previous.reset();
      tail.now.clear();
    };

    for (Range &r : t.ranges)
    {
      keep_tail();

      for (uint64_t slot = 0; slot < r.slots; slot += slots)
      {
        const size_t count = (size_t)std::min<uint64_t>(slots, r.slots - slot);
        progress.reach(r.first_slot + slot);

        if (stopped(c, (uint32_t)t.pid) || !r.any(slot, slot + count))
        {
          for (uint64_t i = slot / 64; i <= (slot + count - 1) / 64; i++)
            left += std::popcount(r.bits[i]);
          keep_tail();
          continue;
        }

        const uint64_t offset = slot * t.step;
        const size_t have = (size_t)std::min<uint64_t>(slots * t.step + t.length - 1, r.length - offset);
        read_padded(t.pid, r.address + offset, now.data(), have);
        t.current->read(r.store_at + offset, before.data(), have);

        std::vector<uint64_t> kept(count / 64 + 1);
        compare_block(s, now.data(), needs_previous(s.compare) ? before.data() : nullptr, count, t.step, t.step,
                      [&](size_t i)
                      { kept[i / 64] |= 1ull << (i % 64); return true; });

        for (size_t i = 0; i * 64 < count; i++)
          left += std::popcount(r.bits[slot / 64 + i] &= kept[i]);

        const size_t own = std::min(have, slots * t.step);
        if (t.previous && !t.previous->write(r.store_at + offset, before.data(), own))
          t.previous.reset();
        t.current->write(r.store_at + offset, now.data(), own);

        tail.at = r.store_at + offset + own;
        tail.now.assign(now.begin() + own, now.begin() + have);
        tail.before.assign(before.begin() + own, before.begin() + have);
      }
    }

    keep_tail();
    t.count = left;
    progress.finish();
  }

  void narrow_list(Client &c, Turbo &t, const Spec &s)
  {
    std::vector<uint8_t> buf;
    size_t kept = 0;
    const size_t count = t.addresses.size();

    for (size_t i = 0; i < count;)
    {
      const uint64_t base = t.addresses[i];
      size_t stop = i + 1;

      while (stop < count && t.addresses[stop] >= base && t.addresses[stop] - t.addresses[stop - 1] < WINDOW / 4 &&
             t.addresses[stop] - base + t.length <= BLOCK)
        stop++;

      const bool skip = stopped(c, (uint32_t)t.pid);
      buf.resize((size_t)(t.addresses[stop - 1] - base) + t.length);
      if (!skip)
        read_padded(t.pid, base, buf.data(), buf.size());

      for (; i < stop; i++)
      {
        const uint8_t *before = t.values.data() + i * t.length;
        const uint8_t *now = skip ? before : buf.data() + (t.addresses[i] - base);
        bool keep = skip;

        if (!skip)
          compare_block(s, now, needs_previous(s.compare) ? before : nullptr, 1, t.length, t.length,
                        [&](size_t)
                        { return keep = true; });

        if (!keep)
          continue;

        t.addresses[kept] = t.addresses[i];
        memmove(t.earlier.data() + kept * t.length, before, t.length);
        memmove(t.values.data() + kept * t.length, now, t.length);
        kept++;
      }
    }

    t.addresses.resize(kept);
    t.values.resize(kept * t.length);
    t.earlier.resize(kept * t.length);
    t.count = kept;
    c.put(END_OF_LIST);
  }

  void count(Client &c)
  {
    uint32_t pid, value_length, flags;
    uint64_t base;
    Spec s;

    if (!c.need(pid, base, s.type, s.compare, value_length, flags))
      return;

    if (!(flags & ON_SERVER))
      return count_candidates(c, flags);

    begin(pid);
    const std::shared_ptr<Turbo> t = session_of(c);
    if (!t || t->pid != (pid_t)pid || !prepare(c, s, value_length, true))
      return !t || t->pid != (pid_t)pid ? c.reply(NO_DATA) : void();

    float_policy(s, flags);
    c.reply(DONE);

    if (s.length != t->length)
      c.put(END_OF_LIST);
    else if (t->snapshot)
      narrow_snapshot(c, *t, s);
    else
      narrow_list(c, *t, s);

    c.put(t->count);
    c.reply(DONE);
  }

  template <typename F>
  void each_survivor(const Turbo &t, uint64_t skip, F &&f)
  {
    if (!t.snapshot)
    {
      for (uint64_t i = skip; i < t.addresses.size(); i++)
        if (!f(t.addresses[i], i))
          return;
      return;
    }

    for (const Range &r : t.ranges)
      for (uint64_t i = 0; i < r.bits.size(); i++)
      {
        const uint64_t here = std::popcount(r.bits[i]);
        if (skip >= here)
        {
          skip -= here;
          continue;
        }

        for (uint64_t word = r.bits[i]; word; word &= word - 1)
        {
          if (skip)
          {
            skip--;
            continue;
          }

          const uint64_t offset = (i * 64 + std::countr_zero(word)) * t.step;
          if (!f(r.address + offset, r.store_at + offset))
            return;
        }
      }
  }

  void get(Client &c)
  {
    uint32_t from, wanted, flags;
    if (!c.need(from, wanted, flags))
      return;

    const std::shared_ptr<Turbo> t = session_of(c);
    if (!t)
      return c.reply(NO_DATA);

    uint32_t left = (uint32_t)std::min<uint64_t>(wanted & ~THREE_VALUES, from < t->count ? t->count - from : 0);
    c.reply(DONE);
    c.put(left | (t->first ? THREE_VALUES : 0u));

    Window current, previous, first;
    current.store = t->current.get();
    previous.store = t->previous ? t->previous.get() : t->current.get();
    first.store = t->first.get();

    std::vector<uint8_t> out;
    auto append = [&](const void *data, size_t len)
    {
      const uint8_t *at = static_cast<const uint8_t *>(data);
      out.insert(out.end(), at, at + len);
    };

    if (left)
      each_survivor(*t, from, [&](uint64_t address, uint64_t at)
                    {
                      append(&address, sizeof(address));

                      if (t->snapshot)
                      {
                        append(current.at(at, t->length), t->length);
                        append(previous.at(at, t->length), t->length);
                        if (t->first)
                          append(first.at(at, t->length), t->length);
                      }
                      else
                      {
                        append(t->values.data() + at * t->length, t->length);
                        append(t->earlier.data() + at * t->length, t->length);
                      }

                      if (out.size() >= BLOCK)
                      {
                        c.send(out.data(), out.size());
                        out.clear();
                      }

                      return --left > 0 && c.alive;
                    });

    c.send(out.data(), out.size());
    c.reply(DONE);
  }

  void configure(Client &c)
  {
    uint32_t memory, length;
    if (!c.need(memory, length))
      return;
    if (length > MAX_PATH_LENGTH)
      return c.reply(NO_DATA);

    const std::vector<uint8_t> path = c.receive_bytes(length);
    if (!c.alive)
      return;

    {
      std::lock_guard<std::mutex> lock(g_lock);
      g_memory_mb = memory ? memory : DEFAULT_MEMORY_MB;
      g_spill_dir = path.empty() ? std::string(DATA_DIR) : std::string(path.begin(), path.end());
    }

    c.reply(DONE);
  }

  void regions(Client &c)
  {
    constexpr uint32_t DEFAULT_REGIONS = 1024, MAX_REGIONS = 8192;
    constexpr uint32_t DEFAULT_PROBE = 0x10000, MAX_PROBE = 0x100000;

    struct __attribute__((packed)) Region
    {
      uint64_t start, end;
      uint32_t prot, flags, speed, reserved;
    };

    static_assert(sizeof(Region) == 32);

    uint32_t pid, most, probe, reserved;
    if (!c.need(pid, most, probe, reserved))
      return;

    most = std::min(most ? most : DEFAULT_REGIONS, MAX_REGIONS);
    probe = std::min(probe ? probe : DEFAULT_PROBE, MAX_PROBE);

    std::vector<uint8_t> buf(probe);
    std::vector<Region> found;

    for (const proc_vm_map_entry &m : get_vm_maps((pid_t)pid).entries)
    {
      if (!(m.prot & PROT_READ) || found.size() >= most)
        continue;

      Region r = {m.start, m.end, m.prot, 0, 0, 0};
      const size_t len = (size_t)std::min<uint64_t>(probe, m.end - m.start);

      struct timespec from, to;
      clock_gettime(CLOCK_MONOTONIC, &from);
      const size_t got = proc_read_checked((pid_t)pid, m.start, buf.data(), len, false);
      clock_gettime(CLOCK_MONOTONIC, &to);

      const uint64_t ns = (uint64_t)(to.tv_sec - from.tv_sec) * 1000000000ull + (uint64_t)(to.tv_nsec - from.tv_nsec);
      r.speed = (uint32_t)(got * 1000ull / std::max<uint64_t>(ns, 1));
      r.flags = kmem::uncached((pid_t)pid, m.start) ? 1 : 0;
      found.push_back(r);
    }

    c.reply(DONE);
    c.put((uint32_t)found.size());
    c.send(found.data(), found.size() * sizeof(Region));
    c.reply(DONE);
  }

  void cancel(Client &c)
  {
    uint32_t pid;
    if (!c.need(pid))
      return;
    if (!pid)
      return c.reply(NO_DATA);

    g_cancelled = pid;
    c.reply(DONE);
  }

  void capabilities(Client &c)
  {
    c.reply(DONE);
    c.put(VERSION);
    c.put((uint32_t)(SIMD_COMPARE | SERVER_RESIDENT | SNAPSHOT | SNAPSHOT_SEGMENTS | SNAPSHOT_CONFIG |
                     SNAPSHOT_FIRST | SNAPSHOT_PREVIOUS | FLOAT_POLICY));
    c.put((uint32_t)1);
    c.put((uint32_t)0);
  }
}

namespace ps4debug
{
  void end_turbo(const Client &c) { keep_session(c, nullptr); }

  bool turbo_command(Client &c, uint32_t command)
  {
    switch (command)
    {
    case 0xBDAACC10: return capabilities(c), true;
    case 0xBDAACC11: return start(c), true;
    case 0xBDAACC12: return count(c), true;
    case 0xBDAACC13: return get(c), true;
    case 0xBDAACC14: return end_turbo(c), c.reply(DONE), true;
    case 0xBDAACC15: return configure(c), true;
    case 0xBDAACC16: return regions(c), true;
    case 0xBDAACC17: return cancel(c), true;
    }

    return false;
  }
}
