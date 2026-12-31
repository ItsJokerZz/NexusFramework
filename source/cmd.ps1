param(
    [Parameter(Position=0)]
    [ValidateSet("build","send","buildsend","help")]
    [string]$Command = "help",

    [Parameter(Position=1)]
    [string]$Target = "all",

    [Parameter(Position=2)]
    [string]$TargetIP = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$IP_FILE = Join-Path $PSScriptRoot ".consoles.json"

$ALL_TARGETS = @("ps4","ps5")
$PAYLOAD_PORT = @{ ps4 = 9021; ps5 = 9021 }
$PAYLOAD_PATH = @{
    ps4 = "console/output/nexus-ps4.elf"
    ps5 = "console/output/nexus-ps5.elf"
}
$NEXUS_PORT  = 2567
$UNLOAD_TIMEOUT_S  = 8
$HTTP_TIMEOUT_MS   = 2000

$PS4_SDK = "/opt/ps-payload-sdk/ps4"
$PS5_SDK = "/opt/ps-payload-sdk/ps5"
$SOLUTION = "libraries/.NET/NexusFramework.slnx"

function Write-Log {
    param(
        [ValidateSet("INFO","OK","WARN","ERROR","STEP")]
        [string]$Level,
        [string]$Msg
    )

    $color = switch ($Level) {
        "INFO"  { "Cyan"    }
        "OK"    { "Green"   }
        "WARN"  { "Yellow"  }
        "ERROR" { "Red"     }
        "STEP"  { "Magenta" }
    }

    $symbol = switch ($Level) {
        "INFO"  { "·" }
        "OK"    { "✓" }
        "WARN"  { "!" }
        "ERROR" { "✗" }
        "STEP"  { "»" }
    }

    Write-Host ("[{0:HH:mm:ss}] {1} [{2}] {3}" -f (Get-Date), $symbol, $Level, $Msg) `
        -ForegroundColor $color
}

function Log-Info  { param($m) Write-Log INFO  $m }
function Log-Ok    { param($m) Write-Log OK    $m }
function Log-Warn  { param($m) Write-Log WARN  $m }
function Log-Step  { param($m) Write-Log STEP  $m }
function Log-Error {
    param($m)
    Write-Log ERROR $m
    exit 1
}

function Write-Banner {
    $title = "NexusFramework  -  Build & Deploy"
    $width = [Math]::Max($title.Length + 8, 52)

    $totalPad = $width - $title.Length
    $lp = " " * [Math]::Floor($totalPad / 2)
    $rp = " " * [Math]::Ceiling($totalPad / 2)

    Write-Host ""
    Write-Host ("  ╔" + ("═" * $width) + "╗") -ForegroundColor DarkCyan
    Write-Host ("  ║" + $lp + $title + $rp + "║") -ForegroundColor Cyan
    Write-Host ("  ╚" + ("═" * $width) + "╝") -ForegroundColor DarkCyan
    Write-Host ""
}
function Write-Section {
    param([string]$Title)
    Write-Host ""
    Write-Host ("  ── $Title " + ("─" * [Math]::Max(0, 44 - $Title.Length))) -ForegroundColor DarkGray
}

function Show-Usage {
    Write-Host "  COMMANDS" -ForegroundColor White
    Write-Host "    build       Build WSL payload + .NET solution"
    Write-Host "    send        Send existing payload to console"
    Write-Host "    buildsend   Build then send"
    Write-Host "    help        Show this menu"
    Write-Host ""
    Write-Host "  TARGETS" -ForegroundColor White
    Write-Host "    ps4 | ps5 | all      (omit for all)"
    Write-Host ""
    Write-Host "  USAGE" -ForegroundColor White
    Write-Host "    ./cmd.ps1 <command> [target] [ip]"
    Write-Host ""
    Write-Host "  EXAMPLES" -ForegroundColor White
    Write-Host "    ./cmd.ps1 build      <target>"
    Write-Host "    ./cmd.ps1 send       <target>"
    Write-Host "    ./cmd.ps1 buildsend  <target>"
    Write-Host ""

    exit
}

function Get-SavedIPs {
    $saved = @{}
    if (Test-Path $IP_FILE) {
        (Get-Content $IP_FILE -Raw | ConvertFrom-Json).PSObject.Properties |
            ForEach-Object { $saved[$_.Name] = $_.Value }
    }
    return $saved
}

function Resolve-IP {
    param([string]$Target, [string]$TargetIP)

    $saved = Get-SavedIPs

    if (-not $TargetIP) {
        if (-not $saved[$Target]) {
            Log-Error "No IP saved for $Target - pass one once: ./cmd.ps1 send $Target <ip>"
        }
        return $saved[$Target]
    }

    $parsed = $null
    if (-not [Net.IPAddress]::TryParse($TargetIP, [ref]$parsed)) {
        Log-Error "Invalid IP address: $TargetIP"
    }

    if ($saved[$Target] -ne $TargetIP) {
        $saved[$Target] = $TargetIP
        $saved | ConvertTo-Json | Set-Content $IP_FILE
        Log-Ok "Saved $Target -> $TargetIP"
    }

    return $TargetIP
}

function Invoke-WSLBuild {
    param([string]$Target)

    Write-Section "WSL Build  ($Target)"
    Log-Step "Invoking build.sh in WSL..."

    $cmd = "export PS4_PAYLOAD_SDK=$PS4_SDK && " +
           "export PS5_PAYLOAD_SDK=$PS5_SDK && " +
           "./build.sh $Target"

    wsl bash -lc $cmd

    if ($LASTEXITCODE -ne 0) {
        Log-Error "WSL build failed for $Target (exit $LASTEXITCODE)"
    }

    Log-Ok "WSL build completed  ($Target)"
}

function Invoke-MSBuild {
    Write-Section ".NET Build"

    $solution = Join-Path $PSScriptRoot $SOLUTION

    if (-not (Test-Path $solution)) {
        Log-Error "Solution not found: $solution"
    }

    if (-not (Get-Command dotnet -ErrorAction SilentlyContinue)) {
        Log-Error ".NET SDK not found — ensure dotnet is in PATH"
    }

    Log-Step "Building $([System.IO.Path]::GetFileName($solution))..."

    dotnet build $solution -c Release --nologo

    if ($LASTEXITCODE -ne 0) {
        Log-Error ".NET build failed (exit $LASTEXITCODE)"
    }

    Log-Ok ".NET build succeeded"
}

function Send-TcpPayload {
    param([string]$IP, [int]$Port, [string]$Path, [bool]$Soft)

    if (-not (Test-Path $Path)) {
        if ($Soft) { Log-Warn "Payload not found: $Path"; return $false }
        Log-Error "Payload not found: $Path"
    }

    $bytes = [IO.File]::ReadAllBytes($Path)
    Log-Step ("Sending {0:N0} bytes → {1}:{2} ..." -f $bytes.Length, $IP, $Port)

    try {
        $client = [Net.Sockets.TcpClient]::new()
        $client.Connect($IP, $Port)
        $stream = $client.GetStream()
        $stream.Write($bytes, 0, $bytes.Length)
        $stream.Flush()
        $stream.Close()
        $client.Close()
        Log-Ok ("Payload delivered  ({0:N0} bytes → {1}:{2})" -f $bytes.Length, $IP, $Port)
        return $true
    }
    catch {
        $msg = "TCP send failed to {0}:{1} — {2}" -f $IP, $Port, $_.Exception.Message
        if ($Soft) { Log-Warn $msg; return $false }
        Log-Error $msg
    }
}

function Invoke-UnloadAndWait {
    param([string]$IP, [int]$PayloadPort, [bool]$Soft)

    Log-Step "Checking if Nexus is running on port $NEXUS_PORT..."

    $loaderUp = Test-TcpPort $IP $NEXUS_PORT

    if (-not $loaderUp) {
        Log-Info "No loader detected — skipping unload"
        return $true
    }

    Log-Info "Nexus is running — sending unload request..."

    try {
        $req                  = [Net.HttpWebRequest]::Create("http://$IP`:$NEXUS_PORT/unload")
        $req.Method           = "GET"
        $req.Timeout          = $HTTP_TIMEOUT_MS
        $req.ReadWriteTimeout = $HTTP_TIMEOUT_MS
        $req.KeepAlive        = $false

        $resp = $req.GetResponse()
        $resp.Close()

        Log-Ok "Unload acknowledged"
    }
    catch [Net.WebException] {
        if ($_.Exception.Status -eq [Net.WebExceptionStatus]::ReceiveFailure -or
            $_.Exception.Status -eq [Net.WebExceptionStatus]::ConnectionClosed) {
            Log-Ok "Unload sent (connection dropped — expected)"
        }
        else {
            Log-Warn ("Unload request returned an error: " + $_.Exception.Message)
        }
    }
    catch {
        Log-Warn ("Unload request failed: " + $_.Exception.Message)
    }

    Log-Step "Waiting for port $NEXUS_PORT to close (timeout ${UNLOAD_TIMEOUT_S}s)..."

    $deadline = (Get-Date).AddSeconds($UNLOAD_TIMEOUT_S)
    $closed   = $false

    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 300
        if (-not (Test-TcpPort $IP $NEXUS_PORT)) { $closed = $true; break }
    }

    if (-not $closed) {
        $msg = "Nexus still answering on $NEXUS_PORT after ${UNLOAD_TIMEOUT_S}s"
        if ($Soft) { Log-Warn $msg; return $false }
        Log-Error "$msg — aborting"
    }

    Log-Ok "Nexus unloaded"

    if (-not (Test-TcpPort $IP $PayloadPort)) {
        $msg = "Loader port $PayloadPort is not open"
        if ($Soft) { Log-Warn $msg; return $false }
        Log-Error "$msg — aborting"
    }

    Log-Ok "Port $PayloadPort ready — proceeding to send"
    return $true
}

