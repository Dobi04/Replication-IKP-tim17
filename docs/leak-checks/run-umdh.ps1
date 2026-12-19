<#
.SYNOPSIS
    Leak check of OriginalMaster.exe and OriginalQueueProc.exe with UMDH and process counters.

.DESCRIPTION
    Starts the workload (Protocol.Tests.exe --leak-workload <folder>), which runs the real OriginalMaster.exe
    and one OriginalQueueProc.exe against a fake Copy side. Both processes stay alive and idle while each
    snapshot is taken: first after a warm-up, then after the load. The two snapshots are compared with UMDH.
    The results are written to docs\leak-checks\results\<time>.

    UMDH needs user-mode stack traces (gflags +ust) for both executables. gflags writes to HKLM, so the script
    must run in an elevated PowerShell. It removes the setting (gflags -ust) at the end, also after an error.
    The script installs nothing and does not ask for elevation.

.PARAMETER DebuggersDir
    Folder with umdh.exe and gflags.exe ("Debugging Tools for Windows", x64).

.PARAMETER Configuration
    Build to check. Use Debug, or a Release build with .pdb files.

.PARAMETER CountersOnly
    Skip gflags and UMDH: only record handles, private bytes and threads. Needs no elevation and no tools.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File docs\leak-checks\run-umdh.ps1
#>
param(
    [string]$DebuggersDir = "${env:ProgramFiles(x86)}\Windows Kits\10\Debuggers\x64",
    [ValidateSet("Debug", "Release")][string]$Configuration = "Debug",
    [switch]$CountersOnly
)

$ErrorActionPreference = "Stop"
$images = "OriginalMaster.exe", "OriginalQueueProc.exe"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$bin = Join-Path $root "bin\x64\$Configuration"
$umdh = Join-Path $DebuggersDir "umdh.exe"
$gflags = Join-Path $DebuggersDir "gflags.exe"

function Wait-ForFile([string]$Path, [int]$TimeoutSeconds, $Process) {
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while (-not (Test-Path $Path)) {
        if ($Process.HasExited) { throw "The workload ended early; see workload.txt" }
        if ((Get-Date) -gt $deadline) { throw "Timeout while waiting for $Path" }
        Start-Sleep -Milliseconds 200
    }
}

function Write-Counters([string]$Label, [int[]]$Ids, [string]$File) {
    foreach ($id in $Ids) {
        $p = Get-Process -Id $id
        "{0,-8} {1,-18} handles {2,5}  private bytes {3,9}  threads {4,3}" -f `
            $Label, $p.ProcessName, $p.HandleCount, $p.PrivateMemorySize64, $p.Threads.Count |
            Tee-Object -FilePath $File -Append
    }
}

function Save-Snapshot([string]$Label, $Targets, [string]$Folder) {
    foreach ($name in $Targets.Keys) {
        & $umdh "-p:$($Targets[$name])" "-f:$Folder\$name-$Label.txt"
        if ($LASTEXITCODE -ne 0) { throw "umdh failed for $name ($LASTEXITCODE)" }
    }
}

# --- checks -------------------------------------------------------------------------------------------------
foreach ($file in $images + "Protocol.Tests.exe") {
    if (-not (Test-Path (Join-Path $bin $file))) { throw "$file is missing in $bin; build the solution first" }
}
if (Get-Process -Name "OriginalMaster", "OriginalQueueProc" -ErrorAction SilentlyContinue) {
    throw "An Original process is already running; stop it first"
}
if (-not $CountersOnly) {
    if (-not (Test-Path $umdh) -or -not (Test-Path $gflags)) {
        throw "umdh.exe / gflags.exe not found in '$DebuggersDir' (see README.md); use -DebuggersDir or -CountersOnly"
    }
    $identity = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
    if (-not $identity.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw "gflags needs an elevated PowerShell; open one with 'Run as administrator'"
    }
}

# --- run ----------------------------------------------------------------------------------------------------
$results = Join-Path $PSScriptRoot ("results\" + (Get-Date -Format "yyyy-MM-dd_HH-mm-ss"))
$work = Join-Path ([IO.Path]::GetTempPath()) ("ikp17-umdh-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $results, $work | Out-Null
$counters = Join-Path $results "counters.txt"
$workload = $null
$oldSymbolPath = $env:_NT_SYMBOL_PATH
$oldNoCache = $env:OANOCACHE
try {
    if (-not $CountersOnly) {
        foreach ($image in $images) {
            & $gflags /i $image +ust | Out-Null
            if ($LASTEXITCODE -ne 0) { throw "gflags +ust failed for $image" }
        }
        $env:_NT_SYMBOL_PATH = $bin
        $env:OANOCACHE = "1"   # UMDH otherwise compares against cached BSTR blocks
    }

    $workload = Start-Process -FilePath (Join-Path $bin "Protocol.Tests.exe") -ArgumentList "--leak-workload", "`"$work`"" `
        -NoNewWindow -PassThru -RedirectStandardOutput (Join-Path $results "workload.txt")
    $null = $workload.Handle   # keeps the exit code readable

    Wait-ForFile "$work\warm" 120 $workload
    $ids = (Get-Content "$work\warm").Trim() -split "\s+"
    $targets = [ordered]@{ "OriginalMaster" = [int]$ids[0]; "OriginalQueueProc" = [int]$ids[1] }
    Write-Counters "warm-up" $targets.Values $counters
    if (-not $CountersOnly) { Save-Snapshot "1-warm" $targets $results }

    New-Item -ItemType File -Path "$work\go" | Out-Null
    Wait-ForFile "$work\done" 900 $workload
    Write-Counters "load" $targets.Values $counters
    if (-not $CountersOnly) {
        Save-Snapshot "2-load" $targets $results
        foreach ($name in $targets.Keys) {
            & $umdh -d "$results\$name-1-warm.txt" "$results\$name-2-load.txt" "-f:$results\$name-diff.txt"
            if ($LASTEXITCODE -ne 0) { throw "umdh comparison failed for $name" }
        }
    }

    New-Item -ItemType File -Path "$work\stop" | Out-Null
    if (-not $workload.WaitForExit(30000)) { throw "The workload did not stop" }
    "workload exit code $($workload.ExitCode) (0 = both processes stopped gracefully with exit code 0)" |
        Tee-Object -FilePath $counters -Append
}
finally {
    if ($workload -and -not $workload.HasExited) {
        Stop-Process -Id $workload.Id -Force   # its job object also ends the master and the queue process
        $workload.WaitForExit()
    }
    if (-not $CountersOnly) {
        foreach ($image in $images) {
            & $gflags /i $image -ust | Out-Null
            if ($LASTEXITCODE -ne 0) { Write-Warning "gflags -ust failed for $image; remove the setting by hand" }
        }
    }
    $env:_NT_SYMBOL_PATH = $oldSymbolPath
    $env:OANOCACHE = $oldNoCache
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
Write-Host "Results: $results"
