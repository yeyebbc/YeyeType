#Requires -Version 7.2
param([switch]$TestUI, [switch]$TestVisual,[ValidateSet("ARM64","x64")][string]$Arch="ARM64")
$out=if ($Arch -eq "x64") {"build-x64"} else {"build-ms"}
$ErrorActionPreference='Stop'
Push-Location $PSScriptRoot
try {
New-Item -ItemType Directory -Force build | Out-Null
$ErrorActionPreference='Stop'
$nuget=Join-Path $pwd 'build\nuget.exe'
if(!(Test-Path $nuget)){curl.exe -fsSL https://dist.nuget.org/win-x86-commandline/v6.14.0/nuget.exe -o $nuget}
$sig=Get-AuthenticodeSignature $nuget
if($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notmatch 'Microsoft Corporation'){throw "NuGet signature: $($sig.Status)"}
foreach ($lib in @('Microsoft.Windows.CppWinRT:2.0.250303.1','Microsoft.WindowsAppSDK:1.8.260921001')){
 $n,$v=$lib.Split(':')
 & $nuget install $n -Version $v -OutputDirectory packages -Source https://api.nuget.org/v3/index.json -NonInteractive -DirectDownload -NoHttpCache -Framework native -Verbosity quiet
 if ($LASTEXITCODE){throw "NuGet failed: $n"}
}
# Always configure here. Avoid re-running CMake from generated MSBuild
# command files, whose legacy code page can corrupt non-ASCII paths.
cmake -S . -B $out -G 'Visual Studio 17 2022' -A $Arch -DCMAKE_SUPPRESS_REGENERATION=ON
if($LASTEXITCODE){throw 'Configure failed'}
cmake --build $out --config Release -- /m:1 /nr:false
if($LASTEXITCODE){throw 'Native build failed'}
ctest --test-dir $out -C Release --output-on-failure
if($LASTEXITCODE){throw 'Native tests failed'}
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.Component.MSBuild -version '[17.0,18.0)' -property installationPath
$b=Join-Path $vs 'MSBuild\Current\Bin\MSBuild.exe'
& $b ui/YeyeType.vcxproj /p:Configuration=Release /p:Platform=$Arch /m:1 /nr:false /v:m /nologo >build/native.log 2>&1
Get-Content build/native.log -Tail 10
if ($LASTEXITCODE -ne 0){throw 'UI build failed'}
Copy-Item ui/Main.xaml $out/app -Force
Copy-Item profiles -Destination $out/app -Recurse -Force
Copy-Item LICENSE $out/app -Force
if($Arch -eq "ARM64"){Copy-Item build-ms/Release/YeyeService.exe,build-ms/Release/YeyeHook.dll,build-ms/Release/YeyeLoader.exe $out/app -Force}
$crt = Get-ChildItem "$vs\VC\Redist\MSVC\*\$Arch\Microsoft.VC143.CRT" -Directory | Sort-Object FullName -Descending | Select-Object -First 1
if ($crt) {Copy-Item "$($crt.FullName)\*.dll" $out/app -Force}
$hostArch = if ([Runtime.InteropServices.RuntimeInformation]::OSArchitecture -eq 'Arm64') {'arm64'} else {'x64'}
$pri = "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.26100.0\$hostArch\makepri.exe"
$stage="$out\pri"
New-Item -Path $stage -ItemType Directory -Force | Out-Null
Copy-Item ${out}/obj/MsixContent/*.pri $stage -Force
& $pri createconfig /cf $out/pri.xml /dq en-US /o | Out-Null
(Get-Content $out/pri.xml -Raw) -replace '(?s)<packaging>.*?</packaging>', '' | Set-Content $out/pri.xml -Encoding utf8
& $pri new /pr $stage /cf $out/pri.xml /of $out/app/resources.pri /in YeyeType /o | Out-Null
if($LASTEXITCODE){throw 'PRI merge failed'}
if ($TestUI -or $TestVisual) {
$exe=(Resolve-Path $out/app/YeyeType.exe).Path
foreach ($test in '--self-test','--render-test') {
    if ($test -eq '--render-test' -and !$TestVisual) { continue }
    $p=Start-Process -FilePath $exe -ArgumentList $test -WorkingDirectory (Split-Path $exe) -WindowStyle Hidden -PassThru
    if (!$p.WaitForExit(45000)) { throw "Timed out in $test" }
    Get-Content $out/app/selftest.log -Tail 10 -ErrorAction SilentlyContinue
    if ($p.ExitCode -ne 0) {throw "$test failed with code $($p.ExitCode)"}
}
}
} finally {Pop-Location}
