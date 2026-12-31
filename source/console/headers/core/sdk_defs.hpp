#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define KERNEL_PRIO_FIFO_HIGHEST 0x100

#define SYSTEM_SERVICE_PARAM_ID_SYSTEM_NAME 6
#define USER_SERVICE_MAX_USER_NAME_LENGTH 16

#define SCE_NOTIFICATION_LOCAL_USER_ID_SYSTEM 0xFE

#define SCE_MONOTONIC 4

#define NET_CTL_INFO_ETHER_ADDR 2
#define NET_CTL_INFO_IP_ADDRESS 14
#define NET_CTL_INFO_NETMASK 15

struct app_info
{
  int32_t AppId;
  uint8_t _unknown0[12];
  char TitleId[10];
  uint8_t _unknown1[102];
};

static_assert(sizeof(app_info) == 128);

struct notify_request
{
  int32_t type, request_id, priority, message_id, target_id, user_id;
  int32_t unknown1, unknown2, app_id, error_number, unknown3;
  bool use_icon;
  char message[1024];
  char icon_uri[1024];
  char reserved[1024];
};

static_assert(offsetof(notify_request, message) == 45);

struct launch_app_params
{
  uint32_t size;
  int user_id;
#ifdef __ORBIS__
  int app_attr;
  int enable_crash_report;
#else
  int enable_crash_report;
  int reserved;
#endif
  uint64_t check_flag;
};

static_assert(sizeof(launch_app_params) == 24);
static_assert(offsetof(launch_app_params, check_flag) == 16);
#ifdef __ORBIS__
static_assert(offsetof(launch_app_params, enable_crash_report) == 12);
#else
static_assert(offsetof(launch_app_params, enable_crash_report) == 8);
#endif

constexpr uint64_t LAUNCH_SKIP_SYSTEM_UPDATE_CHECK = 2;

struct launch_uri_params
{
  unsigned int size;
  int user_id;
};

struct kernel_sw_info
{
  uint64_t pad0;
  char version_string[0x1C];
  uint32_t version;
  uint64_t pad1;
};

struct user_service_init_params
{
  uint32_t priority;
};

struct process_stats
{
  int32_t lo_data;
  uint32_t td_tid;
  timeval user_cpu_usage_time;
  timeval system_cpu_usage_time;
};

constexpr int CPU_USAGE_MAX_ENTRIES = 3072;

#ifdef __PROSPERO__
struct app_install_meta
{
  const char *uri;
  const char *ex_uri;
  const char *playgo_scenario_id;
  const char *content_id;
  const char *content_name;
  const char *icon_url;
  uint64_t reserved[8];
};

struct app_install_package
{
  char content_id[48];
  int content_type;
  int content_platform;
};

struct app_install_playgo
{
  char languages[30][8];
  char scenario_ids[64][3];
  char content_ids[64][48];
  uint8_t reserved[6480];
};

struct app_install_error
{
  int32_t code;
  int32_t version;
  char description[512];
  char type[9];
};

struct app_install_status
{
  char status[16];
  char source_type[8];
  uint32_t remaining_time;
  uint64_t downloaded_size;
  uint64_t initial_chunk_size;
  uint64_t total_size;
  uint32_t promote_progress;
  app_install_error error;
  int32_t local_copy_percent;
  bool copy_only;
};

static_assert(sizeof(app_install_meta) == 0x70);
static_assert(sizeof(app_install_playgo) == 0x2700);
#else
struct bgft_heap
{
  void *memory;
  size_t size;
};

struct bgft_param
{
  int user_id, entitlement_type;
  const char *id, *url, *extra_url, *name, *icon, *sku;
  uint32_t option;
  const char *scenario, *release, *type, *subtype;
  uint64_t size;
};

struct bgft_param_ex
{
  bgft_param param;
  uint32_t slot;
};

struct bgft_progress
{
  uint32_t bits;
  int error;
  uint64_t length, transferred, length_total, transferred_total;
  uint32_t index, count, remaining, remaining_total;
  int preparing, copying;
};

static_assert(sizeof(bgft_param) == 104 && sizeof(bgft_param_ex) == 112);
static_assert(sizeof(bgft_progress) == 64);
#endif

typedef struct SceNetEtherAddr
{
  uint8_t data[6];
} SceNetEtherAddr;

typedef union SceNetCtlInfo
{
  SceNetEtherAddr ether_addr;
  char ip_address[16];
  uint8_t _pad[256];
} SceNetCtlInfo;

