# Rebuild with pwsh -File assets/brand.ps1 on Windows. All artwork is in 624 x 108 units.
using namespace System.Drawing
using namespace System.Drawing.Drawing2D
using namespace System.Drawing.Imaging

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$brushes = @{}
$art = [Bitmap]::new(3120, 540, [PixelFormat]::Format24bppRgb)
$g = [Graphics]::FromImage($art)
$g.SmoothingMode = [SmoothingMode]::AntiAlias
$g.PixelOffsetMode = [PixelOffsetMode]::HighQuality
$g.ScaleTransform(5, 5)
$g.Clear([Color]::White)

function Get-BrandBrush([string]$color) {
    if (!$brushes.ContainsKey($color)) {
        $brushes[$color] = [SolidBrush]::new([ColorTranslator]::FromHtml("#$color"))
    }
    return $brushes[$color]
}

function Draw-BrandBox([single]$x, [single]$y, [single]$w, [single]$h, [single]$r, [string]$color) {
    $path = [GraphicsPath]::new()
    $d = 2 * $r
    $path.AddArc($x, $y, $d, $d, 180, 90)
    $path.AddArc(($x+$w-$d), $y, $d, $d, 270, 90)
    $path.AddArc(($x+$w-$d), ($y+$h-$d), $d, $d, 0, 90)
    $path.AddArc($x, ($y+$h-$d), $d, $d, 90, 90)
    $path.CloseFigure()
    $g.FillPath((Get-BrandBrush $color), $path)
    $path.Dispose()
}

function Draw-BrandCircle([single]$x, [single]$y, [single]$r, [string]$color) {
    $g.FillEllipse((Get-BrandBrush $color), ($x-$r), ($y-$r), (2*$r), (2*$r))
}

function Draw-BrandStroke([GraphicsPath]$path, [single]$width, [string]$color) {
    $pen = [Pen]::new((Get-BrandBrush $color), $width)
    $pen.StartCap = $pen.EndCap = [LineCap]::Round
    $pen.LineJoin = [LineJoin]::Round
    $g.DrawPath($pen, $path)
    $pen.Dispose()
}

function Draw-BrandLine([single[]]$coords, [single]$width, [string]$color) {
    $path = [GraphicsPath]::new()
    for ($i = 2; $i -lt $coords.Length; $i += 2) {
        $path.AddLine($coords[$i-2], $coords[$i-1], $coords[$i], $coords[$i+1])
    }
    Draw-BrandStroke $path $width $color
    $path.Dispose()
}

function Draw-BrandSpark([single]$x, [single]$y, [single]$radius, [string]$color) {
    $saved = $g.Save()
    $g.TranslateTransform($x, $y)
    $g.ScaleTransform($radius, $radius)
    $s = [GraphicsPath]::new()
    $s.AddBezier(0,-1, 0,-0.35, 0.35,0, 1,0)
    $s.AddBezier(1,0, 0.35,0, 0,0.35, 0,1)
    $s.AddBezier(0,1, 0,0.35, -0.35,0, -1,0)
    $s.AddBezier(-1,0, -0.35,0, 0,-0.35, 0,-1)
    $g.FillPath((Get-BrandBrush $color), $s)
    $s.Dispose()
    $g.Restore($saved)
}

