#pragma once

namespace cmds
{
  namespace injection
  {
    void load_elf();
    json place_elf(pid_t pid, const std::vector<uint8_t> &elf, bool start, const std::string &name);
    void unload_elf();
    void load_module();
    void unload_module();
    void get_module_handle();
    void get_all_modules();
    void resolve_symbol();
    void rpc_call();
    void install_shellcode();
    void detour_method();
    void install_hooks();
    void remove_detour();
    void uninstall_hooks();
    void list_hooks();
  }
}
