#include "utils/condition.hpp"

#include <cctype>
#include <stdexcept>

namespace
{
  constexpr int MAX_DEPTH = 32;

  struct Parser
  {
    std::string_view text;
    const condition_source &source;
    condition_result &result;
    size_t at = 0;
    int skipping = 0;
    int depth = 0;

    [[noreturn]] void fail(const std::string &why) const
    {
      throw std::invalid_argument(why + " at character " + std::to_string(at + 1));
    }

    void space()
    {
      while (at < text.size() && std::isspace((unsigned char)text[at]))
        at++;
    }

    bool take(std::string_view token, std::string_view not_before = {})
    {
      space();
      if (text.substr(at, token.size()) != token)
        return false;

      const size_t after = at + token.size();
      if (after < text.size() && not_before.find(text[after]) != std::string_view::npos)
        return false;

      at = after;
      return true;
    }

    void expect(std::string_view token)
    {
      if (!take(token))
        fail("expected " + std::string(token));
    }

    uint64_t load(uint64_t address, size_t size)
    {
      uint64_t value = 0;
      if (!skipping && result.readable && !source.memory(address, &value, size))
        result.readable = false;
      return value;
    }

    uint64_t number()
    {
      const bool hex = text.substr(at, 2) == "0x" || text.substr(at, 2) == "0X";
      const uint64_t base = hex ? 16 : 10;
      const size_t start = at += hex ? 2 : 0;
      uint64_t value = 0;

      for (; at < text.size() && std::isalnum((unsigned char)text[at]); at++)
      {
        const char c = (char)std::tolower((unsigned char)text[at]);
        const uint64_t digit = c <= '9' ? (uint64_t)(c - '0') : (uint64_t)(c - 'a' + 10);
        if (digit >= base)
          fail("bad number");
        if (value > (UINT64_MAX - digit) / base)
          fail("the number is over 64 bits");
        value = value * base + digit;
      }

      if (at == start)
        fail("bad number");
      return value;
    }

    uint64_t bracket(size_t size)
    {
      const uint64_t address = any();
      expect("]");
      return load(address, size);
    }

    uint64_t primary()
    {
      if (take("("))
      {
        const uint64_t value = any();
        expect(")");
        return value;
      }
      if (take("["))
        return bracket(8);

      space();
      if (at >= text.size())
        fail("something is missing");
      if (std::isdigit((unsigned char)text[at]))
        return number();

      std::string name;
      const size_t start = at;
      while (at < text.size() && (std::isalnum((unsigned char)text[at]) || text[at] == '_'))
        name += (char)std::toupper((unsigned char)text[at++]);
      if (name.empty())
        fail("unexpected character");

      const size_t size = name == "BYTE" ? 1 : name == "WORD" ? 2 : name == "DWORD" ? 4 : name == "QWORD" ? 8 : 0;
      if (size)
      {
        expect("[");
        return bracket(size);
      }

      uint64_t value = 0;
      if (!source.name(name, value))
      {
        at = start;
        fail("unknown name " + name);
      }
      return value;
    }

    uint64_t unary()
    {
      if (++depth > MAX_DEPTH)
        fail("too deeply nested");

      uint64_t value;
      if (take("!", "="))
        value = !unary();
      else if (take("~"))
        value = ~unary();
      else if (take("-"))
        value = 0 - unary();
      else
        value = primary();

      depth--;
      return value;
    }

    uint64_t product()
    {
      uint64_t value = unary();
      while (take("*"))
        value *= unary();
      return value;
    }

    uint64_t sum()
    {
      uint64_t value = product();
      for (;;)
        if (take("+"))
          value += product();
        else if (take("-"))
          value -= product();
        else
          return value;
    }

    uint64_t shift()
    {
      uint64_t value = sum();
      for (;;)
        if (take("<<"))
        {
          const uint64_t by = sum();
          value = by < 64 ? value << by : 0;
        }
        else if (take(">>"))
        {
          const uint64_t by = sum();
          value = by < 64 ? value >> by : 0;
        }
        else
          return value;
    }

    uint64_t bits_and()
    {
      uint64_t value = shift();
      while (take("&", "&"))
        value &= shift();
      return value;
    }

    uint64_t bits_xor()
    {
      uint64_t value = bits_and();
      while (take("^"))
        value ^= bits_and();
      return value;
    }

    uint64_t bits_or()
    {
      uint64_t value = bits_xor();
      while (take("|", "|"))
        value |= bits_xor();
      return value;
    }

    uint64_t compare()
    {
      const uint64_t value = bits_or();
      if (take("=="))
        return value == bits_or();
      if (take("!="))
        return value != bits_or();
      if (take("<="))
        return value <= bits_or();
      if (take(">="))
        return value >= bits_or();
      if (take("<"))
        return value < bits_or();
      if (take(">"))
        return value > bits_or();
      return value;
    }

    uint64_t every()
    {
      uint64_t value = compare();
      while (take("&&"))
      {
        const bool known = !value;
        skipping += known;
        const uint64_t next = compare();
        skipping -= known;
        value = value && next;
      }
      return value;
    }

    uint64_t any()
    {
      uint64_t value = every();
      while (take("||"))
      {
        const bool known = value != 0;
        skipping += known;
        const uint64_t next = every();
        skipping -= known;
        value = value || next;
      }
      return value;
    }
  };
}

condition_result evaluate_condition(std::string_view text, const condition_source &source)
{
  condition_result result;

  if (text.size() > MAX_CONDITION)
  {
    result.error = "over " + std::to_string(MAX_CONDITION) + " characters";
    return result;
  }

  try
  {
    Parser parser{text, source, result};
    result.value = parser.any();
    parser.space();
    if (parser.at != text.size())
      parser.fail("unexpected text");
  }
  catch (const std::invalid_argument &e)
  {
    result.error = e.what();
  }

  return result;
}
