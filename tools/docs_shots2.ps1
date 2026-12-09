param(
    [string]$Exe = "D:\KMCounter\build\demo2\MouseKeyboard-Stattrack-dev.exe",
    [string]$OutDir = "D:\KMCounter\docs\screens2"
)
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public class DS {
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string n);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint f);
  public struct RECT { public int Left, Top, Right, Bottom; }
}
"@
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

function Shot([IntPtr]$h, [string]$name) {
    if ($h -eq [IntPtr]::Zero) { Write-Host "no window: $name"; return }
    $r = New-Object DS+RECT
    [void][DS]::GetWindowRect($h, [ref]$r)
    $w = $r.Right - $r.Left; $ht = $r.Bottom - $r.Top
    $bmp = New-Object System.Drawing.Bitmap($w, $ht)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $g.GetHdc()
    [void][DS]::PrintWindow($h, $hdc, 2)
    $g.ReleaseHdc($hdc); $g.Dispose()
    $bmp.Save((Join-Path $OutDir "$name.png"), [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    Write-Host "saved $name ($w x $ht)"
}

function Click([IntPtr]$h, [int]$x, [int]$y) {
    [void][DS]::PostMessageW($h, 0x0202, [IntPtr]::Zero, [IntPtr]($x -bor ($y -shl 16)))
}

Get-Process -Name "MouseKeyboard-Stattrack-dev" -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 500
Start-Process -FilePath $Exe -WorkingDirectory (Split-Path $Exe) | Out-Null
Start-Sleep -Seconds 2

# 首次运行弹窗
$fr = [DS]::FindWindow("MKStat_FirstRun", [NullString]::Value)
Shot $fr "firstrun"
if ($fr -ne [IntPtr]::Zero) { [void][DS]::PostMessageW($fr, 0x0100, [IntPtr]27, [IntPtr]::Zero) }
Start-Sleep -Milliseconds 600

$main = [DS]::FindWindow("MKStat_MainWnd", [NullString]::Value)
Shot $main "main"

# 日历
Click $main 60 55
Start-Sleep -Milliseconds 800
$cal = [DS]::FindWindow("MKStat_Calendar", [NullString]::Value)
Shot $cal "calendar-day"

Click $cal 120 35
Start-Sleep -Milliseconds 600
Shot $cal "calendar-yearlist"

Click $cal 100 190
Start-Sleep -Milliseconds 600
Shot $cal "calendar-month"

[void][DS]::PostMessageW($cal, 0x0100, [IntPtr]27, [IntPtr]::Zero)
Start-Sleep -Milliseconds 500

# 设置 + 设备列表
$frame = [DS]::FindWindow("MKStat_FrameWnd", [NullString]::Value)
[void][DS]::PostMessageW($frame, 0x0111, [IntPtr]1002, [IntPtr]::Zero)
Start-Sleep -Milliseconds 1200
$set = [DS]::FindWindow("MKStat_Settings", [NullString]::Value)
Shot $set "settings"

Click $set 300 403
Start-Sleep -Milliseconds 900
$pick = [DS]::FindWindow("MKStat_DevicePick", [NullString]::Value)
Shot $pick "device-picker"
if ($pick -ne [IntPtr]::Zero) { [void][DS]::PostMessageW($pick, 0x0100, [IntPtr]27, [IntPtr]::Zero) }
Start-Sleep -Milliseconds 400
if ($set -ne [IntPtr]::Zero) { [void][DS]::PostMessageW($set, 0x0100, [IntPtr]27, [IntPtr]::Zero) }
Start-Sleep -Milliseconds 400

Get-Process -Name "MouseKeyboard-Stattrack-dev" -ErrorAction SilentlyContinue | Stop-Process -Force
Write-Host "done"
