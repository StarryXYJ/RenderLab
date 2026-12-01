#Requires -Version 7.0
param(
    [Parameter(Mandatory)][string]$NativeBuildDir,
    [Parameter(Mandatory)][ValidateSet('Debug', 'Release')][string]$Configuration
)

$ErrorActionPreference = 'Stop'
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
# VsDevCmd can reset VSLANG; Ninja must see the same include prefix as configuration.
$env:VSLANG = '1033'
$previousRules = Join-Path $nativeDir 'CMakeFiles/rules.ninja'
$previousPrefix = if (Test-Path -LiteralPath $previousRules -PathType Leaf) {
    Get-Content -LiteralPath $previousRules -Encoding utf8 | Where-Object { $_ -like 'msvc_deps_prefix = *' } | Select-Object -First 1
} else { $null }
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
if ($generatorLine -eq 'CMAKE_GENERATOR:INTERNAL=Ninja') {
    function Get-MissingNinjaRules {
        param([string]$BuildFile, [string]$RuleFile)
        if (-not (Test-Path -LiteralPath $RuleFile -PathType Leaf)) { return @('<missing rules.ninja>') }
        $defined = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        [void]$defined.Add('phony')
        foreach ($line in [IO.File]::ReadLines($RuleFile)) {
            if ($line -match '^rule\s+(\S+)') { [void]$defined.Add($Matches[1]) }
        }
        $missing = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        foreach ($line in [IO.File]::ReadLines($BuildFile)) {
            if ($line -match '^build .*?:\s+(\S+)' -and -not $defined.Contains($Matches[1])) {
                [void]$missing.Add($Matches[1])
            }
        }
        return @($missing | Sort-Object)
    }
    $buildFile = Join-Path $nativeDir 'build.ninja'
    $missingRules = @(Get-MissingNinjaRules $buildFile $rules)
    if ($missingRules.Count) {
        Write-Host "Missing Ninja rules after configuration: $($missingRules -join ', '). Regenerating."
        & $cmake -S $repoRoot -B $nativeDir
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        $missingRules = @(Get-MissingNinjaRules $buildFile $rules)
        if ($missingRules.Count) {
            throw "Ninja rules are still missing after regeneration in ${nativeDir}: $($missingRules -join ', ')"
        }
    }
    $currentPrefix = Get-Content -LiteralPath $rules -Encoding utf8 |
        Where-Object { $_ -like 'msvc_deps_prefix = *' } | Select-Object -First 1
    $depsFile = Join-Path $nativeDir '.ninja_deps'
    if (Test-Path -LiteralPath $depsFile -PathType Leaf) {
        $makeLine = $cacheLines | Where-Object { $_ -like 'CMAKE_MAKE_PROGRAM:FILEPATH=*' } | Select-Object -First 1
        $ninja = if ($makeLine) { ($makeLine -split '=', 2)[1] } else { $null }
        $emptyDependencies = $false
        if ($ninja -and (Test-Path -LiteralPath $ninja -PathType Leaf)) {
            $probe = & $ninja -C $nativeDir -t deps 'CMakeFiles/renderlab_project_module.dir/src/renderer/project_module.cpp.obj'
            $emptyDependencies = ($probe | Select-String -Pattern '#deps 0,').Count -gt 0
        }
        if (($previousPrefix -and $currentPrefix -and $previousPrefix -ne $currentPrefix) -or $emptyDependencies) {
            Write-Host 'Ninja include dependencies are stale; rebuilding affected native targets.'
            Remove-Item -LiteralPath $depsFile -Force
        }
    }
}
& $cmake --build $nativeDir --config $Configuration --target renderlab_editor_bridge --parallel 4
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
