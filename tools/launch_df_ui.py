import json
import os


def _load_launch_config():
    cfg = {
        "executable": r"F:\WeGame\wegame.exe",
        "workingDir": r"F:\WeGame",
        "commandLine": "",
        "hookIntoChildren": True,
        "autoTrigger": True,
    }
    cfg_path = os.environ.get("TINECMA_LAUNCH_CONFIG", "").strip()
    if cfg_path and os.path.isfile(cfg_path):
        try:
            with open(cfg_path, "r", encoding="utf-8-sig") as f:
                data = json.load(f)
            if isinstance(data, dict):
                if data.get("executable"):
                    cfg["executable"] = str(data["executable"])
                if "workingDir" in data and data["workingDir"] is not None:
                    cfg["workingDir"] = str(data["workingDir"])
                if "commandLine" in data and data["commandLine"] is not None:
                    cfg["commandLine"] = str(data["commandLine"])
                if "hookIntoChildren" in data:
                    cfg["hookIntoChildren"] = bool(data["hookIntoChildren"])
                if "autoTrigger" in data:
                    cfg["autoTrigger"] = bool(data["autoTrigger"])
        except Exception as exc:
            print("Failed to load TINECMA_LAUNCH_CONFIG: " + str(exc))
    return cfg


def launch_target():
    cfg = _load_launch_config()
    exe = cfg["executable"]
    working_dir = cfg["workingDir"] or os.path.dirname(exe)
    if not os.path.isfile(exe):
        print("Target executable not found: " + exe)
        return

    pyrenderdoc.ShowCaptureDialog()
    dialog = pyrenderdoc.GetCaptureDialog()
    settings = dialog.Settings()
    settings.inject = False
    settings.autoStart = False
    settings.executable = exe
    settings.workingDir = working_dir
    settings.commandLine = cfg["commandLine"]
    settings.options.hookIntoChildren = cfg["hookIntoChildren"]
    dialog.SetSettings(settings)

    if cfg["autoTrigger"]:
        print(
            "Launching target from TinecmaTool: "
            + exe
            + " (hookIntoChildren="
            + str(cfg["hookIntoChildren"])
            + ")"
        )
        dialog.TriggerCapture()
    else:
        print(
            "Capture dialog populated for: "
            + exe
            + " (autoTrigger=False, ready for manual Launch)."
        )


pyrenderdoc.Extensions().GetMiniQtHelper().InvokeOntoUIThread(launch_target)
