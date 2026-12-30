#Requires -Version 7.2
# SPDX-License-Identifier: GPL-3.0-only
param([Parameter(Mandatory)][string]$Release,[ValidateSet('arm64','x64')][string]$Arch='arm64')
$build=if($Arch -eq 'x64'){'build-x64'}else{'build-ms'}
$ErrorActionPreference = 'Stop'
$releasePath = (Resolve-Path -LiteralPath $Release).Path
foreach ($asset in 'YeyeType.exe','resources.pri','source/CMakeLists.txt','profiles/ini/Default.ini','LICENSE') {
    if (!(Test-Path -LiteralPath (Join-Path $releasePath $asset) -PathType Leaf)) {throw "Missing $asset"}
}
$version=(Get-Item -LiteralPath (Join-Path $releasePath 'YeyeType.exe')).VersionInfo.ProductVersion
if ($version -notmatch '^\d+\.\d+\.\d+$') {throw 'Invalid manager version'}
$msiName="YeyeType-$version-$Arch.msi"
$root = Split-Path -Parent $PSScriptRoot
$archive = Join-Path $root 'build/wix314-binaries.zip'
if (!(Test-Path -LiteralPath $archive)) {
    curl.exe --fail --silent --show-error --location 'https://github.com/wixtoolset/wix3/releases/download/wix3141rtm/wix314-binaries.zip' --output $archive
    if ($LASTEXITCODE) {throw 'WiX download failed'}
}
if ((Get-FileHash -LiteralPath $archive).Hash -ne '6AC824E1642D6F7277D0ED7EA09411A508F6116BA6FAE0AA5F2C7DAA2FF43D31') {
    throw 'Unexpected WiX source archive'
}
$work = Join-Path $root ("$build/msi-"+[Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work | Out-Null
$toolsDir = Join-Path $work 'wix'
[System.IO.Compression.ZipFile]::ExtractToDirectory($archive, $toolsDir)
$payload = [Text.StringBuilder]::new()
$features = [Text.StringBuilder]::new()
$localizedResources = [Collections.Generic.List[string]]::new()

function Get-ComponentKey([string]$Relative) {
    $bytes = [Text.Encoding]::UTF8.GetBytes("YeyeType/$($Arch.ToUpperInvariant())/0/"+$Relative.ToLowerInvariant())
    [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).Substring(0,32)
}
function Add-PayloadDirectory([string]$Folder) {
    $relative = [IO.Path]::GetRelativePath($releasePath, $Folder)
    $id = Get-ComponentKey $relative
    $guid = [Guid]::ParseExact($id,'N').ToString('D')
    $null = $features.AppendLine(('<ComponentRef Id="C{0}"/>' -f $id))
    $null = $payload.AppendLine(('<Component Id="C{0}" Guid="{1}" Win64="yes">' -f $id, $guid))
    # HKCU is the key path for each per-user component. Every subdirectory
    # has its own removal row. Windows only removes empty directories.
    $null = $payload.AppendLine(('<RegistryValue Root="HKCU" Key="Software\YeyeType\Installer" Name="C{0}" Type="integer" Value="1" KeyPath="yes"/>' -f $id))
    $null = $payload.AppendLine(('<RemoveFolder Id="R{0}" On="uninstall"/>' -f $id))
    if ($relative -eq '.') {
        $null = $payload.AppendLine('<Shortcut Id="StartYeyeType" Name="YeyeType" Directory="ProgramMenuFolder" Target="[AppDir]YeyeType.exe" WorkingDirectory="AppDir" Icon="AppIcon.exe" Advertise="no"/>')
    }
    foreach ($file in Get-ChildItem -LiteralPath $Folder -File | Sort-Object Name) {
        $path = [IO.Path]::GetRelativePath($releasePath, $file.FullName)
        $fileId = Get-ComponentKey $path
        if ($file.Name -match '^Microsoft\.UI\.Xaml(\.Phone)?\.dll(\.mui)?$') {
            $localizedResources.Add("F$fileId")
        }
        $source = [Security.SecurityElement]::Escape($file.FullName)
        $null = $payload.AppendLine(('<File Id="F{0}" Source="{1}"/>' -f $fileId,$source))
    }
    $null = $payload.AppendLine('</Component>')
    foreach ($dir in Get-ChildItem -LiteralPath $Folder -Directory | Sort-Object Name) {
        if ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint) {throw 'Unexpected link in payload'}
        $dirId = Get-ComponentKey ([IO.Path]::GetRelativePath($releasePath, $dir.FullName))
        $name = [Security.SecurityElement]::Escape($dir.Name)
        $null = $payload.AppendLine(('<Directory Id="D{0}" Name="{1}">' -f $dirId, $name))
        Add-PayloadDirectory $dir.FullName
        $null = $payload.AppendLine('</Directory>')
    }
}
Add-PayloadDirectory $releasePath
$source = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'Product.wxs')
# Always take the MSI version from the manager executable so the installer,
# ARP entry and UI version cannot drift apart.
$source=$source -replace ' Version="\d+\.\d+\.\d+"',(' Version="'+$version+'"')
$source=$source.Replace('__LAUNCH_FILE_ID__','F'+(Get-ComponentKey 'YeyeType.exe'))
if($Arch -eq 'x64'){
    $source=$source.Replace('e659f60c-efa0-4ca8-bdbf-718b41e0ed8a','156dbd83-ffbb-44a7-9f7d-5d93924a5b69').Replace('Windows 11 ARM64','Windows 11 x64').Replace('Name="YeyeType.App"','Name="YeyeType.x64.App"').Replace('Name="YeyeType" Manufacturer','Name="YeyeType x64" Manufacturer')
    $null=$payload.Replace('Software\YeyeType\Installer','Software\YeyeType.x64\Installer').Replace('Name="YeyeType" Directory="ProgramMenuFolder"','Name="YeyeType x64" Directory="ProgramMenuFolder"')
}
$source.Replace('<!-- PAYLOAD -->',$payload.ToString()).Replace('<!-- FILES -->',$features.ToString()) |
    Set-Content -LiteralPath (Join-Path $work 'YeyeType.wxs') -Encoding utf8
