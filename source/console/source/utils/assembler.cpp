#include "headers.hpp"

#include <Zydis/Zydis.h>

#include <asmjit/x86.h>
#include <asmtk/asmtk.h>

namespace
{
  const ZydisDecoder &decoder()
  {
    static const ZydisDecoder instance = []
    {
      ZydisDecoder d;
      ZydisDecoderInit(&d, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
      return d;
    }();

    return instance;
  }

  const ZydisFormatter &formatter()
  {
    static const ZydisFormatter instance = []
    {
      ZydisFormatter f;
      ZydisFormatterInit(&f, ZYDIS_FORMATTER_STYLE_INTEL);
      ZydisFormatterSetProperty(&f, ZYDIS_FORMATTER_PROP_FORCE_SIZE, ZYAN_TRUE);
      ZydisFormatterSetProperty(&f, ZYDIS_FORMATTER_PROP_HEX_UPPERCASE, ZYAN_TRUE);
      ZydisFormatterSetProperty(&f, ZYDIS_FORMATTER_PROP_ADDR_PADDING_ABSOLUTE,
                                ZYDIS_PADDING_DISABLED);
      ZydisFormatterSetProperty(&f, ZYDIS_FORMATTER_PROP_DISP_PADDING, ZYDIS_PADDING_DISABLED);
      ZydisFormatterSetProperty(&f, ZYDIS_FORMATTER_PROP_IMM_PADDING, ZYDIS_PADDING_DISABLED);
      return f;
    }();

    return instance;
  }

  void classify(const ZydisDecodedInstruction &insn, instruction &out)
  {
    switch (insn.meta.category)
    {
    case ZYDIS_CATEGORY_CALL:
      out.kind = "call";
      out.flags |= INSN_CALL;
      break;
    case ZYDIS_CATEGORY_RET:
      out.kind = "ret";
      out.flags |= INSN_RET;
      break;
    case ZYDIS_CATEGORY_UNCOND_BR:
      out.kind = "jump";
      out.flags |= INSN_JUMP;
      break;
    case ZYDIS_CATEGORY_COND_BR:
      out.kind = "jump";
      out.flags |= INSN_BRANCH;
      break;
    case ZYDIS_CATEGORY_SYSCALL:
      out.kind = "syscall";
      break;
    default:
      if (insn.mnemonic == ZYDIS_MNEMONIC_INT3)
        out.kind = "int3";
      break;
    }
  }

  std::string trimmed(const std::string &text)
  {
    const size_t first = text.find_first_not_of(" \t\r");
    if (first == std::string::npos)
      return "";

    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
  }

  std::vector<std::string> source_lines(const std::string &text)
  {
    std::vector<std::string> lines(1);

    for (const char c : text)
      if (c == '\n' || c == ';')
        lines.emplace_back();
      else
        lines.back() += c;

    for (std::string &line : lines)
    {
      if (const size_t note = line.find('#'); note != std::string::npos)
        line.resize(note);

      line = trimmed(line);
    }

    return lines;
  }
}

bool decode_instruction(const uint8_t *code, size_t len, uint64_t address, instruction &out,
                        bool with_text)
{
  out = {};
  out.address = address;

  ZydisDecodedInstruction insn;
  ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];

  if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder(), code, len, &insn, operands)))
    return false;

  out.length = insn.length;
  out.mnemonic = (uint16_t)insn.mnemonic;
  classify(insn, out);

  for (unsigned i = 0; i < insn.operand_count; i++)
  {
    const ZydisDecodedOperand &op = operands[i];

    if (op.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && op.imm.is_relative)
    {
      ZyanU64 to = 0;
      if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&insn, &op, address, &to)))
        out.target = to;
    }

    if (op.type != ZYDIS_OPERAND_TYPE_MEMORY || op.visibility == ZYDIS_OPERAND_VISIBILITY_HIDDEN)
      continue;

    out.flags |= INSN_MEMORY;

    if (op.actions & ZYDIS_OPERAND_ACTION_MASK_READ)
      out.flags |= INSN_READ;
    if (op.actions & ZYDIS_OPERAND_ACTION_MASK_WRITE)
      out.flags |= INSN_WRITE;

    out.displacement = op.mem.disp.value;
    out.base = (uint8_t)op.mem.base;
    out.index = (uint8_t)op.mem.index;
    out.scale = op.mem.scale;

    ZyanU64 at = 0;
    const bool fixed = op.mem.base == ZYDIS_REGISTER_RIP ||
                       (op.mem.base == ZYDIS_REGISTER_NONE && op.mem.index == ZYDIS_REGISTER_NONE);

    if (fixed && ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&insn, &op, address, &at)))
    {
      out.memory = at;
      if (op.mem.base == ZYDIS_REGISTER_RIP)
        out.flags |= INSN_RIP_RELATIVE;
    }
  }

  if (with_text)
  {
    char text[160];
    if (ZYAN_SUCCESS(ZydisFormatterFormatInstruction(&formatter(), &insn, operands,
                                                     insn.operand_count_visible, text,
                                                     sizeof(text), address, nullptr)))
      out.text = text;
  }

  return true;
}

bool decode_memory_access(const uint8_t *code, size_t len, memory_access &out)
{
  out = {};

  ZydisDecodedInstruction insn;
  ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];

  if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder(), code, len, &insn, operands)))
    return false;

  for (unsigned i = 0; i < insn.operand_count; i++)
  {
    const ZydisDecodedOperand &op = operands[i];

    if (op.type != ZYDIS_OPERAND_TYPE_MEMORY || op.mem.type == ZYDIS_MEMOP_TYPE_AGEN)
      continue;

    out.size = std::max<unsigned>(out.size, (op.size + 7) / 8);
    out.reads = out.reads || op.actions & ZYDIS_OPERAND_ACTION_MASK_READ;
    out.writes = out.writes || op.actions & ZYDIS_OPERAND_ACTION_MASK_WRITE;
  }

  return out.size != 0;
}

bool assemble_code(const std::string &text, uint64_t address, std::vector<uint8_t> &out,
                   size_t &count, std::string &error)
{
  out.clear();
  count = 0;

  asmjit::CodeHolder holder;
  if (holder.init(asmjit::Environment(asmjit::Arch::kX64), address) != asmjit::Error::kOk)
  {
    error = "the assembler could not start";
    return false;
  }

  asmjit::x86::Assembler assembler(&holder);
  asmtk::AsmParser parser(&assembler);

  const std::vector<std::string> lines = source_lines(text);

  for (size_t i = 0; i < lines.size(); i++)
  {
    if (lines[i].empty())
      continue;

    if (const asmjit::Error err = parser.parse(lines[i].c_str(), lines[i].size());
        err != asmjit::Error::kOk)
    {
      error = "line " + std::to_string(i + 1) + ", \"" + lines[i].substr(0, 80) +
              "\": " + asmjit::DebugUtils::error_as_string(err);
      return false;
    }

    if (lines[i].back() != ':')
      count++;
  }

  asmjit::Error err = holder.flatten();
  if (err == asmjit::Error::kOk)
    err = holder.resolve_cross_section_fixups();
  if (err == asmjit::Error::kOk && holder.has_unresolved_fixups())
    err = asmjit::Error::kInvalidLabel;
  if (err == asmjit::Error::kOk)
    err = holder.relocate_to_base(address);

  if (err != asmjit::Error::kOk)
  {
    error = std::string("the code could not be placed: ") +
            asmjit::DebugUtils::error_as_string(err);
    return false;
  }

  out.resize(holder.code_size());
  if (!out.empty())
    holder.copy_flattened_data(out.data(), out.size());

  return true;
}
