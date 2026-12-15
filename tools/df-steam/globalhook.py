"""Run inside qTinecmaTool.exe (--ui-script) to start the AppInit_DLLs global hook."""
import pyrenderdoc

out = r"C:\Users\yinqiangzhu\Desktop\df_globalhook_result.txt"

def log(msg):
    with open(out, "a", encoding="utf-8") as f:
        f.write(str(msg) + "\n")
    print(msg)

log("CanGlobalHook: %s" % pyrenderdoc.CanGlobalHook())
log("IsGlobalHookActive: %s" % pyrenderdoc.IsGlobalHookActive())

match = r"C:\Program Files (x86)\Steam\steamapps\common\Delta Force\Game\DeltaForce\Binaries\Win64\DeltaForceClient-Win64-Shipping.exe"
capfile = r"C:\Users\yinqiangzhu\Desktop\DF_RDC_globalhook"

opts = pyrenderdoc.CaptureOptions()
opts.hookIntoChildren = False

try:
    res = pyrenderdoc.StartGlobalHook(match, capfile, opts)
    log("StartGlobalHook: %s" % (res.result if hasattr(res, "result") else res))
except Exception as e:
    log("StartGlobalHook exception: %r" % (e,))

log("IsGlobalHookActive now: %s" % pyrenderdoc.IsGlobalHookActive())
