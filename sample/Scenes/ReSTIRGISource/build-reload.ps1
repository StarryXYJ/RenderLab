#Requires -Version 7.0
$ErrorActionPreference = 'Stop'
# The hidden child console must use UTF-8 for Ninja to recognize MSVC include output.
& $env:ComSpec /d /c 'chcp 65001 >nul'
if ($LASTEXITCODE -ne 0) { throw 'Could not set the project build console to UTF-8.' }
$configuration = $env:RENDERLAB_RELOAD_CONFIGURATION
if ($configuration -notin @('Debug', 'Release')) { throw 'Editor reload configuration is missing or invalid.' }
if (-not $env:RENDERLAB_RELOAD_DIR) { throw 'Editor reload candidate directory is missing.' }
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../..'))
$buildDir = Join-Path $repoRoot "out/build/restirgi-editor-$($configuration.ToLowerInvariant())"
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
$env:VSLANG = '1033'
$cache = Join-Path $buildDir 'CMakeCache.txt'
if (-not (Test-Path -LiteralPath $cache)) {
    $configure = @('-S', $repoRoot, '-B', $buildDir, '-G', 'Ninja',
        "-DCMAKE_BUILD_TYPE=$configuration", "-DRENDERLAB_PROJECT_SOURCE_DIR=$PSScriptRoot")
    # Reuse the host's configured dependency sources when available.
    if ($env:RENDERLAB_EDITOR_NATIVE_DIR) {
        $hostCache = Join-Path $env:RENDERLAB_EDITOR_NATIVE_DIR 'CMakeCache.txt'
        if (Test-Path -LiteralPath $hostCache) {
            $hostLines = [IO.File]::ReadAllLines($hostCache)
            $configuredSources = @{}
            foreach ($line in $hostLines) {
                if ($line -match '^(FETCHCONTENT_SOURCE_DIR_[A-Z0-9_]+):PATH=(.+)$' -and
                    (Test-Path -LiteralPath $Matches[2] -PathType Container)) {
                    $configuredSources[$Matches[1]] = $Matches[2]
                }
            }
            $baseLine = $hostLines | Where-Object { $_ -like 'FETCHCONTENT_BASE_DIR:PATH=*' } | Select-Object -First 1
            $deps = if ($baseLine) { ($baseLine -split '=', 2)[1] } else { Join-Path $env:RENDERLAB_EDITOR_NATIVE_DIR '_deps' }
            foreach ($name in @('DIRECTXMATH', 'NLOHMANN_JSON', 'SPIRV_REFLECT', 'VOLK', 'VULKAN_HEADERS', 'WINPIX', 'D3D12MA')) {
                $key = "FETCHCONTENT_SOURCE_DIR_$name"
                if (-not $configuredSources.ContainsKey($key)) {
                    $source = Join-Path $deps "$($name.ToLowerInvariant())-src"
                    if (Test-Path -LiteralPath $source -PathType Container) { $configuredSources[$key] = $source }
                }
            }
            foreach ($key in $configuredSources.Keys) { $configure += "-D${key}=$($configuredSources[$key])" }
        }
    }
    & $cmake @configure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} else {
    $lines = Get-Content -LiteralPath $cache
    if (-not ($lines -contains "CMAKE_BUILD_TYPE:STRING=$configuration")) {
        throw "Project build directory does not match $configuration`: $buildDir"
    }
    $sourceLine = $lines | Where-Object { $_ -like 'RENDERLAB_PROJECT_SOURCE_DIR:PATH=*' } | Select-Object -First 1
    $homeLine = $lines | Where-Object { $_ -like 'CMAKE_HOME_DIRECTORY:INTERNAL=*' } | Select-Object -First 1
    if (-not $sourceLine -or -not $homeLine -or
        [IO.Path]::GetFullPath(($sourceLine -split '=', 2)[1]) -ne [IO.Path]::GetFullPath($PSScriptRoot) -or
        [IO.Path]::GetFullPath(($homeLine -split '=', 2)[1]) -ne [IO.Path]::GetFullPath($repoRoot)) {
        throw "Project build directory belongs to a different source tree: $buildDir"
    }
    & $cmake -S $repoRoot -B $buildDir
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
# Older redirected builds may have recorded zero header dependencies.
$depsFile = Join-Path $buildDir '.ninja_deps'
if (Test-Path -LiteralPath $depsFile -PathType Leaf) {
    $ninja = Join-Path $vs 'Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe'
    if (Test-Path -LiteralPath $ninja -PathType Leaf) {
        $objects = @(Get-ChildItem -Path (Join-Path $buildDir 'project-source-*/CMakeFiles/restirgi_project_render.dir/direct.cpp.obj') -File -ErrorAction SilentlyContinue)
        $objectPath = if ($objects.Count -eq 1) { [IO.Path]::GetRelativePath($buildDir, $objects[0].FullName).Replace('\', '/') } else { $null }
        $probe = if ($objectPath) { & $ninja -C $buildDir -t deps $objectPath } else { @() }
        if (($probe | Select-String -Pattern '#deps 0,').Count -gt 0) {
            Write-Host 'Ninja include dependencies are stale; rebuilding the project.'
            Remove-Item -LiteralPath $depsFile -Force
        }
    }
}
& $cmake --build $buildDir --config $configuration --target restirgi_project_reload --parallel 4
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
