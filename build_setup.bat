@echo off
setlocal
set "VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
    echo ERROR: Could not locate vcvars64.bat
    exit /b 1
)
if not defined VSCMD_VER call "%VCVARS%" > nul

if not exist build\DesktopSnow.exe (
    echo ERROR: build\DesktopSnow.exe not found. Run build.bat first.
    exit /b 1
)

rc /nologo /fo build\setup.res setup\setup.rc
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /utf-8 /O2 /Os /MT /EHsc- /GR- /W4 /WX- /DUNICODE /D_UNICODE /DNDEBUG ^
    setup\setup.cpp build\setup.res ^
    /Fe:DesktopSnow-Setup.exe /Fo:build\ ^
    /link /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF /INCREMENTAL:NO ^
    user32.lib gdi32.lib shell32.lib ole32.lib advapi32.lib dwmapi.lib
if errorlevel 1 exit /b 1

echo.
echo Installer built: DesktopSnow-Setup.exe
for %%F in (DesktopSnow-Setup.exe) do echo Installer size: %%~zF bytes
