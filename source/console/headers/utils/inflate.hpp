#pragma once

using inflate_input = std::function<size_t(uint8_t *data, size_t len)>;
using inflate_output = std::function<bool(const uint8_t *data, size_t len)>;

bool inflate(const inflate_input &input, const inflate_output &output);
