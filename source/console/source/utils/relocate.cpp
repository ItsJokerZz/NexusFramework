#include "relocate.hpp"
#include "hde64.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace
{
constexpr size_t NONE = (size_t)-1;

struct Insn
{
  size_t at = 0;
  size_t len = 0;
  bool vex = false;
  size_t rex_at = NONE;
  size_t opcode_at = 0;
  size_t modrm_at = NONE;
  size_t imm_size = 0;
  bool rip = false;
  int32_t disp = 0;
  bool branch = false;
  int64_t rel = 0;
  bool ends = false;
  bool padding = false;
  uint16_t regs = 0;
  hde64s hs{};
};

__attribute__((format(printf, 2, 3))) bool fail(Relocated &out, const char *format, ...)
{
  char text[160];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  out.error = text;
  return false;
}

bool legacy_prefix(uint8_t b)
{
  switch (b)
  {
  case 0xF0: case 0xF2: case 0xF3:
  case 0x2E: case 0x36: case 0x3E: case 0x26: case 0x64: case 0x65:
  case 0x66: case 0x67:
    return true;
  default:
    return false;
  }
}

bool decode_vex(const uint8_t *p, Insn &in, std::string &why)
{
  size_t i;
  uint8_t map;
  bool r, x, b;
  uint8_t vvvv;
  if (p[0] == 0xC5)
  {
    map = 1;
    r = !(p[1] & 0x80);
    x = b = false;
    vvvv = (~p[1] >> 3) & 0xF;
    i = 2;
  }
  else
  {
    map = p[1] & 0x1F;
    r = !(p[1] & 0x80);
    x = !(p[1] & 0x40);
    b = !(p[1] & 0x20);
    vvvv = (~p[2] >> 3) & 0xF;
    i = 3;
  }
  if (map < 1 || map > 3)
  {
    why = "an AVX instruction from an unknown opcode map";
    return false;
  }

  in.vex = true;
  in.opcode_at = i;
  const uint8_t op = p[i++];
  if (vvvv >= 8)
    in.regs |= 1u << vvvv;

  if (map == 1 && op == 0x77)
  {
    in.len = i;
    return true;
  }

  in.modrm_at = i;
  const uint8_t modrm = p[i++];
  const uint8_t mod = modrm >> 6, reg = (modrm >> 3) & 7, rm = modrm & 7;
  if (r)
    in.regs |= 1u << (8 + reg);

  size_t disp = 0;
  if (mod != 3 && rm == 4)
  {
    const uint8_t sib = p[i++];
    if (b)
      in.regs |= 1u << (8 + (sib & 7));
    if (x)
      in.regs |= 1u << (8 + ((sib >> 3) & 7));
    if (mod == 0 && (sib & 7) == 5)
      disp = 4;
  }
  else if (b)
    in.regs |= 1u << (8 + rm);

  if (mod == 0 && rm == 5)
  {
    in.rip = true;
    memcpy(&in.disp, p + i, 4);
    disp = 4;
  }
  else if (mod == 1)
    disp = 1;
  else if (mod == 2)
    disp = 4;
  i += disp;

  if (map == 3 || (map == 1 && ((op >= 0x70 && op <= 0x73) || op == 0xC2 ||
                                op == 0xC4 || op == 0xC5 || op == 0xC6)))
    in.imm_size = 1;
  i += in.imm_size;
  in.len = i;
  return true;
}

bool decode(const uint8_t *p, Insn &in, std::string &why)
{
  if (p[0] == 0xC4 || p[0] == 0xC5)
    return decode_vex(p, in, why);

  hde64s &hs = in.hs;
  const unsigned len = hde64_disasm(p, &hs);
  if (!len || (hs.flags & F_ERROR))
  {
    why = "an instruction the disassembler does not know";
    return false;
  }
  in.len = len;

  size_t k = 0;
  while (k < len && legacy_prefix(p[k]))
    k++;
  if (hs.flags & F_PREFIX_REX)
  {
    if ((p[k] & 0xF0) != 0x40)
    {
      why = "prefixes in an unusual order";
      return false;
    }
    in.rex_at = k++;
  }
  in.opcode_at = k;
  if (p[k] != hs.opcode)
  {
    why = "prefixes in an unusual order";
    return false;
  }

  const uint8_t op = hs.opcode, op2 = hs.opcode2;
  if (op == 0xC4 || op == 0xC5 || op == 0x62)
  {
    why = op == 0x62 ? "an AVX-512 instruction" : "a prefixed AVX instruction";
    return false;
  }

  in.imm_size = ((hs.flags & F_IMM8) ? 1 : 0) + ((hs.flags & F_IMM16) ? 2 : 0) +
                ((hs.flags & F_IMM32) ? 4 : 0) + ((hs.flags & F_IMM64) ? 8 : 0);

  if (hs.flags & F_RELATIVE)
  {
    in.branch = true;
    in.rel = (hs.flags & F_IMM32) ? (int64_t)(int32_t)hs.imm.imm32
             : (hs.flags & F_IMM16) ? (int64_t)(int16_t)hs.imm.imm16
                                    : (int64_t)(int8_t)hs.imm.imm8;
  }
  else if ((hs.flags & F_MODRM) && hs.modrm_mod == 0 && hs.modrm_rm == 5)
  {
    in.rip = true;
    in.disp = (int32_t)hs.disp.disp32;
    in.modrm_at = len - in.imm_size - 5;
    if (p[in.modrm_at] != hs.modrm)
    {
      why = "an instruction whose operand could not be located";
      return false;
    }
  }

  if (hs.flags & F_PREFIX_REX)
  {
    if ((hs.flags & F_MODRM) && hs.rex_r)
      in.regs |= 1u << (8 + hs.modrm_reg);
    if (hs.rex_b)
    {
      if (hs.flags & F_SIB)
        in.regs |= 1u << (8 + hs.sib_base);
      else if (hs.flags & F_MODRM)
        in.regs |= 1u << (8 + hs.modrm_rm);
      else
        in.regs |= 1u << (8 + (op & 7));
    }
    if ((hs.flags & F_SIB) && hs.rex_x)
      in.regs |= 1u << (8 + hs.sib_index);
  }
  if (op == 0x0F && op2 == 0x05)
    in.regs |= 1u << 11;

  in.ends = op == 0xE9 || op == 0xEB || op == 0xC3 || op == 0xC2 ||
            (op == 0xFF && (hs.flags & F_MODRM) && (hs.modrm_reg == 4 || hs.modrm_reg == 5)) ||
            (op == 0x0F && op2 == 0x0B);
  in.padding = op == 0xCC || (op == 0x90 && !hs.rex_b) || (op == 0x0F && op2 == 0x1F);
  return true;
}

bool byte_register_op(const Insn &in)
{
  const uint8_t op = in.hs.opcode;
  if (op == 0x0F)
    return in.hs.opcode2 == 0xB0 || in.hs.opcode2 == 0xC0;
  if (op < 0x40)
    return (op & 7) == 0 || (op & 7) == 2;
  return op == 0x84 || op == 0x86 || op == 0x88 || op == 0x8A;
}

void put(std::vector<uint8_t> &out, const void *data, size_t size)
{
  const uint8_t *b = (const uint8_t *)data;
  out.insert(out.end(), b, b + size);
}

bool rewrite_branch(const Insn &in, uint64_t target, Relocated &out)
{
  const uint8_t op = in.hs.opcode;

  if (op == 0xE8)
  {
    const uint8_t call[] = {0xFF, 0x15, 0x02, 0x00, 0x00, 0x00, 0xEB, 0x08};
    put(out.code, call, sizeof(call));
    put(out.code, &target, 8);
  }
  else if (op == 0xE9 || op == 0xEB)
    append_abs_jump(out.code, target);
  else if ((op >= 0x70 && op <= 0x7F) || (op == 0x0F && (in.hs.opcode2 & 0xF0) == 0x80))
  {
    const uint8_t cc = (op == 0x0F ? in.hs.opcode2 : op) & 0xF;
    const uint8_t skip[] = {(uint8_t)(0x70 | (cc ^ 1)), 14};
    put(out.code, skip, sizeof(skip));
    append_abs_jump(out.code, target);
  }
  else
    return fail(out, "a loop/jrcxz at +%zu", in.at);

  return true;
}

void rewrite_rip_operand(const Insn &in, const uint8_t *i, uint64_t target, int scratch,
                         Relocated &out)
{
  const uint8_t mov[] = {0x49, (uint8_t)(0xB8 | (scratch & 7))};
  put(out.code, mov, sizeof(mov));
  put(out.code, &target, 8);

  const uint8_t modrm = (uint8_t)((i[in.modrm_at] & 0x38) | (scratch & 7));
  if (in.vex)
  {
    uint8_t vex[3];
    vex[0] = 0xC4;
    if (i[0] == 0xC5)
    {
      vex[1] = (uint8_t)((i[1] & 0x80) | 0x40 | 0x01);
      vex[2] = (uint8_t)(i[1] & 0x7F);
    }
    else
    {
      vex[1] = (uint8_t)(i[1] & ~0x20);
      vex[2] = i[2];
    }
    put(out.code, vex, 3);
  }
  else
  {
    const size_t prefixes = in.rex_at != NONE ? in.rex_at : in.opcode_at;
    put(out.code, i, prefixes);
    const uint8_t rex = (uint8_t)((in.rex_at != NONE ? i[in.rex_at] : 0x40) | 0x01);
    put(out.code, &rex, 1);
  }
  put(out.code, i + in.opcode_at, in.modrm_at - in.opcode_at);
  put(out.code, &modrm, 1);
  put(out.code, i + in.len - in.imm_size, in.imm_size);
}
}

