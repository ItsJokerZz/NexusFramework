#include "headers.hpp"

namespace
{
  std::atomic<bool> g_ready{false};
  pthread_mutex_t g_mutex;

  struct KernelLock
  {
    const bool held = g_ready.load(std::memory_order_acquire);

    KernelLock()
    {
      if (held)
        pthread_mutex_lock(&g_mutex);
    }

    ~KernelLock()
    {
      if (held)
        pthread_mutex_unlock(&g_mutex);
    }

    KernelLock(const KernelLock &) = delete;
    KernelLock &operator=(const KernelLock &) = delete;
  };
}

void kernel_lock_init()
{
  pthread_mutexattr_t attr;

  pthread_mutexattr_init(&attr);
  pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init(&g_mutex, &attr);
  pthread_mutexattr_destroy(&attr);

  g_ready.store(true, std::memory_order_release);
}

#define KERNEL_WRAP(ret, name, params, args)                                   \
  ret __real_##name params;                                                    \
  ret __wrap_##name params                                                     \
  {                                                                            \
    KernelLock lock;                                                           \
    return __real_##name args;                                                 \
  }                                                                            \
  static_assert(std::is_same_v<decltype(&__wrap_##name), decltype(&name)>,     \
                #name " does not match the SDK's declaration");

extern "C"
{
  KERNEL_WRAP(int, kernel_copyin, (const void *uaddr, unsigned long kaddr, unsigned long len), (uaddr, kaddr, len))
  KERNEL_WRAP(int, kernel_copyout, (unsigned long kaddr, void *uaddr, unsigned long len), (kaddr, uaddr, len))

  KERNEL_WRAP(long, kernel_dynlib_dlsym, (int pid, unsigned int handle, const char *sym), (pid, handle, sym))
  KERNEL_WRAP(unsigned long, kernel_dynlib_entry_addr, (int pid, unsigned int handle), (pid, handle))
  KERNEL_WRAP(unsigned long, kernel_dynlib_fini_addr, (int pid, unsigned int handle), (pid, handle))
  KERNEL_WRAP(int, kernel_dynlib_handle, (int pid, const char *basename, unsigned int *handle), (pid, basename, handle))
  KERNEL_WRAP(unsigned long, kernel_dynlib_init_addr, (int pid, unsigned int handle), (pid, handle))
  KERNEL_WRAP(unsigned long, kernel_dynlib_mapbase_addr, (int pid, unsigned int handle), (pid, handle))
  KERNEL_WRAP(int, kernel_dynlib_obj, (int pid, unsigned int handle, dynlib_obj_t *obj), (pid, handle, obj))
  KERNEL_WRAP(long, kernel_dynlib_resolve, (int pid, unsigned int handle, const char *nid), (pid, handle, nid))

  KERNEL_WRAP(unsigned int, kernel_get_fw_version, (void), ())
  KERNEL_WRAP(unsigned long, kernel_get_proc, (int pid), (pid))
  KERNEL_WRAP(unsigned long, kernel_get_proc_currdir, (int pid), (pid))
  KERNEL_WRAP(unsigned long, kernel_get_proc_file, (int pid, int fd), (pid, fd))
  KERNEL_WRAP(unsigned long, kernel_get_proc_jaildir, (int pid), (pid))
  KERNEL_WRAP(unsigned long, kernel_get_proc_rootdir, (int pid), (pid))
  KERNEL_WRAP(unsigned long, kernel_get_proc_thread, (int pid, int tid), (pid, tid))
  KERNEL_WRAP(unsigned long, kernel_get_proc_ucred, (int pid), (pid))
  KERNEL_WRAP(int, kernel_get_qaflags, (unsigned char qaflags[16]), (qaflags))
  KERNEL_WRAP(unsigned long, kernel_get_root_vnode, (void), ())
  KERNEL_WRAP(unsigned long, kernel_get_ucred_authid, (int pid), (pid))
  KERNEL_WRAP(int, kernel_get_ucred_caps, (int pid, unsigned char caps[16]), (pid, caps))
  KERNEL_WRAP(unsigned long, kernel_get_ucred_prison, (int pid), (pid))

  KERNEL_WRAP(unsigned int, kernel_getint, (unsigned long addr), (addr))
  KERNEL_WRAP(unsigned long, kernel_getlong, (unsigned long addr), (addr))
  KERNEL_WRAP(unsigned short, kernel_getshort, (unsigned long addr), (addr))

  KERNEL_WRAP(int, kernel_mprotect, (int pid, unsigned long addr, unsigned long size, int prot), (pid, addr, size, prot))
  KERNEL_WRAP(int, kernel_patch, (unsigned long addr, const void *before, const void *after, unsigned short size), (addr, before, after, size))
  KERNEL_WRAP(int, kernel_proc_copyin, (int pid, const void *buf, unsigned long addr, unsigned long len), (pid, buf, addr, len))
  KERNEL_WRAP(int, kernel_proc_copyout, (int pid, unsigned long addr, void *buf, unsigned long len), (pid, addr, buf, len))

  KERNEL_WRAP(int, kernel_set_proc_currdir, (int pid, unsigned long vnode), (pid, vnode))
  KERNEL_WRAP(int, kernel_set_proc_jaildir, (int pid, unsigned long vnode), (pid, vnode))
  KERNEL_WRAP(int, kernel_set_proc_rootdir, (int pid, unsigned long vnode), (pid, vnode))
  KERNEL_WRAP(int, kernel_set_qaflags, (const unsigned char qaflags[16]), (qaflags))
  KERNEL_WRAP(int, kernel_set_ucred_authid, (int pid, unsigned long authid), (pid, authid))
  KERNEL_WRAP(int, kernel_set_ucred_caps, (int pid, const unsigned char caps[16]), (pid, caps))
  KERNEL_WRAP(int, kernel_set_ucred_prison, (int pid, unsigned long prison), (pid, prison))
  KERNEL_WRAP(int, kernel_set_ucred_uid, (int pid, unsigned int uid), (pid, uid))

#ifdef __ORBIS__
  KERNEL_WRAP(unsigned long, kernel_find_pattern, (unsigned long addr, unsigned int len, const char *pattern), (addr, len, pattern))
#endif
#ifdef __PROSPERO__
  KERNEL_WRAP(int, kernel_overlap_sockets, (int pid, int master_sock, int victim_sock), (pid, master_sock, victim_sock))
#endif
}

#undef KERNEL_WRAP

#ifndef __PROSPERO__
void *libkernel_sym(const char *name)
{
  static unsigned handle = 0;
  static bool searched = false;

  if (!searched)
  {
    searched = true;
    for (const char *module : {"libkernel_sys.sprx", "libkernel.sprx", "libkernel_web.sprx"})
      if (kernel_dynlib_handle(getpid(), module, &handle) == 0)
        break;
      else
        handle = 0;
  }

  const long address = handle ? kernel_dynlib_dlsym(getpid(), handle, name) : 0;
  if (address > 0)
    return reinterpret_cast<void *>(address);

  log_message("[init] %s is not in this firmware's libkernel; it is skipped", name);
  return nullptr;
}
#endif
