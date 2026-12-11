$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$image = [Drawing.Bitmap]::new(256, 256, [Drawing.Imaging.PixelFormat]::Format32bppArgb)
$canvas = [Drawing.Graphics]::FromImage($image)
$canvas.SmoothingMode = [Drawing.Drawing2D.SmoothingMode]::AntiAlias

function Fill-RoundedRect($x, $y, $width, $height, $radius, $brush) {
    $path = [Drawing.Drawing2D.GraphicsPath]::new()
    $corner = 2 * $radius
    try {
        $path.AddArc($x, $y, $corner, $corner, 180, 90)
        $path.AddArc(($x + $width - $corner), $y, $corner, $corner, 270, 90)
        $path.AddArc(($x + $width - $corner), ($y + $height - $corner), $corner, $corner, 0, 90)
        $path.AddArc($x, ($y + $height - $corner), $corner, $corner, 90, 90)
        $path.CloseFigure()
        $canvas.FillPath($brush, $path)
    } finally { $path.Dispose() }
}

$tile = [Drawing.Drawing2D.LinearGradientBrush]::new([Drawing.Rectangle]::new(8, 8, 240, 240),
    [Drawing.ColorTranslator]::FromHtml('#193949'), [Drawing.ColorTranslator]::FromHtml('#09141F'), 60.0)
$accent = [Drawing.SolidBrush]::new([Drawing.ColorTranslator]::FromHtml('#4DE8EE'))
$wheels = [Drawing.SolidBrush]::new([Drawing.ColorTranslator]::FromHtml('#DAF7F9'))
$hub = [Drawing.SolidBrush]::new([Drawing.ColorTranslator]::FromHtml('#132E3B'))
try {
    Fill-RoundedRect 8 8 240 240 52 $tile
    Fill-RoundedRect 122 73 12 110 6 $accent
    foreach ($axleY in (76, 180)) {
        Fill-RoundedRect 81 ($axleY - 5) 94 10 5 $accent
        foreach ($wheelX in (61, 173)) {
            Fill-RoundedRect $wheelX ($axleY - 22) 22 44 8 $wheels
        }
    }
    Fill-RoundedRect 106 106 44 44 13 $accent
    Fill-RoundedRect 117 117 22 22 6 $hub
    $image.Save((Join-Path $PSScriptRoot 'icon.png'), [Drawing.Imaging.ImageFormat]::Png)
} finally {
    $canvas.Dispose()
    $image.Dispose()
    foreach ($brush in ($tile, $accent, $wheels, $hub)) { $brush.Dispose() }
}
