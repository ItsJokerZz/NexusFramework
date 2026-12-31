#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct Relocated
{
  size_t taken = 0;
  std::vector<uint8_t> code;
  size_t rewritten = 0;
  std::string error;
};

bool relocate_instructions(const uint8_t *code, size_t available, uint64_t from,
                           size_t minimum, Relocated &out);

void append_abs_jump(std::vector<uint8_t> &out, uint64_t target);
