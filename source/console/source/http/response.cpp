#include "headers.hpp"

void close_client_socket()
{
  requestContext &ctx = req();
  const int fd = ctx.client;

  if (fd < 0)
    return;

  ctx.client = -1;

  shutdown(fd, SHUT_WR);

  constexpr long LINGER_DRAIN_US = 100'000;

  struct timeval linger_timeout = {0, LINGER_DRAIN_US};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &linger_timeout,
             sizeof(linger_timeout));

  char drain[512];
  for (int i = 0; i < 16; i++)
    if (recv(fd, drain, sizeof(drain), 0) <= 0)
      break;

  close(fd);
}

bool send_all(int fd, const char *data, size_t len)
{
  size_t sent = 0;

  while (sent < len)
  {
    const ssize_t n = send(fd, data + sent, len - sent, MSG_NOSIGNAL);

    if (n > 0)
      sent += (size_t)n;
    else if (n < 0 && errno == EINTR)
      continue;
    else
      return false;
  }

  return true;
}

namespace
{
  void finish(std::string_view head, const char *body, size_t body_len)
  {
    requestContext &ctx = req();
    const int fd = ctx.client;

    if (fd < 0)
      return;

    if (ctx.download_started)
    {
      log_message("[http] %s: a response after the download began; closing it short",
                  ctx.path.c_str());
      return close_client_socket();
    }

    if (send_all(fd, head.data(), head.size()) && body_len)
      send_all(fd, body, body_len);

    close_client_socket();
  }

  std::string header_safe(const std::string &text)
  {
    std::string out = text;

    for (char &c : out)
      if ((unsigned char)c < 0x20 || c == 0x7F || c == '"' || c == '\\')
        c = '_';

    return out;
  }

  std::string attachment_head(size_t length, const std::string &filename,
                              const char *content_type)
  {
    return std::string("HTTP/1.1 200 OK\r\n"
                       "Content-Type: ") +
           content_type +
           "\r\n"
           "Content-Disposition: attachment; filename=\"" +
           header_safe(filename) +
           "\"\r\n"
           "Content-Length: " +
           std::to_string(length) +
           "\r\n"
           "Access-Control-Allow-Origin: *\r\n"
           "Access-Control-Expose-Headers: Content-Disposition, Content-Length\r\n"
           "Connection: close\r\n\r\n";
  }

  nlohmann::json error_body(ErrorCode code)
  {
    const ErrorCode safe = (code >= 0 && code < ERROR_COUNT) ? code : UNKNOWN_ERROR;
    return {{"ERROR", safe}, {"MESSAGE", error_messages[safe]}};
  }
}

void send_response(const nlohmann::json &data)
{
  if (nlohmann::json *const capture = std::exchange(req().capture, nullptr))
  {
    *capture = data;
    return;
  }

  if (req().client < 0)
    return;

  const std::string body = nlohmann::json{{"RESPONSE", data}}.dump(
      -1, ' ', false, nlohmann::json::error_handler_t::replace);

  const std::string head = "HTTP/1.1 200 OK\r\n"
                           "Content-Type: application/json\r\n"
                           "Content-Length: " +
                           std::to_string(body.size()) +
                           "\r\n"
                           "Access-Control-Allow-Origin: *\r\n"
                           "Connection: close\r\n\r\n";

  finish(head, body.data(), body.size());
}

void send_error_response(ErrorCode code) { send_response(error_body(code)); }

void send_error_response(ErrorCode code, const std::string &detail)
{
  nlohmann::json body = error_body(code);
  body["DETAIL"] = printable(detail.c_str(), detail.size());
  send_response(body);
}

std::string errno_text(const std::string &what, int err)
{
  if (!err)
    return what;

  return what + ": " + strerror(err) + " (errno " + std::to_string(err) + ")";
}

request_error out_of_memory(const char *what, uint64_t bytes)
{
  return request_error(OPERATION_FAILED,
                       std::string("out of memory: the console could not allocate ") +
                           std::to_string(bytes) + " bytes for " + what +
                           "; ask for less");
}

std::vector<uint8_t> request_buffer(size_t len, const char *what)
{
  try
  {
    return std::vector<uint8_t>(len);
  }
  catch (const std::bad_alloc &)
  {
    throw out_of_memory(what, len);
  }
  catch (const std::length_error &)
  {
    throw out_of_memory(what, len);
  }
}

void send_raw_file_response(const uint8_t *data, size_t len,
                            const std::string &filename,
                            const char *content_type)
{
  finish(attachment_head(len, filename, content_type),
         reinterpret_cast<const char *>(data), len);
}

bool begin_download(size_t total, const std::string &filename,
                    const char *content_type)
{
  const int fd = req().client;
  if (fd < 0)
    return false;

  const std::string head = attachment_head(total, filename, content_type);

  req().download_started = true;
  return send_all(fd, head.data(), head.size());
}

bool send_chunk(const void *data, size_t len)
{
  const int fd = req().client;
  return fd >= 0 && send_all(fd, static_cast<const char *>(data), len);
}

void end_download() { close_client_socket(); }

void send_options_response()
{
  finish("HTTP/1.1 204 No Content\r\n"
         "Access-Control-Allow-Origin: *\r\n"
         "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
         "Access-Control-Allow-Headers: Content-Type, X-Nexus-Library\r\n"
         "Access-Control-Max-Age: 86400\r\n"
         "Connection: close\r\n\r\n",
         nullptr, 0);
}
