param(
    [string]$Exe = "D:\KMCounter\build\demo\MouseKeyboard-Stattrack-dev.exe",
    [string]$OutDir = "D:\KMCounter\docs\screens"
)
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public class D {
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string n);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint f);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  public struct RECT { public int Left, Top, Right, Bottom; }
}
"@
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

function Shot([IntPtr]$h, [string]$name) {
    if ($h -eq [IntPtr]::Zero) { Write-Host "no window: $name"; return }
    $r = New-Object D+RECT
    [void][D]::GetWindowRect($h, [ref]$r)
    $w = $r.Right - $r.Left; $ht = $r.Bottom - $r.Top
    $bmp = New-Object System.Drawing.Bitmap($w, $ht)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $g.GetHdc()
    [void][D]::PrintWindow($h, $hdc, 2)
    $g.ReleaseHdc($hdc); $g.Dispose()
    $bmp.Save((Join-Path $OutDir "$name.png"), [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    Write-Host "saved $name ($w x $ht)"
}

function Click([IntPtr]$h, [int]$x, [int]$y) {
    [void][D]::PostMessageW($h, 0x0202, [IntPtr]::Zero, [IntPtr]($x -bor ($y -shl 16)))
}

Get-Process -Name "MouseKeyboard-Stattrack-dev" -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 400
Start-Process -FilePath $Exe -WorkingDirectory (Split-Path $Exe) | Out-Null
Start-Sleep -Seconds 2

$main = [D]::FindWindow("MKStat_MainWnd", [NullString]::Value)
Shot $main "main"

# 打开日历（点左上角日期）
Click $main 60 50
Start-Sleep -Milliseconds 800
$cal = [D]::FindWindow("MKStat_Calendar", [NullString]::Value)
Shot $cal "calendar-day"

# 点小标题 -> 年历
Click $cal 120 35
Start-Sleep -Milliseconds 600
Shot $cal "calendar-yearlist"

# 点 2026 行 -> 月历
Click $cal 100 190
Start-Sleep -Milliseconds 600
Shot $cal "calendar-month"

# 点 10 月 -> 回到日视图
Click $cal 300 595
Start-Sleep -Milliseconds 600
Shot $cal "calendar-day2"

# 关闭日历
[void][D]::PostMessageW($cal, 0x0100, [IntPtr]27, [IntPtr]::Zero)
Start-Sleep -Milliseconds 400

# 设置窗口
$frame = [D]::FindWindow("MKStat_FrameWnd", [NullString]::Value)
[void][D]::PostMessageW($frame, 0x0111, [IntPtr]1002, [IntPtr]::Zero)
Start-Sleep -Milliseconds 1200
$set = [D]::FindWindow("MKStat_Settings", [NullString]::Value)
Shot $set "settings"
if ($set -ne [IntPtr]::Zero) { [void][D]::PostMessageW($set, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) }
Start-Sleep -Milliseconds 500
Get-Process -Name "MouseKeyboard-Stattrack-dev" -ErrorAction SilentlyContinue | Stop-Process -Force
Write-Host "done"
