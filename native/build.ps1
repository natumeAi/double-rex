$ErrorActionPreference = 'Stop'
$nativeRoot = $PSScriptRoot
$outputRoot = Join-Path $nativeRoot 'build'
New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null
$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
$vsRoot = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsRoot) { throw 'Visual Studio C++ Build Tools are required.' }
$compilerRoot = (Get-ChildItem -LiteralPath (Join-Path $vsRoot 'VC\Tools\MSVC') -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName
$sdkRoot = 'C:\Program Files (x86)\Windows Kits\10'
$sdkVersion = (Get-ChildItem -LiteralPath (Join-Path $sdkRoot 'Lib') -Directory | Sort-Object Name -Descending | Select-Object -First 1).Name
$compiler = Join-Path $compilerRoot 'bin\Hostx64\x64\cl.exe'
$common = @('/nologo','/std:c++20','/EHsc','/O2','/MT','/W4','/WX','/utf-8','/DUNICODE','/D_UNICODE',
    "/I$compilerRoot\include", "/I$sdkRoot\Include\$sdkVersion\ucrt", "/I$sdkRoot\Include\$sdkVersion\shared", "/I$sdkRoot\Include\$sdkVersion\um")
$libraries = @("/LIBPATH:$compilerRoot\lib\x64", "/LIBPATH:$sdkRoot\Lib\$sdkVersion\ucrt\x64", "/LIBPATH:$sdkRoot\Lib\$sdkVersion\um\x64")
function Compile-Target([string]$source,[string]$name,[bool]$dll,[string[]]$extra = @()) {
    $arguments = $common + @((Join-Path $nativeRoot $source), "/Fo$outputRoot\$name.obj", "/Fe$outputRoot\$name")
    if ($dll) { $arguments += '/LD' }
    & $compiler @arguments @extra /link @libraries kernel32.lib bcrypt.lib user32.lib gdi32.lib
    if ($LASTEXITCODE -ne 0) { throw "Build failed: $source" }
}
Compile-Target 'bridge.cpp' 'AC8SteamBridge.dll' $true
Compile-Target 'protocol_test.cpp' 'protocol_test.exe' $false
Compile-Target 'panel_test.cpp' 'panel_test.exe' $false
Compile-Target 'marker_test.cpp' 'marker_test.exe' $false
if (Test-Path -LiteralPath (Join-Path $nativeRoot 'mock_steam.cpp')) {
    Compile-Target 'bridge.cpp' 'AC8SteamBridge.test.dll' $true @('/DAC8_TESTING')
    Compile-Target 'mock_steam.cpp' 'steam_api64.dll' $true
    Compile-Target 'bridge_test.cpp' 'bridge_test.exe' $false
}
