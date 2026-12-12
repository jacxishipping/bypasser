<#
.SYNOPSIS
    Guided tr4mpass launcher for native Windows.

.DESCRIPTION
    The POSIX counterpart is start.sh, which refuses to run outside a Unix
    shell. This script does the same job with what Windows already has:
    locate the exe, detect the device, walk the user into DFU mode if the
    selected bypass path needs it, then run the tool.

    No package installation is attempted -- the build instructions live in
    docs/WINDOWS.md, and a packaged dist\ folder needs nothing installed.

.PARAMETER TimeoutSeconds
    How long to wait for a device to appear (DFU entry). Default 120.

.PARAMETER NoWait
    Detect once and exit; never wait for a device.

.PARAMETER ToolArgs
    Extra arguments forwarded to tr4mpass.exe (e.g. -ToolArgs '-v').

.EXAMPLE
    .\start.ps1

.EXAMPLE
    .\start.ps1 -ToolArgs '--detect-only'
#>
[CmdletBinding()]
param(
    [int]$TimeoutSeconds = 120,
    [switch]$NoWait,
    [string[]]$ToolArgs = @()
)

$ErrorActionPreference = 'Stop'

# $PSScriptRoot is only populated at script scope, not inside functions.
$script:Root = if ($PSScriptRoot) { $PSScriptRoot } else { (Get-Location).Path }

# ------------------------------------------------------------------ #
# Console output                                                      #
# ------------------------------------------------------------------ #

$script:UseColor = $false
try {
    $script:UseColor = [bool]$Host.UI.SupportsVirtualTerminal
} catch { $script:UseColor = $false }

function Write-Colored([string]$Color, [string]$Prefix, [string]$Message) {
    if ($script:UseColor) {
        Write-Host "$Prefix" -ForegroundColor $Color -NoNewline
        Write-Host " $Message"
    } else {
        Write-Host "$Prefix $Message"
    }
}

function Write-Ok($m)   { Write-Colored Green  '[+]' $m }
function Write-Err($m)  { Write-Colored Red    '[-]' $m }
function Write-Info($m) { Write-Colored Cyan   '[*]' $m }
function Write-Warn($m) { Write-Colored Yellow '[!]' $m }

# ------------------------------------------------------------------ #
# Locate the executable                                               #
# ------------------------------------------------------------------ #

function Find-Tr4mpass {
    $here = $script:Root
    $candidates = @(
        (Join-Path $here 'tr4mpass.exe'),
        (Join-Path $here 'dist\tr4mpass.exe')
    )
    foreach ($c in $candidates) {
        if (Test-Path -LiteralPath $c -PathType Leaf) { return (Resolve-Path -LiteralPath $c).Path }
    }
    return $null
}

# ------------------------------------------------------------------ #
# Device detection                                                    #
# ------------------------------------------------------------------ #

# Runs --detect-only and reports whether a device answered. The tool exits
# non-zero when nothing is found, so the exit code is the signal.
function Test-Device {
    param([string]$Exe)

    # Windows PowerShell turns a native command's stderr into a terminating
    # error while $ErrorActionPreference is 'Stop', and the tool logs to
    # stderr -- so relax it just for the call.
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $output = & $Exe --detect-only 2>&1
        $code   = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $previous
    }
    return [pscustomobject]@{ Found = ($code -eq 0); Output = $output }
}

function Show-Detection($Result) {
    if ($Result.Found) {
        $Result.Output | Where-Object { $_ -match '^\[' } | ForEach-Object { Write-Host $_ }
    }
}

# ------------------------------------------------------------------ #
# DFU guidance                                                        #
# ------------------------------------------------------------------ #

function Show-DfuGuideHomeButton {
    Write-Info 'DFU entry instructions (Home button device):'
    Write-Host ''
    Write-Host '  1. Connect device to computer via USB'
    Write-Host '  2. Power off the device completely'
    Write-Host '  3. Hold Power + Home for 10 seconds'
    Write-Host '  4. Release Power, keep holding Home for 5 more seconds'
    Write-Host '  5. Screen must be BLACK (not Apple logo)'
    Write-Host ''
    Write-Host '  If you see the Apple logo, you entered recovery mode. Start over.'
    Write-Host ''
}

function Show-DfuGuideFaceId {
    Write-Info 'DFU entry instructions (Face ID / no Home button device):'
    Write-Host ''
    Write-Host '  1. Connect device to computer via USB'
    Write-Host '  2. Quick-press Volume Up, then Volume Down'
    Write-Host '  3. Hold Side button until screen goes black'
    Write-Host '  4. Hold Side + Volume Down for 5 seconds'
    Write-Host '  5. Release Side, keep holding Volume Down for 10 seconds'
    Write-Host '  6. Screen must be BLACK (not Apple logo)'
    Write-Host ''
    Write-Host '  If you see the Apple logo, you entered recovery mode. Start over.'
    Write-Host ''
}

# The model string is only available once a device is in normal mode, so
# without it both guides are shown -- the user knows which buttons they have.
function Show-DfuGuide {
    Show-DfuGuideHomeButton
    Show-DfuGuideFaceId
}

function Wait-ForDevice {
    param([string]$Exe, [int]$TimeoutSeconds)

    Write-Info "Waiting for a device (DFU or normal mode), up to ${TimeoutSeconds}s..."
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        $r = Test-Device -Exe $Exe
        if ($r.Found) {
            Write-Ok 'Device detected!'
            Show-Detection $r
            return $true
        }
        $left = [int]($deadline - (Get-Date)).TotalSeconds
        Write-Host ("`r{0} Waiting for device... {1}s left" -f '[*]', $left) -NoNewline
        Start-Sleep -Seconds 2
    }
    Write-Host ''
    return $false
}

# ------------------------------------------------------------------ #
# Main                                                                #
# ------------------------------------------------------------------ #

function Main {
    Write-Host '========================================'
    Write-Host '  tr4mpass  --  Windows launcher'
    Write-Host '  Activation lock bypass research tool'
    Write-Host '========================================'
    Write-Host ''

    $exe = Find-Tr4mpass
    if (-not $exe) {
        Write-Err 'tr4mpass.exe not found next to this script or in dist\.'
        Write-Info 'Build it first: see docs\WINDOWS.md (MSYS2 UCRT64, then make).'
        exit 1
    }
    Write-Info "Using $exe"

    $detected = Test-Device -Exe $exe
    if ($detected.Found) {
        Show-Detection $detected
    } else {
        Write-Warn 'No device detected.'
        if ($NoWait) { exit 1 }

        Show-DfuGuide
        if (-not (Wait-ForDevice -Exe $exe -TimeoutSeconds $TimeoutSeconds)) {
            Write-Err "No device appeared within ${TimeoutSeconds}s."
            Write-Info 'Check the USB cable/port (USB 2.0 is more reliable for checkm8).'
            Write-Info 'DFU mode needs the Apple USB driver, or WinUSB via Zadig -- see docs\WINDOWS.md.'
            exit 1
        }
    }

    Write-Host ''
    Write-Host 'Press Enter to start, or Ctrl+C to abort...' -NoNewline
    [void](Read-Host)

    Write-Info 'Starting tr4mpass...'
    Write-Host ''

    if ($ToolArgs.Count -gt 0) {
        & $exe @ToolArgs
    } else {
        & $exe
    }
    exit $LASTEXITCODE
}

Main
