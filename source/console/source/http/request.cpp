#include "headers.hpp"

namespace
{
  using Pairs = std::vector<std::pair<std::string, std::string>>;

  pthread_key_t request_key;
  pthread_once_t request_key_once = PTHREAD_ONCE_INIT;

  void destroy_request(void *ctx) { delete static_cast<requestContext *>(ctx); }

  void create_request_key() { pthread_key_create(&request_key, destroy_request); }

  bool equals_ci(std::string_view a, std::string_view b)
  {
    if (a.size() != b.size())
      return false;

    for (size_t i = 0; i < a.size(); i++)
      if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i]))
        return false;

    return true;
  }

  bool contains_ci(std::string_view haystack, std::string_view needle)
  {
    for (size_t i = 0; i + needle.size() <= haystack.size(); i++)
      if (equals_ci(haystack.substr(i, needle.size()), needle))
        return true;

    return false;
  }

  std::string_view trim(std::string_view text)
  {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
      text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
      text.remove_suffix(1);
    return text;
  }

  void split_pairs(std::string_view text, Pairs &out)
  {
    while (!text.empty())
    {
      const size_t amp = text.find('&');
      const std::string_view pair = text.substr(0, amp);

      if (!pair.empty())
      {
        const size_t eq = pair.find('=');
        out.emplace_back(decode_url(pair.substr(0, eq), false),
                         eq == std::string_view::npos
                             ? std::string()
                             : std::string(pair.substr(eq + 1)));
      }

      if (amp == std::string_view::npos)
        break;
      text.remove_prefix(amp + 1);
    }
  }

  const std::string *raw_value(const Pairs &pairs, std::string_view key)
  {
    for (const auto &kv : pairs)
      if (kv.first == key)
        return &kv.second;

    return nullptr;
  }

  const nlohmann::json *json_lookup(const nlohmann::json &root,
                                    std::string_view key)
  {
    const nlohmann::json *current = &root;

    while (true)
    {
      const size_t dot = key.find('.');
      const std::string part(key.substr(0, dot));

      if (current->is_object())
      {
        auto it = current->find(part);
        if (it == current->end())
          return nullptr;
        current = &*it;
      }
      else if (current->is_array())
      {
        if (part.empty() ||
            !std::all_of(part.begin(), part.end(),
                         [](char c) { return c >= '0' && c <= '9'; }))
          return nullptr;

        const size_t index = std::strtoul(part.c_str(), nullptr, 10);
        if (index >= current->size())
          return nullptr;
        current = &(*current)[index];
      }
      else
        return nullptr;

      if (dot == std::string_view::npos)
        return current;

      key.remove_prefix(dot + 1);
    }
  }

  std::string json_text(const nlohmann::json &v)
  {
    if (v.is_string())
      return v.get<std::string>();
    if (v.is_boolean())
      return v.get<bool>() ? "true" : "false";
    if (v.is_number_unsigned())
      return std::to_string(v.get<uint64_t>());
    if (v.is_number_integer())
      return std::to_string(v.get<int64_t>());
    if (v.is_number_float())
      return std::to_string(v.get<double>());
    if (v.is_null())
      return "";
    return v.dump();
  }

  bool lookup(std::string_view key, bool plus_as_space, std::string &out)
  {
    const requestContext &ctx = req();

    for (const Pairs *pairs : {&ctx.query, &ctx.form})
      if (const std::string *raw = raw_value(*pairs, key))
      {
        out = decode_url(*raw, plus_as_space);
        return true;
      }

    if (ctx.body.is_object() || ctx.body.is_array())
      if (const nlohmann::json *v = json_lookup(ctx.body, key))
      {
        out = json_text(*v);
        return !v->is_null();
      }

    return false;
  }

  size_t utf8_sequence(const unsigned char *s, size_t left)
  {
    const unsigned char c = s[0];
    size_t n = 0;
    unsigned char lo = 0x80, hi = 0xBF;

    if (c >= 0xC2 && c <= 0xDF)
      n = 2;
    else if (c >= 0xE0 && c <= 0xEF)
    {
      n = 3;
      if (c == 0xE0)
        lo = 0xA0;
      if (c == 0xED)
        hi = 0x9F;
    }
    else if (c >= 0xF0 && c <= 0xF4)
    {
      n = 4;
      if (c == 0xF0)
        lo = 0x90;
      if (c == 0xF4)
        hi = 0x8F;
    }

    if (!n || n > left || s[1] < lo || s[1] > hi)
      return 0;

    for (size_t k = 2; k < n; k++)
      if ((s[k] & 0xC0) != 0x80)
        return 0;

    return n;
  }
}

