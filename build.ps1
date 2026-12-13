# MouseKeyboard-Stattrack 构建脚本
#   .\build.ps1           发布版（requireAdministrator 清单）
#   .\build.ps1 -Dev      开发版（asInvoker 清单，方便直接运行调试）
#   .\build.ps1 -Clean    先清空 build 目录
param(
    [switch]$Dev,
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$vcvars = "D:\Microsoft Visual Studio\2022\VC\Auxiliary\Build\vcvars64.bat"

if (-not (Test-Path $vcvars)) {
    $vs = "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vs) {
        $inst = & $vs -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($inst) { $vcvars = Join-Path $inst "VC\Auxiliary\Build\vcvars64.bat" }
    }
}
if (-not (Test-Path $vcvars)) { throw "找不到 vcvars64.bat，请安装 Visual Studio 的 C++ 桌面开发组件。" }

$obj = Join-Path $root "build"
$dist = Join-Path $root "dist"
if ($Clean -and (Test-Path $obj)) { Remove-Item $obj -Recurse -Force }
New-Item -ItemType Directory -Force -Path $obj, $dist | Out-Null

$name = if ($Dev) { "MouseKeyboard-Stattrack-dev" } else { "MouseKeyboard-Stattrack" }
$exe = Join-Path $dist "$name.exe"
$def = if ($Dev) { "/DDEVBUILD" } else { "" }

$bat = Join-Path $obj "build.bat"
# 递归收集 src 下所有 .cpp（按职责分了子目录）
$sources = (Get-ChildItem -Path (Join-Path $root "src") -Recurse -Filter *.cpp |
            Sort-Object FullName |
            ForEach-Object { '"' + $_.FullName + '"' }) -join ' '

$lines = @(
    "@echo off",
    "call `"$vcvars`" >nul 2>&1",
    "if errorlevel 1 exit /b 1",
    "cd /d `"$root`"",
    "rc /nologo /I res $def /fo `"$obj\app.res`" res\app.rc",
    "if errorlevel 1 exit /b 2",
    ("cl /nologo /std:c++20 /EHsc /O2 /Oi /GS /W3 /utf-8 /permissive- /DUNICODE /D_UNICODE " +
     "/D_WIN32_WINNT=0x0A00 /I res /I src /Fo:`"$obj\\`" /Fd:`"$obj\\vc.pdb`" " +
     "$sources $def `"$obj\app.res`" /Fe:`"$exe`" /link /SUBSYSTEM:WINDOWS " +
     "user32.lib gdi32.lib shell32.lib advapi32.lib comctl32.lib ole32.lib oleaut32.lib dwmapi.lib taskschd.lib hid.lib msimg32.lib"),
    "if errorlevel 1 exit /b 3",
    "exit /b 0"
)
Set-Content -Path $bat -Value $lines -Encoding OEM

& cmd /c "`"$bat`""
$code = $LASTEXITCODE
if ($code -ne 0) {
    Write-Host "构建失败，退出码 $code" -ForegroundColor Red
    exit $code
}
Write-Host "构建成功：$exe" -ForegroundColor Green
Get-Item $exe | Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
