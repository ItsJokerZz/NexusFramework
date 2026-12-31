using System;
using System.IO;
using System.Net.Sockets;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

namespace NexusFramework
{
    public partial class Library
    {
        private const int KernelLogPort = 7000;

        public static async Task ReadKernelLog(string address, Action<string> onLine, CancellationToken cancellationToken)
        {
            if (string.IsNullOrWhiteSpace(address))
                throw new ArgumentException("The console's address is required.", nameof(address));
            if (onLine == null)
                throw new ArgumentNullException(nameof(onLine));

            using var client = new TcpClient();
            using var stop = cancellationToken.Register(client.Close);

            try
            {
                await client.ConnectAsync(address, KernelLogPort).ConfigureAwait(false);

                using var reader = new StreamReader(client.GetStream(), Encoding.UTF8);
                while (await reader.ReadLineAsync().ConfigureAwait(false) is string line)
                    onLine(line);
            }
            catch (Exception) when (cancellationToken.IsCancellationRequested)
            {
            }
            catch (Exception ex) when (ex is SocketException || ex is IOException)
            {
                throw Utilities.ConnectionFailure(address, KernelLogPort, "klog", ex);
            }
        }
    }
}
