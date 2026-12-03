@echo off
REM Helper script to resolve GAME_DIR without setlocal so the caller receives %GAME_DIR%.

set "GAME_DIR="

REM 1. Explicit CLI argument
if not "%~1"=="" (
    set "GAME_DIR=%~1"
    goto :validate
)

REM 2. Environment variable
if defined STARWOLVES_DIR (
    set "GAME_DIR=%STARWOLVES_DIR%"
    goto :validate
)

REM 3. Optional gitignored local_paths.bat (e.g., set "GAME_DIR=...")
if exist "%~dp0local_paths.bat" (
    call "%~dp0local_paths.bat"
    if defined GAME_DIR goto :validate
)

REM 4. Auto-detect across common Steam / GOG paths on drives C..J
for %%D in (C D E F G H I J) do (
    if exist "%%D:\SteamLibrary\steamapps\common\Star Wolves\StarWolves.exe" (
        set "GAME_DIR=%%D:\SteamLibrary\steamapps\common\Star Wolves"
        goto :validate
    )
    if exist "%%D:\Steam\steamapps\common\Star Wolves\StarWolves.exe" (
        set "GAME_DIR=%%D:\Steam\steamapps\common\Star Wolves"
        goto :validate
    )
    if exist "%%D:\Program Files (x86)\Steam\steamapps\common\Star Wolves\StarWolves.exe" (
        set "GAME_DIR=%%D:\Program Files (x86)\Steam\steamapps\common\Star Wolves"
        goto :validate
    )
    if exist "%%D:\Program Files\Steam\steamapps\common\Star Wolves\StarWolves.exe" (
        set "GAME_DIR=%%D:\Program Files\Steam\steamapps\common\Star Wolves"
        goto :validate
    )
    if exist "%%D:\GOG Games\Star Wolves\StarWolves.exe" (
        set "GAME_DIR=%%D:\GOG Games\Star Wolves"
        goto :validate
    )
)

REM 5. Fallback: query Steam registry + libraryfolders.vdf via PowerShell
for /f "usebackq delims=" %%P in (`powershell -NoProfile -Command "$sp = (Get-ItemProperty 'HKCU:\Software\Valve\Steam' -Name SteamPath -ErrorAction SilentlyContinue).SteamPath; if ($sp) { $vdf = Join-Path $sp 'steamapps\libraryfolders.vdf'; if (Test-Path $vdf) { $text = Get-Content $vdf -Raw; [regex]::Matches($text, '\"path\"\s+\"([^\"]+)\"') | ForEach-Object { $lib = $_.Groups[1].Value -replace '\\\\','\'; $cand = Join-Path $lib 'steamapps\common\Star Wolves'; if (Test-Path (Join-Path $cand 'StarWolves.exe')) { $cand; break } } } }" 2^>nul`) do (
    if not defined GAME_DIR set "GAME_DIR=%%P"
)

:validate
if not defined GAME_DIR goto :notfound
if "%GAME_DIR:~-1%"=="\" set "GAME_DIR=%GAME_DIR:~0,-1%"
if not exist "%GAME_DIR%\StarWolves.exe" goto :notfound
echo === Target game directory: "%GAME_DIR%" ===
exit /b 0

:notfound
echo [ERROR] Could not locate Star Wolves directory (StarWolves.exe not found).
echo Pass the game folder as an argument:
echo   %~nx0 "C:\Path\To\Star Wolves"
echo Or set STARWOLVES_DIR environment variable, or create scripts\local_paths.bat.
exit /b 1