requestContext &req()
{
  pthread_once(&request_key_once, create_request_key);

  auto *ctx = static_cast<requestContext *>(pthread_getspecific(request_key));

  if (!ctx)
  {
    ctx = new requestContext();
    pthread_setspecific(request_key, ctx);
  }

  return *ctx;
}

std::string_view requestContext::head() const
{
  const std::string_view all = buffer;
  return body_offset == std::string::npos ? all : all.substr(0, body_offset - 4);
}

void requestContext::reset()
{
  body_offset = std::string::npos;
  is_library = false;
  binary_body = false;
  download_started = false;
  method.clear();
  path.clear();
  query.clear();
  form.clear();
  body = nullptr;
}

std::string_view raw_body()
{
  const requestContext &ctx = req();

  if (ctx.body_offset == std::string::npos)
    return {};

  return std::string_view(ctx.buffer).substr(ctx.body_offset);
}

bool find_header(std::string_view head, std::string_view name,
                 std::string_view &value)
{
  size_t pos = head.find("\r\n");

  while (pos != std::string_view::npos)
  {
    pos += 2;
    const size_t end = head.find("\r\n", pos);
    const std::string_view line = head.substr(pos, end == std::string_view::npos
                                                       ? std::string_view::npos
                                                       : end - pos);

    if (line.size() > name.size() && line[name.size()] == ':' &&
        equals_ci(line.substr(0, name.size()), name))
    {
      value = trim(line.substr(name.size() + 1));
      return true;
    }

    pos = end;
  }

  return false;
}

bool parse_request(requestContext &ctx)
{
  ctx.reset();

  const std::string_view buf = ctx.buffer;

  const size_t header_end = buf.find("\r\n\r\n");
  if (header_end != std::string_view::npos)
    ctx.body_offset = header_end + 4;

  const std::string_view line = buf.substr(0, buf.find("\r\n"));

  const size_t space = line.find(' ');
  if (space == std::string_view::npos || space == 0)
    return false;

  for (char c : line.substr(0, space))
    ctx.method += (char)std::toupper((unsigned char)c);

  std::string_view target = line.substr(space + 1);

  const size_t version = target.rfind(" HTTP/");
  if (version != std::string_view::npos)
    target = target.substr(0, version);

  target = target.substr(0, target.find('#'));

  const size_t query = target.find('?');
  ctx.path = decode_url(target.substr(0, query), false);

  if (query != std::string_view::npos)
    split_pairs(target.substr(query + 1), ctx.query);

  if (ctx.path.empty() || ctx.path[0] != '/')
    ctx.path.insert(ctx.path.begin(), '/');

  if (ctx.path.size() > 1 && ctx.path.back() == '/')
    ctx.path.pop_back();

  const std::string_view head = ctx.head();
  std::string_view value;

  const std::string *library = raw_value(ctx.query, "library");
  ctx.is_library = find_header(head, "x-nexus-library", value) ||
                   (library && *library == "1");

  ctx.binary_body = find_header(head, "content-type", value) &&
                    contains_ci(value, "application/octet-stream");

  if (ctx.binary_body)
    return true;

  std::string_view body = ctx.body_offset == std::string_view::npos
                              ? std::string_view()
                              : buf.substr(ctx.body_offset);

  while (!body.empty() && std::isspace((unsigned char)body.front()))
    body.remove_prefix(1);

  if (body.empty())
    return true;

  if (body.front() == '{' || body.front() == '[')
  {
    ctx.body = nlohmann::json::parse(body.begin(), body.end(), nullptr, false);
    if (ctx.body.is_discarded())
      ctx.body = nullptr;
  }
  else
    split_pairs(body, ctx.form);

  return true;
}

std::string decode_url(std::string_view url, bool plus_as_space)
{
  auto hex = [](char c) -> int
  {
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
  };

  std::string decoded;
  decoded.reserve(url.size());

  for (size_t i = 0; i < url.size(); ++i)
  {
    if (url[i] == '%' && i + 2 < url.size() && hex(url[i + 1]) >= 0 &&
        hex(url[i + 2]) >= 0)
    {
      decoded += (char)((hex(url[i + 1]) << 4) | hex(url[i + 2]));
      i += 2;
    }
    else if (url[i] == '+' && plus_as_space)
      decoded += ' ';
    else
      decoded += url[i];
  }

  return decoded;
}

