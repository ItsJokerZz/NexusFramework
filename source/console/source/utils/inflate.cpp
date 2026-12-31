#include "headers.hpp"

#include <array>

namespace
{
  constexpr size_t INPUT = 0x10000;
  constexpr size_t WINDOW = 0x8000;
  constexpr size_t OUTPUT = 0x40000;
  constexpr unsigned MAX_BITS = 15;
  constexpr unsigned FAST_BITS = 10;

  struct bad_data
  {
  };

  struct Codes
  {
    std::array<uint16_t, 1 << FAST_BITS> fast;
    std::array<uint16_t, MAX_BITS + 2> count;
    std::array<uint16_t, 320> symbols;

    void build(const uint8_t *lengths, size_t total)
    {
      count.fill(0);
      fast.fill(0);
      for (size_t i = 0; i < total; i++)
        count[lengths[i]]++;
      count[0] = 0;

      int left = 1;
      for (unsigned bits = 1; bits <= MAX_BITS; bits++)
        if ((left = left * 2 - count[bits]) < 0)
          throw bad_data{};

      std::array<uint16_t, MAX_BITS + 2> next = {}, code = {};
      for (unsigned bits = 1; bits <= MAX_BITS; bits++)
      {
        next[bits + 1] = next[bits] + count[bits];
        code[bits + 1] = (uint16_t)((code[bits] + count[bits]) << 1);
      }

      for (size_t i = 0; i < total; i++)
      {
        const unsigned bits = lengths[i];
        if (!bits)
          continue;

        symbols[next[bits]++] = (uint16_t)i;
        const unsigned value = code[bits]++;
        if (bits > FAST_BITS)
          continue;

        unsigned reversed = 0;
        for (unsigned bit = 0; bit < bits; bit++)
          reversed |= (value >> bit & 1) << (bits - 1 - bit);
        for (unsigned at = reversed; at < fast.size(); at += 1u << bits)
          fast[at] = (uint16_t)(i << 4 | bits);
      }
    }
  };

  struct Stream
  {
    const inflate_input &input;
    const inflate_output &output;

    std::vector<uint8_t> in = std::vector<uint8_t>(INPUT);
    std::vector<uint8_t> out = std::vector<uint8_t>(WINDOW + OUTPUT);
    size_t in_at = 0, in_end = 0;
    size_t out_at = WINDOW;
    uint64_t written = 0;
    uint64_t held = 0;
    unsigned bits = 0;

    bool fill(unsigned need)
    {
      while (bits < need)
      {
        if (in_at == in_end)
        {
          in_end = input(in.data(), in.size());
          in_at = 0;
          if (!in_end)
            return false;
        }
        held |= (uint64_t)in[in_at++] << bits;
        bits += 8;
      }
      return true;
    }

    unsigned take(unsigned count)
    {
      if (!fill(count))
        throw bad_data{};

      const unsigned value = (unsigned)(held & ((1ull << count) - 1));
      held >>= count;
      bits -= count;
      return value;
    }

