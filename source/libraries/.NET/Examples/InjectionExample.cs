using NexusFramework;
using static NexusFramework.Definitions;

namespace NexusExamples;

public static class InjectionExample
{
    public static async Task Run(ExampleArgs args)
    {
        await using var session = await NexusSession.OpenAsync(args.Ip);
        var api = session.Api;

        var target = await Targets.RequireAsync(api, args, args.Arg(0), "example calls functions and runs shellcode");
        var proc = target.Target;

        await RemoteCalls(api, proc);
        await Shellcode(api, proc);

        if (args.Option("sprx") is { } sprx)
            await LoadModule(api, proc, sprx);

        if (args.Option("elf") is { } elf)
        {
            var loaded = await api.LoadELF(elf, proc);
            Console.WriteLine($"ELF {elf}: base 0x{loaded?.Base:X}, entry 0x{loaded?.Entry:X}, {loaded?.Size:N0} bytes");
        }
    }

    private static async Task RemoteCalls(Library api, ProcessTarget proc)
    {
        var modules = await api.GetModules(proc);
        string kernelName = modules.FirstOrDefault(m => m.Name.StartsWith("libkernel", StringComparison.OrdinalIgnoreCase))?.Name ?? "libkernel.sprx";
        string libcName = modules.FirstOrDefault(m => m.Name.StartsWith("libSceLibcInternal", StringComparison.OrdinalIgnoreCase))?.Name ?? "libSceLibcInternal.sprx";

        int libkernel = await api.GetModuleHandle(kernelName, proc);
        int libc = await api.GetModuleHandle(libcName, proc);
        Console.WriteLine($"{kernelName} handle {libkernel}, {libcName} handle {libc}");

        ulong getpid = await api.ResolveSymbol(libkernel, "getpid", proc);
        ulong strlen = await api.ResolveSymbol(libc, "strlen", proc);
        ulong memcpy = await api.ResolveSymbol(libc, "memcpy", proc);
        ulong snprintf = await api.ResolveSymbol(libc, "snprintf", proc);

        ulong pid = await api.RemoteCallMethod(proc, getpid);
        Console.WriteLine($"getpid() = {pid}");

        ulong length = await api.RemoteCallMethod(proc, strlen, false, "Hello from C#");
        Console.WriteLine($"strlen(\"Hello from C#\") = {length}");

        ulong buffer = await api.AllocateMemory(0x4000, MemoryProtection.ReadWrite, proc);
        try
        {
            await api.RemoteCallMethod(proc, memcpy, false, buffer, new byte[] { 0xDE, 0xAD, 0xBE, 0xEF }, 4);
            Console.WriteLine($"memcpy -> {Convert.ToHexString(await api.ReadMemory<byte[]>(buffer, 4, proc))}");

            await api.RemoteCallMethod(proc, snprintf, false, buffer + 0x100, 64, "pi is about %.4f", Math.PI);
            Console.WriteLine($"snprintf -> \"{await api.ReadMemory<string>(buffer + 0x100, process: proc)}\"");

            try
            {
                ulong lroundf = await api.ResolveSymbol(libc, "lroundf", proc);
                Console.WriteLine($"lroundf(2.6f) = {(long)await api.RemoteCallMethod(proc, lroundf, false, 2.6f)}");
            }
            catch (NexusApiException ex)
            {
                Console.WriteLine($"lroundf not resolved ({ex.Code}); skipped.");
            }
        }
        finally
        {
            await api.FreeMemory(buffer, 0x4000, proc);
        }
    }

    private static async Task Shellcode(Library api, ProcessTarget proc)
    {
        string path = Path.Combine(Path.GetTempPath(), "nexus-return42.bin");
        await File.WriteAllBytesAsync(path, [0xB8, 0x2A, 0x00, 0x00, 0x00, 0xC3]);

        try
        {
            var code = await api.InstallShellcode(path, proc);
            Console.WriteLine($"Shellcode at 0x{code.Entry:X} ({code.Size} bytes)");

            ulong result = await api.RemoteCallMethod(proc, code.Entry);
            Console.WriteLine($"It returned {result}");

            await api.RemoveShellcode(code, proc);
        }
        finally
        {
            File.Delete(path);
        }
    }

    private static async Task LoadModule(Library api, ProcessTarget proc, string localPath)
    {
        if (!File.Exists(localPath))
            throw new UsageException($"No such file: {localPath}");

        var module = await api.LoadModuleFromFile(localPath, proc)
            ?? throw new InvalidOperationException("LoadModuleFromFile returned nothing.");

        Console.WriteLine($"{module.Name}: handle {module.Handle}, base 0x{module.Base:X}" +
                          (module.AlreadyLoaded ? " (was already loaded)" : "") +
                          (module.PluginLoadResult is int r ? $", plugin_load returned {r}" : ""));

        if (module.LoadedByNexus)
        {
            await api.UnloadModule(module, proc);
            Console.WriteLine("Unloaded.");
        }
    }
}
