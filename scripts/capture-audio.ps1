# Record what the cartridge actually sounds like, out of LoopyMSE.
#
# The premise this replaces is written down in two places in this repo -- "the
# uPD937's output is not capturable from a desktop" (README.md, host/hp_sound.c)
# -- and it is no longer true. The SDL2 that ships beside LoopyMSE has the disk
# audio driver compiled in, so pointing two environment variables at a file
# makes SDL write the mixer's output to it instead of to a sound card:
#
#     SDL_AUDIODRIVER=disk
#     SDL_DISKAUDIOFILE=<path>
#
# What lands is the exact pre-DAC signal -- raw 32-bit float, stereo, 48 kHz,
# headerless -- with no device, no resampler and no room in the way. It is
# strictly better than recording the speakers, and it needs no change to the
# emulator.
#
# Two settings matter and are already right in loopymse.ini: run_in_background,
# without which the audio fades out the moment the window loses focus, and the
# BIOS paths. The disk driver paces itself by sleeping for each buffer, so a
# capture runs at roughly wall-clock speed -- which is also why the emulator's
# tempo is not evidence about the console's (see scripts/capture-nes.ps1 and
# the sound notes in README.md).
param(
    [string]$Rom = "LoopyManiac.bin",
    [string]$EmuDir = "G:\LoopyManiac\LoopyMSE-mouse",
    [string]$OutDir = "G:\LoopyManiac\ref\audio",
    [string]$Out = "port-intro.wav",
    [int]$Seconds = 100,
    # Pass --autodrive, for an AUTOPILOT_MOUSE cartridge that steers itself.
    [switch]$Autodrive,
    # Keep the headerless float32 capture beside the wav.
    [switch]$KeepRaw
)

if (-not [System.IO.Path]::IsPathRooted($Rom)) {
    $Rom = Join-Path (Resolve-Path "$PSScriptRoot\..").Path $Rom
}
if (-not (Test-Path $Rom)) { Write-Output "ROM not found: $Rom"; exit 1 }

$exe = Join-Path $EmuDir "LoopyMSE.exe"
if (-not (Test-Path $exe)) { Write-Output "no LoopyMSE.exe in $EmuDir"; exit 1 }

New-Item -ItemType Directory -Force $OutDir | Out-Null
$raw = Join-Path $OutDir "capture.raw"
$wav = Join-Path $OutDir $Out
Remove-Item $raw, $wav -ErrorAction SilentlyContinue

$env:SDL_AUDIODRIVER = 'disk'
$env:SDL_DISKAUDIOFILE = $raw

$emuArgs = @("`"$Rom`"", '--verbose')
if ($Autodrive) { $emuArgs += '--autodrive' }

Push-Location $EmuDir
try {
    $p = Start-Process -FilePath $exe -ArgumentList $emuArgs `
        -RedirectStandardOutput cap_out.txt -RedirectStandardError cap_err.txt `
        -PassThru -NoNewWindow
    Start-Sleep -Seconds $Seconds
    if (-not $p.HasExited) { $p.CloseMainWindow() | Out-Null; Start-Sleep -Seconds 2 }
    if (-not $p.HasExited) { $p.Kill() }
} finally {
    Pop-Location
    Remove-Item Env:SDL_AUDIODRIVER, Env:SDL_DISKAUDIOFILE -ErrorAction SilentlyContinue
}

if (-not (Test-Path $raw)) { Write-Output "no audio captured"; exit 1 }

# ffmpeg only to put a header on it; the samples are untouched.
& ffmpeg -y -v error -f f32le -ar 48000 -ac 2 -i $raw $wav
if (-not $KeepRaw) { Remove-Item $raw -ErrorAction SilentlyContinue }

if (Test-Path $wav) {
    $mb = (Get-Item $wav).Length / 1MB
    Write-Output ("wrote {0} ({1:N1} MB, 48000 Hz stereo)" -f $wav, $mb)
    Write-Output "the MIDI that produced it is in $EmuDir\cap_out.txt as [Serial] port1 tx"
} else {
    Write-Output "ffmpeg produced no wav"
    exit 1
}
