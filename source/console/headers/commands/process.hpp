#pragma once

namespace cmds
{
  namespace process
  {
    void get_list();
    void get_info();
    void get_details();
    void get_base_address();
    void get_threads();
    void get_vm_maps();
    void kill_process();
    void suspend_process();
    void resume_process();
  }
}
