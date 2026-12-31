#include "headers.hpp"

const char *const payload_version = VERSION;

namespace cmds
{
  namespace connection
  {
    namespace
    {
      void release_target()
      {
        dbg::shutdown();
        release_suspended();
      }
    }

    void status()
    {
      using namespace std::chrono;
      const auto secs = duration_cast<seconds>(steady_clock::now() - start_time).count();

      std::ostringstream uptime;
      uptime << "Server is running. Uptime: " << (secs / 86400) << "D "
             << ((secs % 86400) / 3600) << "H " << ((secs % 3600) / 60) << "M "
             << (secs % 60) << "S";

      send_response(uptime.str());
    }

    void version()
    {
      json info;
      info["DATE"] = std::string(__DATE__);
      info["VERSION"] = std::string(payload_version);
      info["NUMBER"] = BUILD;
      send_response(info);
    }

    void connect()
    {
      connected = true;
      send_response(SUCCESS_MESSAGE);
    }

    void metrics()
    {
      uint64_t requests = 0;
      double latency_us = 0.0, uptime_s = 0.0;
      api_metrics_snapshot(&requests, &latency_us, &uptime_s);

      json info;
      info["REQUESTS"] = requests;
      info["RPS"] = uptime_s > 0.0 ? requests / uptime_s : 0.0;
      info["LATENCY"] = requests > 0 ? latency_us / requests : 0.0;
      info["UPTIME"] = uptime_s;
      info["CONNECTED"] = (bool)connected;

      send_response(info);
    }

    void unload()
    {
      send_response(SUCCESS_MESSAGE);

      release_target();

      connected = false;
      unloaded = true;

      stop_listeners();
    }

    void disconnect()
    {
      send_response(SUCCESS_MESSAGE);

      release_target();

      connected = false;
    }
  }
}
