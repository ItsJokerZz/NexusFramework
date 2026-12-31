#include "headers.hpp"

namespace cmds
{
  namespace kernel
  {
    void get_kern_base()
    {
#ifdef __PROSPERO__
      send_response(to_hex(KERNEL_ADDRESS_TEXT_BASE));
#else
      send_response(to_hex(KERNEL_ADDRESS_IMAGE_BASE));
#endif
    }

    void get_kern_layout()
    {
      const kmem::layout layout = kmem::get_layout();
      const kmem::code_access access = kmem::get_code_access();

      send_response({{"TEXT", to_hex(layout.text)},
                     {"DATA", to_hex(layout.data)},
                     {"DATA_END", to_hex(layout.data_end)},
                     {"DMAP", to_hex(layout.dmap)},
                     {"KERNEL_PATCHES", access.rwx},
                     {"CODE_PAGES_OPEN", access.pages_open},
                     {"CODE_OPEN", access.open()}});
    }

    void read_kern_memory()
    {
      const uintptr_t address = need_number("address", 16);
      const uint64_t length = need_number("length");

      if (!length || length > MAX_TRANSFER)
        return send_error_response(INVALID_ARGS, "length must be 1 to 64MB");

      const std::string refused = kmem::refusal(address, length);
      if (!refused.empty())
        return send_error_response(INVALID_ARGS, "not read: " + refused);

      std::vector<uint8_t> buffer = request_buffer(length, "the kernel read");

      errno = 0;
      if (kernel_copyout(static_cast<intptr_t>(address), buffer.data(), length) != 0)
      {
        const int err = errno;
        return send_error_response(OPERATION_FAILED,
                                   errno_text("kernel_copyout of " + std::to_string(length) +
                                                  " bytes at " + to_hex(address) + " failed",
                                              err));
      }

      memory::send_memory(buffer.data(), buffer.size(), param_bool("raw", false));
    }

    void write_kern_memory()
    {
      const uintptr_t address = need_number("address", 16);

      std::vector<uint8_t> buffer;
      if (!decode_hex(param("data"), buffer))
        return send_error_response(INVALID_ARGS, "data= must be hex bytes");

      const std::string refused = kmem::refusal(address, buffer.size());
      if (!refused.empty())
        return send_error_response(INVALID_ARGS, "not written: " + refused);

      errno = 0;
      if (kernel_copyin(buffer.data(), static_cast<intptr_t>(address), buffer.size()) != 0)
      {
        const int err = errno;
        return send_error_response(OPERATION_FAILED,
                                   errno_text("kernel_copyin of " + std::to_string(buffer.size()) +
                                                  " bytes at " + to_hex(address) + " failed",
                                              err));
      }

      send_response(SUCCESS_MESSAGE);
    }

    static constexpr size_t DUMP_CHUNK = 0x4000;

    static std::string dump_name()
    {
#ifdef __PROSPERO__
      return "ps5-" + g_system_info.firmware_str() + "-kernel.bin";
#else
      return "ps4-" + g_system_info.firmware_str() + "-kernel.elf";
#endif
    }

    static void send_kernel()
    {
      const uint64_t size = kmem::image_size();
      const std::string file = dump_name();
      std::vector<uint8_t> buf(DUMP_CHUNK);

      if (!begin_download(size, file))
        return end_download();

      for (uint64_t offset = 0; offset < size; offset += buf.size())
      {
        const size_t len = std::min<uint64_t>(buf.size(), size - offset);
        if (!kmem::read_image(offset, buf.data(), len))
          memset(buf.data(), 0, len);
        if (!send_chunk(buf.data(), len))
          break;
      }

      log_message("[dump] kernel sent as %s", file.c_str());
      end_download();
    }

    static std::string save_kernel(const char *path)
    {
      const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0777);
      if (fd < 0)
      {
        const int err = errno;
        return errno_text(std::string("cannot create ") + path, err);
      }

      const uint64_t size = kmem::image_size();
      std::vector<uint8_t> buf(DUMP_CHUNK);
      std::string failed;

      for (uint64_t offset = 0; failed.empty() && offset < size; offset += buf.size())
      {
        const size_t len = std::min<uint64_t>(buf.size(), size - offset);

        errno = 0;
        if (!kmem::read_image(offset, buf.data(), len))
        {
          const int err = errno;
          failed = errno_text("kernel_copyout failed at offset " + to_hex(offset), err);
        }
        else if (write(fd, buf.data(), len) != (ssize_t)len)
        {
          const int err = errno;
          failed = errno_text(std::string("writing ") + path + " failed at offset " + to_hex(offset), err);
        }
      }

