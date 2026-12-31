#include "headers.hpp"

namespace
{
  constexpr uint64_t MAX_INSTRUCTIONS = 1024;
  constexpr size_t MAX_SOURCE = 256 * 1024;

  std::string hex_text(const uint8_t *data, size_t len)
  {
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(len * 2);

    for (size_t i = 0; i < len; i++)
    {
      out += digits[data[i] >> 4];
      out += digits[data[i] & 15];
    }

    return out;
  }

  json instruction_json(const uint8_t *bytes, const instruction &insn)
  {
    json item;
    item["ADDRESS"] = to_hex(insn.address);
    item["LENGTH"] = insn.length;
    item["BYTES"] = hex_text(bytes, insn.length);
    item["TEXT"] = insn.text;
    item["KIND"] = insn.kind;

    if (insn.target)
      item["TARGET"] = to_hex(insn.target);
    if (insn.memory)
      item["MEMORY"] = to_hex(insn.memory);
    if (insn.flags & INSN_READ)
      item["READS"] = true;
    if (insn.flags & INSN_WRITE)
      item["WRITES"] = true;

    return item;
  }

  json decode_list(const uint8_t *code, size_t len, uint64_t address, uint64_t count)
  {
    json list = json::array();
    size_t off = 0;

    while (list.size() < count && off < len)
    {
      instruction insn;

      if (!decode_instruction(code + off, len - off, address + off, insn))
      {
        list.push_back({{"ADDRESS", to_hex(address + off)}, {"ERROR", true}});
        break;
      }

      list.push_back(instruction_json(code + off, insn));
      off += insn.length;
    }

    return list;
  }
}

namespace cmds
{
  namespace code
  {
    void assemble()
    {
      const std::string text = param_text("text");
      if (text.empty())
        return send_error_response(INVALID_ARGS,
                                   "text= is required: Intel syntax, one instruction per line "
                                   "(or split with ;)");

      if (text.size() > MAX_SOURCE)
        return send_error_response(INVALID_ARGS, "text= is over 256 KB");

      uint64_t address = 0;
      param_number("address", address, 16);

      const bool write = param_bool("write", false);
      if (write && !address)
        return send_error_response(INVALID_ARGS, "write=1 needs address=");

      std::vector<uint8_t> bytes;
      size_t count = 0;
      std::string error;

      if (!assemble_code(text, address, bytes, count, error))
        return send_error_response(INVALID_ARGS, error);

      if (bytes.empty())
        return send_error_response(INVALID_ARGS, "text= has no instructions");

      if (write)
      {
        const pid_t pid = target_pid();

        if (!memory::write_bytes(pid, address, bytes, error))
          return send_error_response(OPERATION_FAILED, error);
      }

      send_response({{"ADDRESS", to_hex(address)},
                     {"LENGTH", bytes.size()},
                     {"COUNT", count},
                     {"BYTES", hex_text(bytes.data(), bytes.size())},
                     {"WRITTEN", write}});
    }

    void decode_insn()
    {
      uint64_t address = 0, count = 1;
      param_number("count", count);
      count = std::max<uint64_t>(1, std::min<uint64_t>(count, MAX_INSTRUCTIONS));

      const std::string given = param("bytes");
      if (!given.empty())
      {
        std::vector<uint8_t> bytes;
        if (!decode_hex(given, bytes))
          return send_error_response(INVALID_ARGS, "bytes= is not hex");

        param_number("address", address, 16);

        const json list = decode_list(bytes.data(), bytes.size(), address,
                                      has_param("count") ? count : MAX_INSTRUCTIONS);
        return send_response({{"COUNT", list.size()}, {"LIST", list}});
      }

      if (!param_number("address", address, 16) || !address)
        return send_error_response(INVALID_ARGS, "address= is required");

      const pid_t pid = target_pid();
      std::vector<uint8_t> bytes(count * INSTRUCTION_MAX, 0);

      if (!proc_read_checked(pid, (uintptr_t)address, bytes.data(), bytes.size(), true))
        return send_error_response(OPERATION_FAILED,
                                   to_hex(address) + " is not mapped (or not readable) in pid " +
                                       std::to_string(pid));
      dbg::mask_breakpoints(pid, (uintptr_t)address, bytes.data(), bytes.size());

      const json list = decode_list(bytes.data(), bytes.size(), address, count);
      send_response({{"COUNT", list.size()}, {"LIST", list}});
    }
  }
}
