param([switch]$Stop)

$ErrorActionPreference = 'Stop'

$src = @"
using System;
using System.Runtime.InteropServices;
public static class GH {
  [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
  public static extern IntPtr LoadLibraryW(string path);
  [DllImport("kernel32.dll", SetLastError=true)]
  public static extern IntPtr GetProcAddress(IntPtr mod, string name);

  [StructLayout(LayoutKind.Sequential)]
  public struct ResultDetails { public uint code; public IntPtr message; }

  [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
  public delegate ResultDetails StartGlobalHook(IntPtr pathmatch, IntPtr capfile, IntPtr opts);
  [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
  public delegate void StopGlobalHook();
  [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
  public delegate bool IsGlobalHookActive();
  [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
  public delegate bool CanGlobalHook();
}
"@
Add-Type -TypeDefinition $src

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$dir = Join-Path $root 'x64\Development'
Push-Location $dir
try {
    $mod = [GH]::LoadLibraryW((Join-Path $dir 'TinecmaTool.dll'))
    if ($mod -eq [IntPtr]::Zero) { throw "LoadLibrary failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }

    $can = [System.Runtime.InteropServices.Marshal]::GetDelegateForFunctionPointer([GH]::GetProcAddress($mod, 'RENDERDOC_CanGlobalHook'), [type][GH+CanGlobalHook])
    $active = [System.Runtime.InteropServices.Marshal]::GetDelegateForFunctionPointer([GH]::GetProcAddress($mod, 'RENDERDOC_IsGlobalHookActive'), [type][GH+IsGlobalHookActive])
    Write-Output "CanGlobalHook=$($can.Invoke()) IsGlobalHookActive=$($active.Invoke())"

    if ($Stop) {
        if ($active.Invoke()) {
            $stop = [System.Runtime.InteropServices.Marshal]::GetDelegateForFunctionPointer([GH]::GetProcAddress($mod, 'RENDERDOC_StopGlobalHook'), [type][GH+StopGlobalHook])
            $stop.Invoke()
            Write-Output 'Stopped global hook'
        }
        return
    }

    if ($active.Invoke()) { Write-Output 'Global hook already active'; return }

    $start = [System.Runtime.InteropServices.Marshal]::GetDelegateForFunctionPointer([GH]::GetProcAddress($mod, 'RENDERDOC_StartGlobalHook'), [type][GH+StartGlobalHook])

    # CaptureOptions = 10 bools (0-9), uint32 delayForDebugger (12-15, 4-byte aligned),
    # bool debugOutputMute (16), uint32 softMemoryLimit (20-23) => 24 bytes.
    # Defaults: allowVSync/allowFullscreen/debugOutputMute = 1, hookIntoChildren = 0.
    $allocState = [uint64]1 -shl 62
    $matchText = 'C:\Program Files (x86)\Steam\steamapps\common\Delta Force\Game\DeltaForce\Binaries\Win64\DeltaForceClient-Win64-Shipping.exe'
    $capText = 'C:\Users\yinqiangzhu\Desktop\DF_RDC_globalhook'
    $pmStr = [System.Runtime.InteropServices.Marshal]::StringToHGlobalAnsi($matchText)
    $cfStr = [System.Runtime.InteropServices.Marshal]::StringToHGlobalAnsi($capText)
    $opts = [System.Runtime.InteropServices.Marshal]::AllocHGlobal(24)
    $pm = [System.Runtime.InteropServices.Marshal]::AllocHGlobal(24)
    $cf = [System.Runtime.InteropServices.Marshal]::AllocHGlobal(24)
    [System.Runtime.InteropServices.Marshal]::WriteInt64($pm, 0, [int64]$pmStr.ToInt64())
    [System.Runtime.InteropServices.Marshal]::WriteInt64($pm, 8, [int64]$matchText.Length)
    [System.Runtime.InteropServices.Marshal]::WriteInt64($pm, 16, [int64]$allocState)
    [System.Runtime.InteropServices.Marshal]::WriteInt64($cf, 0, [int64]$cfStr.ToInt64())
    [System.Runtime.InteropServices.Marshal]::WriteInt64($cf, 8, [int64]$capText.Length)
    [System.Runtime.InteropServices.Marshal]::WriteInt64($cf, 16, [int64]$allocState)
    try {
        $bytes = New-Object byte[] 24
        $bytes[0] = 1   # allowVSync
        $bytes[1] = 1   # allowFullscreen
        $bytes[16] = 1  # debugOutputMute
        [System.Runtime.InteropServices.Marshal]::Copy($bytes, 0, $opts, 24)
        $res = $start.Invoke($pm, $cf, $opts)
        Write-Output ("StartGlobalHook result code=" + $res.code)
        if ($res.message -ne [IntPtr]::Zero) { Write-Output ("message=" + [System.Runtime.InteropServices.Marshal]::PtrToStringAnsi($res.message)) }
    } finally {
        [System.Runtime.InteropServices.Marshal]::FreeHGlobal($opts)
        [System.Runtime.InteropServices.Marshal]::FreeHGlobal($pm)
        [System.Runtime.InteropServices.Marshal]::FreeHGlobal($cf)
        [System.Runtime.InteropServices.Marshal]::FreeHGlobal($pmStr)
        [System.Runtime.InteropServices.Marshal]::FreeHGlobal($cfStr)
    }
    Write-Output ("IsGlobalHookActive now=" + $active.Invoke())
}
finally { Pop-Location }
