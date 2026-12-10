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

Get-Process -Name "MouseKeyboard-Stattrack-dev" -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 500
Start-Process -FilePath $Exe -WorkingDirectory (Split-Path $Exe) | Out-Null
Start-Sleep -Seconds 2

# 首次运行弹窗
$fr = [DS]::FindWindow("MKStat_FirstRun", [NullString]::Value)
if ($fr -ne [IntPtr]::Zero) {
    [void][DS]::PostMessageW($fr, 0x0100, [IntPtr]27, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 600
}

$main = [DS]::FindWindow("MKStat_MainWnd", [NullString]::Value)
Shot $main "main"

Get-Process -Name "MouseKeyboard-Stattrack-dev" -ErrorAction SilentlyContinue | Stop-Process -Force
Write-Host "done"
