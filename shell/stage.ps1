#Requires -Version 7.2
# SPDX-License-Identifier: GPL-3.0-only
param([Parameter(Mandatory)][string]$Destination,[switch]$IncludeTest)
$ErrorActionPreference='Stop'
$release=Join-Path (Split-Path $PSScriptRoot -Parent) 'build-ms/Release'
if(Test-Path -LiteralPath $Destination){throw 'Use a new destination.'}
New-Item -ItemType Directory -Path $Destination | Out-Null
$dll=Join-Path $release 'YeyeFolder.dll'
Copy-Item -LiteralPath $dll -Destination $Destination
if ($IncludeTest){Copy-Item -LiteralPath (Join-Path $release 'FolderHostTest.exe') -Destination $Destination}
$script=Get-Content -LiteralPath (Join-Path $PSScriptRoot 'FolderView.ps1') -Raw
$script.Replace('@YeyetypeFileHash@',(Get-FileHash -LiteralPath $dll).Hash) |
    Set-Content -LiteralPath (Join-Path $Destination 'FolderView.ps1') -Encoding utf8
