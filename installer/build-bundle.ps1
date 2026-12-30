#Requires -Version 7.2
# SPDX-License-Identifier: GPL-3.0-only
[CmdletBinding()]
param([string]$Original)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$build=Join-Path $root 'build-x64'
$version=(Get-Item -LiteralPath (Join-Path $build 'app/YeyeType.exe')).VersionInfo.ProductVersion
if ($version -notmatch '^\d+\.\d+\.\d+$') {throw 'Invalid x64 manager version'}
$release=Join-Path $build "releases/$version"
$msi=Join-Path $release "YeyeType-$version-x64.msi"
if(!(Test-Path -LiteralPath $msi)){throw "Run package.ps1 -Arch x64 -Installer first: missing $msi"}
if(!$Original) {
  $Original=Join-Path $root 'build/upstream-render/MacTypeInstaller_2025.6.9.exe'
  if(!(Test-Path -LiteralPath $Original)){
    New-Item -ItemType Directory -Path (Split-Path $Original) -Force | Out-Null
    curl.exe -fLsS 'https://github.com/snowie2000/mactype/releases/download/v1.2025.6.9/MacTypeInstaller_2025.6.9.exe' -o $Original
    if($LASTEXITCODE){throw 'Official installer download failed'}
  }
}
$Original=(Resolve-Path -LiteralPath $Original).Path
if((Get-FileHash -LiteralPath $Original).Hash -ne '66678F5535C2E2AA24D20D538612CF340ACF9113B63579F722404E4ECE9DD0DE'){throw 'Unexpected MacType package'}
$sig=Get-AuthenticodeSignature -LiteralPath $Original
if($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Thumbprint -ne 'E12CD5409D42763A8173F611667CD12A8275BAD6'){throw 'MacType signature mismatch'}
$wi=New-Object -ComObject WindowsInstaller.Installer
$db=$wi.OpenDatabase($msi,0)
if($db.SummaryInformation(0).Property(7) -notmatch '^x64;'){throw 'Expected x64 MSI'}
$q=$db.OpenView("SELECT Value FROM Property WHERE Property='ProductVersion'")
$q.Execute()
$v=$q.Fetch().StringData(1)
if($v -ne $version){throw "MSI version $v does not match manager $version"}
$bundle=Join-Path $build 'bundle'
cmake -S "$PSScriptRoot/bundle" -B $bundle -G 'Visual Studio 17 2022' -A x64 "-DMACTYPE:FILEPATH=$Original" "-DMANAGER:FILEPATH=$msi" "-DMANAGER_VERSION=$v" -DCMAKE_SUPPRESS_REGENERATION=ON
if($LASTEXITCODE){throw 'Bundle configuration failed'}
cmake --build $bundle --config Release -- /m:1 /nr:false
if($LASTEXITCODE){throw 'Bundle build failed'}
New-Item -Path $release -ItemType Directory -Force | Out-Null
$setup=Join-Path $release "YeyeType-$version-x64-Setup.exe"
Copy-Item -LiteralPath "$bundle/Release/YeyeType-Setup-x64.exe" -Destination $setup -Force
$digest=Get-FileHash -LiteralPath $setup
$digest
"$($digest.Hash)  $([IO.Path]::GetFileName($setup))" | Set-Content -LiteralPath "$setup.sha256" -Encoding ascii
