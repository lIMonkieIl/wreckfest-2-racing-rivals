$ErrorActionPreference = 'Stop'

function Get-Hash([string]$Path) {
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}

function Test-GameRunning([string]$Game) {
    $expected = Join-Path $Game 'Wreckfest2.exe'
    foreach ($process in @(Get-Process -Name Wreckfest2 -ErrorAction SilentlyContinue)) {
        $path = $null
        try { $path = $process.Path } catch { $path = $null }
        if (-not $path -or [string]::Equals($path, $expected, [StringComparison]::OrdinalIgnoreCase)) {
            return $true
        }
    }
    return $false
}

function Copy-Verified([string]$From, [string]$To) {
    [System.IO.File]::Copy($From, $To, $true)
    if ((Get-Hash $From) -ne (Get-Hash $To)) {
        throw "Could not verify the copy of $From."
    }
}

$backup = $null
$exitCode = 0
try {
    Write-Host 'Racing Rivals for Wreckfest 2 - Install or update'
    Write-Host ''
    Write-Host 'Close Wreckfest 2 before continuing.'
    Write-Host 'In Steam, right-click Wreckfest 2 and select Manage > Browse local files.'
    Write-Host 'Copy the path of the folder containing Wreckfest2.exe.'
    Write-Host ''

    $source = Join-Path $PSScriptRoot 'Copy into game folder'
    $sourcePlugin = Join-Path $source 'plugins\RacingRivals'
    foreach ($name in @('RacingRivals.asi', 'RacingRivals.ini')) {
        if (-not (Test-Path -LiteralPath (Join-Path $sourcePlugin $name) -PathType Leaf)) {
            throw "The download is incomplete. Extract the entire ZIP and run the installer from the extracted folder."
        }
    }
    $sourceLoader = Join-Path $source 'version.dll'
    $sourceLicenses = Join-Path $sourcePlugin 'licenses'
    if (-not (Test-Path -LiteralPath $sourceLoader -PathType Leaf) -or
        -not (Test-Path -LiteralPath $sourceLicenses -PathType Container)) {
        throw 'The download is incomplete. Extract the entire ZIP and run the installer from the extracted folder.'
    }

    $game = $null
    while (-not $game) {
        $answer = Read-Host 'Enter the Wreckfest 2 game folder (or press Enter to cancel)'
        if ($null -eq $answer -or [string]::IsNullOrWhiteSpace($answer)) {
            Write-Host 'Installation cancelled. No files were changed.'
            exit 0
        }
        try {
            $candidate = [Environment]::ExpandEnvironmentVariables($answer.Trim().Trim('"').Trim())
            if ($candidate -notmatch '^(?:[A-Za-z]:[\\/]|\\\\)') {
                throw 'Enter the full folder path, for example C:\Program Files (x86)\Steam\steamapps\common\Wreckfest 2.'
            }
            $candidate = [System.IO.Path]::GetFullPath($candidate)
            if ([System.IO.Path]::GetFileName($candidate) -ieq 'Wreckfest2.exe') {
                $candidate = [System.IO.Path]::GetDirectoryName($candidate)
            }
            if (-not (Test-Path -LiteralPath (Join-Path $candidate 'Wreckfest2.exe') -PathType Leaf)) {
                throw "Wreckfest2.exe was not found in $candidate."
            }
            $game = $candidate.TrimEnd('\', '/')
        } catch {
            Write-Host $_.Exception.Message -ForegroundColor Yellow
        }
    }

    if (Test-GameRunning $game) {
        throw 'Close Wreckfest 2 before installing or updating Racing Rivals.'
    }

    $plugins = Join-Path $game 'plugins'
    $target = Join-Path $plugins 'RacingRivals'
    $targetLicenses = Join-Path $target 'licenses'
    $targetPlugin = Join-Path $target 'RacingRivals.asi'
    $targetConfig = Join-Path $target 'RacingRivals.ini'
    $loader = Join-Path $game 'version.dll'

    $installLoader = $true
    if (Test-Path -LiteralPath $loader) {
        if (-not (Test-Path -LiteralPath $loader -PathType Leaf)) {
            throw "$loader is not a file."
        }
        if ((Get-Hash $loader) -ne (Get-Hash $sourceLoader)) {
            $version = (Get-Item -LiteralPath $loader).VersionInfo
            $description = "$($version.ProductName) $($version.FileDescription) $($version.OriginalFilename)"
            if ($description -notmatch 'Ultimate.?ASI.?Loader') {
                throw "A different version.dll already exists in $game. It was not overwritten."
            }
        }
        $installLoader = $false
    } else {
        foreach ($name in @('dinput8.dll', 'dinput.dll', 'dsound.dll', 'winmm.dll', 'winhttp.dll',
                            'wininet.dll', 'xinput1_3.dll', 'xinput1_4.dll', 'xinput9_1_0.dll',
                            'xinputuap.dll', 'd3d8.dll', 'd3d9.dll', 'd3d10.dll', 'd3d11.dll',
                            'd3d12.dll', 'dxgi.dll', 'ddraw.dll', 'vorbisFile.dll', 'binkw32.dll',
                            'bink2w64.dll', 'xlive.dll', 'msacm32.dll', 'mscoree.dll', 'uxtheme.dll')) {
            $alternative = Join-Path $game $name
            if (Test-Path -LiteralPath $alternative -PathType Leaf) {
                $version = (Get-Item -LiteralPath $alternative).VersionInfo
                $description = "$($version.ProductName) $($version.FileDescription)"
                if ($description -match 'Ultimate.?ASI.?Loader') {
                    $installLoader = $false
                    break
                }
            }
        }
    }

    $otherDuplicates = @()
    foreach ($folder in @('plugins', 'scripts', 'update')) {
        $base = Join-Path $game $folder
        if (Test-Path -LiteralPath $base -PathType Container) {
            $locations = @($base)
            $locations += @(Get-ChildItem -LiteralPath $base -Directory -Force | ForEach-Object { $_.FullName })
            foreach ($location in $locations) {
                $duplicate = Join-Path $location 'RacingRivals.asi'
                if ($duplicate -ine $targetPlugin -and (Test-Path -LiteralPath $duplicate)) {
                    $otherDuplicates += $duplicate
                }
            }
        }
    }
    if ($otherDuplicates.Count -gt 0) {
        throw ("Another copy of Racing Rivals was found. Move or remove it before installing:`r`n" + ($otherDuplicates -join "`r`n"))
    }

    $hasConfig = Test-Path -LiteralPath $targetConfig -PathType Leaf

    $copies = New-Object System.Collections.ArrayList
    if ($installLoader) {
        [void]$copies.Add(@($sourceLoader, $loader))
    }
    [void]$copies.Add(@((Join-Path $sourcePlugin 'RacingRivals.asi'), $targetPlugin))

    if (-not $hasConfig) {
        [void]$copies.Add(@((Join-Path $sourcePlugin 'RacingRivals.ini'), $targetConfig))
    }
    foreach ($license in @(Get-ChildItem -LiteralPath $sourceLicenses -File)) {
        [void]$copies.Add(@($license.FullName, (Join-Path $targetLicenses $license.Name)))
    }

    Write-Host ''
    Write-Host "Install Racing Rivals into: $target"
    if ($hasConfig) { Write-Host 'Your existing settings and saved rivals will be preserved.' }
    if (-not $installLoader) { Write-Host 'The existing Ultimate ASI Loader will be kept.' }
    $confirm = ([string](Read-Host 'Continue? (Y/N)')).Trim()
    if ($confirm -notin @('y', 'yes')) {
        Write-Host 'Installation cancelled. No files were changed.'
        exit 0
    }
    if (Test-GameRunning $game) {
        throw 'Close Wreckfest 2 before installing or updating Racing Rivals.'
    }

    $affected = New-Object System.Collections.ArrayList
    foreach ($copy in $copies) {
        if (-not $affected.Contains($copy[1])) { [void]$affected.Add($copy[1]) }
    }

    foreach ($directory in @($plugins, $target, $targetLicenses)) {
        if ((Test-Path -LiteralPath $directory) -and -not (Test-Path -LiteralPath $directory -PathType Container)) {
            throw "$directory exists and is not a folder."
        }
    }
    foreach ($path in $affected) {
        if (Test-Path -LiteralPath $path) {
            $item = Get-Item -LiteralPath $path -Force
            if ($item.PSIsContainer) { throw "$path exists and is a folder." }
            if ($item.IsReadOnly) { throw "$path is read-only. Clear its read-only attribute and try again." }
        }
    }

    $backup = Join-Path ([System.IO.Path]::GetTempPath()) ('RacingRivals-install-' + [guid]::NewGuid().ToString('N'))
    [void][System.IO.Directory]::CreateDirectory($backup)
    $saved = @{}
    $n = 0
    foreach ($path in $affected) {
        if (Test-Path -LiteralPath $path -PathType Leaf) {
            $savedPath = Join-Path $backup ([string]$n)
            Copy-Verified $path $savedPath
            $saved[$path] = $savedPath
            $n++
        } else {
            $saved[$path] = $null
        }
    }

    $createdDirectories = New-Object System.Collections.ArrayList
    $changed = New-Object System.Collections.ArrayList
    try {
        foreach ($directory in @($plugins, $target, $targetLicenses)) {
            if (-not (Test-Path -LiteralPath $directory)) {
                [void][System.IO.Directory]::CreateDirectory($directory)
                [void]$createdDirectories.Add($directory)
            }
        }

        foreach ($copy in $copies) {
            [void]$changed.Add($copy[1])
            Copy-Verified $copy[0] $copy[1]
        }
    } catch {
        $failure = $_.Exception.Message
        $restoreFailed = $false
        for ($i = $changed.Count - 1; $i -ge 0; $i--) {
            $path = $changed[$i]
            try {
                if ($saved[$path]) {
                    $unchanged = (Test-Path -LiteralPath $path -PathType Leaf) -and
                                 ((Get-Hash $path) -eq (Get-Hash $saved[$path]))
                    if (-not $unchanged) {
                        Copy-Verified $saved[$path] $path
                    }
                } elseif (Test-Path -LiteralPath $path -PathType Leaf) {
                    [System.IO.File]::Delete($path)
                }
            } catch {
                $restoreFailed = $true
                Write-Host "Could not restore $path : $($_.Exception.Message)" -ForegroundColor Red
            }
        }
        for ($i = $createdDirectories.Count - 1; $i -ge 0; $i--) {
            $directory = $createdDirectories[$i]
            try {
                if ((Test-Path -LiteralPath $directory) -and @(Get-ChildItem -LiteralPath $directory -Force).Count -eq 0) {
                    [System.IO.Directory]::Delete($directory)
                }
            } catch { }
        }
        if ($restoreFailed) {
            $retained = $backup
            $backup = $null
            throw "$failure`r`nSome files could not be restored. Recovery copies are in $retained."
        }
        throw "$failure`r`nThe previous files were restored."
    }

    Write-Host ''
    Write-Host "Racing Rivals was installed in $target." -ForegroundColor Green
    Write-Host 'Set the graphics API to Direct3D 12 in the game settings.'
    Write-Host 'Start Wreckfest 2 from Steam.'
} catch {
    $exitCode = 1
    Write-Host ''
    Write-Host "Installation failed: $($_.Exception.Message)" -ForegroundColor Red
    Write-Host 'If Windows denied access, right-click "Install Racing Rivals.bat" and select Run as administrator.'
    Write-Host 'You can also install Racing Rivals manually using INSTALL.txt.'
} finally {
    if ($backup -and (Test-Path -LiteralPath $backup)) {
        Remove-Item -LiteralPath $backup -Recurse -Force -ErrorAction SilentlyContinue
    }
}
exit $exitCode
