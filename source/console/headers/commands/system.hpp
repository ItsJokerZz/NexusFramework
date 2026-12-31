#pragma once

namespace cmds
{
  namespace sys
  {
    void get_all();
    void get_ids();
    void get_name();
    void get_fw();
    void get_type();
    void get_model();
    void get_temp();
    void get_user();
    void get_uptime();
    void get_ip();
    void get_cpu_freq();
    void get_disk_info();
    void get_stats();
    void get_app_list();
    void get_app_icon();
    void get_net_info();
    void get_storage();
    void get_users();

    void fan_threshold();
    void ring_buzzer();
    void set_led();
    void send_notify();
    void launch_app();
    void launch_uri();
    void system_state();
    void registry();
    void exit_app();
    void log_message();
    void clear_web_cache();
  }
}
