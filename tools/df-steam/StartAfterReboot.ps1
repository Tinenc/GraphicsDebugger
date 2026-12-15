param([int]$Seconds = 0, [switch]$Stop)

$ErrorActionPreference = 'Stop'
$native = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Windows'

if ($Stop) {
    Get-Process -Name TinecmaToolcmd -ErrorAction SilentlyContinue | Stop-Process -Force
    & reg.exe import "$env:TEMP\RenderDoc_RestoreGlobalHook.reg" 2>&1 | Out-String
    Write-Output 'hook stopped, registry restored'
    return
}

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$admin = (New-Object Security.Principal.WindowsPrincipal($id)).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { throw '请以管理员身份运行 PowerShell' }

$hostScript = Join-Path $PSScriptRoot 'StartGlobalHookHost2.ps1'
Write-Output "启动长驻宿主: $hostScript -Seconds $Seconds (0 = 无限期，直到关窗口或 -Stop)"
Write-Output '进地图后按 F12 抓帧；日志: %TEMP%\TinecmaTool\df-gh-host.log'
Write-Output "停止: powershell -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Stop"
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $hostScript -Seconds $Seconds
