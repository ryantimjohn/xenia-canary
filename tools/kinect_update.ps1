<#
.SYNOPSIS
  Updates Xenia Canary Kinect to the newest release on GitHub, or goes back one
  version. Asks no questions, so that a start script can call it.

.DESCRIPTION
  The program always stays at <InstallDir>\xenia_canary.exe. The version before
  it is kept beside it as xenia_canary-previous.exe.

  An update is installed only after the whole package has arrived and its SHA-256
  matches the checksum file of the release. If anything goes wrong (no network,
  a cut-off download, a wrong checksum, the program is running), the installed
  version stays as it is.

  The other files of the package (documentation, presets, this script) are
  replaced too, so keep your own settings in copies. Settings, saves and other
  files that are not in the package are never touched.

  <InstallDir>\update holds update.log and what the script remembers. A version
  is recognized by the checksum of the program, not by a stored number.

  Exit code 0: up to date, updated or gone back. 1: nothing was changed because
  of a problem; the reason is the last line of update.log. 2: only with -Look,
  a newer version can be installed.

.PARAMETER InstallDir
  Folder of xenia_canary.exe. Default: the folder above this script's. If there
  is no program in it yet, the newest release is installed.
.PARAMETER Back
  Swap the program with the previous version. The version you leave is not
  installed again; the next newer one is.
.PARAMETER Look
  Only say whether there is a newer version, and install nothing.
.PARAMETER CancelFile
  Stop the download as soon as this file exists, for a program that shows the
  progress and lets somebody cancel. The swap itself can't be interrupted.
.PARAMETER LookSeconds
  Longest time to wait for GitHub's answer about the newest release.
.PARAMETER DownloadSeconds
  Longest time for the download.
.PARAMETER ReleaseUrl
  Where to ask for the newest release. Only for tests.

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File tools\kinect_update.ps1
.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File tools\kinect_update.ps1 -Back
#>
param(
    [string]$InstallDir = (Split-Path -Parent $PSScriptRoot),
    [switch]$Back,
    [switch]$Look,
    [string]$CancelFile,
    [int]$LookSeconds = 5,
    [int]$DownloadSeconds = 120,
    [string]$ReleaseUrl = 'https://api.github.com/repos/ryantimjohn/xenia-canary/releases/latest'
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$package = 'xenia_canary_kinect_windows.zip'

function Write-Log([string]$text) {
    Write-Output $text
    try {
        [IO.File]::AppendAllText($log, "$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')  $text`r`n")
    } catch { }  # A log that can't be written is no reason to stop.
}

function Get-Sum([string]$path) {
    (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
}

# Windows refuses to open a running program for writing.
function Assert-NotRunning([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return }
    try {
        [IO.File]::Open($path, 'Open', 'ReadWrite', 'None').Dispose()
    } catch {
        throw "$(Split-Path -Leaf $path) is running or can't be written"
    }
}

function Wait-Task($task, [long]$milliseconds, [string]$problem) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    while (-not $task.Wait([int][Math]::Max(1, [Math]::Min(200, $milliseconds - $clock.ElapsedMilliseconds)))) {
        if ($CancelFile -and (Test-Path -LiteralPath $CancelFile)) { throw 'canceled' }
        if ($clock.ElapsedMilliseconds -ge $milliseconds) { throw $problem }
    }
}

# Every wait has its own limit, because the time limits built into .NET don't
# cover the name lookup or a connection that stops delivering.
function Save-Url([string]$url, [string]$path, [int]$seconds, [long]$most) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $response = $null; $file = $null
    try {
        $task = $http.GetAsync($url, [Net.Http.HttpCompletionOption]::ResponseHeadersRead)
        Wait-Task $task ($seconds * 1000) "no answer within $seconds s"
        $response = $task.Result
        if (-not $response.IsSuccessStatusCode) { throw "the server answered $([int]$response.StatusCode)" }
        $length = $response.Content.Headers.ContentLength
        $stream = $response.Content.ReadAsStreamAsync().Result
        $file = [IO.File]::Create($path)
        $buffer = New-Object byte[] 131072
        while ($true) {
            $left = $seconds * 1000 - $clock.ElapsedMilliseconds
            if ($left -le 0) { throw "not finished within $seconds s" }
            $read = $stream.ReadAsync($buffer, 0, $buffer.Length)
            Wait-Task $read ([Math]::Min($left, 15000)) 'the connection stopped delivering'
            if ($CancelFile -and (Test-Path -LiteralPath $CancelFile)) { throw 'canceled' }
            if ($read.Result -eq 0) { break }
            $file.Write($buffer, 0, $read.Result)
            if ($file.Length -gt $most) { throw "larger than the $most bytes allowed" }
        }
        if ($null -ne $length -and $file.Length -ne $length) { throw "cut off after $($file.Length) of $length bytes" }
    } catch {
        $cause = $_.Exception
        while ($cause.InnerException) { $cause = $cause.InnerException }
        throw "$(Split-Path -Leaf $path): $($cause.Message)"
    } finally {
        if ($file) { $file.Dispose() }
        if ($response) { $response.Dispose() }
    }
}

