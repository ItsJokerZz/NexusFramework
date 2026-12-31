#pragma once

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#include <arpa/inet.h>

#include <netinet/in.h>
#include <netinet/tcp.h>

#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/proc.h>
#include <sys/ptrace.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <sys/wait.h>

#ifdef __PROSPERO__
#include <ps5/kernel.h>
#include <ps5/klog.h>
#include <ps5/mdbg.h>
#include <ps5/nid.h>
#else
#include <ps4/kernel.h>
#include <ps4/klog.h>
#include <ps4/mdbg.h>
#include <ps4/nid.h>
#endif

#include <nineS.hpp>
#include <ptrace.h>

#include "hde64.hpp"
#include <nlohmann/json.hpp>
#include "sfo_parser.hpp"

using json = nlohmann::json;
namespace fs = std::filesystem;

#include "global_defs.hpp"
#include "sdk_defs.hpp"
#include "common.hpp"

#include "request.hpp"
#include "response.hpp"
#include "router.hpp"
#include "server.hpp"

#include "utils/assembler.hpp"
#include "utils/condition.hpp"
#include "utils/core_dump.hpp"
#include "utils/memory.hpp"
#include "utils/process.hpp"
#include "utils/relocate.hpp"
#include "utils/system.hpp"
#include "utils/kernel_memory.hpp"
#include "utils/access.hpp"
#include "utils/digest.hpp"
#include "utils/inflate.hpp"
#include "utils/http_client.hpp"
#include "utils/file_job.hpp"
#include "utils/archive.hpp"
#include "utils/package.hpp"

#include "commands/connection.hpp"
#include "commands/system.hpp"
#include "commands/kernel.hpp"
#include "commands/process.hpp"
#include "commands/memory.hpp"
#include "commands/files.hpp"
#include "commands/install.hpp"
#include "commands/discovery.hpp"
#include "commands/automation.hpp"
#include "commands/injection.hpp"
#include "commands/scanner.hpp"
#include "commands/code.hpp"
#include "commands/debugger.hpp"

#include "wire/ps4debug.hpp"
