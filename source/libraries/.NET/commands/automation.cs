using System.Collections.Generic;
using System.Linq;
using System.Text.Json;
using System.Threading.Tasks;

namespace NexusFramework
{
    public partial class Library
    {
        public async Task<Definitions.AccessList> GetAccessList()
            => ParseAccessList(await CallAsync("access_list").ConfigureAwait(false));

        public async Task<Definitions.AccessList> SetAccessList(IEnumerable<string> addresses)
            => ParseAccessList(await PostAsync("access_list",
                new Dictionary<string, object> { ["addresses"] = addresses.ToArray() }).ConfigureAwait(false));

        public async Task<List<Definitions.StartupCommand>> GetStartupCommands()
            => Json.List(await CallAsync("startup_commands").ConfigureAwait(false), "COMMANDS", ParseStartupCommand);

        public async Task<List<Definitions.StartupCommand>> SetStartupCommands(IEnumerable<Definitions.StartupCommand> commands)
        {
            var body = new Dictionary<string, object>
            {
                ["commands"] = commands.Select(c =>
                {
                    var item = new Dictionary<string, object>
                    {
                        ["path"] = c.Path.StartsWith("/") ? c.Path : "/" + c.Path,
                        ["params"] = c.Parameters,
                    };
                    if (c.Title.Length > 0)
                        item["title"] = c.Title;
                    if (c.WaitSeconds > 0)
                        item["wait"] = c.WaitSeconds;
                    return item;
                }).ToArray()
            };

            return Json.List(await PostAsync("startup_commands", body).ConfigureAwait(false), "COMMANDS", ParseStartupCommand);
        }

        private static Definitions.AccessList ParseAccessList(JsonElement json) => new Definitions.AccessList
        {
            Restricted = Json.Bool(json, "RESTRICTED"),
            Addresses = Json.List(json, "ADDRESSES", a => a.GetString() ?? string.Empty),
            You = Json.Str(json, "YOU"),
        };

        private static Definitions.StartupCommand ParseStartupCommand(JsonElement json)
        {
            var command = new Definitions.StartupCommand
            {
                Path = Json.Str(json, "path"),
                Title = Json.Str(json, "title"),
                WaitSeconds = Json.Int(json, "wait"),
            };

            if (json.TryGetProperty("params", out var given) && given.ValueKind == JsonValueKind.Object)
                command.Parameters = given.EnumerateObject().ToDictionary(p => p.Name, p => p.Value.ToString());

            return command;
        }
    }
}
