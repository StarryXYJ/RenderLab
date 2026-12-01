#Requires -Version 7.0
param(
    [Parameter(Mandatory)][string]$NativeBuildDir,
    [Parameter(Mandatory)][ValidateSet('Debug', 'Release')][string]$Configuration
)

$ErrorActionPreference = 'Stop'
$env:VSLANG = '1033'
$repoRoot = Split-Path $PSScriptRoot -Parent
$nativeDir = [IO.Path]::GetFullPath($NativeBuildDir, $repoRoot)
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio C++ tools were not found.' }
$devcmd = Join-Path $vs 'Common7/Tools/VsDevCmd.bat'
$cmake = Join-Path $vs 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
if (-not (Test-Path -LiteralPath $cmake)) { throw "Visual Studio CMake was not found: $cmake" }
$environment = & $env:ComSpec /d /c "call `"$devcmd`" -no_logo -arch=x64 >nul && set"
if ($LASTEXITCODE -ne 0) { throw 'Could not initialize the Visual Studio build environment.' }
foreach ($entry in $environment) {
    $split = $entry.IndexOf('=')
    if ($split -gt 0) { [Environment]::SetEnvironmentVariable($entry.Substring(0, $split), $entry.Substring($split + 1)) }
}
$cache = Join-Path $nativeDir 'CMakeCache.txt'
$newBuild = -not (Test-Path -LiteralPath $cache)
if ($newBuild) {
    & $cmake -S $repoRoot -B $nativeDir -G Ninja "-DCMAKE_BUILD_TYPE=$Configuration"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
$cacheLines = Get-Content -LiteralPath $cache
$homeLine = $cacheLines | Where-Object { $_ -like 'CMAKE_HOME_DIRECTORY:INTERNAL=*' } | Select-Object -First 1
$buildLine = $cacheLines | Where-Object { $_ -like 'CMAKE_BUILD_TYPE:STRING=*' } | Select-Object -First 1
$generatorLine = $cacheLines | Where-Object { $_ -like 'CMAKE_GENERATOR:INTERNAL=*' } | Select-Object -First 1
if (-not $homeLine -or [IO.Path]::GetFullPath(($homeLine -split '=', 2)[1]) -ne [IO.Path]::GetFullPath($repoRoot)) {
    throw "Native build directory belongs to a different source tree: $nativeDir"
}
if ($generatorLine -notmatch 'Visual Studio|Multi-Config' -and
    (-not $buildLine -or ($buildLine -split '=', 2)[1] -ne $Configuration)) {
    throw "Native build directory $nativeDir does not match $Configuration. Configure a matching build or set NativeBuildDir."
}
if (-not $newBuild) {
    & $cmake -S $repoRoot -B $nativeDir
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
$rules = Join-Path $nativeDir 'CMakeFiles/rules.ninja'
if ($generatorLine -eq 'CMAKE_GENERATOR:INTERNAL=Ninja' -and -not (Test-Path -LiteralPath $rules -PathType Leaf)) {
    Write-Host "Missing $rules after configuration. Regenerating the Ninja build files."
    & $cmake -S $repoRoot -B $nativeDir
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if (-not (Test-Path -LiteralPath $rules -PathType Leaf)) {
        throw "Ninja rules are still missing after regeneration: $rules"
    }
}
& $cmake --build $nativeDir --config $Configuration --target renderlab_editor_bridge --parallel 4
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
