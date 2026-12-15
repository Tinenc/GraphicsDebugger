param(
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$toolDll = Join-Path $root 'x64\Development\TinecmaTool.dll'
$proxyDir = $PSScriptRoot
$gameDir = 'C:\Program Files (x86)\Steam\steamapps\common\Delta Force\Game\DeltaForce\Binaries\Win64'
$desktop = [Environment]::GetFolderPath('DesktopDirectory')
$ini = Join-Path $desktop 'dxgi_proxy.ini'

$deployed = @('dxgi.dll', 'd3d12.dll', 'dxgi_proxy.ini')

if ($Uninstall) {
    foreach ($f in $deployed) {
        $p = Join-Path $gameDir $f
        if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force; Write-Output "removed $p" }
    }
    if (Test-Path -LiteralPath $ini) { Remove-Item -LiteralPath $ini -Force; Write-Output "removed $ini" }
    Write-Output 'Uninstalled. The Steam game files are back to their original state.'
    exit 0
}

if (-not (Test-Path -LiteralPath $toolDll)) { throw "Tool DLL not built: $toolDll" }
if (-not (Test-Path -LiteralPath $gameDir)) { throw "DF Steam install not found: $gameDir" }
foreach ($f in @('dxgi.dll', 'd3d12.dll')) {
    if (-not (Test-Path -LiteralPath (Join-Path $proxyDir $f))) { throw "Proxy not built: $f (run build.bat)" }
}

# Fail rather than overwrite a game file we did not put there.
foreach ($f in @('dxgi.dll', 'd3d12.dll')) {
    $p = Join-Path $gameDir $f
    if (Test-Path -LiteralPath $p) {
        $desc = (Get-Item -LiteralPath $p).VersionInfo.FileDescription
        if ($desc -notmatch 'GraphicsDebugger|TinecmaTool|DF proxy') {
            throw "Refusing to overwrite existing $p (description: $desc)"
        }
    }
}

Copy-Item (Join-Path $proxyDir 'dxgi.dll') (Join-Path $gameDir 'dxgi.dll') -Force
Copy-Item (Join-Path $proxyDir 'd3d12.dll') (Join-Path $gameDir 'd3d12.dll') -Force

$iniContent = @"
[proxy]
mode=renderdoc
rdoc_dll=$toolDll

[Capture]
mode=renderdoc
rdoc_dll=$toolDll
"@
[IO.File]::WriteAllText($ini, $iniContent, [Text.Encoding]::UTF8)
[IO.File]::WriteAllText((Join-Path $gameDir 'dxgi_proxy.ini'), $iniContent, [Text.Encoding]::UTF8)

Write-Output "Deployed proxies to: $gameDir"
Write-Output "Config: $ini (rdoc_dll=$toolDll)"
Write-Output 'Now launch Delta Force from Steam. Log: <Desktop>\dxgi_proxy.log'
Write-Output 'Capture: F12, or create <Desktop>\trigger_capture; output <Desktop>\DF_RDC_*.rdc'
Write-Output 'Rollback: powershell -ExecutionPolicy Bypass -File deploy.ps1 -Uninstall'