function Test-TcpPort {
    param([string]$IP, [int]$Port, [int]$TimeoutMs = 1500)
    $client = [Net.Sockets.TcpClient]::new()
    try {
        return $client.ConnectAsync($IP, $Port).Wait($TimeoutMs) -and $client.Connected
    }
    catch { return $false }
    finally { $client.Dispose() }
}

function Send-Payload {
    param([string]$Target, [string]$IP, [bool]$Soft)

    $port    = $PAYLOAD_PORT[$Target]
    $payload = Join-Path $PSScriptRoot $PAYLOAD_PATH[$Target]

    Write-Section "Send  ($Target  →  $IP`:$port)"

    $online = (Test-TcpPort $IP $port) -or (Test-TcpPort $IP $NEXUS_PORT)

    if (-not $online) {
        $msg = "$Target unreachable at $IP (ports $port / $NEXUS_PORT closed)"
        if ($Soft) { Log-Warn "$msg — skipping"; return $false }
        Log-Error $msg
    }

    if (-not (Invoke-UnloadAndWait -IP $IP -PayloadPort $port -Soft $Soft)) {
        Log-Warn "$Target skipped — console did not become ready"
        return $false
    }

    return (Send-TcpPayload -IP $IP -Port $port -Path $payload -Soft $Soft)
}

