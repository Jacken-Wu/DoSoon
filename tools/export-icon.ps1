param([string]$Inkscape = 'inkscape.com')

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$svg = Join-Path $root 'assets/dosoon.svg'
$output = Join-Path $root 'assets/dosoon.ico'
$preview = Join-Path $root 'build/icons'
New-Item -ItemType Directory -Path $preview -Force | Out-Null

# Render the vector separately for each size, including 125% and 150% tray icons.
$sizes = 16, 20, 24, 32, 40, 48, 64, 96, 128, 256
$frames = [Collections.Generic.List[byte[]]]::new()
foreach ($size in $sizes) {
    $path = Join-Path $preview "dosoon-$size.png"
    & $Inkscape $svg --export-area-page --export-type=png "--export-width=$size" "--export-filename=$path"
    if ($LASTEXITCODE -ne 0) { throw "Inkscape failed at $size px" }
    $frames.Add([IO.File]::ReadAllBytes($path))
}

# ICO contains a six-byte header, a directory and then the original PNG streams.
$buffer = [IO.MemoryStream]::new()
$writer = [IO.BinaryWriter]::new($buffer)
try {
    $writer.Write([uint16]0)
    $writer.Write([uint16]1)
    $writer.Write([uint16]$frames.Count)
    $offset = 6 + 16 * $frames.Count
    for ($i = 0; $i -lt $frames.Count; $i++) {
        $dimension = [byte]($sizes[$i] % 256)  # A zero byte denotes 256 px.
        $writer.Write($dimension)
        $writer.Write($dimension)
        $writer.Write([uint16]0)
        $writer.Write([uint16]1)
        $writer.Write([uint16]32)
        $writer.Write([uint32]$frames[$i].Length)
        $writer.Write([uint32]$offset)
        $offset += $frames[$i].Length
    }
    foreach ($frame in $frames) { $writer.Write($frame) }
    $writer.Flush()
    [IO.File]::WriteAllBytes($output, $buffer.ToArray())
} finally {
    $writer.Dispose()
    $buffer.Dispose()
}