function Remove-Staging {
    foreach ($path in $new, "$state\release.json", "$state\$package", "$state\$package.sha256") {
        if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Recurse -Force }
    }
}

$lock = $null; $http = $null; $log = $null
try {
    $InstallDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($InstallDir)
    $exe = Join-Path $InstallDir 'xenia_canary.exe'
    $previous = Join-Path $InstallDir 'xenia_canary-previous.exe'
    $swap = Join-Path $InstallDir 'xenia_canary-swap.exe'
    $state = Join-Path $InstallDir 'update'
    $new = Join-Path $state 'new'
    $versions = Join-Path $state 'versions.txt'  # "<checksum of the program> <tag>" per line
    $skip = Join-Path $state 'skip.txt'          # checksum of the version -Back left
    New-Item -ItemType Directory -Force -Path $state | Out-Null
    $log = Join-Path $state 'update.log'
    if ((Test-Path -LiteralPath $log) -and (Get-Item -LiteralPath $log).Length -gt 200000) {
        Move-Item -LiteralPath $log -Destination "$log.old" -Force
    }
    try {
        $lock = [IO.File]::Open("$state\lock", 'OpenOrCreate', 'ReadWrite', 'None')
    } catch { throw 'another update is running' }

    # Finish what a power cut may have interrupted between two renames.
    if (-not (Test-Path -LiteralPath $exe)) {
        foreach ($path in $swap, $previous) {
            if (Test-Path -LiteralPath $path) {
                Move-Item -LiteralPath $path -Destination $exe
                Write-Log "Restored the program from $(Split-Path -Leaf $path)."
                break
            }
        }
    } elseif (Test-Path -LiteralPath $swap) {
        if (Test-Path -LiteralPath $previous) { Remove-Item -LiteralPath $swap -Force }
        else { Move-Item -LiteralPath $swap -Destination $previous }
    }

    $tagOf = @{}
    if (Test-Path -LiteralPath $versions) {
        foreach ($line in [IO.File]::ReadAllLines($versions)) {
            $sum, $name = $line -split ' ', 2
            if ($name) { $tagOf[$sum] = $name }
        }
    }
    $installed = $null
    if (Test-Path -LiteralPath $exe) { $installed = Get-Sum $exe }
    $installedName = 'no version'
    if ($installed) { $installedName = 'an unknown version' }
    if ($installed -and $tagOf[$installed]) { $installedName = $tagOf[$installed] }

    if ($Back) {
        if (-not $installed -or -not (Test-Path -LiteralPath $previous)) { throw 'there is no previous version' }
        Assert-NotRunning $exe
        Assert-NotRunning $previous
        $target = $tagOf[(Get-Sum $previous)]
        if (-not $target) { $target = 'an unknown version' }
        # First, so that no interruption can bring the unwanted version back.
        [IO.File]::WriteAllText($skip, $installed)
        Move-Item -LiteralPath $exe -Destination $swap
        try {
            Move-Item -LiteralPath $previous -Destination $exe
        } catch {
            Move-Item -LiteralPath $swap -Destination $exe
            throw
        }
        Move-Item -LiteralPath $swap -Destination $previous
        Write-Log "Went back from $installedName to $target."
        exit 0
    }

    Add-Type -AssemblyName System.Net.Http, System.IO.Compression, System.IO.Compression.FileSystem
    [Net.ServicePointManager]::SecurityProtocol =
        [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $http = New-Object Net.Http.HttpClient
    $http.Timeout = [Threading.Timeout]::InfiniteTimeSpan  # Save-Url has the limits.
    [void]$http.DefaultRequestHeaders.UserAgent.TryParseAdd('xenia-canary-kinect-update')

    Remove-Staging
    Save-Url $ReleaseUrl "$state\release.json" $LookSeconds 5MB
    $release = [IO.File]::ReadAllText("$state\release.json") | ConvertFrom-Json
    $tag = [string]$release.tag_name
    if ($tag -notmatch '^kinect-v[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z][0-9A-Za-z.-]*)?$') { throw "unexpected release name" }

    $skipped = $null
    if (Test-Path -LiteralPath $skip) { $skipped = [IO.File]::ReadAllText($skip).Trim() }
    $known = @($tagOf.Keys | Where-Object { $tagOf[$_] -eq $tag })
    if ($installed -and $known -contains $installed) {
        Write-Log "Up to date: $tag."
        exit 0
    }
    if ($installed -and $skipped -and $known -contains $skipped) {
        Write-Log "Staying with $installedName. You went back from $tag; the next newer one will be installed."
        exit 0
    }
    if ($Look) {
        $size = ($release.assets | Where-Object { $_.name -eq $package } | Select-Object -First 1).size
        if (-not $size) { throw "release $tag has no $package" }
        Write-Log "Newer version: $tag, $size bytes. Installed: $installedName."
        exit 2
    }
    if ($installed) { Assert-NotRunning $exe }  # before a download that could not be used

    $zip = "$state\$package"
    foreach ($name in "$package.sha256", $package) {
        $asset = @($release.assets | Where-Object { $_.name -eq $name })
        if ($asset.Count -ne 1) { throw "release $tag has no $name" }
        $most = 1KB
        if ($name -eq $package) { $most = 300MB }
        Save-Url $asset[0].browser_download_url "$state\$name" $DownloadSeconds $most
    }
    $expected = [regex]::Match([IO.File]::ReadAllText("$zip.sha256"), '^([0-9a-fA-F]{64}) [ *]' + [regex]::Escape($package) + '\s*$')
    if (-not $expected.Success) { throw 'the checksum file is not readable' }
    if ((Get-Sum $zip) -ne $expected.Groups[1].Value) { throw "wrong checksum of $package, not installed" }

    $archive = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        foreach ($entry in $archive.Entries) {
            if ($entry.FullName -match '(^|[\\/])\.\.([\\/]|$)|:|^[\\/]') { throw 'unexpected path in the package' }
            if (-not $entry.Name) { continue }  # a folder
            $path = Join-Path $new $entry.FullName
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $path, $true)
        }
    } finally { $archive.Dispose() }
    $newExe = Join-Path $new 'xenia_canary.exe'
    if (-not (Test-Path -LiteralPath $newExe)) { throw 'the package has no program in it' }

    $sum = Get-Sum $newExe
    [IO.File]::AppendAllText($versions, "$sum $tag`r`n")  # before the swap, so that it is known in any case
    if ($sum -eq $installed) {
        Write-Log "Up to date: the installed program is that of $tag."
        exit 0
    }
    if ($installed -and $sum -eq $skipped) {
        Write-Log "Staying with $installedName. You went back from $tag; the next newer one will be installed."
        exit 0
    }

    if ($installed) {
        Assert-NotRunning $exe  # once more, the download took a while
        Assert-NotRunning $previous
        if (Test-Path -LiteralPath $previous) { Remove-Item -LiteralPath $previous -Force }
        Move-Item -LiteralPath $exe -Destination $previous
    }
    try {
        Move-Item -LiteralPath $newExe -Destination $exe
    } catch {
        if ($installed) { Move-Item -LiteralPath $previous -Destination $exe }
        throw
    }
    if (Test-Path -LiteralPath $skip) { Remove-Item -LiteralPath $skip -Force }
    Write-Log "Updated from $installedName to $tag."
    try {
        Get-ChildItem -LiteralPath $new -Force | Copy-Item -Destination $InstallDir -Recurse -Force
    } catch {
        Write-Log "The program is updated, but not all of its other files: $($_.Exception.Message)"
    }
    exit 0
} catch {
    Write-Log "Nothing changed: $($_.Exception.Message)"
    exit 1
} finally {
    if ($http) { $http.Dispose() }
    if ($lock) {
        try { Remove-Staging } catch { }
        $lock.Dispose()
        Remove-Item -LiteralPath "$state\lock" -Force -ErrorAction SilentlyContinue
    }
}
