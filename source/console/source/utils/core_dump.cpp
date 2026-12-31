#include "utils/core_dump.hpp"

#include <algorithm>
#include <cstring>
#include <elf.h>

namespace
{
  constexpr uint32_t NOTE_PRSTATUS = 1, NOTE_FPREGSET = 2, NOTE_PRPSINFO = 3;
  constexpr uint16_t MACHINE_X86_64 = 62;
  constexpr size_t PROCESS_NAME = 16, PROCESS_ARGS = 80;

  struct Bytes
  {
    std::vector<uint8_t> data;

    template <typename T>
    void put(T value)
    {
      const uint8_t *p = reinterpret_cast<const uint8_t *>(&value);
      data.insert(data.end(), p, p + sizeof(value));
    }

    void put(const std::vector<uint8_t> &bytes) { data.insert(data.end(), bytes.begin(), bytes.end()); }

    void text(const std::string &value, size_t size)
    {
      for (size_t i = 0; i < size; i++)
        data.push_back(i + 1 < size && i < value.size() ? (uint8_t)value[i] : 0);
    }

    void align(size_t to) { data.resize((data.size() + to - 1) / to * to); }
  };

  void add_note(Bytes &notes, uint32_t type, const std::vector<uint8_t> &body)
  {
    notes.put<uint32_t>(5);
    notes.put<uint32_t>((uint32_t)body.size());
    notes.put<uint32_t>(type);
    notes.text("CORE", 8);
    notes.put(body);
    notes.align(4);
  }
}

std::vector<uint8_t> core_header(int pid, const std::string &process,
                                 const std::vector<core_thread> &threads,
                                 const std::vector<core_region> &regions)
{
  Bytes notes;

  Bytes process_info;
  process_info.data.resize(24);
  process_info.put<int32_t>(pid);
  process_info.data.resize(40);
  process_info.text(process, PROCESS_NAME);
  process_info.text(process, PROCESS_ARGS);
  add_note(notes, NOTE_PRPSINFO, process_info.data);

  for (const core_thread &thread : threads)
  {
    Bytes status;
    status.put<int32_t>(thread.signal);
    status.data.resize(12);
    status.put<int16_t>((int16_t)thread.signal);
    status.data.resize(32);
    status.put<int32_t>(thread.id);
    status.data.resize(112);
    status.put(thread.regs);
    status.put<int32_t>(!thread.fpregs.empty());
    status.align(8);
    add_note(notes, NOTE_PRSTATUS, status.data);

    if (!thread.fpregs.empty())
      add_note(notes, NOTE_FPREGSET, thread.fpregs);
  }

  const uint64_t notes_at = sizeof(Elf64_Ehdr) + sizeof(Elf64_Phdr) * (regions.size() + 1);
  const uint64_t memory_at = (notes_at + notes.data.size() + CORE_PAGE - 1) / CORE_PAGE * CORE_PAGE;

  Elf64_Ehdr header{};
  memcpy(header.e_ident, "\x7F" "ELF", 4);
  header.e_ident[4] = 2;
  header.e_ident[5] = 1;
  header.e_ident[6] = 1;
  header.e_type = ET_CORE;
  header.e_machine = MACHINE_X86_64;
  header.e_version = 1;
  header.e_phoff = sizeof(Elf64_Ehdr);
  header.e_ehsize = sizeof(Elf64_Ehdr);
  header.e_phentsize = sizeof(Elf64_Phdr);
  header.e_phnum = (uint16_t)(regions.size() + 1);

  Bytes out;
  out.put(header);

  Elf64_Phdr note{};
  note.p_type = PT_NOTE;
  note.p_offset = notes_at;
  note.p_filesz = notes.data.size();
  note.p_align = 4;
  out.put(note);

  uint64_t offset = memory_at;
  for (const core_region &region : regions)
  {
    Elf64_Phdr load{};
    load.p_type = PT_LOAD;
    load.p_flags = (region.prot & 1 ? PF_R : 0) | (region.prot & 2 ? PF_W : 0) | (region.prot & 4 ? PF_X : 0);
    load.p_offset = offset;
    load.p_vaddr = region.start;
    load.p_filesz = load.p_memsz = region.end - region.start;
    load.p_align = CORE_PAGE;
    out.put(load);
    offset += region.end - region.start;
  }

  out.put(notes.data);
  out.data.resize(memory_at);
  return out.data;
}

void merge_regions(std::vector<core_region> &regions)
{
  std::sort(regions.begin(), regions.end(),
            [](const core_region &a, const core_region &b) { return a.start < b.start; });

  std::vector<core_region> merged;
  for (const core_region &region : regions)
  {
    if (region.end <= region.start)
      continue;
    if (!merged.empty() && region.start < merged.back().end)
      merged.back().end = std::max(merged.back().end, region.end);
    else if (!merged.empty() && region.start == merged.back().end && region.prot == merged.back().prot)
      merged.back().end = region.end;
    else
      merged.push_back(region);
  }
  regions.swap(merged);
}
