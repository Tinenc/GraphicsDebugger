param([string]$Start = '2026-12-14 19:00:00', [string]$End = '2026-12-14 19:06:00')
$e = Get-WinEvent -FilterHashtable @{LogName='Security';Id=4688;StartTime=(Get-Date $Start);EndTime=(Get-Date $End)} -ErrorAction Stop
Write-Output ("EVENTS: " + $e.Count)
foreach ($ev in $e) {
  $x = [xml]$ev.ToXml()
  $d = @{}
  foreach ($n in $x.Event.EventData.Data) { $d[$n.Name] = $n.'#text' }
  $name = $d.NewProcessName
  if ($name -match 'Delta|Steam|Tinecma|gameoverlay|ACE|conhost|cmd.exe') {
    $pn = $d.ParentProcessName
    $pi = $pn.LastIndexOf('\')
    if ($pi -ge 0) { $pn = $pn.Substring($pi+1) }
    $cl = ($d.CommandLine -replace '\s+',' ')
    if ($cl.Length -gt 200) { $cl = $cl.Substring(0,200) }
    Write-Output ('{0} pid={1} parent={2} :: {3} :: {4}' -f $ev.TimeCreated.ToString('HH:mm:ss'), $d.NewProcessId, $pn, $name, $cl)
  }
}
