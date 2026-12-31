using System;

namespace NexusFramework
{
    public class NexusFrameworkException : Exception
    {
        public NexusFrameworkException()
        {
        }

        public NexusFrameworkException(string message)
            : base(message)
        {
        }

        public NexusFrameworkException(string message, Exception inner)
            : base(message, inner)
        {
        }
    }

    public class TargetNotConnectedException : NexusFrameworkException
    {
        public TargetNotConnectedException()
            : base("The target device is not connected.")
        {
        }

        public TargetNotConnectedException(string message)
            : base(message)
        {
        }

        public TargetNotConnectedException(string message, Exception inner)
            : base(message, inner)
        {
        }
    }

    public class InvalidResponseException : NexusFrameworkException
    {
        public InvalidResponseException()
            : base("The response from the target was invalid.")
        {
        }

        public InvalidResponseException(string message)
            : base(message)
        {
        }

        public InvalidResponseException(string message, Exception inner)
            : base(message, inner)
        {
        }
    }

    public class NexusApiException : NexusFrameworkException
    {
        public Definitions.ApiErrorCode Code { get; }

        public string Detail { get; }

        public string Command { get; }

        public int HttpStatus { get; internal set; } = 200;

        public bool IsTransient => Code == Definitions.ApiErrorCode.TargetBusy;

        public NexusApiException(Definitions.ApiErrorCode code, string message, string detail, string command)
            : base(string.IsNullOrEmpty(detail)
                ? $"API Error ({command}): {message}"
                : $"API Error ({command}): {message} [{detail}]")
        {
            Code = code;
            Detail = detail ?? string.Empty;
            Command = command;
        }

        internal static NexusApiException Create(Definitions.ApiErrorCode code, string message, string detail,
            string command, int httpStatus)
        {
            NexusApiException ex = code switch
            {
                Definitions.ApiErrorCode.NotConnected => new NexusNotConnectedException(message, detail, command),
                Definitions.ApiErrorCode.InvalidCommand => new NexusInvalidCommandException(message, detail, command),
                Definitions.ApiErrorCode.InvalidArguments => new NexusInvalidArgumentsException(message, detail, command),
                Definitions.ApiErrorCode.NoOpenApp => new NexusNoOpenAppException(message, detail, command),
                Definitions.ApiErrorCode.PS4Only or Definitions.ApiErrorCode.PS5Only
                    => new NexusPlatformException(code, message, detail, command),
                Definitions.ApiErrorCode.TargetBusy => new NexusTargetBusyException(message, detail, command),
                Definitions.ApiErrorCode.NotAttached or Definitions.ApiErrorCode.NotStopped
                    => new NexusDebuggerStateException(code, message, detail, command),
                Definitions.ApiErrorCode.NotFound => new NexusNotFoundException(message, detail, command),
                Definitions.ApiErrorCode.LimitReached => new NexusLimitReachedException(message, detail, command),
                Definitions.ApiErrorCode.OperationFailed => new NexusOperationFailedException(message, detail, command),
                _ => new NexusApiException(code, message, detail, command),
            };

            ex.HttpStatus = httpStatus;
            return ex;
        }
    }

    public class NexusNotConnectedException : NexusApiException
    {
        public NexusNotConnectedException(string message, string detail, string command)
            : base(Definitions.ApiErrorCode.NotConnected, message, detail, command)
        {
        }
    }

    public class NexusInvalidCommandException : NexusApiException
    {
        public NexusInvalidCommandException(string message, string detail, string command)
            : base(Definitions.ApiErrorCode.InvalidCommand, message, detail, command)
        {
        }
    }

    public class NexusInvalidArgumentsException : NexusApiException
    {
        public NexusInvalidArgumentsException(string message, string detail, string command)
            : base(Definitions.ApiErrorCode.InvalidArguments, message, detail, command)
        {
        }
    }

    public class NexusNoOpenAppException : NexusApiException
    {
        public NexusNoOpenAppException(string message, string detail, string command)
            : base(Definitions.ApiErrorCode.NoOpenApp, message, detail, command)
        {
        }
    }

    public class NexusPlatformException : NexusApiException
    {
        public NexusPlatformException(Definitions.ApiErrorCode code, string message, string detail, string command)
            : base(code, message, detail, command)
        {
        }
    }

    public class NexusTargetBusyException : NexusApiException
    {
        public NexusTargetBusyException(string message, string detail, string command)
            : base(Definitions.ApiErrorCode.TargetBusy, message, detail, command)
        {
        }
    }

    public class NexusDebuggerStateException : NexusApiException
    {
        public NexusDebuggerStateException(Definitions.ApiErrorCode code, string message, string detail, string command)
            : base(code, message, detail, command)
        {
        }
    }

    public class NexusNotFoundException : NexusApiException
    {
        public NexusNotFoundException(string message, string detail, string command)
            : base(Definitions.ApiErrorCode.NotFound, message, detail, command)
        {
        }
    }

    public class NexusLimitReachedException : NexusApiException
    {
        public NexusLimitReachedException(string message, string detail, string command)
            : base(Definitions.ApiErrorCode.LimitReached, message, detail, command)
        {
        }
    }

    public class NexusOperationFailedException : NexusApiException
    {
        public NexusOperationFailedException(string message, string detail, string command)
            : base(Definitions.ApiErrorCode.OperationFailed, message, detail, command)
        {
        }
    }

    public class NexusConnectionException : NexusFrameworkException
    {
        public string Host { get; }

        public int Port { get; }

        public string Command { get; }

        public System.Net.Sockets.SocketError? SocketError { get; }

        public bool RequestMayHaveRun { get; }

        public NexusConnectionException(string host, int port, string command, string message,
            System.Net.Sockets.SocketError? socketError, bool requestMayHaveRun, Exception? inner)
            : base(message, inner!)
        {
            Host = host;
            Port = port;
            Command = command;
            SocketError = socketError;
            RequestMayHaveRun = requestMayHaveRun;
        }
    }

    public class PayloadLoaderNotFoundException : NexusFrameworkException
    {
        public string Host { get; }

        public PayloadLoaderNotFoundException(string host, string message)
            : base(message)
        {
            Host = host;
        }
    }

    public class NexusTimeoutException : NexusFrameworkException
    {
        public string Command { get; }

        public TimeSpan Timeout { get; }

        public NexusTimeoutException(string command, TimeSpan timeout)
            : base($"'{command}' did not answer within {timeout.TotalSeconds:F0}s.")
        {
            Command = command;
            Timeout = timeout;
        }
    }

    public class InvalidJsonException : NexusFrameworkException
    {
        public InvalidJsonException()
            : base("The response from the target was not valid JSON.")
        {
        }

        public InvalidJsonException(string message)
            : base(message)
        {
        }

        public InvalidJsonException(string message, Exception inner)
            : base(message, inner)
        {
        }
    }
}
