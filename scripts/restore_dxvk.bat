@echo off
setlocal

set "SCRIPT_DIR=%~dp0"
call "%SCRIPT_DIR%_find_game.bat" "%~1"
if errorlevel 1 exit /b 1

set "BACKUP_DIR=%GAME_DIR%\backup_dxvk"

if not exist "%BACKUP_DIR%" (
    echo [ERROR] Backup directory not found: "%BACKUP_DIR%"
    exit /b 1
)

if exist "%GAME_DIR%\d3d9.dll" del /F /Q "%GAME_DIR%\d3d9.dll"

if exist "%BACKUP_DIR%\d3d9.dll" (
    copy /Y "%BACKUP_DIR%\d3d9.dll" "%GAME_DIR%\d3d9.dll" >nul
    echo   Restored d3d9.dll from backup_dxvk\
)
if exist "%BACKUP_DIR%\dxgi.dll" (
    copy /Y "%BACKUP_DIR%\dxgi.dll" "%GAME_DIR%\dxgi.dll" >nul
    echo   Restored dxgi.dll from backup_dxvk\
)

echo === DXVK restored cleanly ===
exit /b 0
