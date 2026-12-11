@echo off
setlocal

set "VERSION=%~1"
if "%VERSION%"=="" set "VERSION=v1.0.0"

set "SCRIPT_DIR=%~dp0"
for %%I in ("%SCRIPT_DIR%..") do set "ROOT=%%~fI"

set "DLL32=%ROOT%\build\d3d9.dll"
set "HOST64=%ROOT%\build64\sw_dx12_host64.exe"
set "SHADER_MAIN=%ROOT%\shaders\ffp_uber.hlsl"
set "SHADER_POST=%ROOT%\shaders\post_hdr_bloom.hlsl"
set "INI_FILE=%ROOT%\sw_dx11.ini"
set "README_FILE=%ROOT%\README.md"

if not exist "%DLL32%" (
    echo [ERROR] Built 32-bit DLL not found at "%DLL32%". Run scripts\build.bat first.
    exit /b 1
)
if not exist "%HOST64%" (
    echo [ERROR] Built 64-bit host not found at "%HOST64%". Run scripts\build.bat first.
    exit /b 1
)
if not exist "%SHADER_MAIN%" (
    echo [ERROR] Missing shader: "%SHADER_MAIN%"
    exit /b 1
)
if not exist "%SHADER_POST%" (
    echo [ERROR] Missing shader: "%SHADER_POST%"
    exit /b 1
)
if not exist "%INI_FILE%" (
    echo [ERROR] Missing config: "%INI_FILE%"
    exit /b 1
)
if not exist "%README_FILE%" (
    echo [ERROR] Missing README: "%README_FILE%"
    exit /b 1
)

set "DXC86_BIN_DIR="
for /f "delims=" %%D in ('dir /b /ad /on "C:\Program Files (x86)\Windows Kits\10\bin\10.*" 2^>nul') do (
    if exist "C:\Program Files (x86)\Windows Kits\10\bin\%%D\x86\dxcompiler.dll" (
        set "DXC86_BIN_DIR=C:\Program Files (x86)\Windows Kits\10\bin\%%D\x86"
    )
)
if not defined DXC86_BIN_DIR (
    echo [ERROR] x86 dxcompiler.dll not found under Windows Kits 10 bin\10.*\x86
    exit /b 1
)
if not exist "%DXC86_BIN_DIR%\dxil.dll" (
    echo [ERROR] x86 dxil.dll not found in "%DXC86_BIN_DIR%"
    exit /b 1
)

set "DXC64_BIN_DIR="
for /f "delims=" %%D in ('dir /b /ad /on "C:\Program Files (x86)\Windows Kits\10\bin\10.*" 2^>nul') do (
    if exist "C:\Program Files (x86)\Windows Kits\10\bin\%%D\x64\dxcompiler.dll" (
        set "DXC64_BIN_DIR=C:\Program Files (x86)\Windows Kits\10\bin\%%D\x64"
    )
)
if not defined DXC64_BIN_DIR (
    echo [ERROR] x64 dxcompiler.dll not found under Windows Kits 10 bin\10.*\x64
    exit /b 1
)
if not exist "%DXC64_BIN_DIR%\dxil.dll" (
    echo [ERROR] x64 dxil.dll not found in "%DXC64_BIN_DIR%"
    exit /b 1
)

set "DIST_DIR=%ROOT%\dist"
set "STAGE_DIR=%DIST_DIR%\staging"
set "ZIP_PATH=%DIST_DIR%\StarWolvesDX12_DXR_%VERSION%.zip"

if exist "%STAGE_DIR%" rmdir /S /Q "%STAGE_DIR%"
if exist "%ZIP_PATH%" del /F /Q "%ZIP_PATH%"

mkdir "%STAGE_DIR%"
mkdir "%STAGE_DIR%\shaders"
mkdir "%STAGE_DIR%\dx12_host64"

copy /Y "%DLL32%"       "%STAGE_DIR%\d3d9.dll" >nul || exit /b 1
copy /Y "%INI_FILE%"    "%STAGE_DIR%\sw_dx11.ini" >nul || exit /b 1
copy /Y "%README_FILE%" "%STAGE_DIR%\README.md" >nul || exit /b 1

copy /Y "%DXC86_BIN_DIR%\dxcompiler.dll" "%STAGE_DIR%\dxcompiler.dll" >nul || exit /b 1
copy /Y "%DXC86_BIN_DIR%\dxil.dll"       "%STAGE_DIR%\dxil.dll" >nul || exit /b 1

copy /Y "%SHADER_MAIN%" "%STAGE_DIR%\shaders\ffp_uber.hlsl" >nul || exit /b 1
copy /Y "%SHADER_POST%" "%STAGE_DIR%\shaders\post_hdr_bloom.hlsl" >nul || exit /b 1

copy /Y "%HOST64%"                        "%STAGE_DIR%\dx12_host64\sw_dx12_host64.exe" >nul || exit /b 1
copy /Y "%DXC64_BIN_DIR%\dxcompiler.dll"  "%STAGE_DIR%\dx12_host64\dxcompiler.dll" >nul || exit /b 1
copy /Y "%DXC64_BIN_DIR%\dxil.dll"        "%STAGE_DIR%\dx12_host64\dxil.dll" >nul || exit /b 1

<nul set /p="%VERSION%">"%STAGE_DIR%\sw_dx12_version.txt" || exit /b 1

powershell -NoProfile -Command "Compress-Archive -Path '%STAGE_DIR%\*' -DestinationPath '%ZIP_PATH%' -Force"
if errorlevel 1 (
    echo [ERROR] Failed to create release zip at "%ZIP_PATH%"
    exit /b 1
)

rmdir /S /Q "%STAGE_DIR%"

echo === Release package created: "%ZIP_PATH%" ===
certutil -hashfile "%ZIP_PATH%" SHA256
exit /b 0
