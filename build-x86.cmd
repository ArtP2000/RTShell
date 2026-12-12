@echo off
rem RTShell - build for 32 bit shitbox
setlocal
cd /d "%~dp0"

if not exist "dll\rvamap-x86.txt" (
    echo [build] WARNING: dll\rvamap-x86.txt is missing so stuff will be broken
)

rem no cmake in path? grab the one vs2019 ships with
where cmake >nul 2>&1
if errorlevel 1 (
    for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath 2^>nul`) do (
        if exist "%%i\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" set "PATH=%%i\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%PATH%"
    )
)
where cmake >nul 2>&1
if errorlevel 1 (
    echo [build] cmake not found - install "C++ CMake tools for Windows" in the VS installer or put cmake in PATH
    goto :failed
)

echo [build] cmake --preset vs2019-x86
cmake --preset vs2019-x86
if errorlevel 1 goto :failed

echo.
echo [build] cmake --build build-x86 --config Release
cmake --build build-x86 --config Release
if errorlevel 1 goto :failed

echo.
echo [build] OK - output in build-x86\Release
set "RC=0"
goto :end

:failed
echo.
echo [build] FAILED (exit code %errorlevel%)
set "RC=1"

:end
echo %cmdcmdline% | find /i "%~0" >nul
if not errorlevel 1 pause
endlocal & exit /b %RC%
