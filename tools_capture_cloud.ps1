param(
    [string]$Scene = 'Sandbox/Scenes/flight.scene.json',
    [string]$Out = 'capture_flight_clouds.png',
    [int]$DelaySeconds = 12,
    [string]$ExtraArgs = '--hide-ui --static-camera'
)

Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class NativeWin {
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }
    [DllImport("user32.dll")]
    public static extern bool GetWindowRect(IntPtr hWnd, out RECT rect);
    [DllImport("user32.dll")]
    public static extern bool PrintWindow(IntPtr hWnd, IntPtr hdc, uint flags);
}
'@

$root = $PSScriptRoot
$exe = Join-Path $root 'build/windows-debug/Debug/mukki_sandbox.exe'
$scenePath = Join-Path $root $Scene
$arguments = @('--scene', $scenePath, '--frames', '7200') + ($ExtraArgs -split ' ')
$process = Start-Process -FilePath $exe -ArgumentList $arguments -PassThru -WindowStyle Normal
Start-Sleep -Seconds $DelaySeconds
$process.Refresh()
$handle = $process.MainWindowHandle
if ($handle -eq [IntPtr]::Zero) {
    $process.Kill()
    throw 'main window not found'
}

$rect = New-Object NativeWin+RECT
[NativeWin]::GetWindowRect($handle, [ref]$rect) | Out-Null
$width = $rect.Right - $rect.Left
$height = $rect.Bottom - $rect.Top

$bitmap = New-Object System.Drawing.Bitmap $width, $height
$graphics = [System.Drawing.Graphics]::FromImage($bitmap)
$hdc = $graphics.GetHdc()
$printed = [NativeWin]::PrintWindow($handle, $hdc, 2)
$graphics.ReleaseHdc($hdc)
$graphics.Dispose()

$center = $bitmap.GetPixel([int]($width / 2), [int]($height / 3))
if (-not $printed -or ($center.R -eq 0 -and $center.G -eq 0 -and $center.B -eq 0)) {
    $bitmap.Dispose()
    $bitmap = New-Object System.Drawing.Bitmap $width, $height
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen($rect.Left, $rect.Top, 0, 0, $bitmap.Size)
    $graphics.Dispose()
}

$bitmap.Save((Join-Path $root $Out), [System.Drawing.Imaging.ImageFormat]::Png)
$bitmap.Dispose()
Write-Output "captured $Out ($width x $height)"

if (-not $process.HasExited) {
    $process.Kill()
    $process.WaitForExit(5000) | Out-Null
}