extern "C"
{
#ifdef __PROSPERO__
  int get_page_table_stats(int vm, unsigned long long Table, int *totalOut,
                           int *AvailableOut);

  void sceKernelSetProcessName(const char *name);
  int sceKernelGetAppInfo(pid_t pid, app_info *info);
  int sceKernelGetThreadName(int id, char *out);
#endif

  int sceKernelLoadStartModule(const char *name, size_t argc, const void *argv,
                               unsigned int flags, int option, int ret);
  int sceShellCoreUtilRequestEjectDevice(const char *device);
  int sceKernelDlsym(int handle, const char *symbol, void **address);
  int sceKernelClockGettime(clockid_t clockId, struct timespec *outTime);

#ifdef __PROSPERO__
  int sceKernelGetCpuTemperature(int *out);
  int sceKernelGetSocSensorTemperature(int unk, int *out);
  int sceKernelGetCpuFrequency(void);
  int sceKernelGetCpuUsage(struct process_stats *out, int *size);

  int sceKernelGetHwSerialNumber(char *out);
  int sceKernelGetHwModelName(char *out);
  void sceKernelGetIdPs(void *ret);
  int sceKernelGetOpenPsIdForSystem(void *ret);
  int sceKernelGetProsperoSystemSwVersion(kernel_sw_info *sw);

  void sceKernelIccSetBuzzer(int type);
  int sceKernelIccIndicatorBootDone(void);
  int sceKernelIccIndicatorStandby(void);
  int sceKernelIccIndicatorStandbyBoot(void);
  int sceKernelIccIndicatorStandbyShutdown(void);
  int sceKernelIccIndicatorShutdown(void);
#endif

  int sceKernelSendNotificationRequest(int device, notify_request *request,
                                       size_t size, bool blocking);

#ifdef __PROSPERO__
  int sceNotificationSend(int userId, bool isLogged, const char *toast);
#endif

  int sceSystemServiceParamGetString(int paramId, char *buf, size_t bufSize);

  int sceSystemServiceGetAppIdOfBigApp(void);
#ifdef __PROSPERO__
  int sceSystemServiceGetAppIdOfRunningBigApp(void);
#endif

#ifdef __ORBIS__
  int sceLncUtilLaunchApp(const char *titleId, const char *args[],
                          launch_app_params *params);
#else
  int sceSystemServiceLaunchApp(const char *titleId, const char *args[],
                                launch_app_params *params);
#endif

#ifdef __ORBIS__
  int sceSysmoduleLoadModuleInternal(uint32_t id);
#endif

  int sceSystemStateMgrReboot();
  int sceSystemStateMgrTurnOff();
  int sceSystemStateMgrEnterStandby();

  int sceNetCtlInit(void);
  int sceNetCtlGetInfo(int size, SceNetCtlInfo *info);

  int sceUserServiceInitialize(user_service_init_params *params);
  int sceUserServiceGetForegroundUser(int *userId);
  int sceUserServiceGetUserName(int userId, char *outName, size_t nameSize);
  int sceUserServiceGetLoginUserIdList(int32_t *userIds);
}

#ifndef __PROSPERO__
void *libkernel_sym(const char *name);

#define NF_LATE_KERNEL_FN(ret, name, params, args, fail)                       \
  inline ret name params                                                       \
  {                                                                            \
    using fn_t = ret(*) params;                                                \
    static const fn_t fn = reinterpret_cast<fn_t>(libkernel_sym(#name));       \
    if (!fn)                                                                   \
      return fail;                                                             \
    return fn args;                                                            \
  }

NF_LATE_KERNEL_FN(int, get_page_table_stats,
                  (int vm, unsigned long long table, int *total, int *available),
                  (vm, table, total, available), -1)
NF_LATE_KERNEL_FN(void, sceKernelSetProcessName, (const char *name), (name), void())
NF_LATE_KERNEL_FN(int, sceKernelGetAppInfo, (pid_t pid, app_info *info), (pid, info), -1)
NF_LATE_KERNEL_FN(int, sceKernelGetThreadName, (int id, char *out), (id, out), -1)
NF_LATE_KERNEL_FN(int, sceKernelGetCpuTemperature, (int *out), (out), -1)
NF_LATE_KERNEL_FN(int, sceKernelGetSocSensorTemperature, (int unk, int *out), (unk, out), -1)
NF_LATE_KERNEL_FN(int, sceKernelGetCpuFrequency, (void), (), 0)
NF_LATE_KERNEL_FN(int, sceKernelGetCpuUsage, (struct process_stats * out, int *size), (out, size), -1)
NF_LATE_KERNEL_FN(int, sceKernelGetHwSerialNumber, (char *out), (out), -1)
NF_LATE_KERNEL_FN(int, sceKernelGetHwModelName, (char *out), (out), -1)
NF_LATE_KERNEL_FN(void, sceKernelGetIdPs, (void *ret), (ret), void())
NF_LATE_KERNEL_FN(int, sceKernelGetOpenPsIdForSystem, (void *ret), (ret), -1)
NF_LATE_KERNEL_FN(int, sceKernelGetSystemSwVersion, (kernel_sw_info * sw), (sw), -1)
NF_LATE_KERNEL_FN(void, sceKernelIccSetBuzzer, (int type), (type), void())
NF_LATE_KERNEL_FN(int, sceKernelIccIndicatorBootDone, (void), (), -1)
NF_LATE_KERNEL_FN(int, sceKernelIccIndicatorStandby, (void), (), -1)
NF_LATE_KERNEL_FN(int, sceKernelIccIndicatorStandbyBoot, (void), (), -1)
NF_LATE_KERNEL_FN(int, sceKernelIccIndicatorStandbyShutdown, (void), (), -1)
NF_LATE_KERNEL_FN(int, sceKernelIccIndicatorShutdown, (void), (), -1)

#undef NF_LATE_KERNEL_FN
#endif

inline int (*sceShellUIUtilLaunchByUri)(const char *uri,
                                        launch_uri_params *param) = nullptr;
