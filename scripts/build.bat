@echo off
setlocal

set "SCRIPT_DIR=%~dp0"
for %%I in ("%SCRIPT_DIR%..") do set "ROOT=%%~fI"

set "CFG=%~1"
if "%CFG%"=="" set "CFG=Release"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VS_PATH="
if exist "%VSWHERE%" (
    for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        set "VS_PATH=%%I"
    )
)

if not defined VS_PATH (
    echo [ERROR] Could not locate a Visual Studio installation with C++ x86/x64 tools.
    exit /b 1
)

call "%VS_PATH%\VC\Auxiliary\Build\vcvarsall.bat" x86
if errorlevel 1 (
    echo [ERROR] Failed to initialize vcvarsall x86 from "%VS_PATH%"
    exit /b 1
)

echo === Configuring CMake (Win32 x86, %CFG%) ===
cmake -S "%ROOT%" -B "%ROOT%\build" -A Win32
if errorlevel 1 (
    echo [ERROR] CMake configure x86 failed
    exit /b 1
)

echo === Building d3d9.dll (Win32 x86, %CFG%) ===
cmake --build "%ROOT%\build" --config %CFG% --parallel
if errorlevel 1 (
    echo [ERROR] Build x86 failed
    exit /b 1
)

echo === Configuring CMake (x64 Host, %CFG%) ===
cmake -S "%ROOT%" -B "%ROOT%\build64" -A x64
if errorlevel 1 (
    echo [ERROR] CMake configure x64 failed
    exit /b 1
)

echo === Building sw_dx12_host64.exe (x64, %CFG%) ===
cmake --build "%ROOT%\build64" --config %CFG% --parallel
if errorlevel 1 (
    echo [ERROR] Build x64 failed
    exit /b 1
)

echo === Build succeeded: "%ROOT%\build\d3d9.dll" and "%ROOT%\build64\sw_dx12_host64.exe" ===
exit /b 0