function Send-All {
    param([string[]]$Targets, [string]$TargetIP)

    $soft = $Targets.Count -gt 1
    $ok   = @()
    $bad  = @()

    foreach ($t in $Targets) {
        $ip = Resolve-IP $t $TargetIP
        if (Send-Payload -Target $t -IP $ip -Soft $soft) { $ok += $t } else { $bad += $t }
    }

    if (-not $soft) { return }

    Write-Section "Summary"
    if ($ok.Count)  { Log-Ok   ("Sent:    " + ($ok  -join ", ")) }
    if ($bad.Count) { Log-Warn ("Skipped: " + ($bad -join ", ")) }
    if ($ok.Count -eq 0) { Log-Error "No consoles received the payload" }
}

try { Clear-Host } catch { }
Write-Banner

if ($Command -eq "help") { Show-Usage }

if (-not $Target) { $Target = "all" }

$Target = $Target.ToLower()

if ($Target -notin @("ps4","ps5","all")) {
    Log-Error "Invalid target '$Target' — must be ps4, ps5 or all"
}

if ($Target -eq "all" -and $TargetIP) {
    Log-Error "IP override cannot be used with target 'all' — specify a single target"
}

$targets = if ($Target -eq "all") { $ALL_TARGETS } else { @($Target) }

if ($Target -eq "all") { Log-Info ("Target: all  (" + ($ALL_TARGETS -join ", ") + ")") }

switch ($Command) {
    "build" {
        foreach ($t in $targets) { Invoke-WSLBuild $t }
        Invoke-MSBuild
    }

    "send" {
        Send-All -Targets $targets -TargetIP $TargetIP
    }

    "buildsend" {
        foreach ($t in $targets) { Invoke-WSLBuild $t }
        Invoke-MSBuild
        Send-All -Targets $targets -TargetIP $TargetIP
    }
}

Write-Host ""
