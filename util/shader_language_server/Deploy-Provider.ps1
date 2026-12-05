[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$ApplicationDirectory,
    [string]$ArchivePath = "",
    [switch]$VerifyOnly
)

$ErrorActionPreference = "Stop"
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$manifest = Get-Content -LiteralPath (Join-Path $PSScriptRoot "provider.json") -Raw | ConvertFrom-Json
$python = $null
foreach ($candidate in @(
    $env:BREAD_BUILD_PYTHON,
    (Join-Path $repoRoot "replaylab\.venv\Scripts\python.exe"),
    (Join-Path $repoRoot "replaylab\output\build-inputs\environment\Scripts\python.exe")
)) {
    if ($candidate -and (Test-Path -LiteralPath $candidate)) {
        $python = $candidate
        break
    }
}
if (-not $python) {
    $pyLauncher = Get-Command py.exe -ErrorAction SilentlyContinue
    if ($pyLauncher) {
        $resolved = (& $pyLauncher.Source -3 -c "import sys; print(sys.executable)" 2>$null | Select-Object -First 1)
        if ($LASTEXITCODE -eq 0 -and $resolved -and (Test-Path -LiteralPath $resolved.Trim())) {
            $python = $resolved.Trim()
        }
    }
}
if (-not $python) {
    $pythonCommand = Get-Command python.exe -All -ErrorAction SilentlyContinue |
        Where-Object { $_.Source -and ($_.Source -notmatch '\\Microsoft\\WindowsApps\\python\.exe$') } |
        Select-Object -First 1
    if (-not $pythonCommand) {
        throw "No usable Python interpreter found (skipped WindowsApps alias). Install Python 3 or set BREAD_BUILD_PYTHON."
    }
    $python = $pythonCommand.Source
}
$script = Join-Path $PSScriptRoot "deploy_provider.py"
$application = [System.IO.Path]::GetFullPath($ApplicationDirectory)
# Verifying an already installed bundle avoids rewriting a running language server.
$previousErrorAction = $ErrorActionPreference
$ErrorActionPreference = "Continue"
& $python $script --application $application --verify-only 2>$null
$verified = $LASTEXITCODE -eq 0
$ErrorActionPreference = $previousErrorAction
if ($verified) { exit 0 }
if ($VerifyOnly) { throw "The packaged Shader language server or its licenses are missing or changed." }
if (-not $ArchivePath) { $ArchivePath = $env:BREAD_SHADER_LANGUAGE_SERVER_ARCHIVE }
if (-not $ArchivePath) {
    $ArchivePath = Join-Path $env:LOCALAPPDATA "Bread\provider-cache\slang-$($manifest.version)-$($manifest.platform).zip"
}
if (-not (Test-Path -LiteralPath $ArchivePath)) {
    throw "Pinned Shader language-server archive is unavailable. Download $($manifest.archive_url), then run Deploy-Provider.ps1 -ApplicationDirectory `"$application`" -ArchivePath <archive>. Builds never download dependencies silently."
}
& $python $script --archive $ArchivePath --application $application
if ($LASTEXITCODE -ne 0) { throw "Shader language-server deployment failed (exit $LASTEXITCODE)." }
& $python $script --application $application --verify-only
if ($LASTEXITCODE -ne 0) { throw "Shader language-server verification failed (exit $LASTEXITCODE)." }
