@echo off
setlocal

set "SCRIPT_DIR=%~dp0"
for %%I in ("%SCRIPT_DIR%..") do set "ROOT=%%~fI"

set "CFG=%~1"
if "%CFG%"=="" set "CFG=Release"

call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars32.bat"
if errorlevel 1 (
    echo [ERROR] Failed to initialize vcvars32.bat
    exit /b 1
)

echo === Configuring CMake (Win32 x86, %CFG%) ===
cmake -S "%ROOT%" -B "%ROOT%\build" -G "Visual Studio 18 2026" -A Win32
if errorlevel 1 (
    echo [ERROR] CMake configure failed
    exit /b 1
)

echo === Building StarWolvesDX11 (%CFG%) ===
cmake --build "%ROOT%\build" --config %CFG% --parallel
if errorlevel 1 (
    echo [ERROR] Build failed
    exit /b 1
)

echo === Build succeeded: %ROOT%\build\d3d9.dll ===
exit /b 0
