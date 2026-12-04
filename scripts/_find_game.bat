@echo off
REM Helper script to resolve GAME_DIR without setlocal so the caller receives %GAME_DIR%.

set "GAME_DIR="
for %%I in ("%~dp0..") do set "ROOT=%%~fI"
set "GAME_PATH_FILE=%ROOT%\game_path.txt"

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

REM 3. Plain-text game_path.txt in repository root (first non-comment line)
if exist "%GAME_PATH_FILE%" (
    for /f "usebackq eol=# tokens=* delims=" %%L in ("%GAME_PATH_FILE%") do (
        call :check_line "%%~L"
    )
    if defined GAME_DIR goto :validate
)

REM 4. Auto-detect across common Steam / GOG paths on drives C..Z
for %%D in (C D E F G H I J K L M N O P Q R S T U V W X Y Z) do (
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
if exist "%GAME_DIR%\StarWolves.exe" goto :found_ok
if exist "%GAME_DIR%\Star Wolves 2.exe" goto :found_ok
if exist "%GAME_DIR%\sw3cw.exe" goto :found_ok
goto :notfound

:found_ok
echo === Target game directory: "%GAME_DIR%" ===
exit /b 0

:check_line
if "%~1"=="" goto :eof
set "CAND=%~1"
if "%CAND:~0,1%"==";" goto :eof
if "%CAND:~0,1%"=="#" goto :eof
if not defined GAME_DIR set "GAME_DIR=%CAND%"
goto :eof

:notfound
if not exist "%GAME_PATH_FILE%" (
    > "%GAME_PATH_FILE%" echo # Paste the full path to your Star Wolves 1, 2, or 3 folder ^(containing StarWolves.exe, Star Wolves 2.exe, or sw3cw.exe^) on a line below:
    >> "%GAME_PATH_FILE%" echo # Example: C:\Program Files ^(x86^)\Steam\steamapps\common\Star Wolves
    echo === Created "%GAME_PATH_FILE%" ===
)
echo [ERROR] Could not locate Star Wolves directory (StarWolves.exe / Star Wolves 2.exe / sw3cw.exe not found).
echo Paste your game folder path into:
echo   "%GAME_PATH_FILE%"
echo Or pass it as an argument:
echo   %~nx0 "C:\Path\To\Star Wolves"
exit /b 1
