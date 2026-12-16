@echo off
rem Builds the Comet Systematics MOD Windows installer:
rem   dist\Comet-Systematics-MOD-<version>_Setup.exe
rem
rem Usage: tools\build_installer.bat [release-build-dir] [version]
rem   The folder defaults to out\build\app-release. It must hold Comet.exe and
rem   every DLL the app needs at run time (the CMake build copies them next to
rem   the exe, together with the assets folder).
rem   The version defaults to the one in Comet.iss; the release workflow passes
rem   the tag version so the Setup file name matches the release.
rem   Set ISCC to the full path of ISCC.exe if Inno Setup 6 is not in a
rem   standard install folder.
setlocal

set "ROOT=%~dp0.."
set "PF86=%ProgramFiles(x86)%"
set "STAGE=%ROOT%\installer\stage"
set "BUILD_DIR=%~1"
if not defined BUILD_DIR set "BUILD_DIR=%ROOT%\out\build\app-release"
set "VERSION=%~2"

if not exist "%BUILD_DIR%\Comet.exe" (
    echo Comet.exe was not found in "%BUILD_DIR%".
    echo Build the Release app first, for example:
    echo   cmake --build out\build\app-release --target Comet
    exit /b 1
)

if not defined ISCC if exist "%PF86%\Inno Setup 6\ISCC.exe" set "ISCC=%PF86%\Inno Setup 6\ISCC.exe"
if not defined ISCC if exist "%ProgramFiles%\Inno Setup 6\ISCC.exe" set "ISCC=%ProgramFiles%\Inno Setup 6\ISCC.exe"
if not defined ISCC if exist "%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe" set "ISCC=%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe"
if not defined ISCC (
    echo Inno Setup 6 was not found. Install it from https://jrsoftware.org/isdl.php
    echo or set ISCC to the full path of ISCC.exe.
    exit /b 1
)

if exist "%STAGE%" rmdir /s /q "%STAGE%"
mkdir "%STAGE%"
if errorlevel 1 exit /b 1

copy /y "%BUILD_DIR%\Comet.exe" "%STAGE%\Comet.exe" >nul
if errorlevel 1 exit /b 1
copy /y "%BUILD_DIR%\*.dll" "%STAGE%\" >nul
if errorlevel 1 exit /b 1
xcopy /e /i /q /y "%ROOT%\assets" "%STAGE%\assets" >nul
if errorlevel 1 exit /b 1
rem The app makes ./colors on first run, but that fails in Program Files without
rem admin rights and the app then stops before its window opens. Ship the folder.
xcopy /e /i /q /y "%ROOT%\colors" "%STAGE%\colors" >nul
if errorlevel 1 exit /b 1
copy /y "%ROOT%\LICENSE.txt" "%STAGE%\LICENSE.txt" >nul
if errorlevel 1 exit /b 1
copy /y "%ROOT%\README.md" "%STAGE%\README.md" >nul
if errorlevel 1 exit /b 1

echo Staged files from "%BUILD_DIR%".
if defined VERSION (
    echo Building installer version %VERSION%.
    "%ISCC%" "/DAppVersion=%VERSION%" "%ROOT%\installer\Comet.iss"
) else (
    "%ISCC%" "%ROOT%\installer\Comet.iss"
)
if errorlevel 1 exit /b 1
echo Installer written to "%ROOT%\dist".
exit /b 0