      if (close(fd) != 0 && failed.empty())
      {
        const int err = errno;
        failed = errno_text(std::string("closing ") + path + " failed", err);
      }

      if (failed.empty())
        return "";

      unlink(path);
      return failed + "; the partial dump was removed";
    }

    void dump_kernel()
    {
      if (!kmem::get_code_access().open())
        return send_error_response(OPERATION_FAILED,
                                   "the hypervisor keeps this kernel's code execute-only, and reading "
                                   "it would panic the console; it needs a hypervisor exploit first");

      if (param_bool("download", false))
        return send_kernel();

#ifdef __PROSPERO__
      constexpr const char *PATH = DATA_DIR "kernel.bin";
#else
      constexpr const char *PATH = DATA_DIR "kernel.elf";
#endif

      const std::string failed = save_kernel(PATH);
      if (!failed.empty())
        return send_error_response(OPERATION_FAILED, failed);

      notify_debug("Dumped kernel to %s", PATH);
      send_response(SUCCESS_MESSAGE);
    }

    void read_msr()
    {
      const uint64_t reg = need_number("register", 16);
      if (reg > 0xFFFFFFFF)
        return send_error_response(INVALID_ARGS, "register= is a 32-bit number, such as 0xC0000080");

      uint64_t value = 0;
      std::string error;
      if (!kmem::read_msr((uint32_t)reg, value, error))
        return send_error_response(OPERATION_FAILED, error);

      send_response({{"REGISTER", to_hex(reg)}, {"VALUE", to_hex(value)}});
    }

    static const char *region_name(const kmem::mapping &m, const kmem::layout &layout)
    {
      if (layout.dmap && m.start >= layout.dmap && m.start < layout.dmap + (1ull << 39))
        return "dmap";

      if (layout.data_end && m.start >= layout.data && m.start < layout.data_end)
        return "data";

#ifdef __PROSPERO__
      const bool image = m.start >= layout.text && m.start < layout.data;
#else
      const bool image = m.start >= layout.text && m.start < layout.text + KERNEL_IMAGE_SIZE;
#endif
      return image ? "kernel" : "";
    }

    void get_kern_maps()
    {
      uint64_t max = 20000;
      param_number("max", max);
      max = std::max<uint64_t>(1, std::min<uint64_t>(max, 200000));

      const bool with_dmap = param_bool("dmap", false);
      const kmem::layout layout = kmem::get_layout();

      std::vector<kmem::mapping> maps;
      std::string error;

      if (!kmem::list_mappings(max, maps, error))
        return send_error_response(OPERATION_FAILED, error);

      json list = json::array();

      for (const kmem::mapping &m : maps)
      {
        const char *name = region_name(m, layout);
        if (!with_dmap && !strcmp(name, "dmap"))
          continue;

        list.push_back({{"NAME", name},
                        {"START", to_hex(m.start)},
                        {"END", to_hex(m.end)},
                        {"PHYSICAL", to_hex(m.physical)},
                        {"PROT", m.prot}});
      }

      send_response({{"COUNT", list.size()}, {"TRUNCATED", maps.size() >= max}, {"LIST", list}});
    }

    void read_phys_memory()
    {
      const uint64_t address = need_number("address", 16);
      const uint64_t length = need_number("length");

      if (!length || length > MAX_TRANSFER)
        return send_error_response(INVALID_ARGS, "length must be 1 to 64MB");

      const std::string refused = kmem::physical_refusal(address, length);
      if (!refused.empty())
        return send_error_response(INVALID_ARGS, "not read: " + refused);

      std::vector<uint8_t> buffer = request_buffer(length, "the physical read");

      if (kernel_copyout(KERNEL_ADDRESS_DMAP_BASE + address, buffer.data(), length))
        return send_error_response(OPERATION_FAILED,
                                   errno_text("reading physical " + to_hex(address) + " failed", errno));

      memory::send_memory(buffer.data(), buffer.size(), param_bool("raw", false));
    }

    void write_phys_memory()
    {
      const uint64_t address = need_number("address", 16);

      std::vector<uint8_t> buffer;
      if (!decode_hex(param("data"), buffer))
        return send_error_response(INVALID_ARGS, "data= must be hex bytes");

      const std::string refused = kmem::physical_refusal(address, buffer.size());
      if (!refused.empty())
        return send_error_response(INVALID_ARGS, "not written: " + refused);

      if (kernel_copyin(buffer.data(), KERNEL_ADDRESS_DMAP_BASE + address, buffer.size()))
        return send_error_response(OPERATION_FAILED,
                                   errno_text("writing physical " + to_hex(address) + " failed", errno));

      send_response(SUCCESS_MESSAGE);
    }
  }
}
