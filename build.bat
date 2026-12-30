@echo off
setlocal

set "MOD_DIR=%~dp0"
if "%UE4SS_SOURCE%"=="" set "UE4SS_SOURCE=%MOD_DIR%..\RE-UE4SS"
if not "%~1"=="" set "UE4SS_DLL=%~1"
if "%UE4SS_DLL%"=="" set "UE4SS_DLL=<PATH_TO_GAME>\Binaries\Win64\ue4ss\UE4SS.dll"

if not exist "%UE4SS_DLL%" (
    echo ERROR: UE4SS.dll not found at "%UE4SS_DLL%"
    echo Pass the path as an argument or set UE4SS_DLL environment variable:
    echo   build.bat "C:\Path\To\Game\Binaries\Win64\ue4ss\UE4SS.dll"
    pause
    exit /b 1
)

powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%MOD_DIR%build.ps1" -Ue4ssSource "%UE4SS_SOURCE%" -Ue4ssDll "%UE4SS_DLL%"
set "BUILD_RESULT=%ERRORLEVEL%"

if not "%BUILD_RESULT%"=="0" (
    echo.
    echo Build failed. Review the error above.
) else (
    echo.
    echo Build succeeded. DLL installed to your UE4SS Mods\PyBridgeMod\dlls\main.dll
)

pause
exit /b %BUILD_RESULT%
