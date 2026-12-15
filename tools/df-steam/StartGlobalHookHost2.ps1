param(
    [int]$Seconds = 0,
    [string]$CapOpts = 'ababaaaaaaaaabaaaaaaaaaaaaabaaaaabaaaaaaaaaaaaaa'
)

$ErrorActionPreference = 'Stop'

$native = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Windows'
$orig = @{
    AppInit_DLLs = (Get-ItemProperty $native).AppInit_DLLs
    LoadAppInit_DLLs = (Get-ItemProperty $native).LoadAppInit_DLLs
}
$shim = 'C:\Users\YINQIA~1\AppData\Local\Temp\GRAPHI~1\x64\DEVELO~1\TINECM~2.DLL'

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$cmd = Join-Path $root 'x64\Development\TinecmaToolcmd.exe'
$match = 'C:\Program Files (x86)\Steam\steamapps\common\Delta Force\Game\DeltaForce\Binaries\Win64\DeltaForceClient-Win64-Shipping.exe'
$capfile = 'R:\DF_Captures\DF'
$log = Join-Path $env:TEMP 'TinecmaTool\df-gh-host.log'

Set-ItemProperty -Path $native -Name LoadAppInit_DLLs -Value 1
Set-ItemProperty -Path $native -Name AppInit_DLLs -Value $shim

Write-Output "AppInit_DLLs=$shim capopts=$CapOpts"

$psi = New-Object Diagnostics.ProcessStartInfo
$psi.FileName = $cmd
$psi.Arguments = ('globalhook --match "{0}" --capfile "{1}" --debuglog "{2}" --capopts "{3}"' -f $match, $capfile, $log, $CapOpts)
$psi.UseShellExecute = $false
$psi.RedirectStandardInput = $true
$psi.RedirectStandardOutput = $true
$psi.RedirectStandardError = $true
$psi.CreateNoWindow = $true
$proc = [Diagnostics.Process]::Start($psi)
Write-Output ("globalhook pid=" + $proc.Id)

Start-Sleep -Seconds 3
Write-Output ("running=" + (-not $proc.HasExited))

if ($Seconds -gt 0) {
    Start-Sleep -Seconds $Seconds
} else {
    # 无限期：前台窗口开着就一直持有 stdin 管道
    Write-Output '无限期长驻中（关闭本窗口或 Ctrl+C 结束）'
    $proc.WaitForExit()
    Write-Output ("globalhook exited rc=" + $proc.ExitCode)
    Write-Output ("stdout=" + $proc.StandardOutput.ReadToEnd())
    Write-Output ("stderr=" + $proc.StandardError.ReadToEnd())
}
if (-not $proc.HasExited) {
    try { $proc.StandardInput.Write('x'); $proc.StandardInput.Flush() } catch {}
    $proc.StandardInput.Close()
    if (-not $proc.WaitForExit(5000)) { $proc.Kill() }
    if ($Seconds -gt 0) {
        Write-Output ("stdout=" + $proc.StandardOutput.ReadToEnd())
        Write-Output ("stderr=" + $proc.StandardError.ReadToEnd())
    }
}

# 收尾一律还原为空值：宿主启动时若已有残留 shim 值，不能把它当"原值"恢复
Set-ItemProperty -Path $native -Name AppInit_DLLs -Value ''
Set-ItemProperty -Path $native -Name LoadAppInit_DLLs -Value 0
Write-Output 'registry restored (AppInit_DLLs cleared)'