bool has_param(std::string_view key)
{
  std::string value;
  return lookup(key, false, value) && !value.empty();
}

std::string param(std::string_view key)
{
  std::string value;
  lookup(key, false, value);
  return value;
}

std::string param_text(std::string_view key)
{
  std::string value;
  lookup(key, true, value);
  return value;
}

bool parse_u64(const std::string &text, uint64_t &out, int base)
{
  const char *begin = text.c_str();
  while (*begin == ' ')
    begin++;

  if (*begin == '-' || *begin == '\0')
    return false;

  if (base == 0 && begin[0] == '0' && begin[1] >= '0' && begin[1] <= '9')
    base = 10;

  errno = 0;
  char *end = nullptr;
  const unsigned long long value = strtoull(begin, &end, base);

  if (errno || end == begin)
    return false;

  while (*end == ' ')
    end++;

  if (*end != '\0')
    return false;

  out = value;
  return true;
}

bool param_u64(std::string_view key, uint64_t &out, int base)
{
  return parse_u64(param(key), out, base);
}

bool param_number(std::string_view key, uint64_t &out, int base)
{
  std::string text;
  if (!lookup(key, false, text) || text.empty())
    return false;

  int radix = base;
  if (radix == 0)
  {
    const size_t at = text.find_first_not_of(' ');
    const bool hex = at != std::string::npos && at + 1 < text.size() &&
                     text[at] == '0' && (text[at + 1] == 'x' || text[at + 1] == 'X');
    radix = hex ? 16 : 10;
  }

  uint64_t value = 0;
  if (!parse_u64(text, value, radix))
    throw request_error(INVALID_ARGS,
                        std::string(key) +
                            (base == 16 ? "= must be a hex number (0x1A2B or 1A2B)"
                                        : "= must be a number (decimal, or hex with 0x)") +
                            ", got \"" + text.substr(0, 32) + "\"");

  out = value;
  return true;
}

uint64_t need_number(std::string_view key, int base)
{
  uint64_t value = 0;
  if (!param_number(key, value, base))
    throw request_error(INVALID_ARGS, std::string(key) + "= is required");
  return value;
}

bool param_i64(std::string_view key, int64_t &out)
{
  const std::string text = param(key);
  if (text.empty())
    return false;

  errno = 0;
  char *end = nullptr;
  const long long value = strtoll(text.c_str(), &end, 0);

  if (errno || end == text.c_str() || *end != '\0')
    return false;

  out = value;
  return true;
}

bool param_signed(std::string_view key, int64_t &out)
{
  std::string text;
  if (!lookup(key, false, text) || text.empty())
    return false;

  std::string_view digits = text;
  while (!digits.empty() && digits.front() == ' ')
    digits.remove_prefix(1);
  const bool negative = !digits.empty() && digits.front() == '-';
  if (negative)
    digits.remove_prefix(1);

  const bool hex = digits.size() > 1 && digits[0] == '0' &&
                   (digits[1] == 'x' || digits[1] == 'X');

  uint64_t magnitude = 0;
  if (digits.empty() || digits.front() == '-' ||
      !parse_u64(std::string(digits), magnitude, hex ? 16 : 10) ||
      magnitude > (negative ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX))
    throw request_error(INVALID_ARGS, std::string(key) +
                                          "= must be a whole number (decimal, or hex with 0x), "
                                          "got \"" + text.substr(0, 32) + "\"");

  out = negative ? (int64_t)(0 - magnitude) : (int64_t)magnitude;
  return true;
}

bool param_bool(std::string_view key, bool fallback)
{
  const std::string text = to_lower(param(key));

  if (text.empty())
    return fallback;

  return text == "1" || text == "true" || text == "yes" || text == "on";
}

std::string printable(const char *text, size_t max_len)
{
  std::string out;
  const auto *s = reinterpret_cast<const unsigned char *>(text);

  for (size_t i = 0; i < max_len && s[i];)
  {
    const unsigned char c = s[i];

    if (c >= 0x20 && c < 0x7F)
    {
      out += (char)c;
      i++;
      continue;
    }

    size_t left = 0;
    while (i + left < max_len && s[i + left] && left < 4)
      left++;

    const size_t n = utf8_sequence(s + i, left);
    if (n)
    {
      out.append(text + i, n);
      i += n;
    }
    else
    {
      out += '?';
      i++;
    }
  }

  return out;
}
