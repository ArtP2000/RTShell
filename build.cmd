@echo off
rem RTShell - build for 64 bit shitbox
setlocal
cd /d "%~dp0"

if not exist "dll\rvamap.txt" (
    echo [build] WARNING: dll\rvamap.txt is missing so stuff will be broken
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

echo [build] cmake --preset vs2019
cmake --preset vs2019
if errorlevel 1 goto :failed

echo.
echo [build] cmake --build build --config Release
cmake --build build --config Release
if errorlevel 1 goto :failed

echo.
echo [build] OK - output in build\Release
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
