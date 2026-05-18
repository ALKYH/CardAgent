param(
    [switch]$CurrentSessionOnly
)

$scriptsDir = Join-Path $env:APPDATA "Python\Python313\Scripts"
if (-not (Test-Path $scriptsDir)) {
    throw "Python user Scripts directory not found: $scriptsDir"
}

if ($CurrentSessionOnly) {
    if (-not (($env:PATH -split ';') -contains $scriptsDir)) {
        $env:PATH = "$scriptsDir;$env:PATH"
    }
    Write-Host "Added to current session PATH:"
    Write-Host "  $scriptsDir"
    return
}

$userPath = [System.Environment]::GetEnvironmentVariable("Path", "User")
$segments = @()
if ($userPath) {
    $segments = $userPath -split ';' | Where-Object { $_ -and $_.Trim() }
}

if ($segments -contains $scriptsDir) {
    Write-Host "User PATH already contains:"
    Write-Host "  $scriptsDir"
    return
}

$newPath = if ($userPath -and $userPath.Trim()) {
    "$scriptsDir;$userPath"
} else {
    $scriptsDir
}

[System.Environment]::SetEnvironmentVariable("Path", $newPath, "User")
Write-Host "Added to user PATH:"
Write-Host "  $scriptsDir"
Write-Host ""
Write-Host "Open a new terminal, then you can run:"
Write-Host "  cardagent-debug"
