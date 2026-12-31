#pragma once

namespace ps4debug
{
  constexpr uint16_t PORT = 744, FRAME4_PORT = 2811;
  constexpr uint16_t KLOG_PORT = 3232, FRAME4_KLOG_PORT = 3321;

  bool enabled();
  void set_enabled(bool on, bool remember);

  json status();
}

namespace cmds
{
  namespace connection
  {
    void ps4debug_server();
  }
}
