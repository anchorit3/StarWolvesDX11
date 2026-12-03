@echo off
setlocal

set "SCRIPT_DIR=%~dp0"
for %%I in ("%SCRIPT_DIR%..") do set "ROOT=%%~fI"

call "%SCRIPT_DIR%_find_game.bat" "%~1"
if errorlevel 1 exit /b 1

set "BACKUP_DIR=%GAME_DIR%\backup_dxvk"
set "DLL_SRC=%ROOT%\build\d3d9.dll"

if not exist "%DLL_SRC%" (
    echo [ERROR] Built DLL not found at "%DLL_SRC%". Run scripts\build.bat first.
    exit /b 1
)

if not exist "%GAME_DIR%" (
    echo [ERROR] Game directory not found: "%GAME_DIR%"
    exit /b 1
)

if not exist "%BACKUP_DIR%" (
    echo === Creating DXVK backup at "%BACKUP_DIR%" ===
    mkdir "%BACKUP_DIR%"
    if exist "%GAME_DIR%\d3d9.dll" (
        move /Y "%GAME_DIR%\d3d9.dll" "%BACKUP_DIR%\d3d9.dll" >nul
        echo   Moved original d3d9.dll to backup_dxvk\
    )
    if exist "%GAME_DIR%\dxgi.dll" (
        move /Y "%GAME_DIR%\dxgi.dll" "%BACKUP_DIR%\dxgi.dll" >nul
        echo   Moved original dxgi.dll to backup_dxvk\
    )
) else (
    echo === Existing backup_dxvk\ preserved ===
    if exist "%GAME_DIR%\dxgi.dll" (
        if not exist "%BACKUP_DIR%\dxgi.dll" (
            move /Y "%GAME_DIR%\dxgi.dll" "%BACKUP_DIR%\dxgi.dll" >nul
        ) else (
            del /F /Q "%GAME_DIR%\dxgi.dll" >nul
        )
        echo   Removed stray dxgi.dll from game root
    )
)

copy /Y "%DLL_SRC%" "%GAME_DIR%\d3d9.dll" >nul
if errorlevel 1 (
    echo [ERROR] Failed to copy d3d9.dll to game directory
    exit /b 1
)

if not exist "%GAME_DIR%\shaders" mkdir "%GAME_DIR%\shaders"
copy /Y "%ROOT%\shaders\ffp_uber.hlsl" "%GAME_DIR%\shaders\ffp_uber.hlsl" >nul
if errorlevel 1 (
    echo [ERROR] Failed to copy ffp_uber.hlsl
    exit /b 1
)
copy /Y "%ROOT%\shaders\post_hdr_bloom.hlsl" "%GAME_DIR%\shaders\post_hdr_bloom.hlsl" >nul
if errorlevel 1 (
    echo [ERROR] Failed to copy post_hdr_bloom.hlsl
    exit /b 1
)

if not exist "%GAME_DIR%\sw_dx11.ini" (
    copy /Y "%ROOT%\sw_dx11.ini" "%GAME_DIR%\sw_dx11.ini" >nul
    echo   Installed default sw_dx11.ini
) else (
    echo   Preserved existing sw_dx11.ini
)

set "DXC_BIN_DIR="
for /f "delims=" %%D in ('dir /b /ad /on "C:\Program Files (x86)\Windows Kits\10\bin\10.*" 2^>nul') do (
    if exist "C:\Program Files (x86)\Windows Kits\10\bin\%%D\x86\dxcompiler.dll" (
        set "DXC_BIN_DIR=C:\Program Files (x86)\Windows Kits\10\bin\%%D\x86"
    )
)
if defined DXC_BIN_DIR (
    copy /Y "%DXC_BIN_DIR%\dxcompiler.dll" "%GAME_DIR%\dxcompiler.dll" >nul
    if exist "%DXC_BIN_DIR%\dxil.dll" copy /Y "%DXC_BIN_DIR%\dxil.dll" "%GAME_DIR%\dxil.dll" >nul
    echo   Copied x86 DXC SM 6.5 runtime from "%DXC_BIN_DIR%"
) else (
    echo   [INFO] x86 dxcompiler.dll not found in Windows Kits; DX12 will use D3DCompile SM 5.0 fallback
)

set "HOST64_SRC=%ROOT%\build64\sw_dx12_host64.exe"
if not exist "%HOST64_SRC%" (
    echo   [INFO] sw_dx12_host64.exe not built yet; run scripts\build.bat
    goto :deploy_done
)

if not exist "%GAME_DIR%\dx12_host64" mkdir "%GAME_DIR%\dx12_host64"
copy /Y "%HOST64_SRC%" "%GAME_DIR%\dx12_host64\sw_dx12_host64.exe" >nul
if errorlevel 1 (
    echo [ERROR] Failed to copy sw_dx12_host64.exe
    exit /b 1
)

set "DXC64_BIN_DIR="
for /f "delims=" %%D in ('dir /b /ad /on "C:\Program Files (x86)\Windows Kits\10\bin\10.*" 2^>nul') do (
    if exist "C:\Program Files (x86)\Windows Kits\10\bin\%%D\x64\dxcompiler.dll" (
        set "DXC64_BIN_DIR=C:\Program Files (x86)\Windows Kits\10\bin\%%D\x64"
    )
)
if defined DXC64_BIN_DIR (
    copy /Y "%DXC64_BIN_DIR%\dxcompiler.dll" "%GAME_DIR%\dx12_host64\dxcompiler.dll" >nul
    if exist "%DXC64_BIN_DIR%\dxil.dll" copy /Y "%DXC64_BIN_DIR%\dxil.dll" "%GAME_DIR%\dx12_host64\dxil.dll" >nul
    echo   Copied 64-bit DX12/DXR host + x64 DXC SM 6.5 runtime to dx12_host64\
) else (
    echo   Copied 64-bit DX12/DXR host to dx12_host64\ - x64 DXC not found, using D3DCompile fallback
)

:deploy_done
echo === Deploy complete: "%GAME_DIR%\d3d9.dll" ===
exit /b 0
