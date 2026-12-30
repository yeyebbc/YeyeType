#Requires -Version 7.2
param([switch]$Installer,[ValidateSet('arm64','x64')][string]$Arch='arm64')
$build=if($Arch -eq 'x64'){'build-x64'}else{'build-ms'}
$ErrorActionPreference='Stop'
Push-Location $PSScriptRoot
try {
    $dir=Join-Path $PWD ("$build/stage-"+[Guid]::NewGuid().ToString('N'))
    $release=Join-Path $dir 'YeyeType'
    $src=Join-Path $release 'source'
    $notices=Join-Path $release 'notices'
    New-Item -ItemType Directory -Path $src,$notices -Force | Out-Null
    foreach ($f in Get-ChildItem -LiteralPath "$build/app") {
        if ($f.Name -in 'check','selftest.log' -or $f.Name -like 'resources.*.pri' -or $f.Extension -in '.ilk','.pdb'){continue}
        Copy-Item -LiteralPath $f.FullName -Destination $release -Recurse
    }
    $required=@('YeyeType.exe','Main.xaml','Microsoft.ui.xaml.dll','resources.pri','profiles/ini/Default.ini','LICENSE')
    $native=@('YeyeService.exe','YeyeLoader.exe','YeyeHook.dll')
    if($Arch -eq 'arm64'){$required+=$native}
    elseif ($native | Where-Object {Test-Path (Join-Path $release $_)}) {throw 'ARM64 runtime in x64 package'}
    foreach ($file in $required) {
        if (!(Test-Path -LiteralPath (Join-Path $release $file))){throw "Missing $file"}
    }
    $version=(Get-Item -LiteralPath (Join-Path $release 'YeyeType.exe')).VersionInfo.ProductVersion
    if ($version -notmatch '^\d+\.\d+\.\d+$') {throw 'Invalid manager version'}
    $releaseDir=Join-Path $PWD "$build/releases/$version"
    New-Item -ItemType Directory -Path $releaseDir -Force | Out-Null
    Copy-Item README.md,THIRD_PARTY.md -Destination $release
    Copy-Item -LiteralPath src,ui,shell,tests,profiles,installer,CMakeLists.txt,build.ps1,package.ps1,AGENTS.md,PRODUCT.md,DESIGN.md,README.md,THIRD_PARTY.md,DESKTOP-TEST.md,LICENSE -Destination $src -Recurse
    # Ship the exact customized FreeType source used by the static library.
    $vendor=Join-Path $src 'vendor'
    New-Item -ItemType Directory -Path $vendor | Out-Null
    $ftZip=Join-Path $vendor 'freetype.zip'
    $archives=@('vendor/freetype.zip',"$build/archives/freetype.zip","$build/_deps/ft-tmp/archive.tar",'build-ms/_deps/ft-tmp/archive.tar','build/_deps/ft-tmp/archive.tar','build-ms/_deps/ft-subbuild/ft-populate-prefix/src/archive.tar','build/_deps/ft-subbuild/ft-populate-prefix/src/archive.tar')
    $archive=$archives | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if ($archive) { Copy-Item -LiteralPath $archive -Destination $ftZip }
    else {
        curl.exe -fsSL 'https://codeload.github.com/snowie2000/freetype/zip/ef771574d04721baf45a1b66bfb4692193603088' -o $ftZip
        if ($LASTEXITCODE) { throw 'Cannot obtain matching FreeType sources' }
    }
    if ((Get-FileHash -LiteralPath $ftZip).Hash -ne '2ACC08E16AD22B650DD3C3A6B753E2B0AD9E5A0E65437DA2E8AAF2B064EACCEF') {
        throw 'Unexpected FreeType source archive'
    }
    $ft=@("$build/_deps/ft-src/docs/FTL.TXT","$build/archives/FTL.TXT",'build-ms/_deps/ft-src/docs/FTL.TXT','build/_deps/ft-src/docs/FTL.TXT') | Where-Object {Test-Path $_} | Select-Object -First 1
    Copy-Item -LiteralPath $ft -Destination $notices
    Copy-Item -Path 'packages/Microsoft.WindowsAppSDK.1.8.260921001/license.txt','packages/Microsoft.WindowsAppSDK.1.8.260921001/NOTICE.txt' -Destination $notices
    $zip=Join-Path $releaseDir "YeyeType-$version-$Arch.zip"
    if (Get-ChildItem -LiteralPath $release -Recurse -File | Where-Object Extension -In '.ttf','.otf','.ttc') {throw 'Unexpected font in package'}
    [System.IO.Compression.ZipFile]::CreateFromDirectory($dir,"$zip.tmp",[System.IO.Compression.CompressionLevel]::Fastest,$false)
    Move-Item -LiteralPath "$zip.tmp" -Destination $zip -Force
    $digest = Get-FileHash -LiteralPath $zip
    $digest
    "$($digest.Hash)  $([IO.Path]::GetFileName($zip))" |
        Set-Content -LiteralPath "$zip.sha256" -Encoding ascii
    if ($Installer) {
        & ./installer/build-msi.ps1 -Release $release -Arch $Arch
        if ($Arch -eq 'x64') { & ./installer/build-bundle.ps1 }
    }
} finally {Pop-Location}
