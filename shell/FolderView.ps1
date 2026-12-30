#Requires -Version 7.2
# SPDX-License-Identifier: GPL-3.0-only
# Opt-in YeyeType folder view. This class has no file association or global
# shell handler. Opening its own namespace explicitly is the activation point.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Enable','Disable','Check','Test')][string]$Action,
    [string]$Folder
)
$ErrorActionPreference='Stop'
if([Runtime.InteropServices.RuntimeInformation]::ProcessArchitecture.ToString() -ne 'Arm64') {
    throw 'Run the ARM64 version of PowerShell 7.'
}
$id='{D783DD8D-DBD1-4F4B-A9B4-A0117427E1B5}'
$owner='YeyeType.FileView.1'
$library=Join-Path $PSScriptRoot 'YeyeFolder.dll'
$view=Join-Path $PSScriptRoot "YeyeType.$id"
$key="HKCU:\Software\Classes\CLSID\$id"
$server=Join-Path $key 'InprocServer32'
$node=Join-Path $key 'ShellFolder'
function Test-YeyeFolderOwner {
    if (!(Test-Path -LiteralPath $key)) {return $false}
    $k=Get-Item -LiteralPath $key
    if ($k.GetValue('YeyeTypeOwner') -ne $owner -or !(Test-Path -LiteralPath $server) -or
        (Get-Item -LiteralPath $server).GetValue('') -ne $library){throw 'Different component is already registered.'}
    return $true
}
function Disable-YeyeFolder {
    if(!(Test-YeyeFolderOwner)){return}
    $k=Get-Item -LiteralPath $key
    if ($k.SubKeyCount -ne 2 -or !(Test-Path -LiteralPath $node)) {throw 'Unexpected component state'}
    foreach ($path in @($node,$server)) {
        if ((Get-Item -LiteralPath $path).SubKeyCount) {throw 'Unexpected subkeys'}
    }
    foreach ($path in @($node,$server,$key)) {Remove-Item -LiteralPath $path -ErrorAction Stop}
    if ([IO.Directory]::Exists($view) -and !([IO.File]::GetAttributes($view) -band [IO.FileAttributes]::ReparsePoint) -and ![IO.Directory]::GetFileSystemEntries($view).Length) {
        [IO.Directory]::Delete($view,$false)
    }
}
if ($Action -eq 'Disable') {Disable-YeyeFolder;return}
if ($Action -eq 'Check') {
    if (Test-YeyeFolderOwner) {
        "YeyeType folder: $((Get-Item -LiteralPath $key).GetValue('SourceFolder'))"
        $view
    } else {'Not enabled'}
    return
}
if (!$Folder -or !(Test-Path -LiteralPath $Folder -PathType Container)){throw 'Choose a local folder.'}
if ($Action -eq 'Test' -and !(Test-Path -LiteralPath (Join-Path $PSScriptRoot 'FolderHostTest.exe') -PathType Leaf)) {
    throw 'This package does not contain FolderHostTest.exe. Stage it with -IncludeTest.'
}
$source=(Resolve-Path -LiteralPath $Folder).ProviderPath
if($source -notmatch '^[a-zA-Z]:\\' -or ([IO.DriveInfo]::new([IO.Path]::GetPathRoot($source))).DriveType -ne 'Fixed') {
    throw 'Choose a folder on a local fixed drive.'
}
$current=[IO.DirectoryInfo]::new($source)
while($current){
    if($current.Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'Use a local directory without links.'}
    if($current.Name -match '\.\{.*\}$'){throw 'A Shell namespace cannot be the source folder.'}
    $current=$current.Parent
}
if ((Test-YeyeFolderOwner) -or (Test-Path -LiteralPath "Registry::HKEY_CLASSES_ROOT\CLSID\$id")) {
    throw 'An existing registration will not be replaced. Close that view and disable it first.'
}
if (Test-Path -LiteralPath $view) {throw 'The dedicated view path already exists.'}
if (!(Test-Path -LiteralPath $library -PathType Leaf)){throw 'Missing companion library.'}
$expected='@YeyetypeFileHash@'
if ((Get-FileHash -LiteralPath $library -Algorithm SHA256).Hash -cne $expected) {throw 'Build the matching YeyeFolder package first.'}
$created=[Collections.Generic.List[string]]::new()
try {
    foreach ($path in @($key,$node,$server)) {
        New-Item -Path $path -ErrorAction Stop | Out-Null
        $created.Add($path)
    }
    $k=Get-Item -LiteralPath $key
    Set-Item -LiteralPath $key -Value 'YeyeType'
    New-ItemProperty -LiteralPath $key -Name 'YeyeTypeOwner' -PropertyType String -Value $owner | Out-Null
    New-ItemProperty -LiteralPath $key -Name 'SourceFolder' -PropertyType String -Value $source | Out-Null
    # Virtual folder with real file-system children. Common dialogs can
    # navigate to this folder even with their file-system-only filter.
    New-ItemProperty -LiteralPath $node -Name 'Attributes' -PropertyType DWord -Value 0x38000000 | Out-Null
    New-ItemProperty -LiteralPath $server -Name 'ThreadingModel' -PropertyType String -Value 'Apartment' | Out-Null
    Set-Item -LiteralPath $server -Value $library
    if(!(Test-YeyeFolderOwner)){throw 'Cannot verify registration'}
    New-Item -ItemType Directory -Path $view | Out-Null
} catch {
    for($i=$created.Count-1;$i -ge 0;$i--){Remove-Item -LiteralPath $created[$i] -ErrorAction Continue}
    throw
}
if ($Action -eq 'Test') {
    try {
        & (Join-Path $PSScriptRoot 'FolderHostTest.exe') $view
        if ($LASTEXITCODE) {throw "Browser test failed ($LASTEXITCODE)"}
    } finally {Disable-YeyeFolder}
} else {
    "YeyeType folder: $source"
    $view
}
