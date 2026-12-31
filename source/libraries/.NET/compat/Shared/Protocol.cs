using System;
using System.Runtime.InteropServices;

#if LIBFRAME4
namespace libframe4
{
    public partial class FRAME4
#else
namespace libdebug
{
    public partial class PS4DBG
#endif
    {
#if LIBFRAME4
        public static uint MAX_BREAKPOINTS = 30;
#else
        public static uint MAX_BREAKPOINTS = 10;
#endif
        public static uint MAX_WATCHPOINTS = 4;

        public enum CMDS : uint
        {
            CMD_VERSION = 0xBD000001,
#if LIBFRAME4
            CMD_UNLOAD = 0xBD0000FF,
#else
            CMD_EXT_FW_VERSION = 0xBD000500,
#endif

            CMD_PROC_LIST = 0xBDAA0001,
            CMD_PROC_READ = 0xBDAA0002,
            CMD_PROC_WRITE = 0xBDAA0003,
            CMD_PROC_MAPS = 0xBDAA0004,
#if LIBFRAME4
            CMD_PROC_INSTALL = 0xBDAA0005,
#else
            CMD_PROC_INTALL = 0xBDAA0005,
#endif
            CMD_PROC_CALL = 0xBDAA0006,
            CMD_PROC_ELF = 0xBDAA0007,
            CMD_PROC_PROTECT = 0xBDAA0008,
            CMD_PROC_SCAN = 0xBDAA0009,
            CMD_PROC_INFO = 0xBDAA000A,
            CMD_PROC_ALLOC = 0xBDAA000B,
            CMD_PROC_FREE = 0xBDAA000C,
#if LIBFRAME4
            CMD_PROC_SCAN_GET_RESULTS = 0xBDAA000D,
            CMD_PROC_SCAN_COUNT_RESULTS = 0xBDAA000E,
            CMD_PROC_PRX_LOAD = 0xBDAA000F,
            CMD_PROC_PRX_UNLOAD = 0xBDAA0010,
            CMD_PROC_PRX_LIST = 0xBDAA0011,
            CMD_PROC_AOB = 0xBDAA0012,
#endif

            CMD_DEBUG_ATTACH = 0xBDBB0001,
            CMD_DEBUG_DETACH = 0xBDBB0002,
            CMD_DEBUG_BREAKPT = 0xBDBB0003,
            CMD_DEBUG_WATCHPT = 0xBDBB0004,
            CMD_DEBUG_THREADS = 0xBDBB0005,
            CMD_DEBUG_STOPTHR = 0xBDBB0006,
            CMD_DEBUG_RESUMETHR = 0xBDBB0007,
            CMD_DEBUG_GETREGS = 0xBDBB0008,
            CMD_DEBUG_SETREGS = 0xBDBB0009,
            CMD_DEBUG_GETFPREGS = 0xBDBB000A,
            CMD_DEBUG_SETFPREGS = 0xBDBB000B,
            CMD_DEBUG_GETDBGREGS = 0xBDBB000C,
            CMD_DEBUG_SETDBGREGS = 0xBDBB000D,
            CMD_DEBUG_STOPGO = 0xBDBB0010,
            CMD_DEBUG_THRINFO = 0xBDBB0011,
            CMD_DEBUG_SINGLESTEP = 0xBDBB0012,
            CMD_DEBUG_EXT_STOPGO = 0xBDBB0500,

            CMD_KERN_BASE = 0xBDCC0001,
            CMD_KERN_READ = 0xBDCC0002,
            CMD_KERN_WRITE = 0xBDCC0003,
#if LIBFRAME4
            CMD_KERN_VM_MAP = 0xBDCC0004,
            CMD_KERN_RDMSR = 0xBDCC0005,
            CMD_KERN_PHYS_READ = 0xBDCC0006,
            CMD_KERN_PHYS_WRITE = 0xBDCC0007,
#endif

            CMD_CONSOLE_REBOOT = 0xBDDD0001,
            CMD_CONSOLE_END = 0xBDDD0002,
            CMD_CONSOLE_PRINT = 0xBDDD0003,
            CMD_CONSOLE_NOTIFY = 0xBDDD0004,
            CMD_CONSOLE_INFO = 0xBDDD0005,
#if LIBFRAME4
            CMD_CONSOLE_FANTHRESHOLD = 0xBDDD0006,
#endif
        }

        public enum CMD_STATUS : uint
        {
            CMD_SUCCESS = 0x80000000,
            CMD_ERROR = 0xF0000001,
            CMD_TOO_MUCH_DATA = 0xF0000002,
            CMD_DATA_NULL = 0xF0000003,
            CMD_ALREADY_DEBUG = 0xF0000004,
            CMD_INVALID_INDEX = 0xF0000005,
#if LIBFRAME4
            CMD_SCAN_NOTSTARTED = 0xF0000006,
#endif
        }

        [StructLayout(LayoutKind.Sequential, Pack = 1)]
        public struct CMDPacket
        {
            public uint magic;
            public uint cmd;
            public uint datalen;
        }

        public enum VM_PROTECTIONS : uint
        {
            VM_PROT_NONE = 0x00,
            VM_PROT_READ = 0x01,
            VM_PROT_WRITE = 0x02,
            VM_PROT_EXECUTE = 0x04,
            VM_PROT_DEFAULT = VM_PROT_READ | VM_PROT_WRITE,
#if LIBFRAME4
            VM_PROT_READEXEC = VM_PROT_READ | VM_PROT_EXECUTE,
#endif
            VM_PROT_ALL = VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE,
            VM_PROT_NO_CHANGE = 0x08,
            VM_PROT_COPY = 0x10,
            VM_PROT_WANTS_COPY = 0x10,
        }

        public enum WATCHPT_LENGTH : uint
        {
            DBREG_DR7_LEN_1 = 0x00,
            DBREG_DR7_LEN_2 = 0x01,
            DBREG_DR7_LEN_4 = 0x03,
            DBREG_DR7_LEN_8 = 0x02,
        }

        public enum WATCHPT_BREAKTYPE : uint
        {
            DBREG_DR7_EXEC = 0x00,
            DBREG_DR7_WRONLY = 0x01,
            DBREG_DR7_RDWR = 0x03,
        }

        public enum ScanValueType : byte
        {
            valTypeUInt8 = 0,
            valTypeInt8,
            valTypeUInt16,
            valTypeInt16,
            valTypeUInt32,
            valTypeInt32,
            valTypeUInt64,
            valTypeInt64,
            valTypeFloat,
            valTypeDouble,
            valTypeArrBytes,
            valTypeString,
        }

        public enum ScanCompareType : byte
        {
            ExactValue = 0,
            FuzzyValue,
            BiggerThan,
            SmallerThan,
            ValueBetween,
            IncreasedValue,
            IncreasedValueBy,
            DecreasedValue,
            DecreasedValueBy,
            ChangedValue,
            UnchangedValue,
            UnknownInitialValue,
        }
    }
}
