#pragma once

uint32_t crc32(uint32_t crc, const uint8_t *data, size_t len);

class Md5
{
public:
  void add(const uint8_t *data, size_t len);
  std::string finish();

private:
  void block(const uint8_t *data);

  uint32_t state[4] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476};
  uint8_t pending[64];
  uint64_t length = 0;
};

class Sha256
{
public:
  void add(const uint8_t *data, size_t len);
  std::string finish();

private:
  void block(const uint8_t *data);

  uint32_t state[8] = {0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
                       0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19};
  uint8_t pending[64];
  uint64_t length = 0;
};
