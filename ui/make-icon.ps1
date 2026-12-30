#Requires -Version 7.2
# SPDX-License-Identifier: GPL-3.0-only
# Original vector paths on a 64-unit grid. No installed fonts required.
Add-Type -AssemblyName System.Drawing
$ErrorActionPreference='Stop'
$sizes=@(16,20,24,32,40,48,64,96,128,256)
$images=[Collections.Generic.List[byte[]]]::new()
foreach ($size in $sizes) {
    $bitmap=[Drawing.Bitmap]::new($size,$size,[Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g=[Drawing.Graphics]::FromImage($bitmap)
    $tile=[Drawing.Drawing2D.GraphicsPath]::new()
    $blue=[Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(31,65,145))
    $guide=[Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(115,214,255))
    $stream=[IO.MemoryStream]::new()
    try {
        $g.SmoothingMode=[Drawing.Drawing2D.SmoothingMode]::AntiAlias
        $g.ScaleTransform($size/64.0,$size/64.0)
        $tile.AddArc(1,1,26,26,180,90)
        $tile.AddArc(37,1,26,26,270,90)
        $tile.AddArc(37,37,26,26,0,90)
        $tile.AddArc(1,37,26,26,90,90)
        $tile.CloseFigure()
        $g.FillPath($blue,$tile)
        $points=foreach ($xy in @('10,13','28,13','28,17','24,18','33,32','42,18','38,17','38,13','54,13','54,17','49,18','36,37','36,45','43,46','43,50','21,50','21,46','28,45','28,37','15,18','10,17')) {
            $x,$y=$xy.Split(',')
            [Drawing.PointF]::new([float]$x,[float]$y)
        }
        $g.FillPolygon([Drawing.Brushes]::White,[Drawing.PointF[]]$points)
        $g.FillRectangle($guide,10,47,8,3)
        $g.FillRectangle($guide,46,47,8,3)
        $bitmap.Save($stream,[Drawing.Imaging.ImageFormat]::Png)
        $images.Add($stream.ToArray())
    } finally {
        $g.Dispose()
        $bitmap.Dispose()
        $stream.Dispose()
        $tile.Dispose()
        $blue.Dispose()
        $guide.Dispose()
    }
}
$writer=[IO.BinaryWriter]::new([IO.File]::Create((Join-Path $PSScriptRoot 'YeyeType.ico')))
try {
    $writer.Write([uint16]0)
    $writer.Write([uint16]1)
    $writer.Write([uint16]$sizes.Count)
    $offset=6+16*$sizes.Count
    for ($i=0;$i -lt $sizes.Count;$i++) {
        $side=[byte]($sizes[$i] % 256)
        $writer.Write([byte[]]@($side,$side,0,0))
        $writer.Write([uint16]1)
        $writer.Write([uint16]32)
        $writer.Write([int]$images[$i].Length)
        $writer.Write([int]$offset)
        $offset+=$images[$i].Length
    }
    foreach ($image in $images) {$writer.Write($image)}
} finally {$writer.Dispose()}
