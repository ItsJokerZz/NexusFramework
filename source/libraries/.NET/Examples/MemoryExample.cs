using System.Runtime.InteropServices;
using NexusFramework;
using static NexusFramework.Definitions;

namespace NexusExamples;

public static class MemoryExample
{
    [StructLayout(LayoutKind.Sequential, Pack = 1)]
    public struct PlayerState
    {
        public int Health;
        public float X, Y, Z;
        public ulong Flags;
    }

    public static async Task Run(ExampleArgs args)
    {
        await using var session = await NexusSession.OpenAsync(args.Ip);
        var api = session.Api;

        var target = await Targets.RequireAsync(api, args, args.Arg(0), "example allocates, writes and frees memory");
        var proc = target.Target;

        var exe = await api.GetBaseAddress(proc);
        Console.WriteLine($"{exe.Module} at 0x{exe.Base:X} ({exe.Size:N0} bytes)");

        uint first = await api.ReadMemory<uint>(exe.Base, process: proc);
        byte[] head = await api.ReadMemory<byte[]>(exe.Base, 16, proc);
        Console.WriteLine($"  u32 0x{first:X8}, first 16 bytes {Convert.ToHexString(head)}");

        if (exe.End > exe.Base)
        {
            byte[] tail = await api.ReadMemoryPartial(exe.End - 0x10, 0x20, proc);
            Console.WriteLine($"  across the end of the image: {Convert.ToHexString(tail)}");
        }

        const uint Size = 0x4000;
        ulong buffer = await api.AllocateMemory(Size, MemoryProtection.ReadWrite, proc);
        Console.WriteLine($"Allocated 0x{Size:X} bytes at 0x{buffer:X}");

        try
        {
            await api.WriteMemory(buffer + 0x00, 1337, proc);
            await api.WriteMemory(buffer + 0x04, 3.5f, proc);
            await api.WriteMemory(buffer + 0x08, Math.PI, proc);
            await api.WriteMemory(buffer + 0x10, true, proc);
            await api.WriteMemory(buffer + 0x20, "Hello from C#", proc);

            Console.WriteLine($"  int    {await api.ReadMemory<int>(buffer + 0x00, process: proc)}");
            Console.WriteLine($"  float  {await api.ReadMemory<float>(buffer + 0x04, process: proc)}");
            Console.WriteLine($"  double {await api.ReadMemory<double>(buffer + 0x08, process: proc)}");
            Console.WriteLine($"  bool   {await api.ReadMemory<bool>(buffer + 0x10, process: proc)}");

            Console.WriteLine($"  string \"{await api.ReadMemory<string>(buffer + 0x20, process: proc)}\"");

            var player = new PlayerState { Health = 100, X = 1.5f, Y = -2f, Z = 10f, Flags = 0x5 };
            await WriteStructAsync(api, buffer + 0x100, player, proc);

            var copy = await ReadStructAsync<PlayerState>(api, buffer + 0x100, proc);
            Console.WriteLine($"  struct Health={copy.Health} Pos=({copy.X}, {copy.Y}, {copy.Z}) Flags=0x{copy.Flags:X}");

            await api.WriteMemory(buffer + 0x200, buffer + 0x300, proc);
            await api.WriteMemory(buffer + 0x310, 4242, proc);
            ulong address = await api.ResolvePointerChain(buffer + 0x200, [0x10], proc);
            Console.WriteLine($"  pointer chain -> 0x{address:X} = {await api.ReadMemory<int>(address, process: proc)}");

            await api.SetMemoryProtection(buffer, Size, MemoryProtection.Read, proc);

            foreach (var a in await api.GetAllocations(proc))
                Console.WriteLine($"  allocation {a} {a.Protection}, {a.Age.TotalSeconds:F0}s old");
        }
        finally
        {
            bool freed = await api.FreeMemory(buffer, Size, proc);
            Console.WriteLine(freed ? "Freed." : $"Could not free 0x{buffer:X}.");
        }
    }

    public static async Task<T> ReadStructAsync<T>(Library api, ulong address, ProcessTarget? process) where T : unmanaged
    {
        byte[] bytes = await api.ReadMemory<byte[]>(address, (uint)Marshal.SizeOf<T>(), process);
        return MemoryMarshal.Read<T>(bytes);
    }

    public static Task<byte[]> WriteStructAsync<T>(Library api, ulong address, T value, ProcessTarget? process) where T : unmanaged
    {
        byte[] bytes = new byte[Marshal.SizeOf<T>()];
        MemoryMarshal.Write(bytes, in value);
        return api.WriteMemory(address, bytes, process);
    }
}
