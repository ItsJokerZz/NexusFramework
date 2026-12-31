#include "headers.hpp"

#include <array>
#include <bit>
#include <cmath>

namespace
{
  constexpr size_t BLOCK = 64;

  template <typename F>
  void feed(uint8_t *pending, uint64_t &length, const uint8_t *data, size_t len, F &&block)
  {
    size_t held = length % BLOCK;
    length += len;

    if (held)
    {
      const size_t take = std::min(len, BLOCK - held);
      memcpy(pending + held, data, take);
      data += take;
      len -= take;
      held += take;

      if (held < BLOCK)
        return;
      block(pending);
    }

    for (; len >= BLOCK; data += BLOCK, len -= BLOCK)
      block(data);

    memcpy(pending, data, len);
  }

  template <typename Digest>
  void pad(Digest &digest, uint64_t length, bool big_endian)
  {
    uint8_t tail[BLOCK + 8] = {0x80};
    const size_t zeros = (BLOCK + 56 - (length + 1) % BLOCK) % BLOCK;
    uint64_t bits = length * 8;
    if (big_endian)
      bits = __builtin_bswap64(bits);

    memcpy(tail + 1 + zeros, &bits, sizeof(bits));
    digest.add(tail, 1 + zeros + sizeof(bits));
  }

  std::string hex(const uint32_t *words, size_t count)
  {
    std::string text;
    char part[9];

    for (size_t i = 0; i < count; i++)
    {
      snprintf(part, sizeof(part), "%08" PRIx32, words[i]);
      text += part;
    }
    return text;
  }

  std::array<uint32_t, 256> make_crc_table()
  {
    std::array<uint32_t, 256> table;
    for (uint32_t i = 0; i < table.size(); i++)
    {
      uint32_t value = i;
      for (int bit = 0; bit < 8; bit++)
        value = value & 1 ? 0xEDB88320u ^ value >> 1 : value >> 1;
      table[i] = value;
    }
    return table;
  }

  std::array<uint32_t, 64> make_sines()
  {
    std::array<uint32_t, 64> table;
    for (size_t i = 0; i < table.size(); i++)
      table[i] = (uint32_t)(uint64_t)std::floor(std::fabs(std::sin((double)(i + 1))) * 4294967296.0);
    return table;
  }
}

uint32_t crc32(uint32_t crc, const uint8_t *data, size_t len)
{
  static const std::array<uint32_t, 256> table = make_crc_table();

  crc = ~crc;
  for (size_t i = 0; i < len; i++)
    crc = table[(crc ^ data[i]) & 0xFF] ^ crc >> 8;
  return ~crc;
}

void Md5::add(const uint8_t *data, size_t len)
{
  feed(pending, length, data, len, [this](const uint8_t *at)
       { block(at); });
}

void Md5::block(const uint8_t *data)
{
  static const std::array<uint32_t, 64> sines = make_sines();
  static constexpr int SHIFTS[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};

  uint32_t words[16];
  memcpy(words, data, sizeof(words));

  uint32_t a = state[0], b = state[1], c = state[2], d = state[3];

  for (unsigned i = 0; i < 64; i++)
  {
    uint32_t mix;
    unsigned at;

    switch (i / 16)
    {
    case 0: mix = (b & c) | (~b & d), at = i; break;
    case 1: mix = (d & b) | (~d & c), at = (5 * i + 1) % 16; break;
    case 2: mix = b ^ c ^ d, at = (3 * i + 5) % 16; break;
    default: mix = c ^ (b | ~d), at = (7 * i) % 16; break;
    }

    const uint32_t next = b + std::rotl(a + mix + sines[i] + words[at], SHIFTS[i / 16][i % 4]);
    a = d;
    d = c;
    c = b;
    b = next;
  }

  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
}

std::string Md5::finish()
{
  pad(*this, length, false);
  for (uint32_t &word : state)
    word = __builtin_bswap32(word);
  return hex(state, 4);
}

void Sha256::add(const uint8_t *data, size_t len)
{
  feed(pending, length, data, len, [this](const uint8_t *at)
       { block(at); });
}

void Sha256::block(const uint8_t *data)
{
  static constexpr uint32_t ROUND[64] = {
      0x428A2F98, 0x71374491, 0xB5C0FBCF, 0xE9B5DBA5, 0x3956C25B, 0x59F111F1, 0x923F82A4, 0xAB1C5ED5,
      0xD807AA98, 0x12835B01, 0x243185BE, 0x550C7DC3, 0x72BE5D74, 0x80DEB1FE, 0x9BDC06A7, 0xC19BF174,
      0xE49B69C1, 0xEFBE4786, 0x0FC19DC6, 0x240CA1CC, 0x2DE92C6F, 0x4A7484AA, 0x5CB0A9DC, 0x76F988DA,
      0x983E5152, 0xA831C66D, 0xB00327C8, 0xBF597FC7, 0xC6E00BF3, 0xD5A79147, 0x06CA6351, 0x14292967,
      0x27B70A85, 0x2E1B2138, 0x4D2C6DFC, 0x53380D13, 0x650A7354, 0x766A0ABB, 0x81C2C92E, 0x92722C85,
      0xA2BFE8A1, 0xA81A664B, 0xC24B8B70, 0xC76C51A3, 0xD192E819, 0xD6990624, 0xF40E3585, 0x106AA070,
      0x19A4C116, 0x1E376C08, 0x2748774C, 0x34B0BCB5, 0x391C0CB3, 0x4ED8AA4A, 0x5B9CCA4F, 0x682E6FF3,
      0x748F82EE, 0x78A5636F, 0x84C87814, 0x8CC70208, 0x90BEFFFA, 0xA4506CEB, 0xBEF9A3F7, 0xC67178F2};

  uint32_t w[64];
  memcpy(w, data, BLOCK);
  for (int i = 0; i < 16; i++)
    w[i] = __builtin_bswap32(w[i]);

  for (int i = 16; i < 64; i++)
    w[i] = w[i - 16] + (std::rotr(w[i - 15], 7) ^ std::rotr(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] +
           (std::rotr(w[i - 2], 17) ^ std::rotr(w[i - 2], 19) ^ w[i - 2] >> 10);

  uint32_t v[8];
  memcpy(v, state, sizeof(v));

  for (int i = 0; i < 64; i++)
  {
    const uint32_t one = v[7] + (std::rotr(v[4], 6) ^ std::rotr(v[4], 11) ^ std::rotr(v[4], 25)) +
                         ((v[4] & v[5]) ^ (~v[4] & v[6])) + ROUND[i] + w[i];
    const uint32_t two = (std::rotr(v[0], 2) ^ std::rotr(v[0], 13) ^ std::rotr(v[0], 22)) +
                         ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));

    memmove(v + 1, v, 7 * sizeof(uint32_t));
    v[4] += one;
    v[0] = one + two;
  }

  for (int i = 0; i < 8; i++)
    state[i] += v[i];
}

std::string Sha256::finish()
{
  pad(*this, length, true);
  return hex(state, 8);
}
