# 精确输入自测（增量对比）：水平移动 10 次 × 100px = 1000px，滚轮下 3 格
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public class InpTest {
  [StructLayout(LayoutKind.Sequential)] public struct MOUSEINPUT {
    public int dx; public int dy; public uint mouseData; public uint dwFlags; public uint time; public IntPtr dwExtraInfo;
  }
  [StructLayout(LayoutKind.Sequential)] public struct INPUT { public uint type; public MOUSEINPUT mi; }
  [DllImport("user32.dll")] public static extern uint SendInput(uint n, INPUT[] p, int cb);
  [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
  public const uint MOVE = 0x0001, ABSOLUTE = 0x8000, FLAG_WHEEL = 0x0800;

  public static void MoveAbs(int x, int y) {
    int sw = GetSystemMetrics(0), sh = GetSystemMetrics(1);
    INPUT[] inp = new INPUT[1];
    inp[0].type = 0;
    inp[0].mi.dx = (int)(x * 65535.0 / (sw - 1));
    inp[0].mi.dy = (int)(y * 65535.0 / (sh - 1));
    inp[0].mi.dwFlags = MOVE | ABSOLUTE;
    SendInput(1, inp, Marshal.SizeOf(typeof(INPUT)));
  }
  public static void Scroll(int delta) {
    INPUT[] inp = new INPUT[1];
    inp[0].type = 0;
    inp[0].mi.dwFlags = FLAG_WHEEL;
    inp[0].mi.mouseData = unchecked((uint)delta);
    SendInput(1, inp, Marshal.SizeOf(typeof(INPUT)));
  }
}
"@
Write-Host "before:"
& "D:\anaconda3\python.exe" D:\KMCounter\tools\read_day.py D:\KMCounter\dist\data

$baseX = 400; $baseY = 600

for ($i = 0; $i -le 10; $i++) {
    [InpTest]::MoveAbs($baseX + $i * 100, $baseY)
    Start-Sleep -Milliseconds 25
}
for ($i = 0; $i -lt 3; $i++) {
    [InpTest]::Scroll(-120)
    Start-Sleep -Milliseconds 30
}
Write-Host "sent 1000px + 3 wheel-down"
Start-Sleep -Seconds 18
Write-Host "after:"
& "D:\anaconda3\python.exe" D:\KMCounter\tools\read_day.py D:\KMCounter\dist\data