Push-Location $work
try {
    & "$toolsDir\candle.exe" -nologo -arch $Arch "-dManagerExe=$releasePath\YeyeType.exe" YeyeType.wxs
    if ($LASTEXITCODE) {throw 'MSI component compilation failed'}
    # Validate the final database after normalizing WinUI file languages.
    & "$toolsDir\light.exe" -nologo -sval -out $msiName YeyeType.wixobj
    if ($LASTEXITCODE) {throw 'MSI linking failed'}
    # The WinUI DLLs contain more language IDs than File.Language allows.
    # Their satellite files are selected by directory and installed as one
    # set. Mark these files neutral for MSI versioning. Keep all payload bytes.
    $installer = New-Object -ComObject WindowsInstaller.Installer
    $db = $installer.OpenDatabase((Join-Path $work $msiName), 1)
    foreach ($fileId in $localizedResources) {
        $sql = 'UPDATE `File` SET `Language` = ''0'' WHERE `File` = ''{0}''' -f $fileId
        $view = $db.OpenView($sql)
        $view.Execute()
        $view.Close()
        $null = [Runtime.InteropServices.Marshal]::FinalReleaseComObject($view)
    }
    $db.Commit()
    $null = [Runtime.InteropServices.Marshal]::FinalReleaseComObject($db)
    $null = [Runtime.InteropServices.Marshal]::FinalReleaseComObject($installer)
    & "$toolsDir\smoke.exe" -nologo $msiName > validation.log 2>&1
    $validationExit = $LASTEXITCODE
    $validation = Get-Content -LiteralPath validation.log
    $validation | Where-Object { $_ -notmatch 'warning .*ICE91:' }
    $perUser = @($validation | Where-Object { $_ -match 'warning .*ICE91:' })
    if ($perUser.Count) { Write-Host "ICE91: $($perUser.Count) files under per-user directories as intended" }
    if ($validationExit) {throw 'MSI validation failed. See validation.log in the build directory.'}
    $releaseDir = Join-Path $root "$build/releases/$version"
    New-Item -Path $releaseDir -ItemType Directory -Force | Out-Null
    $msi = Join-Path $releaseDir $msiName
    Copy-Item -LiteralPath $msiName -Destination $msi -Force
    $digest = Get-FileHash -LiteralPath $msi
    $digest
    "$($digest.Hash)  $msiName" | Set-Content -LiteralPath "$msi.sha256" -Encoding ascii
} finally {Pop-Location}
