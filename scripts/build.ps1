param([switch]$RequireCompatibilityTests)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$cmake = Get-Command cmake -ErrorAction SilentlyContinue
if ($cmake) {
    $cmakePath = $cmake.Source
} else {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products * -property installationPath
    $cmakePath = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
}
if (-not (Test-Path $cmakePath)) { throw 'CMake was not found. Install Visual Studio C++ tools and CMake.' }
& $cmakePath -S $root -B (Join-Path $root 'build') -G 'Visual Studio 17 2022' -A x64
if ($LASTEXITCODE) { throw 'CMake configuration failed.' }
& $cmakePath --build (Join-Path $root 'build') --config Release --parallel
if ($LASTEXITCODE) { throw 'Build failed.' }
$ctest = Join-Path (Split-Path $cmakePath) 'ctest.exe'
if ($RequireCompatibilityTests) {
    $cache = Get-Content -LiteralPath (Join-Path $root 'build\CMakeCache.txt')
    $entry = $cache | Where-Object { $_ -match '^WRECKFEST_GAME_DIR:[^=]+=' } | Select-Object -First 1
    if (-not $entry) { throw 'The game directory is missing from the CMake configuration.' }
    $game = ($entry -split '=', 2)[1]
    if (-not (Test-Path -LiteralPath (Join-Path $game 'Wreckfest2.exe') -PathType Leaf) -or
        -not (Test-Path -LiteralPath (Join-Path $game 'Noesis.dll') -PathType Leaf)) {
        throw 'Packaging requires Wreckfest2.exe and Noesis.dll for the read-only compatibility tests.'
    }
}
& $ctest --test-dir (Join-Path $root 'build') -C Release --output-on-failure
if ($LASTEXITCODE) { throw 'Tests failed.' }
