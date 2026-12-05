Add-Type -AssemblyName System.Drawing

$font = [System.Drawing.Font]::new("Consolas", 11, [System.Drawing.FontStyle]::Regular, [System.Drawing.GraphicsUnit]::Pixel)
$bitmap = [System.Drawing.Bitmap]::new(8, 16)
$graphics = [System.Drawing.Graphics]::FromImage($bitmap)
$graphics.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::SingleBitPerPixelGridFit
$graphics.Clear([System.Drawing.Color]::Black)

$format = [System.Drawing.StringFormat]::new()
$format.Alignment = [System.Drawing.StringAlignment]::Center
$format.LineAlignment = [System.Drawing.StringAlignment]::Center
$rect = [System.Drawing.RectangleF]::new(0, 0, 8, 16)
$brush = [System.Drawing.Brushes]::White

$builder = [System.Text.StringBuilder]::new()
[void]$builder.AppendLine('#pragma once')
[void]$builder.AppendLine('')
[void]$builder.AppendLine('#include <stdint.h>')
[void]$builder.AppendLine('')
[void]$builder.AppendLine('static const uint8_t font_ascii_8x16[95][16] = {')

for ($code = 32; $code -le 126; $code++) {
    $graphics.Clear([System.Drawing.Color]::Black)
    $text = [string][char]$code
    $graphics.DrawString($text, $font, $brush, $rect, $format)

    $bytes = [System.Collections.Generic.List[string]]::new()
    for ($y = 0; $y -lt 16; $y++) {
        $bits = 0
        for ($x = 0; $x -lt 8; $x++) {
            $pixel = $bitmap.GetPixel($x, $y)
            if ($pixel.R -gt 100) {
                $bits = $bits -bor (0x80 -shr $x)
            }
        }
        $bytes.Add(('0x{0:X2}' -f $bits))
    }

    [void]$builder.Append('    { ')
    [void]$builder.Append(($bytes -join ', '))
    [void]$builder.AppendLine(' },')
}

[void]$builder.AppendLine('};')

$out = Join-Path $PSScriptRoot '..\main\font_ascii_8x16.h'
[System.IO.File]::WriteAllText($out, $builder.ToString(), [System.Text.UTF8Encoding]::new($false))

$graphics.Dispose()
$bitmap.Dispose()
$font.Dispose()

Write-Output "Generated $out"
