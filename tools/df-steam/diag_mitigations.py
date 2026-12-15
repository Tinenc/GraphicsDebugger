"""Read-only diagnostics: AppInit shim presence and process mitigation policies."""
import ctypes, sys
from ctypes import wintypes

k32 = ctypes.WinDLL('kernel32', use_last_error=True)

PROCESS_QUERY_INFORMATION = 0x0400
k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
k32.OpenProcess.restype = wintypes.HANDLE
k32.CloseHandle.argtypes = [wintypes.HANDLE]
k32.GetProcessMitigationPolicy.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, ctypes.c_size_t]
k32.GetProcessMitigationPolicy.restype = wintypes.BOOL

class U(ctypes.Union):
    _fields_ = [('Flags', wintypes.DWORD), ('raw', ctypes.c_uint64)]
class Mitig(ctypes.Structure):
    _anonymous_ = ('u',)
    _fields_ = [('u', U)]

# PROCESS_MITIGATION_POLICY values
policies = {
    0:'DEP', 1:'ASLR', 2:'DynamicCode', 3:'StrictHandleCheck', 4:'SystemCallDisable',
    5:'MitigationOptionsMask', 6:'ExtensionPointDisable', 7:'ControlFlowGuard',
    8:'Signature', 9:'FontDisable', 10:'ImageLoad', 11:'SystemCallFilter',
    12:'PayloadRestriction', 13:'ChildProcess', 14:'SideChannelIsolation',
    15:'UserShadowStack', 16:'RedirectionTrust',
}

def show(pid):
    h = k32.OpenProcess(PROCESS_QUERY_INFORMATION, False, pid)
    if not h:
        print('  OpenProcess failed', ctypes.get_last_error())
        return
    for n, name in policies.items():
        m = Mitig()
        if k32.GetProcessMitigationPolicy(h, n, ctypes.byref(m), ctypes.sizeof(m)):
            if m.Flags or m.raw:
                print('  %-22s flags=0x%08x raw=0x%016x' % (name, m.Flags, m.raw))
        else:
            err = ctypes.get_last_error()
            if err not in (87, 50):
                print('  %-22s query err=%d' % (name, err))
    k32.CloseHandle(h)

if __name__ == '__main__':
    import subprocess
    # module enumeration for a normal process to check AppInit shim
    p = subprocess.run(['powershell','-NoProfile','-Command',
        "Get-Process | Where-Object {$_.ProcessName -eq 'notepad' -or $_.ProcessName -eq 'mspaint'} | ForEach-Object { $_.Modules | Where-Object {$_.ModuleName -match 'Tinecma'} | ForEach-Object { \"$($_.ModuleName) in $($_.FileName)\" } }"],
        capture_output=True, text=True)
    print('shim check:', p.stdout.strip() or 'NONE')
    for a in sys.argv[1:]:
        print('pid', a)
        show(int(a, 0))