void append_abs_jump(std::vector<uint8_t> &out, uint64_t target)
{
  const uint8_t jmp[] = {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00};
  put(out, jmp, sizeof(jmp));
  put(out, &target, 8);
}

bool relocate_instructions(const uint8_t *code, size_t available, uint64_t from,
                           size_t minimum, Relocated &out)
{
  out = Relocated{};

  std::vector<uint8_t> buffer(available + 16, 0);
  memcpy(buffer.data(), code, available);
  const uint8_t *p = buffer.data();

  std::vector<Insn> moved;
  bool ended = false;
  size_t taken = 0;
  while (taken < minimum)
  {
    Insn in;
    in.at = taken;
    std::string why;
    if (!decode(p + taken, in, why))
      return fail(out, "%s at +%zu (%02X %02X %02X %02X)", why.c_str(), taken, p[taken],
                  p[taken + 1], p[taken + 2], p[taken + 3]);
    if (taken + in.len > available)
      return fail(out, "the instruction at +%zu runs past the %zu bytes read", taken, available);

    if (ended && !in.padding)
      return fail(out, "the function ends at +%zu, too short for the %zu-byte hook", in.at, minimum);

    taken += in.len;
    if (!ended)
      moved.push_back(in);
    ended = ended || in.ends;
  }

  uint16_t regs = 0;
  bool any_rip = false;
  for (const Insn &in : moved)
  {
    regs |= in.regs;
    any_rip = any_rip || in.rip;
  }
  const int scratch = !(regs & (1u << 11)) ? 11 : !(regs & (1u << 10)) ? 10 : -1;
  if (any_rip && scratch < 0)
    return fail(out, "the moved instructions use both r10 and r11, and a rip-relative operand needs one");

  for (const Insn &in : moved)
  {
    const uint8_t *i = p + in.at;
    const uint64_t next = from + in.at + in.len;

    if (in.branch)
    {
      const uint64_t target = next + in.rel;
      if (in.hs.p_66)
        return fail(out, "a 16-bit relative branch at +%zu", in.at);
      if (in.hs.opcode == 0xE8 && in.rel == 0)
        return fail(out, "a call to the next instruction at +%zu (reads its own address)", in.at);
      if (target == from)
        return fail(out, "the branch at +%zu goes back to the function's start, where the hook will be",
                    in.at);
      if (target > from && target < from + taken)
        return fail(out, "the branch at +%zu goes back into the moved bytes (+%llu)", in.at,
                    (unsigned long long)(target - from));
      if (!rewrite_branch(in, target, out))
        return false;
      out.rewritten++;
    }
    else if (in.rip)
    {
      if (!in.vex && in.hs.p_67)
        return fail(out, "a 32-bit rip-relative address at +%zu", in.at);
      if (!in.vex && in.rex_at == NONE && in.hs.modrm_reg >= 4 && byte_register_op(in))
        return fail(out, "a high-byte register (ah/bh/ch/dh) beside a rip-relative operand at +%zu", in.at);

      rewrite_rip_operand(in, i, next + (int64_t)in.disp, scratch, out);
      out.rewritten++;
    }
    else
      put(out.code, i, in.len);
  }

  out.taken = taken;
  return true;
}
