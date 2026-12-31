#pragma once

namespace cmds
{
  namespace memory
  {
    void read_memory();
    void write_memory();
    void read_many();
    void write_many();
    void allocate_memory();
    void free_memory();
    void memory_protection();
    void list_allocations();
    void dump_module();

    void send_memory(const uint8_t *data, size_t len, bool raw);

    bool read_bytes(pid_t pid, uintptr_t address, uint8_t *out, size_t len, bool partial = false);
    bool write_bytes(pid_t pid, uintptr_t address, const std::vector<uint8_t> &bytes,
                     std::string &error);
  }
}
