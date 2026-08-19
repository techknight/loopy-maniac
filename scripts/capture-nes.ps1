# Record the NES original's audio, to compare the port against.
#
# The port's note events are a transcription of the same driver ScummVM runs,
# and check-midi.sh proves they are well formed, but neither says anything
# about how the result sounds or how fast it goes. This is the other half of
# that: an actual recording of the actual game, from the actual ROM.
#
# BizHawk is used rather than an emulator with a nicer command line because it
# is the one that can dump audio without a human in front of it:
#
#     EmuHawk --dump-type=wave --dump-name=<wav> --dump-length=<frames>
#             --dump-close --chromeless <rom>
#
# Three things about that invocation are not guessable and each costs a
# confused half hour:
#
#   - the ROM path must come LAST. Given first, EmuHawk loads it and then sits
#     there with the window open and no dump, forever.
#   - the type is "wave", not "wav". "wav" is accepted on the command line and
#     then silently produces nothing.
#   - the NES core has to be NesHawk. The default is quickerNES, which is fast
#     and approximate; the whole point here is the APU, so accuracy wins. This
#     script sets it in config.ini rather than asking anyone to remember.
#
# The ROM is headerless (a raw PRG image, which is what tools/extract_nes.py
# wants), so a headered iNES copy is written beside it the first time. 256 KB
# of PRG, no CHR-ROM, mapper 1.
param(
    [string]$Rom = "G:\LoopyManiac\nes\Maniac Mansion (USA).unh",
    [string]$BizHawk = "G:\LoopyManiac\ref\bizhawk",
    [string]$OutDir = "G:\LoopyManiac\ref\audio",
    [string]$Out = "nes-intro.wav",
    # 9000 frames at 60.0988 fps is ~150 s: the two logo screens, the intro
    # cutscene and its music, and the silence of the character-select screen
    # after it. The music itself is 20.9 s to 87.5 s in.
    [int]$Frames = 9000,
    [int]$TimeoutSeconds = 400,
    # A Lua script to drive the pad. Without one the recording is whatever the
    # game does from power-on by itself, which is the logos, the intro and its
    # music -- everything past that needs the character-select screen answered.
    # scripts/nes-drive.lua does that and switches the CD player off, which
    # matters: leave it on and a character theme loops under the whole
    # recording, and this port has no character themes.
    [string]$Lua = ""
)

$emu = Join-Path $BizHawk "EmuHawk.exe"
if (-not (Test-Path $emu)) {
    Write-Output "no EmuHawk.exe in $BizHawk"
    Write-Output "portable zip: https://github.com/TASEmulators/BizHawk/releases"
    exit 1
}
if (-not (Test-Path $Rom)) { Write-Output "ROM not found: $Rom"; exit 1 }

# A headered copy for the emulator, built from the headerless PRG image.
$headered = [System.IO.Path]::ChangeExtension($Rom, ".nes")
if (-not (Test-Path $headered)) {
    $prg = [System.IO.File]::ReadAllBytes($Rom)
    $hdr = New-Object byte[] 16
    [System.Text.Encoding]::ASCII.GetBytes("NES") | ForEach-Object -Begin { $i = 0 } -Process { $hdr[$i++] = $_ }
    $hdr[3] = 0x1A
    $hdr[4] = [byte]($prg.Length / 16384)   # 16 KB PRG banks
    $hdr[5] = 0                             # no CHR-ROM, so CHR-RAM
    $hdr[6] = 0x10                          # mapper 1 (MMC1)
    $fs = [System.IO.File]::Create($headered)
    $fs.Write($hdr, 0, 16); $fs.Write($prg, 0, $prg.Length); $fs.Close()
    Write-Output "wrote headered ROM: $headered"
}

# Accuracy over speed: this exists to record an APU.
$cfgPath = Join-Path $BizHawk "config.ini"
if (Test-Path $cfgPath) {
    $cfg = Get-Content $cfgPath -Raw | ConvertFrom-Json
    if ($cfg.PreferredCores.NES -ne "NesHawk") {
        $cfg.PreferredCores.NES = "NesHawk"
        $cfg | ConvertTo-Json -Depth 100 | Set-Content $cfgPath
        Write-Output "set BizHawk's NES core to NesHawk"
    }
}

New-Item -ItemType Directory -Force $OutDir | Out-Null
$wav = Join-Path $OutDir $Out
Remove-Item $wav -ErrorAction SilentlyContinue

$args = @(
    "--dump-type=wave",
    "--dump-name=`"$wav`"",
    "--dump-length=$Frames",
    "--dump-close"
)
if ($Lua) {
    if (-not [System.IO.Path]::IsPathRooted($Lua)) {
        $Lua = Join-Path $PSScriptRoot $Lua
    }
    if (-not (Test-Path $Lua)) { Write-Output "no Lua script at $Lua"; exit 1 }
    # Lua needs the window; --chromeless and the Lua console do not mix.
    $args += "--lua=`"$Lua`""
} else {
    $args += "--chromeless"
}
$args += "`"$headered`""
$p = Start-Process -FilePath $emu -ArgumentList $args -PassThru
$p.WaitForExit($TimeoutSeconds * 1000) | Out-Null
if (-not $p.HasExited) {
    $p.Kill()
    Write-Output "TIMED OUT after ${TimeoutSeconds}s -- killed"
    exit 1
}

if (Test-Path $wav) {
    $mb = (Get-Item $wav).Length / 1MB
    Write-Output ("wrote {0} ({1:N1} MB, 44100 Hz stereo)" -f $wav, $mb)
} else {
    Write-Output "no WAV produced (exit $($p.ExitCode))"
    exit 1
}
