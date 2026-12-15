param([int]$Seconds = 900)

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
$capfile = 'C:\Users\yinqiangzhu\Desktop\DF_RDC_globalhook'
$log = Join-Path $env:TEMP 'TinecmaTool\df-gh-host.log'
$capopts = 'ababaaaaaaaaaaaaaaaaaaaaaaabaaaaabaaaaaaaaaaaaaa'

Set-ItemProperty -Path $native -Name LoadAppInit_DLLs -Value 1
Set-ItemProperty -Path $native -Name AppInit_DLLs -Value $shim

Write-Output "AppInit_DLLs=$shim"
Write-Output "hosting globalhook for $Seconds s (stdin pipe held open)"

$psi = New-Object Diagnostics.ProcessStartInfo
$psi.FileName = $cmd
$psi.Arguments = ('globalhook --match "{0}" --capfile "{1}" --debuglog "{2}" --capopts "{3}"' -f $match, $capfile, $log, $capopts)
$psi.UseShellExecute = $false
$psi.RedirectStandardInput = $true
$psi.RedirectStandardOutput = $true
$psi.RedirectStandardError = $true
$psi.CreateNoWindow = $true
$proc = [Diagnostics.Process]::Start($psi)
Write-Output ("globalhook pid=" + $proc.Id)

Start-Sleep -Seconds 3
Write-Output ("running=" + (-not $proc.HasExited))

# Keep stdin open; on exit write a byte so globalhook unblocks and cleans its shared memory.
Start-Sleep -Seconds $Seconds
if (-not $proc.HasExited) {
    try { $proc.StandardInput.Write('x'); $proc.StandardInput.Flush() } catch {}
    $proc.StandardInput.Close()
    if (-not $proc.WaitForExit(5000)) { $proc.Kill() }
    Write-Output ("stdout=" + $proc.StandardOutput.ReadToEnd())
    Write-Output ("stderr=" + $proc.StandardError.ReadToEnd())
}

Set-ItemProperty -Path $native -Name AppInit_DLLs -Value $orig.AppInit_DLLs
Set-ItemProperty -Path $native -Name LoadAppInit_DLLs -Value $orig.LoadAppInit_DLLs
Write-Output 'registry restored'
