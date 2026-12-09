param(
    [string]$Exe = "D:\KMCounter\dist\MouseKeyboard-Stattrack-dev.exe",
    [string]$OutDir = "D:\KMCounter\build\shots",
    [switch]$NoStart
)
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public class W {
  [DllImport("user32.dll")] public static extern IntPtr FindWindowW(string cls, string name);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string name);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  public struct RECT { public int Left, Top, Right, Bottom; }
}
"@

if (-not $NoStart) {
    Get-Process -Name "MouseKeyboard-Stattrack-dev" -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 300
    Start-Process -FilePath $Exe | Out-Null
    Start-Sleep -Seconds 2
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

function Save-Shot([IntPtr]$h, [string]$name) {
    if ($h -eq [IntPtr]::Zero) { Write-Host "window not found: $name"; return }
    $r = New-Object W+RECT
    [void][W]::GetWindowRect($h, [ref]$r)
    $w = $r.Right - $r.Left; $ht = $r.Bottom - $r.Top
    if ($w -le 0 -or $ht -le 0) { Write-Host "bad rect $name"; return }
    $bmp = New-Object System.Drawing.Bitmap($w, $ht)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $g.GetHdc()
    [void][W]::PrintWindow($h, $hdc, 2)
    $g.ReleaseHdc($hdc)
    $g.Dispose()
    $path = Join-Path $OutDir "$name.png"
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    Write-Host "saved $path ($w x $ht)"
    return $path
}

$main = [W]::FindWindow("MKStat_MainWnd", [NullString]::Value)
Save-Shot $main "main"

# 打开日历：点击左上角日期区（客户区坐标约 120,50）
if ($main -ne [IntPtr]::Zero) {
    $lp = [IntPtr](60 -bor (55 -shl 16))
    [void][W]::PostMessageW($main, 0x0202, [IntPtr]::Zero, $lp)  # WM_LBUTTONUP
    Start-Sleep -Milliseconds 700
    $cal = [W]::FindWindow("MKStat_Calendar", [NullString]::Value)
    Save-Shot $cal "calendar-day"
    if ($cal -ne [IntPtr]::Zero) {
        # 点中字体月日 -> 年视图（坐标约 120,60）
        [void][W]::PostMessageW($cal, 0x0202, [IntPtr]::Zero, [IntPtr](150 -bor (70 -shl 16)))
        Start-Sleep -Milliseconds 500
        Save-Shot $cal "calendar-year"
        # 再点小字体年 -> 年列表（坐标约 120,25）
        [void][W]::PostMessageW($cal, 0x0202, [IntPtr]::Zero, [IntPtr](150 -bor (30 -shl 16)))
        Start-Sleep -Milliseconds 500
        Save-Shot $cal "calendar-yearlist"
        [void][W]::PostMessageW($cal, 0x0100, [IntPtr]27, [IntPtr]::Zero) # ESC
        Start-Sleep -Milliseconds 300
    }
}

# 翻页到“昨天”
if ($main -ne [IntPtr]::Zero) {
    [void][W]::PostMessageW($main, 0x0100, [IntPtr]39, [IntPtr]::Zero)   # VK_RIGHT
    Start-Sleep -Milliseconds 300
    [void][W]::PostMessageW($main, 0x0100, [IntPtr]39, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 400
    Save-Shot $main "main-paged"
}