    unsigned symbol(const Codes &codes)
    {
      fill(MAX_BITS);

      if (const uint16_t entry = codes.fast[held & (codes.fast.size() - 1)]; entry && (entry & 15u) <= bits)
      {
        held >>= entry & 15;
        bits -= entry & 15;
        return entry >> 4;
      }

      int code = 0, first = 0, index = 0;
      for (unsigned length = 1; length <= MAX_BITS && length <= bits; length++)
      {
        code |= (int)(held >> (length - 1) & 1);
        const int count = codes.count[length];
        if (code - count < first)
        {
          held >>= length;
          bits -= length;
          return codes.symbols[(size_t)(index + code - first)];
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
      }
      throw bad_data{};
    }

    void flush()
    {
      const size_t len = out_at - WINDOW;
      if (len && !output(out.data() + WINDOW, len))
        throw bad_data{};

      written += len;
      memmove(out.data(), out.data() + len, WINDOW);
      out_at = WINDOW;
    }

    void put(uint8_t value)
    {
      if (out_at == out.size())
        flush();
      out[out_at++] = value;
    }

    void repeat(size_t distance, size_t length)
    {
      if (distance > WINDOW || distance > written + out_at - WINDOW)
        throw bad_data{};

      while (length)
      {
        if (out_at == out.size())
          flush();

        const size_t run = std::min(length, out.size() - out_at);
        for (size_t i = 0; i < run; i++)
          out[out_at + i] = out[out_at + i - distance];
        out_at += run;
        length -= run;
      }
    }

    void stored()
    {
      held >>= bits % 8;
      bits -= bits % 8;

      const unsigned length = take(16);
      if (take(16) != (length ^ 0xFFFF))
        throw bad_data{};

      for (unsigned i = 0; i < length; i++)
        put((uint8_t)take(8));
    }

    void read_codes(Codes &literals, Codes &distances)
    {
      static constexpr uint8_t ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

      const unsigned literal_count = take(5) + 257, distance_count = take(5) + 1, order_count = take(4) + 4;
      if (literal_count > 286 || distance_count > 30)
        throw bad_data{};

      std::array<uint8_t, 320> lengths = {};
      for (unsigned i = 0; i < order_count; i++)
        lengths[ORDER[i]] = (uint8_t)take(3);
      literals.build(lengths.data(), 19);
      lengths.fill(0);

      for (unsigned i = 0; i < literal_count + distance_count;)
      {
        const unsigned code = symbol(literals);
        if (code < 16)
        {
          lengths[i++] = (uint8_t)code;
          continue;
        }

        if (code == 16 && !i)
          throw bad_data{};

        const uint8_t value = code == 16 ? lengths[i - 1] : 0;
        const unsigned count = code == 16 ? 3 + take(2) : code == 17 ? 3 + take(3) : 11 + take(7);
        if (i + count > literal_count + distance_count)
          throw bad_data{};

        std::fill_n(lengths.begin() + i, count, value);
        i += count;
      }

      if (!lengths[256])
        throw bad_data{};

      literals.build(lengths.data(), literal_count);
      distances.build(lengths.data() + literal_count, distance_count);
    }

    void compressed(const Codes &literals, const Codes &distances)
    {
      static constexpr uint16_t LENGTH[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
                                              31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
      static constexpr uint8_t LENGTH_BITS[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                  2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
      static constexpr uint16_t DISTANCE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25,
                                                33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                                1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};

      for (;;)
      {
        const unsigned code = symbol(literals);
        if (code < 256)
        {
          put((uint8_t)code);
          continue;
        }
        if (code == 256)
          return;
        if (code > 285)
          throw bad_data{};

        const size_t length = LENGTH[code - 257] + take(LENGTH_BITS[code - 257]);
        const unsigned from = symbol(distances);
        if (from > 29)
          throw bad_data{};

        repeat(DISTANCE[from] + take(from < 4 ? 0 : from / 2 - 1), length);
      }
    }

    void run()
    {
      auto literals = std::make_unique<Codes>(), distances = std::make_unique<Codes>();
      bool last = false;

      while (!last)
      {
        last = take(1);
        const unsigned kind = take(2);

        if (kind == 0)
          stored();
        else if (kind == 1)
        {
          std::array<uint8_t, 288> lengths;
          for (unsigned i = 0; i < lengths.size(); i++)
            lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
          literals->build(lengths.data(), lengths.size());
          lengths.fill(5);
          distances->build(lengths.data(), 30);
          compressed(*literals, *distances);
        }
        else if (kind == 2)
        {
          read_codes(*literals, *distances);
          compressed(*literals, *distances);
        }
        else
          throw bad_data{};
      }

      flush();
    }
  };
}

bool inflate(const inflate_input &input, const inflate_output &output)
{
  try
  {
    Stream{input, output}.run();
    return true;
  }
  catch (const bad_data &)
  {
    return false;
  }
}
