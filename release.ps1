# Builds VisualTimer.exe locally into dist/, tags $Version, and pushes to GitHub.
# GitHub Actions (.github/workflows/release.yml) automatically builds and attaches
# the release binaries on tag push (pass -UploadLocal to also upload local builds).
param(
    [string]$Version = "v1.1.0",
    [string]$NotesFile = "",
    [switch]$UploadLocal
)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

& "$PSScriptRoot\build.ps1"

New-Item -ItemType Directory -Force dist | Out-Null
Copy-Item build\VisualTimer.exe dist\VisualTimer.exe -Force

$zip = "dist\VisualTimer-$Version-win64.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path build\VisualTimer.exe, README.md, LICENSE -DestinationPath $zip

Write-Host "Packaged locally:"
Write-Host "  - dist\VisualTimer.exe"
Write-Host "  - $zip"

git tag -f $Version
git push origin main
git push origin $Version --force

Write-Host ""
Write-Host "Pushed $Version -> GitHub Actions will build and publish the release automatically:"
Write-Host "  https://github.com/shashika-mora/VisualTimer/actions"

if ($UploadLocal -or ($NotesFile -and (Test-Path $NotesFile))) {
    $ErrorActionPreference = 'Continue'
    $null = gh auth status 2>&1
    $ghAuthed = ($LASTEXITCODE -eq 0)
    if (-not $ghAuthed -and -not $env:GH_TOKEN) {
        $c = "protocol=https`nhost=github.com`n" | git credential fill 2>$null
        $m = $c | Select-String '^password=(.+)$'
        if ($m) { $env:GH_TOKEN = $m.Matches.Groups[1].Value }
    }
    $ErrorActionPreference = 'Stop'

    if ($ghAuthed -or $env:GH_TOKEN) {
        $ErrorActionPreference = 'Continue'
        $null = gh release view $Version 2>&1
        $exists = ($LASTEXITCODE -eq 0)
        $ErrorActionPreference = 'Stop'

        if ($UploadLocal) {
            if ($exists) {
                gh release upload $Version dist\VisualTimer.exe $zip --clobber
            } elseif ($NotesFile -and (Test-Path $NotesFile)) {
                gh release create $Version dist\VisualTimer.exe $zip --title "Visual Timer $Version" --notes-file $NotesFile
            } else {
                gh release create $Version dist\VisualTimer.exe $zip --title "Visual Timer $Version" --generate-notes
            }
        } elseif ($exists -and $NotesFile -and (Test-Path $NotesFile)) {
            gh release edit $Version --title "Visual Timer $Version" --notes-file $NotesFile
        }
    }
}
