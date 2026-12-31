#pragma once

#include <cstddef>
#include <string_view>

constexpr unsigned short WEB_PORT = 80;

namespace web
{
  struct asset
  {
    const char *path;
    const char *content_type;
    const char *etag;
    const unsigned char *data;
    size_t size;
    const unsigned char *gz;
    size_t gz_size;
  };

  extern const asset assets[];
  extern const size_t asset_count;
  extern const char *const ui_version;

  const asset *find(std::string_view path);

  void prepare_own_copy();
  void serve_request();
}
