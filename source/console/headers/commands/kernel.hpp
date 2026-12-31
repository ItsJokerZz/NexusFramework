#pragma once

namespace cmds
{
  namespace kernel
  {
    void get_kern_base();
    void get_kern_layout();
    void read_kern_memory();
    void write_kern_memory();
    void dump_kernel();
    void get_kern_maps();
    void read_phys_memory();
    void write_phys_memory();
    void read_msr();
  }
}
