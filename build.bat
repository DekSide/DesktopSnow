@echo off
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VCVARS="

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

if not defined VSCMD_VER (
    call "%VCVARS%" > nul
)

if not exist build mkdir build

del /q build\DesktopSnow.old*.exe >nul 2>nul
if exist build\DesktopSnow.exe (
    del /q build\DesktopSnow.exe >nul 2>nul
    if exist build\DesktopSnow.exe (
        ren build\DesktopSnow.exe "DesktopSnow.old.%RANDOM%.exe" >nul 2>nul
    )
)

rc /nologo /fo build\app.res src\app.rc
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /utf-8 /O2 /Os /GL /MT /EHsc- /GR- /W4 /WX- /DUNICODE /D_UNICODE /DNDEBUG ^
    src\main.cpp src\window_tracker.cpp src\snow_sim.cpp src\renderer.cpp ^
    src\audio_monitor.cpp src\audio_eq.cpp src\hw_monitor.cpp src\net_json.cpp ^
    src\media_session.cpp src\weather_service.cpp src\t9_engine.cpp src\global_t9.cpp src\device_battery.cpp ^
    src\settings_wnd.cpp src\chibi_engine.cpp src\dynamic_island.cpp src\win_theme.cpp src\desktop_widgets.cpp build\app.res ^
    /Fe:build\DesktopSnow.exe /Fo:build\ ^
    /link /LTCG /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF /INCREMENTAL:NO ^
    user32.lib gdi32.lib shell32.lib dwmapi.lib advapi32.lib ole32.lib oleaut32.lib winhttp.lib runtimeobject.lib shcore.lib windowscodecs.lib setupapi.lib comdlg32.lib

if errorlevel 1 exit /b 1

echo.
echo Build succeeded: build\DesktopSnow.exe
for %%F in (build\DesktopSnow.exe) do echo Binary size: %%~zF bytes
