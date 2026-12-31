#pragma once

#define NAME "NexusFramework"

#define DATA_DIR "/data/" NAME "/"
#define LOG_FILE DATA_DIR "log.txt"
#define HOOKS_FILE DATA_DIR "hooks.json"
#define MODULES_FILE DATA_DIR "modules.json"

inline auto start_time = std::chrono::steady_clock::now();

inline std::atomic<bool> unloaded{false}, connected{false};
