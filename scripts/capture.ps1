# Launch LoopyMSE with a ROM, optionally send keystrokes, and screenshot the
# emulator window so the rendered output can be inspected.
param(
    [string]$Rom = "LoopyManiac.bin",
    # LoopyMSE lives outside this repo -- it needs console BIOS dumps, which
    # cannot be redistributed. The default is the mouse-capable fork of
    # LoopyMSE 0.5.3.
    [string]$EmuDir = "G:\LoopyManiac\LoopyMSE-mouse",
    [int]$WaitSeconds = 8,
    # Settling time after launch, before -WaitSeconds. 0 starts shooting as
    # soon as the window exists, for what shows right after power-on.
    [int]$StartupSeconds = 3,
    [string]$Out = "shot.png",
    [string]$Keys = "",
    # Take a burst of frames instead of one, so motion is visible. Files are
    # named <Out-basename>_1.png, _2.png, ...
    [int]$Shots = 1,
    [int]$ShotIntervalMs = 700,
    # Leave the emulator running when the shots run out.
    #
    # The default is to kill it, which is right for a capture that is the whole
    # point of the run and wrong for one that is only watching. An autopilot
    # playthrough takes over an hour; guessing its length as a shot budget and
    # having the guess *end the run* is the wrong failure. With this set the
    # budget only bounds the screenshots.
    [switch]$KeepRunning,
    # Attach to an emulator that is already running instead of starting one.
    # Screenshots only -- no ROM is loaded and no keys are sent.
    [switch]$Attach,
    # Pass --autodrive: the emulator plugs in the Loopy mouse and lets an
    # AUTOPILOT_MOUSE cartridge steer it (see platform/lp_apmouse.c). Only
    # meaningful with LoopyMSE.exe, and only for such a cartridge -- the
    # plugged mouse disconnects the pad, so keyboard pad keys stop working.
    [switch]$Autodrive
)

Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms

$sig = @'
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
[DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr hWnd);
[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
[DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hWnd, IntPtr after, int x, int y, int cx, int cy, uint flags);
[DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hWnd, IntPtr hdcBlt, uint nFlags);
[DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hWnd, out RECT lpRect);
[DllImport("user32.dll")] public static extern void keybd_event(byte bVk, byte bScan, uint dwFlags, UIntPtr dwExtraInfo);
[DllImport("user32.dll")] public static extern uint MapVirtualKey(uint uCode, uint uMapType);
[StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
'@
if (-not ("Win32Cap" -as [type])) {
    Add-Type -MemberDefinition $sig -Name Win32Cap -Namespace ""
}

if ($Attach) {
    Set-Location $EmuDir
    $p = Get-Process LoopyMSE -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $p) { Write-Output "no running emulator to attach to"; exit 1 }
} else {
    # Resolve the ROM before changing directory, so a relative path is taken
    # relative to where the caller ran from.
    if (-not [System.IO.Path]::IsPathRooted($Rom)) {
        $Rom = Join-Path (Resolve-Path "$PSScriptRoot\..").Path $Rom
    }
    if (-not (Test-Path $Rom)) { Write-Output "ROM not found: $Rom"; exit 1 }

    Set-Location $EmuDir

    # LoopyMSE takes the ROM as its only positional argument, resolves the
    # BIOS through loopymse.ini beside the exe, and logs the serial port --
    # the observability channel decode_serial.py reads -- only under
    # --verbose.
    if (-not (Test-Path .\LoopyMSE.exe)) {
        Write-Output "no LoopyMSE.exe in $EmuDir"
        exit 1
    }
    $emuArgs = @("`"$Rom`"", '--verbose')
    if ($Autodrive) { $emuArgs += '--autodrive' }

    $p = Start-Process -FilePath .\LoopyMSE.exe -ArgumentList $emuArgs `
        -RedirectStandardOutput cap_out.txt -RedirectStandardError cap_err.txt `
        -PassThru -NoNewWindow

    Start-Sleep -Seconds $StartupSeconds
    if ($StartupSeconds -gt 0) {
        try { $p.WaitForInputIdle(3000) | Out-Null } catch {}
    }

    # Give the ROM time to boot and draw.
    Start-Sleep -Seconds $WaitSeconds

    if ($p.HasExited) {
        Write-Output "EMULATOR EXITED EARLY code=$($p.ExitCode)"
        Get-Content cap_err.txt -ErrorAction SilentlyContinue | Select-Object -First 10
        exit 1
    }
}

# The window can take a moment to exist after launch.
$h = [IntPtr]::Zero
for ($try = 0; $try -lt 100 -and $h -eq [IntPtr]::Zero; $try++) {
    $p.Refresh()
    $h = $p.MainWindowHandle
    if ($h -eq [IntPtr]::Zero) { Start-Sleep -Milliseconds 50 }
}
if ($h -eq [IntPtr]::Zero) {
    Write-Output "NO WINDOW HANDLE"
    $p.Kill(); exit 1
}

# The window is never raised, focused or pinned for a shot: PrintWindow has it
# draw itself whatever is in front of it, and whoever is at the computer keeps
# working. Keys are the one exception. keybd_event goes to whatever has focus,
# so -Keys has to take it, and refuses to type if it cannot.
if ($Keys -ne "" -and -not $Attach) {
    Write-Output "-Keys takes keyboard focus for the emulator window while it types"
    [Win32Cap]::SetForegroundWindow($h) | Out-Null
    Start-Sleep -Milliseconds 250
    if ([Win32Cap]::GetForegroundWindow() -ne $h) {
        Write-Output "emulator window did not get focus; not sending keys to another window"
        $p.Kill(); exit 1
    }
}

# Optionally drive the game before capturing.
#
# SDL reads the keyboard from the low-level input queue, which SendKeys does
# not reach reliably, so synthesise real key events with keybd_event. The game
# samples the pad once per field, so hold each key long enough to be seen.
$vk = @{
    'ENTER' = 0x0D; 'UP' = 0x26; 'DOWN' = 0x28; 'LEFT' = 0x25; 'RIGHT' = 0x27
    'Z' = 0x5A; 'X' = 0x58; 'A' = 0x41; 'S' = 0x53; 'Q' = 0x51; 'W' = 0x57
    # 0.5.3 additions: C/V are the Loopy C and D buttons; F1/F2 plug in the
    # gamepad/mouse, F10 screenshots, F12 reboots the console.
    'C' = 0x43; 'V' = 0x56
    'F1' = 0x70; 'F2' = 0x71; 'F10' = 0x79; 'F12' = 0x7B
}
$KEYEVENTF_KEYUP = 0x2
$KEYEVENTF_EXTENDEDKEY = 0x1

function Send-Key([int]$code, [int]$holdMs) {
    $scan = [Win32Cap]::MapVirtualKey([uint32]$code, 0)
    # Arrow keys and Enter on the numeric pad need the extended-key flag.
    $ext = 0
    if ($code -in 0x25, 0x26, 0x27, 0x28) { $ext = $KEYEVENTF_EXTENDEDKEY }
    [Win32Cap]::keybd_event([byte]$code, [byte]$scan, [uint32]$ext, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds $holdMs
    [Win32Cap]::keybd_event([byte]$code, [byte]$scan, [uint32]($ext -bor $KEYEVENTF_KEYUP), [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 250
}

if ($Attach) { $Keys = "" }

if ($Keys -ne "") {
    foreach ($k in $Keys.Split(',')) {
        $name = $k.Trim().ToUpper()
        # "KEY:ms" holds the key for a custom duration.
        $hold = 200
        if ($name -match '^(.*):(\d+)$') { $name = $Matches[1]; $hold = [int]$Matches[2] }
        if ($vk.ContainsKey($name)) {
            Send-Key $vk[$name] $hold
        } else {
            Write-Output "unknown key: $name"
        }
    }
    Start-Sleep -Seconds 2
}

$r = New-Object Win32Cap+RECT
[Win32Cap]::GetWindowRect($h, [ref]$r) | Out-Null
$w = $r.Right - $r.Left
$ht = $r.Bottom - $r.Top
Write-Output "window ${w}x${ht} at $($r.Left),$($r.Top)"

$base = [System.IO.Path]::GetFileNameWithoutExtension($Out)
$ext = [System.IO.Path]::GetExtension($Out)

# Count distinct colours in a coarse sample. The title bar is in every shot, so
# even a black game frame shows more than two; fewer is an empty buffer.
function Get-Variety($bitmap) {
    $seen = @{}
    for ($y = 0; $y -lt $bitmap.Height; $y += 8) {
        for ($x = 0; $x -lt $bitmap.Width; $x += 8) {
            $seen[$bitmap.GetPixel($x, $y).ToArgb()] = $true
        }
    }
    return $seen.Count
}

# PW_RENDERFULLCONTENT: ask the window to render itself into our DC, whatever is
# in front of it. There is deliberately no fallback to a screen grab: that
# photographs whatever is on top, and has put private windows into screenshots.
$PW_RENDERFULLCONTENT = 2

for ($s = 1; $s -le $Shots; $s++) {
    $bmp = New-Object System.Drawing.Bitmap $w, $ht
    $g = [System.Drawing.Graphics]::FromImage($bmp)

    $hdc = $g.GetHdc()
    $printed = [Win32Cap]::PrintWindow($h, $hdc, $PW_RENDERFULLCONTENT)
    $g.ReleaseHdc($hdc)

    # PrintWindow returns true but yields a blank surface for some
    # hardware-accelerated renderers. Stop and say so.
    if (-not $printed -or (Get-Variety $bmp) -le 2) {
        $g.Dispose(); $bmp.Dispose()
        Write-Output "PrintWindow came back blank on shot $s; stopping rather than grabbing the screen"
        if (-not ($KeepRunning -or $Attach)) { $p.Kill() }
        exit 1
    }

    $name = if ($Shots -eq 1) { $Out } else { "${base}_${s}${ext}" }
    $bmp.Save((Join-Path (Get-Location) $name), [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
    Write-Output "saved $name"

    if ($s -lt $Shots) { Start-Sleep -Milliseconds $ShotIntervalMs }
}

if ($KeepRunning -or $Attach) {
    Write-Output "leaving the emulator running (pid $($p.Id))"
} else {
    $p.Kill()
}