try {
    Draw-BrandBox 0 0 624 108 24 F0EBFF

    # Match the three-node ICM icon in assets/icon.cjs. Keep x=94..379 clear for native text.
    $saved = $g.Save()
    $g.TranslateTransform(22, 26)
    $g.ScaleTransform(1.4, 1.4)
    Draw-BrandBox 0 0 40 40 12 '6347B8'
    Draw-BrandLine @(28,11, 11,20, 28,29) 3 FFFFFF
    Draw-BrandCircle 28 11 4.7 FFFFFF
    Draw-BrandCircle 28 29 4.7 FFFFFF
    Draw-BrandCircle 11 20 4.7 AEF5DC
    $g.Restore($saved)

    # A low-contrast surface keeps the title area quiet and anchors the devices.
    $path = [GraphicsPath]::new()
    $path.AddBezier(384,108, 385,76, 418,77, 431,51)
    $path.AddBezier(431,51, 456,0, 491,-3, 525,22)
    $path.AddBezier(525,22, 559,47, 603,33, 597,80)
    $path.AddBezier(597,80, 595,94, 582,102, 569,108)
    $path.CloseFigure()
    $g.FillPath((Get-BrandBrush E4DCFF), $path)
    $path.Reset()
    $path.AddBezier(492,108, 524,106, 522,78, 566,69)
    $path.AddBezier(566,69, 606,61, 614,83, 597,108)
    $path.CloseFigure()
    $g.FillPath((Get-BrandBrush DAD8FF), $path)
    $path.Reset()
    $g.FillEllipse((Get-BrandBrush CFC3F7), 437, 87, 97, 8)

    # Three continuous network paths behind the devices.
    $path.AddLine(407,46, 407,57)
    $path.AddBezier(407,57, 407,63, 410,66, 416,66)
    $path.AddLine(416,66, 451,66)
    $path.StartFigure()
    $path.AddLine(520,41, 530,41)
    $path.AddBezier(530,41, 542,41, 537,30, 549,30)
    $path.AddLine(549,30, 561,30)
    $path.StartFigure()
    $path.AddLine(520,60, 528,60)
    $path.AddBezier(528,60, 540,60, 534,74, 546,74)
    $path.AddLine(546,74, 556,74)
    Draw-BrandStroke $path 2.4 '856BCF'
    $path.Reset()
    Draw-BrandCircle 425 66 4 '7355BE'
    Draw-BrandCircle 425 66 2.1 FFFFFF
    Draw-BrandCircle 539 36 3.1 '7355BE'

    # Cloud with a simple link indicator.
    $path.AddBezier(398,49, 384,49, 385,30, 398,30)
    $path.AddBezier(398,30, 401,16, 421,17, 422,34)
    $path.AddBezier(422,34, 433,36, 432,49, 422,49)
    $path.CloseFigure()
    $g.FillPath((Get-BrandBrush '5683DD'), $path)
    $path.Reset()
    foreach ($x in 401,408,415) { Draw-BrandCircle $x 39 2.05 FFFFFF }

    # Display, status light and live traffic trace.
    Draw-BrandBox 475 72 20 17 3 '7656C5'
    Draw-BrandBox 465 86 40 5 2.5 '53379D'
    Draw-BrandBox 443 20 84 58 9 '54369D'
    Draw-BrandBox 443 20 84 55 9 '6D4BC5'
    Draw-BrandBox 448 25 74 43 5 FDFCFF
    Draw-BrandCircle 485 72 1.7 AEF5DC
    foreach ($y in 37,46,55) { Draw-BrandLine @(455,$y, 515,$y) 0.8 E7E0FA }
    $trace = @(455,51, 464,51, 471,41, 478,58, 488,34, 496,49, 505,49, 514,40)
    Draw-BrandLine $trace 3.1 '7050C8'
    Draw-BrandCircle 514 40 4.8 FDFCFF
    Draw-BrandCircle 514 40 3.6 '1BB693'

    # Remote host and a small shield.
    Draw-BrandBox 555 16 40 32 7 '523994'
    foreach ($y in 18,33) {
        Draw-BrandBox 555 $y 40 12 4 '7757C5'
        Draw-BrandCircle 563 ($y+6) 2.4 AEF5DC
        Draw-BrandLine @(572,($y+6),587,($y+6)) 2.0 DDD3FF
    }
    $path.AddBezier(564,56, 569,59, 575,61, 581,62)
    $path.AddBezier(581,62, 581,81, 575,86, 564,92)
    $path.AddBezier(564,92, 553,86, 547,81, 547,62)
    $path.AddBezier(547,62, 553,61, 559,59, 564,56)
    $path.CloseFigure()
    $g.FillPath((Get-BrandBrush '83E6C8'), $path)
    Draw-BrandStroke $path 1.6 '218978'
    $path.Dispose()
    Draw-BrandLine @(556.5,73, 562,78.5, 572,68) 3.4 '165B55'
    Draw-BrandSpark 433 20 6 '8E72D3'
    Draw-BrandSpark 596 63 5.8 '856CC9'
    Draw-BrandCircle 405 86 2.8 '6D95EE'

    # Downsample from 5x to 2.5x for clean 24-bit BMP edges at all installer DPIs.
    $out = [Bitmap]::new(1560, 270, [PixelFormat]::Format24bppRgb)
    $dest = [Graphics]::FromImage($out)
    $sampling = [ImageAttributes]::new()
    try {
        $dest.Clear([Color]::White)
        $dest.InterpolationMode = [InterpolationMode]::Bilinear
        $dest.PixelOffsetMode = [PixelOffsetMode]::HighQuality
        $sampling.SetWrapMode([WrapMode]::TileFlipXY)
        $dest.DrawImage($art, [Rectangle]::new(0,0,1560,270),
            0, 0, $art.Width, $art.Height, [GraphicsUnit]::Pixel, $sampling)
        $out.Save((Join-Path $PSScriptRoot '..\installer\brand.bmp'), [ImageFormat]::Bmp)
    } finally {
        $sampling.Dispose()
        $dest.Dispose()
        $out.Dispose()
    }
} finally {
    $g.Dispose()
    $art.Dispose()
    foreach ($brush in $brushes.Values) { $brush.Dispose() }
}
