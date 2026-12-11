@echo off
rem ?? res\app.ico?? appicon ??????????????????????
call "D:\Microsoft Visual Studio\2022\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
    echo ??? vcvars64.bat???? Visual Studio ? C++ ???????
    exit /b 1
)
cd /d "%~dp0.."
if not exist build mkdir build
cl /nologo /std:c++20 /EHsc /O2 /utf-8 /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 /I src /I res /Fo:build\ tools\make_ico.cpp src\ui\appicon.cpp src\ui\theme.cpp src\core\util.cpp src\core\config.cpp src\store\store.cpp /Fe:build\make_ico.exe /link user32.lib gdi32.lib advapi32.lib shell32.lib ole32.lib
if errorlevel 1 exit /b 2
build\make_ico.exe
