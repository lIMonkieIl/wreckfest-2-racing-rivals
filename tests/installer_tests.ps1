param([Parameter(Mandatory)][string]$Package)

$ErrorActionPreference = 'Stop'
$temp = Join-Path ([System.IO.Path]::GetTempPath()) ('racing-rivals-installer-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $temp | Out-Null

function Invoke-Installer([string]$Game, [string]$Confirm = 'Y') {
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $inputText = "$Game`r`n$Confirm`r`n"
    $output = $inputText | & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $temp 'package\Install-RacingRivals.ps1') 2>&1
    $code = $LASTEXITCODE
    $ErrorActionPreference = $previous
    return [pscustomobject]@{ Code = $code; Output = ($output -join "`n") }
}
function Assert([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw "Failed: $Message" }
    Write-Output "Passed: $Message"
}
function New-Game([string]$Name) {
    $game = Join-Path $temp $Name
    New-Item -ItemType Directory -Path $game | Out-Null
    Set-Content -LiteralPath (Join-Path $game 'Wreckfest2.exe') -Value 'test'
    return $game
}

try {
    Expand-Archive -LiteralPath $Package -DestinationPath (Join-Path $temp 'package')
    $g = New-Game 'game one'
    $r = Invoke-Installer $g
    if ($r.Code -ne 0) { Write-Output $r.Output }
    Assert ($r.Code -eq 0) 'fresh installation'
    Assert (Test-Path -LiteralPath "$g\plugins\RacingRivals\RacingRivals.asi") 'plugin installed'
    Assert (Test-Path -LiteralPath "$g\version.dll") 'loader installed'

    Set-Content -LiteralPath "$g\plugins\RacingRivals\RacingRivals.ini" -Value 'custom settings'
    Set-Content -LiteralPath "$g\plugins\RacingRivals\ManualRivals.txt" -Value 'Alex'
    $r = Invoke-Installer $g
    Assert ($r.Code -eq 0) 'reinstallation'
    Assert ((Get-Content -LiteralPath "$g\plugins\RacingRivals\RacingRivals.ini") -eq 'custom settings') 'settings preserved'
    Assert ((Get-Content -LiteralPath "$g\plugins\RacingRivals\ManualRivals.txt") -eq 'Alex') 'saved rivals preserved'

    $g2 = New-Game 'game two'
    New-Item -ItemType Directory -Path "$g2\plugins\OtherMod" -Force | Out-Null
    Copy-Item -LiteralPath "$temp\package\Copy into game folder\version.dll" -Destination "$g2\version.dll"
    Set-Content -LiteralPath "$g2\plugins\OtherMod\OtherMod.asi" -Value 'existing mod'
    $r = Invoke-Installer $g2
    Assert ($r.Code -eq 0 -and $r.Output -match 'existing Ultimate ASI Loader will be kept') 'existing loader reused'
    Assert ((Get-Content -LiteralPath "$g2\plugins\OtherMod\OtherMod.asi") -eq 'existing mod') 'other mod preserved'

    $g3 = New-Game 'game three'
    Set-Content -LiteralPath "$g3\version.dll" -Value 'different loader'
    $r = Invoke-Installer $g3
    Assert ($r.Code -ne 0) 'conflicting loader rejected'
    Assert ((Get-Content -LiteralPath "$g3\version.dll") -eq 'different loader') 'conflicting loader preserved'
    Assert (-not (Test-Path -LiteralPath "$g3\plugins")) 'no files installed after conflict'

    $g4 = New-Game 'game four'
    $r = Invoke-Installer $g4 'N'
    Assert ($r.Code -eq 0 -and -not (Test-Path -LiteralPath "$g4\plugins")) 'cancellation leaves folder unchanged'
} finally {
    $resolved = [System.IO.Path]::GetFullPath($temp)
    $parent = [System.IO.Path]::GetFullPath([System.IO.Path]::GetTempPath())
    if ($resolved.StartsWith($parent) -and (Split-Path -Leaf $resolved).StartsWith('racing-rivals-installer-')) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
