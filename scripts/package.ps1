$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
& (Join-Path $PSScriptRoot 'build.ps1') -RequireCompatibilityTests
if ($LASTEXITCODE) { throw 'Build failed.' }

$cmakeText = Get-Content -LiteralPath (Join-Path $root 'CMakeLists.txt') -Raw
if ($cmakeText -notmatch 'project\(RacingRivals VERSION (\d+\.\d+\.\d+)') { throw 'Could not read the version from CMakeLists.txt.' }
$version = $Matches[1]

$dist = Join-Path $root 'dist'
$stage = Join-Path $dist 'RacingRivals'
$resolvedDist = [System.IO.Path]::GetFullPath($dist)
$resolvedStage = [System.IO.Path]::GetFullPath($stage)
if (-not $resolvedStage.StartsWith($resolvedDist + [System.IO.Path]::DirectorySeparatorChar)) {
    throw 'Invalid staging directory.'
}
if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage -Force | Out-Null

$gameFiles = Join-Path $stage 'Copy into game folder'
$pluginDir = Join-Path $gameFiles 'plugins\RacingRivals'
$licenses = Join-Path $pluginDir 'licenses'
New-Item -ItemType Directory -Path $licenses -Force | Out-Null

Copy-Item -LiteralPath (Join-Path $root 'build\bin\Release\RacingRivals.asi') -Destination $pluginDir
Copy-Item -LiteralPath (Join-Path $root 'config\RacingRivals.ini') -Destination $pluginDir
Copy-Item -LiteralPath (Join-Path $root 'third_party\loader\version.dll') -Destination $gameFiles
Copy-Item -LiteralPath (Join-Path $root 'INSTALL.txt') -Destination $stage
Copy-Item -LiteralPath (Join-Path $root 'README.md') -Destination $stage
Copy-Item -LiteralPath (Join-Path $root 'scripts\Install Racing Rivals.bat') -Destination $stage
Copy-Item -LiteralPath (Join-Path $root 'scripts\Install-RacingRivals.ps1') -Destination $stage

Copy-Item -LiteralPath (Join-Path $root 'LICENSE') -Destination (Join-Path $licenses 'RacingRivals.txt')
Copy-Item -LiteralPath (Join-Path $root 'third_party\imgui\LICENSE.txt') -Destination (Join-Path $licenses 'Dear-ImGui.txt')
Copy-Item -LiteralPath (Join-Path $root 'third_party\imgui\ProggyClean-LICENSE.txt') -Destination (Join-Path $licenses 'ProggyClean.txt')
Copy-Item -LiteralPath (Join-Path $root 'third_party\minhook\LICENSE.txt') -Destination (Join-Path $licenses 'MinHook.txt')
Copy-Item -LiteralPath (Join-Path $root 'third_party\loader\LICENSE') -Destination (Join-Path $licenses 'Ultimate-ASI-Loader.txt')

$lines = @(
    "Racing Rivals $version installation files",
    '',
    'Read INSTALL.txt before installing, updating, or removing Racing Rivals.',
    'Optional: double-click "Install Racing Rivals.bat" in the extracted download folder.',
    'Keep "Install-RacingRivals.ps1" beside it. Neither script needs to be copied into the game folder.',
    'The game folder is the folder containing Wreckfest2.exe.',
    '',
    'Copy from "Copy into game folder" to the game folder:',
    '  version.dll -> version.dll (only if no compatible loader is already installed)',
    '  plugins\RacingRivals\RacingRivals.asi -> plugins\RacingRivals\RacingRivals.asi',
    '  plugins\RacingRivals\RacingRivals.ini -> plugins\RacingRivals\RacingRivals.ini (new installations only)',
    '  plugins\RacingRivals\licenses\ -> plugins\RacingRivals\licenses\',
    '',
    'Created in plugins\RacingRivals while running:',
    '  ManualRivals.txt',
    '  RacingRivals.log',
    '  RacingRivals.previous.log',
    '',
    'SHA256 (paths relative to "Copy into game folder"):',
    ''
)
foreach ($name in @('plugins\RacingRivals\RacingRivals.asi', 'plugins\RacingRivals\RacingRivals.ini', 'version.dll')) {
    $hash = (Get-FileHash -LiteralPath (Join-Path $gameFiles $name) -Algorithm SHA256).Hash
    $lines += "$hash  $name"
}
$lines += '', 'This is an unofficial modification. It is not made, endorsed or supported by THQ Nordic.'
Set-Content -LiteralPath (Join-Path $stage 'FILES.txt') -Value $lines -Encoding ASCII

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = Join-Path $dist "RacingRivals-$version.zip"
$temporaryZip = Join-Path $dist "RacingRivals-$version.zip.tmp"
if (Test-Path -LiteralPath $temporaryZip) { Remove-Item -LiteralPath $temporaryZip }
$stream = [System.IO.File]::Open($temporaryZip, [System.IO.FileMode]::CreateNew)
try {
    $archive = New-Object System.IO.Compression.ZipArchive($stream, [System.IO.Compression.ZipArchiveMode]::Create, $true)
    try {
        foreach ($file in @(Get-ChildItem -LiteralPath $stage -File -Recurse | Sort-Object FullName)) {
            $relative = $file.FullName.Substring($resolvedStage.Length + 1).Replace('\', '/')
            [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $archive, $file.FullName, $relative, [System.IO.Compression.CompressionLevel]::Optimal
            ) | Out-Null
        }
    } finally {
        $archive.Dispose()
    }
} finally {
    $stream.Dispose()
}
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip }
Move-Item -LiteralPath $temporaryZip -Destination $zip
Write-Output "Created $zip"

& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'tests\installer_tests.ps1') -Package $zip
if ($LASTEXITCODE) { throw 'Installer tests failed.' }
