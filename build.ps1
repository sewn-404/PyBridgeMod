[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string] $Ue4ssSource,

    [Parameter(Mandatory = $true)]
    [string] $Ue4ssDll
)

$ErrorActionPreference = 'Stop'
$source = (Resolve-Path -LiteralPath $Ue4ssSource).Path
$loader = (Resolve-Path -LiteralPath $Ue4ssDll).Path
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'

if (-not (Test-Path -LiteralPath $vswhere)) {
    throw 'Visual Studio Installer (vswhere.exe) was not found.'
}

$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudio) {
    throw 'Visual Studio with the MSVC x64 tools is required.'
}

$env:Path = "$(Split-Path -Parent $vswhere);$env:Path"
$vcvars = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'
$environment = & cmd.exe /d /c "call `"$vcvars`" >nul && set"
if ($LASTEXITCODE -ne 0) {
    throw 'Could not initialize the MSVC x64 tools.'
}
foreach ($line in $environment) {
    if ($line -match '^([^=]+)=(.*)$') {
        [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
    }
}

$build = Join-Path $PSScriptRoot 'build'
$objects = Join-Path $build 'obj'
$mod = Join-Path (Split-Path -Parent $loader) 'Mods/PyBridgeMod'
$dlls = Join-Path $mod 'dlls'
$stagedDll = Join-Path $build 'main.dll'
New-Item -ItemType Directory -Force $build, $objects, $dlls | Out-Null

# Create an import library from the same UE4SS DLL that will load the mod.
$exports = & dumpbin.exe /nologo /exports $loader
if ($LASTEXITCODE -ne 0) {
    throw 'Could not read UE4SS DLL exports.'
}
$symbols = foreach ($line in $exports) {
    if ($line -match '^\s+\d+\s+[\da-fA-F]+\s+[\da-fA-F]+\s+(\?\S+)') {
        $Matches[1]
    }
}
if (-not ($symbols -like '??0CppUserModBase@*')) {
    throw 'The supplied UE4SS.dll does not export the C++ mod API constructor.'
}

$definition = Join-Path $build 'UE4SS.def'
$importLibrary = Join-Path $build 'UE4SS.lib'
@('LIBRARY UE4SS.dll', 'EXPORTS') + $symbols | Set-Content -LiteralPath $definition -Encoding Ascii
& lib.exe /nologo /machine:x64 "/def:$definition" "/out:$importLibrary"
if ($LASTEXITCODE -ne 0) {
    throw 'Could not build the UE4SS import library.'
}

function Get-Dependency($Name, $Repository, $Tag, $Header) {
    $checkout = Join-Path $build $Name
    if (-not (Test-Path -LiteralPath (Join-Path $checkout $Header))) {
        & git.exe -c advice.detachedHead=false clone --quiet --depth 1 --branch $Tag $Repository $checkout | Out-Host
        if ($LASTEXITCODE -ne 0) {
            throw "Could not obtain build dependency $Name."
        }
    }
    return $checkout
}

# Header dependencies pinned to the UE4SS revision used by the SAOFB mods.
$imgui = Get-Dependency imgui 'https://github.com/ocornut/imgui.git' 'v1.92.1' 'imgui.h'
$textEdit = Get-Dependency textedit 'https://github.com/UE4SS-RE/ImGuiColorTextEdit.git' 'v1.2.0' 'TextEditor.h'
$fmt = Get-Dependency fmt 'https://github.com/fmtlib/fmt.git' '11.2.0' 'include/fmt/format.h'

$includes = @(
    (Join-Path $source 'UE4SS/include'),
    (Join-Path $source 'deps/first/Unreal/include'),
    $imgui,
    $textEdit,
    (Join-Path $fmt 'include')
)
$includes += 'include/Unreal', 'include/Unreal/Core', 'generated_include' |
    ForEach-Object { Join-Path $source "deps/first/Unreal/$_" }
$includes += Get-ChildItem -LiteralPath (Join-Path $source 'deps/first') -Directory |
    ForEach-Object { Join-Path $_.FullName 'include' } |
    Where-Object { Test-Path -LiteralPath $_ }

$zydis = Get-Dependency zydis 'https://github.com/zyantific/zydis.git' 'v4.1.1' 'include/Zydis/Zydis.h'
if (-not (Test-Path -LiteralPath (Join-Path $zydis 'dependencies/zycore/include/Zycore/Zycore.h'))) {
    & git.exe -C $zydis submodule update --init --depth 1 dependencies/zycore
    if ($LASTEXITCODE -ne 0) {
        throw 'Could not obtain Zycore headers.'
    }
}
$includes += (Join-Path $zydis 'include'), (Join-Path $zydis 'dependencies/zycore/include')
$includeFlags = $includes | ForEach-Object { "/I$_" }
$imguiSources = @(
    (Join-Path $imgui 'imgui.cpp'),
    (Join-Path $imgui 'imgui_draw.cpp'),
    (Join-Path $imgui 'imgui_tables.cpp'),
    (Join-Path $imgui 'imgui_widgets.cpp')
)

# Both mod source files — add more here if you split the bridge further.
$modSources = @(
    (Join-Path $PSScriptRoot 'dllmain.cpp'),
    (Join-Path $PSScriptRoot 'TcpBridge.cpp')
)

& cl.exe /nologo /LD /MD /EHsc /std:c++latest /O2 /utf-8 /DFMT_HEADER_ONLY /DUNICODE /D_UNICODE /DWINVER=0x0601 /D_WIN32_WINNT=0x0601 /DUE_BUILD_SHIPPING=1 @includeFlags `
    /DPLATFORM_WINDOWS /DPLATFORM_MICROSOFT /DOVERRIDE_PLATFORM_HEADER_NAME=Windows /DUBT_COMPILED_PLATFORM=Win64 `
    "/Fo:$objects\" "/Fe:$stagedDll" @modSources @imguiSources `
    /link $importLibrary ws2_32.lib "/IMPLIB:$(Join-Path $build 'PyBridgeMod.lib')"
if ($LASTEXITCODE -ne 0) {
    throw 'Could not build PyBridgeMod.'
}

try {
    Copy-Item -LiteralPath $stagedDll -Destination (Join-Path $dlls 'main.dll') -Force
} catch {
    throw "DLL was built at '$stagedDll' but could not be installed. Close the game and run build.bat again. $($_.Exception.Message)"
}

$enabled = Join-Path $mod 'enabled.txt'
if (-not (Test-Path -LiteralPath $enabled)) {
    New-Item -ItemType File -Path $enabled | Out-Null
}
Write-Output "Built mod: $(Join-Path $dlls 'main.dll')"