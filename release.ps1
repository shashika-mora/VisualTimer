# Builds VisualTimer.exe, packages release artifacts in dist/, pushes to origin,
# and creates/updates the GitHub Release (if `gh` CLI or Git Credential Manager is available).
param(
    [string]$Version = "v1.1.0",
    [string]$NotesFile = ""
)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

& "$PSScriptRoot\build.ps1"

New-Item -ItemType Directory -Force dist | Out-Null
Copy-Item build\VisualTimer.exe dist\VisualTimer.exe -Force

$zip = "dist\VisualTimer-$Version-win64.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path build\VisualTimer.exe, README.md, LICENSE -DestinationPath $zip

Write-Host "Packaged:"
Write-Host "  - dist\VisualTimer.exe"
Write-Host "  - $zip"

# Resolve GitHub auth via gh CLI or Git Credential Manager fallback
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
    git tag -f $Version
    git push origin main
    git push origin $Version --force

    $ErrorActionPreference = 'Continue'
    $null = gh release view $Version 2>&1
    $exists = ($LASTEXITCODE -eq 0)
    $ErrorActionPreference = 'Stop'

    if ($exists) {
        gh release upload $Version dist\VisualTimer.exe $zip --clobber
    } elseif ($NotesFile -and (Test-Path $NotesFile)) {
        gh release create $Version dist\VisualTimer.exe $zip --title "Visual Timer $Version" --notes-file $NotesFile
    } else {
        gh release create $Version dist\VisualTimer.exe $zip --title "Visual Timer $Version" --generate-notes
    }
} else {
    Write-Host ""
    Write-Host "Note: GitHub CLI (gh) is not logged in. To publish the release:"
    Write-Host "  git tag $Version && git push origin main --tags"
    Write-Host "  (GitHub Actions will automatically build and publish the release!)"
    Write-Host "Or upload dist\VisualTimer.exe and $zip directly at:"
    Write-Host "  https://github.com/shashika-mora/VisualTimer/releases/new?tag=$Version"
}
