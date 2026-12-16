@echo off
rem Builds Comet (Release) from a plain shell.
rem
rem The CMake project is generated for the Visual Studio toolchain, so cl.exe
rem needs the MSVC include/library paths that VsDevCmd.bat sets up. Running
rem `cmake --build` without them fails with C1083 on every standard header.
setlocal

set "ROOT=%~dp0.."
set "VSCMD="

for /d %%D in ("C:\Program Files\Microsoft Visual Studio\*") do (
    if exist "%%~fD\Community\Common7\Tools\VsDevCmd.bat" set "VSCMD=%%~fD\Community\Common7\Tools\VsDevCmd.bat"
)
if not defined VSCMD for /d %%D in ("C:\Program Files (x86)\Microsoft Visual Studio\*") do (
    if exist "%%~fD\Community\Common7\Tools\VsDevCmd.bat" set "VSCMD=%%~fD\Community\Common7\Tools\VsDevCmd.bat"
)

if not defined VSCMD (
    echo Could not find VsDevCmd.bat under Program Files\Microsoft Visual Studio.
    echo Install the "Desktop development with C++" workload, then run this again.
    exit /b 1
)

echo Using %VSCMD%
call "%VSCMD%" -arch=amd64 -host_arch=amd64
if errorlevel 1 exit /b 1

pushd "%ROOT%"
cmake --build out\build\x64-release --config Release --parallel
set "BUILD_EXIT=%ERRORLEVEL%"
popd

if not "%BUILD_EXIT%"=="0" (
    echo Build failed with exit code %BUILD_EXIT%.
    exit /b %BUILD_EXIT%
)

echo Build finished: out\build\x64-release\Comet.exe
exit /b 0
