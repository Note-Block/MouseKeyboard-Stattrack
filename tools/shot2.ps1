param(
    [string]$OutDir = "D:\KMCounter\build\shots2"
)
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public class U2 {
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string name);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  public struct RECT { public int Left, Top, Right, Bottom; }
}
"@
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

function Screen-Shot([IntPtr]$h, [string]$name) {
    if ($h -eq [IntPtr]::Zero) { Write-Host "no window $name"; return }
    $r = New-Object U2+RECT
    [void][U2]::GetWindowRect($h, [ref]$r)
    $w = $r.Right - $r.Left; $ht = $r.Bottom - $r.Top
    if ($w -le 4 -or $ht -le 4) { Write-Host "tiny $name"; return }
    $bmp = New-Object System.Drawing.Bitmap($w, $ht)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.Left, $r.Top, 0, 0, (New-Object System.Drawing.Size($w, $ht)))
    $g.Dispose()
    $path = Join-Path $OutDir "$name.png"
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    Write-Host "saved $path ($w x $ht)"
}

$main = [U2]::FindWindow("MKStat_MainWnd", [NullString]::Value)
$frame = [U2]::FindWindow("MKStat_FrameWnd", [NullString]::Value)
Write-Host "main=$main frame=$frame"
if ($main -ne [IntPtr]::Zero) { [void][U2]::SetForegroundWindow($main); Start-Sleep -Milliseconds 400 }
Screen-Shot $main "main-screen"

# 打开设置：向隐藏的消息窗口发 WM_COMMAND(ID_SETTINGS=1002)
if ($frame -ne [IntPtr]::Zero) {
    [void][U2]::PostMessageW($frame, 0x0111, [IntPtr]1002, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 900
    $set = [U2]::FindWindow("MKStat_Settings", [NullString]::Value)
    Screen-Shot $set "settings"
    if ($set -ne [IntPtr]::Zero) {
        [void][U2]::PostMessageW($set, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) # WM_CLOSE
        Start-Sleep -Milliseconds 400
    }
}

# 日历
if ($main -ne [IntPtr]::Zero) {
    [void][U2]::PostMessageW($main, 0x0202, [IntPtr]::Zero, [IntPtr](60 -bor (55 -shl 16)))
    Start-Sleep -Milliseconds 800
    $cal = [U2]::FindWindow("MKStat_Calendar", [NullString]::Value)
    Screen-Shot $cal "calendar"
}
