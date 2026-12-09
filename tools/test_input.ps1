# 输入采集自测：用 SendInput 模拟真实鼠标输入（我们的钩子不过滤注入的鼠标事件）
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public class M {
  [StructLayout(LayoutKind.Sequential)] public struct MOUSEINPUT {
    public int dx; public int dy; public uint mouseData; public uint dwFlags; public uint time; public IntPtr dwExtraInfo;
  }
  [StructLayout(LayoutKind.Sequential)] public struct INPUT {
    public uint type; public MOUSEINPUT mi;
  }
  [DllImport("user32.dll")] public static extern uint SendInput(uint n, INPUT[] p, int cb);
  [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
  public const uint MOVE = 0x0001, LDOWN = 0x0002, LUP = 0x0004, RDOWN = 0x0008, RUP = 0x0010;
  public const uint MDOWN = 0x0020, MUP = 0x0040, WHEEL = 0x0800, ABSOLUTE = 0x8000;

  public static void MoveAbs(int x, int y) {
    int sw = GetSystemMetrics(0), sh = GetSystemMetrics(1);
    INPUT[] inp = new INPUT[1];
    inp[0].type = 0;
    inp[0].mi.dx = (int)(x * 65535.0 / (sw - 1));
    inp[0].mi.dy = (int)(y * 65535.0 / (sh - 1));
    inp[0].mi.dwFlags = MOVE | ABSOLUTE;
    SendInput(1, inp, Marshal.SizeOf(typeof(INPUT)));
  }
  public static void Button(uint downFlag, uint upFlag) {
    INPUT[] inp = new INPUT[2];
    inp[0].type = 0; inp[0].mi.dwFlags = downFlag;
    inp[1].type = 0; inp[1].mi.dwFlags = upFlag;
    SendInput(2, inp, Marshal.SizeOf(typeof(INPUT)));
  }
  public static void Wheel(int delta, bool horizontal) {
    INPUT[] inp = new INPUT[1];
    inp[0].type = 0;
    inp[0].mi.dwFlags = WHEEL;
    inp[0].mi.mouseData = (uint)delta;
    SendInput(1, inp, Marshal.SizeOf(typeof(INPUT)));
  }
}
"@
# 画一个 100 步的小方框（每步 40 像素）
$cx = 1200; $cy = 700
for ($i = 0; $i -lt 25; $i++) { [M]::MoveAbs($cx + $i * 40, $cy); Start-Sleep -Milliseconds 8 }
for ($i = 0; $i -lt 25; $i++) { [M]::MoveAbs($cx + 1000, $cy + $i * 40); Start-Sleep -Milliseconds 8 }
for ($i = 0; $i -lt 25; $i++) { [M]::MoveAbs($cx + 1000 - $i * 40, $cy + 1000); Start-Sleep -Milliseconds 8 }
for ($i = 0; $i -lt 25; $i++) { [M]::MoveAbs($cx, $cy + 1000 - $i * 40); Start-Sleep -Milliseconds 8 }
# 按键
for ($i = 0; $i -lt 20; $i++) { [M]::Button([M]::LDOWN, [M]::LUP); Start-Sleep -Milliseconds 10 }
for ($i = 0; $i -lt 5; $i++)  { [M]::Button([M]::RDOWN, [M]::RUP); Start-Sleep -Milliseconds 10 }
for ($i = 0; $i -lt 2; $i++)  { [M]::Button([M]::MDOWN, [M]::MUP); Start-Sleep -Milliseconds 10 }
for ($i = 0; $i -lt 5; $i++)  { [M]::Wheel(120, $false); Start-Sleep -Milliseconds 10 }
for ($i = 0; $i -lt 3; $i++)  { [M]::Wheel(-120, $false); Start-Sleep -Milliseconds 10 }
Write-Host "input sent"
