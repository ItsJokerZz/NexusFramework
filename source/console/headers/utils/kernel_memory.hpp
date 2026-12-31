#pragma once

void kernel_lock_init();

namespace kmem
{
  struct layout
  {
    uintptr_t text;
    uintptr_t data;
    uintptr_t data_end;
    uintptr_t dmap;
  };

  std::string refusal(uintptr_t address, size_t length);

  layout get_layout();

  struct mapping
  {
    uintptr_t start;
    uintptr_t end;
    uintptr_t physical;
    int prot;
  };

  bool list_mappings(size_t max, std::vector<mapping> &out, std::string &error);

  std::string physical_refusal(uint64_t address, uint64_t length);

  struct code_access
  {
    bool rwx;
    bool pages_open;

    bool open() const { return rwx && pages_open; }
  };

  code_access get_code_access();

  bool uncached(pid_t pid, uintptr_t address);

  uint64_t image_size();
  bool read_image(uint64_t offset, void *out, size_t length);

  bool read_msr(uint32_t reg, uint64_t &value, std::string &error);
}
