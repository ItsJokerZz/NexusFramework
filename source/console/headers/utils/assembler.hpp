#pragma once

struct instruction
{
  uint64_t address = 0;
  unsigned length = 0;
  std::string text;
  const char *kind = "op";
  uint8_t flags = 0;
  uint64_t target = 0;
  uint64_t memory = 0;
  int64_t displacement = 0;
  uint8_t base = 0;
  uint8_t index = 0;
  uint8_t scale = 0;
  uint16_t mnemonic = 0;
};

enum instruction_flag : uint8_t
{
  INSN_CALL = 0x01,
  INSN_RET = 0x02,
  INSN_JUMP = 0x04,
  INSN_BRANCH = 0x08,
  INSN_MEMORY = 0x10,
  INSN_RIP_RELATIVE = 0x20,
  INSN_READ = 0x40,
  INSN_WRITE = 0x80
};

constexpr size_t INSTRUCTION_MAX = 15;

bool decode_instruction(const uint8_t *code, size_t len, uint64_t address, instruction &out,
                        bool with_text = true);

struct memory_access
{
  unsigned size = 0;
  bool reads = false;
  bool writes = false;
};

bool decode_memory_access(const uint8_t *code, size_t len, memory_access &out);

bool assemble_code(const std::string &text, uint64_t address, std::vector<uint8_t> &out,
                   size_t &count, std::string &error);
