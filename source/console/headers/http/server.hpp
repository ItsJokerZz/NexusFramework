#pragma once

constexpr uint16_t DAEMON_PORT = 2567;
constexpr uint16_t UART_PORT = 7000;

namespace threads
{
  void *KLOG(void *);

  void *API(void *);

  void *WEB(void *);

  void *PS4DEBUG(void *);

  void *STARTUP(void *);
}

void stop_listeners();
