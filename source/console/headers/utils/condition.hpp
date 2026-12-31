#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

constexpr size_t MAX_CONDITION = 256;

struct condition_source
{
  std::function<bool(const std::string &name, uint64_t &value)> name;
  std::function<bool(uint64_t address, void *out, size_t size)> memory;
};

struct condition_result
{
  uint64_t value = 0;
  bool readable = true;
  std::string error;
};

condition_result evaluate_condition(std::string_view text, const condition_source &source);
