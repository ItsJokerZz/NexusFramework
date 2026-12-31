using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading.Tasks;
using static NexusFramework.Definitions;

namespace NexusFramework
{
    public partial class Library
    {
        public async Task GetProcessList()
        {
            var json = await CallAsync("get_proc_list").ConfigureAwait(false);

            ProcessList = Json.List(json, "LIST", item => new Definitions.ProcessList
            {
                AppId = Json.Int(item, "AID"),
                PID = Json.Int(item, "PID"),
                Exec = Json.Str(item, "EXEC"),
                TitleId = Json.Str(item, "TID"),
                ParentPID = Json.Int(item, "PPID"),
                Threads = Json.Int(item, "THREADS"),
                State = Json.Str(item, "STATE"),
                VirtualSize = Json.ULong(item, "VSIZE"),
                ResidentPages = Json.ULong(item, "RSS_PAGES"),
                Debugged = Json.Bool(item, "DEBUGGED"),
            });
        }

        public async Task<Definitions.ProcessList?> FindProcess(string name)
        {
            await GetProcessList().ConfigureAwait(false);
            return ProcessList.Find(p => string.Equals(p.Exec, name, StringComparison.OrdinalIgnoreCase) ||
                                         string.Equals(p.TitleId, name, StringComparison.OrdinalIgnoreCase));
        }

        public async Task<string?> GetProcessName(int pid)
        {
            await GetProcessList().ConfigureAwait(false);
            return ProcessList.Find(p => p.PID == pid)?.Exec;
        }

        public async Task GetProcessInfo(bool memoryMaps = true)
        {
            EnsureReady();
            Process.Clear();

            var json = await CallAsync("get_proc_info").ConfigureAwait(false);

            Process.AppID = Json.Int(json, "AID");
            Process.PID = Json.Int(json, "PID");
            Process.TitleID = Json.Str(json, "TID");
            Process.Executable = Json.Str(json, "EXEC");
            Process.Name = Json.Str(json, "NAME");
            Process.Region = Json.Str(json, "REGION");
            Process.SDKMinimum = Json.Float(json, "SDK");
            Process.AppType = Json.Str(json, "type", Json.Str(json, "TYPE"));
            Process.Version = Json.Float(json, "VER");
            Process.BaseAddress = Json.ULong(json, "BASE");
            Process.ModuleCount = Json.Int(json, "MODULES");

            if (memoryMaps && !Definitions.ShellUI_TIDs.Contains(Process.TitleID))
                Process.MemoryMaps = await GetVirtualMemoryMaps().ConfigureAwait(false) ?? new Definitions.MemoryEntry[0];
        }

        public async Task<ProcessDetails> GetProcessDetails(ProcessTarget? process = null)
        {
            var json = await CallAsync("get_proc_details", Utilities.Query(Utilities.Proc(process))).ConfigureAwait(false);

            return new ProcessDetails
            {
                PID = Json.Int(json, "PID"),
                ParentPID = Json.Int(json, "PPID"),
                Name = Json.Str(json, "NAME"),
                TitleId = Json.Str(json, "TID"),
                AppId = Json.Int(json, "AID"),
                State = Json.Str(json, "STATE"),
                Threads = Json.Int(json, "THREADS"),
                UserId = Json.Int(json, "UID"),
                Flags = Json.ULong(json, "FLAGS"),
                Nice = Json.Int(json, "NICE"),
                VirtualSize = Json.ULong(json, "VSIZE"),
                ResidentPages = Json.ULong(json, "RSS_PAGES"),
                RuntimeMicroseconds = Json.ULong(json, "RUNTIME_US"),
                StartTime = DateTimeOffset.FromUnixTimeSeconds(Json.Long(json, "START")),
                AuthId = Json.ULong(json, "AUTHID"),
                Debugged = Json.Bool(json, "DEBUGGED"),
                ModuleCount = Json.Int(json, "MODULES"),
                BaseAddress = Json.ULong(json, "BASE"),
                ExecutableName = Json.Str(json, "EXECUTABLE"),
                Path = Json.Str(json, "PATH"),
                ContentId = Json.Str(json, "CONTENT_ID"),
                MapCount = Json.Int(json, "MAPS"),
                MappedBytes = Json.ULong(json, "MAPPED"),
            };
        }

        public async Task<List<ThreadInfo>> GetProcessThreads(ProcessTarget? process = null)
        {
            var json = await CallAsync("get_proc_threads", Utilities.Query(Utilities.Proc(process))).ConfigureAwait(false);
            bool detailed = Json.Bool(json, "DETAILED");

            return Json.List(json, "THREADS", t => new ThreadInfo
            {
                Id = Json.Int(t, "ID"),
                Name = Json.Str(t, "NAME"),
                State = Json.Str(t, "STATE"),
                Priority = Json.Int(t, "PRIORITY"),
                PriorityClass = Json.Int(t, "PRIORITY_CLASS"),
                Nice = Json.Int(t, "NICE"),
                LastCpu = Json.Int(t, "CPU"),
                RuntimeMicroseconds = Json.ULong(t, "RUNTIME_US"),
                UserMicroseconds = Json.ULong(t, "USER_US"),
                SystemMicroseconds = Json.ULong(t, "SYSTEM_US"),
                WaitChannel = Json.Str(t, "WAIT"),
                Detailed = detailed,
            });
        }

        public async Task<ModuleBase> GetBaseAddress(ProcessTarget? process = null, string? module = null)
        {
            var json = await CallAsync("get_base_address",
                Utilities.Query(Utilities.Proc(process), ("module", module))).ConfigureAwait(false);

            return new ModuleBase
            {
                Pid = Json.Int(json, "PID"),
                Module = Json.Str(json, "MODULE"),
                Handle = Json.UInt(json, "HANDLE"),
                Base = Json.Hex(json, "BASE"),
                End = Json.Hex(json, "END"),
                Size = Json.ULong(json, "SIZE"),
                Entry = Json.Hex(json, "ENTRY"),
            };
        }

        public async Task SuspendProcess(ProcessTarget? process = null)
        {
            await CallAsync("suspend_process", Utilities.Query(Utilities.Proc(process))).ConfigureAwait(false);
        }

        public async Task KillProcess(ProcessTarget process)
        {
            if (process == null)
                throw new ArgumentNullException(nameof(process));

            await CallAsync("kill_process", Utilities.Query(Utilities.Proc(process))).ConfigureAwait(false);
        }

        public async Task ResumeProcess(ProcessTarget? process = null)
        {
            await CallAsync("resume_process", Utilities.Query(Utilities.Proc(process))).ConfigureAwait(false);
        }
    }
}
