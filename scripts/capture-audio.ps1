# Record what the cartridge actually sounds like, out of LoopyMSE.
#
# The premise this replaces is written down in two places in this repo -- "the
# uPD937's output is not capturable from a desktop" (docs/notes.md, host/hp_sound.c)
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
# the sound notes in docs/notes.md).
param(
    [string]$Rom = "LoopyManiac.bin",
    [string]$EmuDir = "G:\LoopyManiac\LoopyMSE-mouse",
    [string]$OutDir = "G:\LoopyManiac\ref\audio",
    [string]$Out = "port-intro.wav",
    [int]$Seconds = 100,
    # Pass --autodrive, for an AUTOPILOT_MOUSE cartridge that steers itself.
    [switch]$Autodrive,
    # Keep the headerless float32 capture beside the wav.
    [switch]$KeepRaw,
    # Keys to press once the ROM has booted, comma separated, "KEY:ms" to hold.
    # Z=A, X=B, C and V are the Loopy C and D buttons, ENTER=Start. Needed for
    # ROMs with more than one mode -- the soundlib's audition ROM reaches its
    # drum-kit sweep on B, for instance.
    [string]$Keys = "",
    # Seconds to let the ROM boot before sending them.
    [int]$KeyDelay = 6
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

    $waited = 0
    if ($Keys -ne "") {
        # SDL reads the keyboard from the low-level input queue, which SendKeys
        # does not reach, so synthesise real key events -- and the window has to
        # have the foreground for them to land anywhere useful.
        $sig = @'
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
[DllImport("user32.dll")] public static extern void keybd_event(byte k, byte s, uint f, UIntPtr e);
[DllImport("user32.dll")] public static extern uint MapVirtualKey(uint c, uint t);
'@
        if (-not ("Win32Key" -as [type])) {
            Add-Type -MemberDefinition $sig -Name Win32Key -Namespace ""
        }
        $vk = @{ 'ENTER' = 0x0D; 'UP' = 0x26; 'DOWN' = 0x28; 'LEFT' = 0x25
                 'RIGHT' = 0x27; 'Z' = 0x5A; 'X' = 0x58; 'A' = 0x41; 'S' = 0x53
                 'Q' = 0x51; 'W' = 0x57; 'C' = 0x43; 'V' = 0x56 }
        Start-Sleep -Seconds $KeyDelay
        $waited = $KeyDelay
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) {
            [Win32Key]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
        }
        Start-Sleep -Milliseconds 400
        foreach ($k in $Keys.Split(',')) {
            $name = $k.Trim().ToUpper(); $hold = 200
            if ($name -match '^(.*):(\d+)$') { $name = $Matches[1]; $hold = [int]$Matches[2] }
            if (-not $vk.ContainsKey($name)) { Write-Output "unknown key: $name"; continue }
            $code = $vk[$name]
            $scan = [Win32Key]::MapVirtualKey([uint32]$code, 0)
            $ext = 0
            if ($code -in 0x25, 0x26, 0x27, 0x28) { $ext = 0x1 }
            [Win32Key]::keybd_event([byte]$code, [byte]$scan, [uint32]$ext, [UIntPtr]::Zero)
            Start-Sleep -Milliseconds $hold
            [Win32Key]::keybd_event([byte]$code, [byte]$scan, [uint32]($ext -bor 0x2), [UIntPtr]::Zero)
            Start-Sleep -Milliseconds 250
        }
    }

    Start-Sleep -Seconds ([Math]::Max(1, $Seconds - $waited))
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
