using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Runtime.CompilerServices;

namespace NexusCompat
{
    internal static class Dependencies
    {
        private static readonly Dictionary<string, Assembly> Loaded =
            new Dictionary<string, Assembly>(StringComparer.OrdinalIgnoreCase);

        [ModuleInitializer]
        internal static void Initialize() => AppDomain.CurrentDomain.AssemblyResolve += Resolve;

        private static Assembly Resolve(object sender, ResolveEventArgs args)
        {
            string name = new AssemblyName(args.Name).Name;

            lock (Loaded)
            {
                if (!Loaded.TryGetValue(name, out Assembly assembly))
                {
                    assembly = name.Equals("NexusFramework", StringComparison.OrdinalIgnoreCase)
                        ? LoadBeside(name)
                        : LoadBundled(name);

                    if (assembly != null)
                        Loaded[name] = assembly;
                }

                return assembly;
            }
        }

        private static Assembly LoadBeside(string name)
        {
            string here = Path.GetDirectoryName(typeof(Dependencies).Assembly.Location);
            if (string.IsNullOrEmpty(here))
                here = AppDomain.CurrentDomain.BaseDirectory;

            string path = Path.Combine(here, name + ".dll");
            return File.Exists(path) ? Assembly.LoadFrom(path) : null;
        }

        private static Assembly LoadBundled(string name)
        {
            bool netFramework = typeof(object).Assembly.GetName().Name == "mscorlib";

            using (Stream stream = typeof(Dependencies).Assembly.GetManifestResourceStream(
                       (netFramework ? "netfx/" : "core/") + name))
            {
                if (stream == null)
                    return null;

                using (var data = new MemoryStream())
                {
                    stream.CopyTo(data);
                    return Assembly.Load(data.ToArray());
                }
            }
        }
    }
}

namespace System.Runtime.CompilerServices
{
    [AttributeUsage(AttributeTargets.Method)]
    internal sealed class ModuleInitializerAttribute : Attribute { }
}
