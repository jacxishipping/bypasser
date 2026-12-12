# Append the distribution payload to a copy of the one-file launcher.
#
# Usage: powershell -NoProfile -File scripts/onefile/build_payload.ps1 `
#            -Launcher build/onefile/tr4mpass-launcher.exe `
#            -Payload  dist/tr4mpass-<version>-windows-x64.zip `
#            -Output   dist/tr4mpass-<version>-windows-x64-onefile.exe
#
# The result is a single executable: on first run the launcher unpacks the
# payload beside itself (or under %LOCALAPPDATA%\tr4mpass) and starts the
# tool.  The layout written here must match tools/onefile/launcher.c:
#
#   [launcher][payload][magic][uint64 payload size LE][magic]
#
#   payload := [uint32 count]
#              [uint32 name length][name][uint64 data length][data] ...
#
# The files are stored uncompressed: the launcher then needs no decompressor,
# and the DLLs inside the payload do not shrink well anyway.
param(
    [Parameter(Mandatory = $true)][string]$Launcher,
    [Parameter(Mandatory = $true)][string]$Payload,
    [Parameter(Mandatory = $true)][string]$Output
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem

foreach ($f in @($Launcher, $Payload)) {
    if (-not (Test-Path -LiteralPath $f -PathType Leaf)) {
        throw "not found: $f"
    }
}

$ascii = [System.Text.Encoding]::ASCII
[byte[]]$magic    = $ascii.GetBytes('TPPAYLD2')
[byte[]]$launcher = [System.IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $Launcher).Path)

# Collect the zip entries as raw byte arrays.
$entries = New-Object System.Collections.ArrayList
$zip = [System.IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $Payload).Path)
try {
    foreach ($entry in $zip.Entries) {
        $name = $entry.FullName.Replace('\', '/')
        if ($name.EndsWith('/') -or $entry.Length -eq 0) { continue }

        $stream = $entry.Open()
        $buffer = New-Object System.IO.MemoryStream
        try {
            $stream.CopyTo($buffer)
            [byte[]]$data = $buffer.ToArray()
        } finally {
            $stream.Dispose()
            $buffer.Dispose()
        }
        [void]$entries.Add([pscustomobject]@{
            Name = $ascii.GetBytes($name)
            Data = $data
        })
    }
} finally {
    $zip.Dispose()
}

if ($entries.Count -eq 0) {
    throw "no files in $Payload"
}

# Compose the whole file in memory: Windows PowerShell 5.1 resolves
# Stream.Write overloads badly for byte[] arguments, so write once at the end.
$payloadSize = 4
foreach ($e in $entries) {
    $payloadSize += 4 + $e.Name.Length + 8 + $e.Data.Length
}
[byte[]]$payloadSizeBytes = [BitConverter]::GetBytes([uint64]$payloadSize)
[byte[]]$countBytes = [BitConverter]::GetBytes([uint32]$entries.Count)

$total = $launcher.Length + $payloadSize + $magic.Length + 8 + $magic.Length
[byte[]]$all = New-Object byte[] $total
$offset = 0

[Array]::Copy($launcher, 0, $all, $offset, $launcher.Length); $offset += $launcher.Length
[Array]::Copy($countBytes, 0, $all, $offset, 4);               $offset += 4
foreach ($e in $entries) {
    [Array]::Copy([BitConverter]::GetBytes([uint32]$e.Name.Length), 0, $all, $offset, 4); $offset += 4
    [Array]::Copy($e.Name, 0, $all, $offset, $e.Name.Length);                            $offset += $e.Name.Length
    [Array]::Copy([BitConverter]::GetBytes([uint64]$e.Data.Length), 0, $all, $offset, 8); $offset += 8
    [Array]::Copy($e.Data, 0, $all, $offset, $e.Data.Length);                            $offset += $e.Data.Length
}
[Array]::Copy($magic, 0, $all, $offset, $magic.Length);        $offset += $magic.Length
[Array]::Copy($payloadSizeBytes, 0, $all, $offset, 8);         $offset += 8
[Array]::Copy($magic, 0, $all, $offset, $magic.Length)

$outPath = [System.IO.Path]::GetFullPath($Output)
$outDir = Split-Path -Parent $outPath
if ($outDir -and -not (Test-Path -LiteralPath $outDir)) {
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
}
[System.IO.File]::WriteAllBytes($outPath, $all)

Write-Host "one-file exe: $Output ($total bytes, $($entries.Count) files, payload $payloadSize bytes)"
