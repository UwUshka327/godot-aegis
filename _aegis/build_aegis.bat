@echo off
setlocal EnableExtensions
title Aegis Engine - Build (Speed Optimized)
cd /d "%~dp0"

set "BUILD_LTO=none"
set "NO_PAUSE=0"
set "DO_CLEAN=0"

:parse_args
if "%~1"=="" goto args_done
if /i "%~1"=="lto" set "BUILD_LTO=full"
if /i "%~1"=="noprompt" set "NO_PAUSE=1"
if /i "%~1"=="clean" set "DO_CLEAN=1"
shift
goto parse_args
:args_done

echo ==========================================
echo   Searching for Visual Studio C++ Compiler...
echo ==========================================

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo [ERROR] vswhere.exe not found! Make sure Visual Studio is installed.
    goto fail
)

set "VS_PATH="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
    set "VS_PATH=%%i"
)

if not defined VS_PATH (
    echo [ERROR] C++ Desktop Development workload not found in Visual Studio!
    echo Please open Visual Studio Installer, click Modify, and check "Desktop development with C++".
    goto fail
)

echo [OK] Found Visual Studio at: %VS_PATH%
call "%VS_PATH%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo [ERROR] Failed to initialize vcvars64.bat environment.
    goto fail
)

echo.
echo ==========================================
echo   Checking Python Dependencies...
echo ==========================================

where python >nul 2>nul
if errorlevel 1 (
    echo [ERROR] Python not found in PATH!
    goto fail
)

where scons >nul 2>nul
if errorlevel 1 (
    echo [INFO] SCons not found. Installing via pip...
    python -m pip install --disable-pip-version-check scons || goto fail
)

python -c "import zstandard" >nul 2>nul
if errorlevel 1 (
    echo [INFO] zstandard not found. Installing via pip...
    python -m pip install --disable-pip-version-check zstandard || goto fail
)

if "%DO_CLEAN%"=="1" (
    echo.
    echo [INFO] Cleaning previous build artifacts...
    scons platform=windows target=editor --clean
)

echo.
echo ==========================================
echo   Building Aegis Engine (optimize=speed, lto=%BUILD_LTO%)
echo   CPU Threads: %NUMBER_OF_PROCESSORS%
echo ==========================================

for /f %%t in ('powershell -NoProfile -Command "[int][double]::Parse((Get-Date -UFormat %%s))"') do set "T_START=%%t"

scons platform=windows target=editor optimize=speed lto=%BUILD_LTO% d3d12=no accesskit=no cache_path=.scons_cache -j%NUMBER_OF_PROCESSORS%
set "BUILD_ERR=%errorlevel%"

for /f %%t in ('powershell -NoProfile -Command "[int][double]::Parse((Get-Date -UFormat %%s))"') do set "T_END=%%t"
set /a "ELAPSED=T_END-T_START"

echo.
if "%BUILD_ERR%"=="0" (
    echo [SUCCESS] Build finished in %ELAPSED%s! Check the "bin" folder.
    if "%NO_PAUSE%"=="0" pause
    exit /b 0
) else (
    echo [ERROR] Build failed after %ELAPSED%s! Check the error messages above.
    goto fail
)

:fail
if "%NO_PAUSE%"=="0" pause
exit /b 1
