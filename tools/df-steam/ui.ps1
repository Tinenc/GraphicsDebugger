param([string]$Action = 'windows', [int]$X = 0, [int]$Y = 0, [string]$Text = '', [int]$TargetPid = 0)
$ErrorActionPreference = 'Stop'
$src = @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class U {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr h, EnumProc p, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, IntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint f, IntPtr e);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
}
"@
Add-Type -TypeDefinition $src
function Dump($h, $depth) {
  $out = New-Object System.Collections.ArrayList
  $sb = New-Object Text.StringBuilder 512
  [U]::GetWindowTextW($h, $sb, 512) | Out-Null
  $cn = New-Object Text.StringBuilder 256
  [U]::GetClassNameW($h, $cn, 256) | Out-Null
  $r = New-Object U+RECT
  [U]::GetWindowRect($h, [ref]$r) | Out-Null
  $pid2 = [uint32]0
  [U]::GetWindowThreadProcessId($h, [ref]$pid2) | Out-Null
  $vis = [U]::IsWindowVisible($h)
  if ($vis -and ($r.Right -gt $r.Left)) {
    [void]$out.Add(('{0}hwnd={1} pid={2} rect=({3},{4},{5},{6}) class={7} title={8}' -f (' ' * $depth), $h, $pid2, $r.Left, $r.Top, $r.Right, $r.Bottom, $cn.ToString(), $sb.ToString()))
  }
  return $out
}
if ($Action -eq 'windows') {
  $lines = New-Object System.Collections.ArrayList
  $cb = [U+EnumProc]{ param($h, $l) foreach($x in (Dump $h 0)) { [void]$lines.Add($x) }; return $true }
  [U]::EnumWindows($cb, [IntPtr]::Zero) | Out-Null
  $lines
} elseif ($Action -eq 'children') {
  $cb = [U+EnumProc]{ param($h, $l) Dump $h 2; return $true }
  $top = [U+EnumProc]{ param($h, $l)
    $p = [uint32]0; [U]::GetWindowThreadProcessId($h, [ref]$p) | Out-Null
    if ($p -eq $TargetPid) { Dump $h 0; [U]::EnumChildWindows($h, $cb, [IntPtr]::Zero) | Out-Null }
    return $true }
  [U]::EnumWindows($top, [IntPtr]::Zero) | Out-Null
} elseif ($Action -eq 'click') {
  [U]::SetCursorPos($X, $Y) | Out-Null
  Start-Sleep -Milliseconds 150
  [U]::mouse_event(0x0002, 0, 0, 0, [IntPtr]::Zero)
  [U]::mouse_event(0x0004, 0, 0, 0, [IntPtr]::Zero)
  Write-Output "clicked $X,$Y"
} elseif ($Action -eq 'key') {
  [U]::keybd_event([byte]$X, 0, 0, [IntPtr]::Zero)
  [U]::keybd_event([byte]$X, 0, 2, [IntPtr]::Zero)
  Write-Output "key $X"
}
