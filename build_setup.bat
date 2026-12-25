@echo off
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VCVARS="

if not defined VSCMD_VER (
    if exist "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" (
        set "VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
    ) else if exist "%VSWHERE%" (
        for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
            if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
        )
    )
    if "%VCVARS%"=="" (
        echo ERROR: Could not locate vcvars64.bat
        exit /b 1
    )
    call "%VCVARS%" > nul
)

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
