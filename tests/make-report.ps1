#Requires -Version 7.2
# SPDX-License-Identifier: GPL-3.0-only
param([string]$DataFile='build/desktop-regions.json',[string]$Output='build-ms/desktop-evidence.html')
$ErrorActionPreference='Stop'
$inputs=Get-Content -LiteralPath $DataFile -Raw | ConvertFrom-Json
$names=@('资源管理器','开始菜单','记事本')
if ($inputs.Count -ne 3) {throw 'Three groups are required'}
$parsed=for ($a=0;$a -lt 3;$a++) {
    $group=$inputs[$a]
    if ($group.name -ne $names[$a]) {throw 'Unexpected group'}
    $totals=@(0,0,0,0)
    $rows=foreach ($entry in $group.rows) {
        [int[]]$box=$entry.box
        if ($box.Length -ne 4 -or $entry.pixels.Count -ne 3) {throw 'Invalid region'}
        $count=($box[2]-$box[0])*($box[3]-$box[1])
        if ($count -lt 1 -or $count -gt 50000) {throw 'Out of range'}
        $data=@()
        foreach ($raw in $entry.pixels) {
            $rgb=[Convert]::FromBase64String($raw)
            if ($rgb.Length -ne 3*$count) {throw 'Invalid RGB length'}
            $data+=,$rgb
        }
        for($i=1;$i -lt 3*$count;$i+=3){
            for($phase=1;$phase -le 2;$phase++) {
                $diff=[Math]::Abs([int]$data[$phase][$i]-[int]$data[0][$i])
                if($diff -ge 10){$totals[$phase-1]++}
                if($diff -ge 20){$totals[$phase+1]++}
            }
        }
        [PSCustomObject]@{box=$box;pixels=@($data|ForEach-Object {[Convert]::ToBase64String($_)})}
    }
    Write-Host "$($group.name) 10 applied/restored $($totals[0])/$($totals[1]) 20 applied/restored $($totals[2])/$($totals[3])"
    [PSCustomObject]@{name=$names[$a];rows=@($rows)}
}
$json=ConvertTo-Json -InputObject $parsed -Depth 8 -Compress
$template=Get-Content -LiteralPath (Join-Path $PSScriptRoot 'desktop-report.html') -Raw
$template.Replace('/*MEASUREMENTS*/[]',$json) | Set-Content -LiteralPath $Output -Encoding utf8
Get-Item -LiteralPath $Output | Select-Object Name,Length
