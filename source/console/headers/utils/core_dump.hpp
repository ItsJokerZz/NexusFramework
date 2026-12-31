#pragma once

#include <cstdint>
#include <string>
#include <vector>

constexpr uint64_t CORE_PAGE = 0x4000;

struct core_regs
{
  uint64_t r15, r14, r13, r12, rbp, rbx, r11, r10, r9, r8, rax, rcx, rdx, rsi, rdi, orig_rax;
  uint64_t rip, cs, rflags, rsp, ss, fs_base, gs_base, ds, es, fs, gs;
};

struct core_thread
{
  int id = 0;
  int signal = 0;
  core_regs regs{};
  std::vector<uint8_t> fpregs;
};

struct core_region
{
  uint64_t start = 0;
  uint64_t end = 0;
  uint32_t prot = 0;
};

std::vector<uint8_t> core_header(int pid, const std::string &process,
                                 const std::vector<core_thread> &threads,
                                 const std::vector<core_region> &regions);

void merge_regions(std::vector<core_region> &regions);
