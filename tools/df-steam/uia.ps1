param([int]$TargetPid = 0, [int]$Max = 100)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
if ($TargetPid -eq 0) { $TargetPid = (Get-Process df_launcher | Select-Object -First 1).Id }
$h = (Get-Process -Id $TargetPid).MainWindowHandle
Write-Output ("hwnd=" + $h)
try {
  $root = [System.Windows.Automation.AutomationElement]::FromHandle($h)
  Write-Output ("root name=" + $root.Current.Name + " class=" + $root.Current.ClassName)
  $cond = [System.Windows.Automation.Condition]::TrueCondition
  $all = $root.FindAll([System.Windows.Automation.TreeScope]::Descendants, $cond)
  Write-Output ("elements=" + $all.Count)
  $n = 0
  foreach ($e in $all) {
    $r = $e.Current.BoundingRectangle
    if ($r.Width -gt 0 -and $n -lt $Max) {
      Write-Output ('{0} name="{1}" class={2} rect=({3},{4},{5},{6})' -f $e.Current.ControlType.ProgrammaticName, $e.Current.Name, $e.Current.ClassName, [int]$r.X, [int]$r.Y, [int]$r.Width, [int]$r.Height)
      $n++
    }
  }
} catch { Write-Output ('ERR ' + $_.Exception.Message) }
