param([int]$Step = 0)
$ErrorActionPreference = 'Stop'
$src = @"
using System;
using System.Runtime.InteropServices;
public static class M {
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, IntPtr e);
}
"@
Add-Type -TypeDefinition $src
$ys = @(380, 440, 500, 560, 620, 680, 740, 800, 860, 920, 980, 1020)
$xs = @(700, 850, 1000, 1150, 1300, 1450, 1600, 1750, 1900)
$points = @()
foreach ($y in $ys) { foreach ($x in $xs) { $points += ,@($x,$y) } }
$i = $Step
while ($i -lt $points.Count) {
  $x = $points[$i][0]; $y = $points[$i][1]
  [M]::SetCursorPos($x,$y) | Out-Null
  Start-Sleep -Milliseconds 60
  [M]::mouse_event(0x0002,0,0,0,[IntPtr]::Zero)
  [M]::mouse_event(0x0004,0,0,0,[IntPtr]::Zero)
  Start-Sleep -Milliseconds 400
  $procs = Get-Process | Where-Object { $_.ProcessName -match 'DeltaForceClient-Win64-Shipping' }
  if ($procs) { Write-Output "GAME STARTED at click index $i ($x,$y): pid=$($procs.Id -join ',')"; exit 0 }
  $i++
}
Write-Output "swept $($points.Count) points, no game"
