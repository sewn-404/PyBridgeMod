@echo off
setlocal

set "MOD_DIR=%~dp0"
set "UE4SS_SOURCE=%MOD_DIR%..\RE-UE4SS"
set "UE4SS_DLL=E:\SteamLibrary\steamapps\common\SWORD ART ONLINE FATAL BULLET\SAOFB\Binaries\Win64\ue4ss\UE4SS.dll"

powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%MOD_DIR%build.ps1" -Ue4ssSource "%UE4SS_SOURCE%" -Ue4ssDll "%UE4SS_DLL%"
set "BUILD_RESULT=%ERRORLEVEL%"

if not "%BUILD_RESULT%"=="0" (
    echo.
    echo Build failed. Review the error above.
) else (
    echo.
    echo Build succeeded. DLL installed to:
    echo   E:\SteamLibrary\steamapps\common\SWORD ART ONLINE FATAL BULLET\SAOFB\Binaries\Win64\ue4ss\Mods\PyBridgeMod\dlls\main.dll
)

pause
exit /b %BUILD_RESULT%