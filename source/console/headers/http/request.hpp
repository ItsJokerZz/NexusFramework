#pragma once

struct requestContext
{
  int client = -1;
  struct sockaddr_in client_addr = {};
  socklen_t client_addr_len = sizeof(struct sockaddr_in);

  std::string buffer;
  size_t body_offset = std::string::npos;

  int64_t declared_length = -1;

  bool is_library = false;

  bool binary_body = false;

  bool download_started = false;

  nlohmann::json *capture = nullptr;

  std::string method;
  std::string path;

  std::vector<std::pair<std::string, std::string>> query;
  std::vector<std::pair<std::string, std::string>> form;

  nlohmann::json body;

  std::string_view head() const;

  void reset();
};

requestContext &req();

bool parse_request(requestContext &ctx);

bool find_header(std::string_view head, std::string_view name,
                 std::string_view &value);

std::string decode_url(std::string_view url, bool plus_as_space = true);

std::string_view raw_body();

bool has_param(std::string_view key);

std::string param(std::string_view key);

std::string param_text(std::string_view key);

bool param_u64(std::string_view key, uint64_t &out, int base = 0);
bool param_i64(std::string_view key, int64_t &out);
bool param_bool(std::string_view key, bool fallback);

bool parse_u64(const std::string &text, uint64_t &out, int base = 0);

bool param_number(std::string_view key, uint64_t &out, int base = 0);
uint64_t need_number(std::string_view key, int base = 0);

bool param_signed(std::string_view key, int64_t &out);

std::string printable(const char *text, size_t max_len);
