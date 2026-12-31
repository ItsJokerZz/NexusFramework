#pragma once

using http_length = std::function<void(uint64_t total)>;
using http_body = std::function<void(const uint8_t *data, size_t len)>;

std::string http_final_url(const std::string &url);

void http_get(const std::string &url, const http_length &on_length, const http_body &on_body);
