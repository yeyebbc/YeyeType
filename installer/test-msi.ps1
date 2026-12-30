#Requires -Version 7.2
# SPDX-License-Identifier: GPL-3.0-only
# Run explicitly in a clean Windows 11 ARM64 user profile. Refuse to modify an
# installed product. Only uninstall the exact product this invocation installs.
param([string]$Version)
$ErrorActionPreference='Stop'
$root = Split-Path -Parent $PSScriptRoot
$releases=Join-Path $root 'build-ms/releases'
if (!$Version) {
    $Version=(Get-ChildItem -LiteralPath $releases -Directory |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName "YeyeType-$($_.Name)-arm64.msi") } |
        Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1).Name
    if (!$Version) {throw 'First run package.ps1 -Installer'}
}
$msi=Join-Path $releases "$Version/YeyeType-$Version-arm64.msi"
$zip=Join-Path $releases "$Version/YeyeType-$Version-arm64.zip"
$dir=Join-Path $env:LOCALAPPDATA 'YeyeType.App'
$link=Join-Path ([Environment]::GetFolderPath('Programs')) 'YeyeType.lnk'
$key='HKCU:\Software\YeyeType\Installer'
$upgrade='{E659F60C-EFA0-4CA8-BDBF-718B41E0ED8A}'
if (!(Test-Path -LiteralPath $zip -PathType Leaf)) {throw 'First run package.ps1 -Installer'}
$installer=New-Object -ComObject WindowsInstaller.Installer
$db=$installer.OpenDatabase($msi,0)
$info=$db.SummaryInformation(0)
if ($info.Property(7) -notmatch '^Arm64;' -or $info.Property(14) -lt 500) {throw 'Unexpected platform'}
$view=$db.OpenView('SELECT * FROM Property')
$view.Execute()
$properties=@{}
while ($row=$view.Fetch()) {$properties[$row.StringData(1)]=$row.StringData(2)}
$view.Close()
# ProductCode is generated per build; read it from this MSI rather than
# hard-coding a value that would go stale on the next version bump.
$product=$properties.ProductCode
if ($product -notmatch '^\{[0-9A-Fa-f]{8}-([0-9A-Fa-f]{4}-){3}[0-9A-Fa-f]{12}\}$' -or
    $properties.UpgradeCode -ne $upgrade -or $properties.ALLUSERS) {
    throw 'Not this per-user YeyeType product'
}
foreach ($item in $info,$view,$db) {$null = [Runtime.InteropServices.Marshal]::FinalReleaseComObject($item)}
function Assert-CleanInstallState {
    foreach ($item in $dir,$link,$key) {
        if (Test-Path -LiteralPath $item) {throw "YeyeType path already present: $item"}
    }
    if (Get-Process -Name YeyeType -ErrorAction SilentlyContinue) {throw 'A manager is already running'}
    if (@($installer.RelatedProducts($upgrade)).Count -gt 0) {throw 'A related product is installed'}
    if ($installer.ProductState($product) -ne -1) {throw 'YeyeType product registration found'}
}
Assert-CleanInstallState

$work=Join-Path $root ('build-ms/msi-test-'+[Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work | Out-Null
function Invoke-YeyeInstaller([string]$Mode,[string]$Target) {
    $log=Join-Path $work ("msi-$Mode.log")
    $p=Start-Process -FilePath "$env:SystemRoot\System32\msiexec.exe" -ArgumentList "/$Mode","""$Target""",'/qn','/norestart','/l*v',"""$log""" -Wait -WindowStyle Hidden -PassThru
    if ($p.ExitCode) {throw "msiexec /$Mode failed with $($p.ExitCode). See $log"}
}
Write-Host "Test logs: $work"
Invoke-YeyeInstaller i $msi
try {
    if ($installer.ProductState($product) -ne 5) {throw 'Product is not installed for this user'}
    if (!(Test-Path -LiteralPath $link)) {throw 'Start shortcut missing'}
    $target = (New-Object -ComObject WScript.Shell).CreateShortcut($link).TargetPath
    if ($target -ne (Join-Path $dir 'YeyeType.exe')) {throw 'Start shortcut target mismatch'}
    $archive=[IO.Compression.ZipFile]::OpenRead($zip)
    $checked=0
    try {
        foreach ($entry in $archive.Entries) {
            if (!$entry.Name) {continue}
            if ($entry.FullName -notmatch '^YeyeType[/\\](.+)$') {throw 'Unexpected ZIP structure'}
            $file=[IO.Path]::GetFullPath((Join-Path $dir $Matches[1]))
            if (!$file.StartsWith($dir+'\',[StringComparison]::OrdinalIgnoreCase)) {throw 'Invalid ZIP entry'}
            $stream=$entry.Open()
            try {$hash=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream))}
            finally {$stream.Dispose()}
            if ((Get-FileHash -LiteralPath $file).Hash -ne $hash) {throw "Mismatch: $file"}
            $checked++
        }
    } finally {$archive.Dispose()}
    Write-Host "Installer and ZIP match for $checked files"
    foreach ($test in '--self-test','--render-test') {
        $p=Start-Process -FilePath $target -ArgumentList $test -WorkingDirectory $work -Wait -WindowStyle Hidden -PassThru
        if ($p.ExitCode -ne 0) {throw "$test failed: $($p.ExitCode)"}
        Write-Host "$test passed"
    }
} finally {
    Invoke-YeyeInstaller x $product
}
Assert-CleanInstallState
Write-Host 'MSI round trip passed'
