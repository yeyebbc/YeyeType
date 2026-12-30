#Requires -Version 7.2
# SPDX-License-Identifier: GPL-3.0-only
# Run only a private loader copy, with rendering disabled and no hook DLL.
param([string]$Loader = "$PSScriptRoot/../build-ms/Release/YeyeLoader.exe")
$ErrorActionPreference = 'Stop'
$tag = 'idle-' + [guid]::NewGuid().ToString('N')
$root = Join-Path ([IO.Path]::GetTempPath()) $tag
$exe = Join-Path $root 'YeyeLoader.exe'
$homeDir = Join-Path $root 'YeyeType'
$ini = Join-Path $homeDir 'MacType.ini'
$handles = @{}
$child = $null
try {
    New-Item -ItemType Directory -Path $root | Out-Null
    New-Item -ItemType Directory -Path $homeDir | Out-Null
    Set-Content -LiteralPath $ini -Value @('[YeyeType]', 'Enabled=0') -Encoding Unicode
    Copy-Item -LiteralPath $Loader -Destination $exe
    # The old watcher was conditional on the DLL being present. An isolated
    # run alone would miss it. Check for its PID enumeration import as well.
    $ascii = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($exe))
    if ($ascii.Contains("EnumProcesses`0")) { throw 'Found legacy PID enumeration import' }
    if (!$ascii.Contains("SetWinEventHook`0")) { throw 'Missing window-create hook import' }

    $start = [Diagnostics.ProcessStartInfo]::new($exe)
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WorkingDirectory = $root
    $start.Environment['LOCALAPPDATA'] = $root
    $start.Arguments = "--loop --tag $tag"
    $child = [Diagnostics.Process]::Start($start)
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do {
        if ($child.HasExited -or $clock.ElapsedMilliseconds -gt 5000) { throw 'Loader not ready' }
        Start-Sleep -Milliseconds 20
        try {
            $handles.ready = [Threading.EventWaitHandle]::OpenExisting("Local\YeyeType.loader.ready.$tag")
        } catch [Threading.WaitHandleCannotBeOpenedException] {}
    } until ($handles.ready)
    if (!$handles.ready.WaitOne(3000)) { throw 'Readiness timed out' }
    foreach ($name in 'stop','sweep') {
        $handles[$name] = [Threading.EventWaitHandle]::OpenExisting("Local\YeyeType.loader.$name.$tag")
    }
    # Stay idle for more than two normal intervals, then check that the
    # loader consumed its auto-reset event and can exit on the stop event.
    if ($child.WaitForExit(1600)) { throw 'Exited while idle' }
    if (!$handles.sweep.Set()) { throw 'Refresh failed' }
    if ($child.WaitForExit(350) -or $handles.sweep.WaitOne(0)) { throw 'Refresh not consumed' }
    $clock.Restart()
    if (!$handles.stop.Set() -or !$child.WaitForExit(3000) -or $child.ExitCode -ne 0) {
        throw 'Stop failed'
    }
    "PASS: no legacy PID enumeration import, idle, refresh, stop ($($clock.ElapsedMilliseconds) ms)"
} finally {
    foreach ($h in $handles.Values) { $h.Dispose() }
    if ($child) {
        if (!$child.HasExited) { $child.Kill(); $child.WaitForExit() }
        $child.Dispose()
    }
    foreach ($file in $exe,$ini) {
        if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file }
    }
    foreach ($dir in $homeDir,$root) {
        if (Test-Path -LiteralPath $dir) { [IO.Directory]::Delete($dir, $false) }
    }
}
