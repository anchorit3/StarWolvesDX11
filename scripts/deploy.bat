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

echo === Deploy complete: "%GAME_DIR%\d3d9.dll" ===
exit /b 0
