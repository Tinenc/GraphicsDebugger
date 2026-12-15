import os


def launch_steam():
    """Steam 版 DF 必须由 Steam 客户端拉起，否则 df_launcher 会提示并拒绝启动。

    这里让工具以「启动式捕获 + 子进程捕获」启动 steam.exe，并带
    steam://rungameid/2507950 参数，使整条启动链都在工具钩子之下。
    """
    steam = r"C:\Program Files (x86)\Steam\steam.exe"
    if not os.path.isfile(steam):
        print("Steam executable not found: " + steam)
        return
    pyrenderdoc.ShowCaptureDialog()
    dialog = pyrenderdoc.GetCaptureDialog()
    settings = dialog.Settings()
    settings.inject = False
    settings.autoStart = False
    settings.executable = steam
    settings.workingDir = r"C:\Program Files (x86)\Steam"
    settings.commandLine = "steam://rungameid/2507950"
    settings.options.hookIntoChildren = True
    dialog.SetSettings(settings)
    print("Launching Steam (app 2507950) from TinecmaTool with child-process capture enabled.")
    dialog.TriggerCapture()


pyrenderdoc.Extensions().GetMiniQtHelper().InvokeOntoUIThread(launch_steam)
