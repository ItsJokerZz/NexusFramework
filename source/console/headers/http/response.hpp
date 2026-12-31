#pragma once

enum ErrorCode
{
  UNKNOWN_ERROR,

  NOT_CONNECTED,

  INVALID_CMD,
  INVALID_ARGS,

  NO_OPEN_APP,

  PS4_ONLY,
  PS5_ONLY,

  TARGET_BUSY,

  NOT_ATTACHED,
  NOT_STOPPED,
  NOT_FOUND,
  LIMIT_REACHED,
  OPERATION_FAILED,

  ERROR_COUNT
};

inline constexpr const char *error_messages[ERROR_COUNT] = {
    "Unknown error occurred. Try again later.",
    "Not connected to server. Check your network.",
    "Command not found. Verify spelling and syntax.",
    "Invalid parameters. Review and correct input.",
    "No open application. Launch one to proceed.",
    "This can only be ran on a PlayStation 4 system.",
    "This can only be ran on a PlayStation 5 system.",
    "Another command is using the target. Try again shortly.",
    "The debugger is not attached to a process.",
    "The process must be stopped for this. Stop it first.",
    "Nothing matches the given id or address.",
    "A limit was reached. Remove something first.",
    "The operation failed on the console.",
};

constexpr const char *SUCCESS_MESSAGE = "Action completed successfully.";

struct request_error : std::runtime_error
{
  ErrorCode code;

  request_error(ErrorCode c, const std::string &detail)
      : std::runtime_error(detail), code(c) {}
};

std::string errno_text(const std::string &what, int err);

std::vector<uint8_t> request_buffer(size_t len, const char *what);

request_error out_of_memory(const char *what, uint64_t bytes);

void send_response(const nlohmann::json &data);
void send_error_response(ErrorCode code);
void send_error_response(ErrorCode code, const std::string &detail);
void send_raw_file_response(const uint8_t *data, size_t len,
                            const std::string &filename = "memory.bin",
                            const char *content_type = "application/octet-stream");

bool begin_download(size_t total, const std::string &filename,
                    const char *content_type = "application/octet-stream");
bool send_chunk(const void *data, size_t len);
void end_download();

void send_options_response();

void close_client_socket();

bool send_all(int fd, const char *data, size_t len);
