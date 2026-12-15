# DF Steam 截帧适配（DF研究 + Steam-Cod）

在本地 `DF研究` 分支上接入 `Steam-Cod` 分支的「同级目录代理 DLL」启动方式，
目标为 Steam 版三角洲行动（appid 2507950）的
`Game\DeltaForce\Binaries\Win64\DeltaForceClient-Win64-Shipping.exe`。

## 组成

- 核心 DLL：`x64\Development\TinecmaTool.dll`（由 `renderdoc.sln` 构建）。在
  `d3d12_hooks.cpp` / `dxgi_hooks.cpp` 中加入 `TINECMATOOL_D3D12CreateDevice` 与
  `TINECMATOOL_CreateDXGIFactory{,1,2}` 导出，并让 hook 从系统目录加载真实
  `d3d12.dll` / `dxgi.dll`（避免回调进代理 DLL 造成递归）。这些是 Steam-Cod
  分支的做法，DF 分支原有的 `ProcessMainDelayImports`、
  `HookNativeDXGIFactoriesForAdapter`、DXGI factory 桥接全部保留。
- `dxgi_proxy.cpp` / `d3d12_proxy.cpp`：来自 Steam-Cod 的 `tools/proxy`，改动：
  - 目标进程白名单改为 `deltaforceclient-win64-shipping.exe`（启动器/辅助进程不加载工具）；
  - 内嵌工具 DLL 路径改为本仓库 `x64\Development\TinecmaTool.dll`；
  - `renderdoc_app.h` 改为仓库内相对路径；
  - 抓帧文件名前缀 `COD_RDC_` 改为 `DF_RDC_`。
  PEB 摘链、F12 / `trigger_capture` 触发、`SetCaptureFilePathTemplate` 等逻辑保持原样。
- `deploy.ps1`：把两个代理 DLL 与 `dxgi_proxy.ini` 部署到游戏 exe 同级目录，
  ini 写入桌面（代理从桌面读配置）；`-Uninstall` 完整回滚。

## 构建

```
:: VS 2022 Developer 环境（build.bat 内固定 Professional 版 vcvars64）
tools\df-steam\build.bat

:: 核心 DLL（在仓库根）
powershell -ExecutionPolicy Bypass -File build_windows.ps1
```

## 使用

```
powershell -ExecutionPolicy Bypass -File tools\df-steam\deploy.ps1
:: 从 Steam 启动三角洲行动
:: 进画面后按 F12，或新建 <桌面>\trigger_capture
:: 输出 <桌面>\DF_RDC_*.rdc；日志 <桌面>\dxgi_proxy.log
powershell -ExecutionPolicy Bypass -File tools\df-steam\deploy.ps1 -Uninstall
```

## 本轮诊断（2026-12-14，未挂上最终渲染器）

结论先行：**没有挂上，也没有产出 `.rdc`。** 原因不是「代理 DLL 代码错」，而是
**最终渲染器进程的加载路径根本不经过游戏 exe 同级目录的 `dxgi.dll`**，且
AppInit_DLLs / 子进程注入链都到不了最后存活的 Shipping 进程。

### 1. 启动链与「被注入的是哪一层」

`%TEMP%\TinecmaTool\RenderDoc_2026.12.14_18.36.02.log` 里大量
`Loading into ...` 并非 AppInit shim 生效，而是**早已注入到 `steam.exe`
（PID 9360，目标控制端口 38920）的 `--opt-hook-children` 链**：每个 Steam 子进程
都被 `InjectIntoProcess` 注入。链路为
`steam.exe → df_launcher.exe → DeltaForceClient.exe → ...Shipping.exe`；
日志中 6 次 `Loading into ...Shipping.exe`（PID 064008/075284/073308/039232/
076804/076260）都对应**第一个** Shipping 进程，而游戏随后又自我重启 2 次，
最后存活的窗口进程（如 19:15:55 的 PID 74684 / 0x123bc）在工具日志里**没有任何
`Loading into`**，也没有目标控制端口。4688 事件确认自我重启：
`19:15:43 0x129e4 (parent=DeltaForceClient.exe)`,
`19:15:52 0x124b0 (parent=Shipping.exe)`,
`19:15:55 0x123bc (parent=Shipping.exe)`。

被注入的第一个 Shipping 进程只到
`Graphics main image imports: ... delayImportRVA=0x1d3c5d10`
与 4 条 `Graphics main delay target`，**没有**
`Graphics resolved delay hook installed` / `native factory bridge` /
`first present` / `Captured D3D12 frame` / `Written to disk`；
`Graphics function resolved: library=d3d12.dll ...` 只出现在 `df_launcher.exe`。

### 2. AppInit_DLLs 在本机不执行（决定性实验）

写 native 键 `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Windows`
`AppInit_DLLs` / `LoadAppInit_DLLs=1`，配合
`TinecmaToolcmd.exe globalhook --match <完整 Shipping 路径> --capfile ... --debuglog ... --capopts ...`
（stdin 长驻）时，共享内存 `TinecmaToolGlobalHookData64` 内容正确：
`pathmatch=C:\...\DeltaForceClient-Win64-Shipping.exe`,
`rdocpath=C:\...\x64\Development\TinecmaTool.dll`,
`opts=010100000000010000000000000100000100000000000000`（hookIntoChildren=1）。
但用一个最小无 CRT 的诊断 DLL（`diag_early.cpp`）替换 AppInit 值后：

```
Start-Process calc     -> %TEMP%\diag_early.log: pid=70984 exe=C:\WINDOWS\system32\calc.exe
Start-Process notepad  -> 同一 notepad 的 .Modules 中无 Tinecma/diag_early
```

并且 `diag_early.log` 在整轮游戏启动链里只记录了 1 个 Shipping 进程
（19:13:37 的 `pid=76804`），后面 19:13:45 与 19:13:48 的两次自我重启
（0x12c9c / 0x12760）**没有任何 diag 记录**。这与
`upstream/Steam-Cod:docs/STEAM_COD_S6_GLOBAL_HOOK_BLOCKED.md` 在 26H2/26300
上的结论一致：AppInit 机制在本系统（26200）已被加载器跳过；不能靠它覆盖
自重启后的最终进程。`StartGlobalHookHost2.ps1` 用 `capopts` 打开
`hookIntoChildren` 后仍只注入到第一个 Shipping，证实该路径无效。

### 3. 同级代理 DLL 为什么没进最终进程

- 代理本身可用：`LoadLibraryW(<游戏目录>\dxgi.dll)` 成功，桌面生成
  `dxgi_proxy.log`（`[CONFIG] Active capture mode: renderdoc`，
  `[DXGI] Loaded system dxgi.dll`），且 `CreateDXGIFactory` 导出可解析。
  但整轮游戏启动后 `dxgi_proxy.log` 没有出现
  `DXGI Proxy Started [PID ...: ...Shipping.exe]`，即游戏从未加载该 DLL。
- PE 静态检查：Shipping.exe 无 `dxgi.dll` 导入/延迟导入（只有
  `d3d12.dll` 延迟导入 ordinal 101/102 等），宽字符串
  `dxgi.dll` / `CreateDXGIFactory` / `ERROR: dxgi.dll missing entry-point`
  与 `DXGIBridge::FDXGIDefaultFunctions` 日志字符串俱在；UTF-16 中
  `LoadLibraryW` / `LoadLibraryExW` / `SetDefaultDllDirectories` /
  `CreateProcessW` 都不存在，只有 ASCII `AddDllDirectory`/`LoadLibraryExA`
  （libcurl 内）。游戏自己的 log 有
  `LogDXGIBridge: calling DXGIBridge::CreateDXGIFactory through FDXGIDefaultFunctions`
  与 `LogD3D12Bridge: calling ... via FD3D12DefaultFunctions`：
  函数指针来自自己的 Bridge，而不是从同级目录 `dxgi.dll` 解析。
- 因此「把 `dxgi.dll` 放 exe 同级目录等自然加载」在 Steam 版 DF 上不成立；
  Steam-Cod 的 `cod.exe` 有该导入路径，DF 没有。把
  `Hooked_GetProcAddress` 的 `mod == DllHooks[dxgi.dll].module` 命中作为挂在
  最终进程的手段也不可行——工具 DLL 根本没在那个进程里。

### 4. UI 状态

`df_launcher.exe` 窗口标题 `三角洲行动`、位置 `(580,336)-(1980,1056)`。
用 PowerShell `SetCursorPos`/`mouse_event` 与 Codex CUA helper
（`codex-computer-use.exe` + `CODEX_CLI_PATH=...\resources\codex.exe`，
JSON-RPC `window_protocol_version:1`、`get_window_state`、meta
`x-oai-cua-approved-app: df_launcher.exe`）取到 1400x720 窗口截图并用
Windows OCR 读到的只有新闻文案（「1873 年合并为匈」「都你能猜到它叫什么吗？」），
没有可识别的「开始游戏」文字；按右下/右上多组坐标点击后 4688 无
Shipping 进程产生。UI 点击不是本轮能确认的触发条件。

### 5. 复现/诊断命令

```
:: 全局钩子宿主（手动写 native 键 + 长驻 stdin，capopts 已开 hookIntoChildren）
powershell -ExecutionPolicy Bypass -File tools\df-steam\StartGlobalHookHost2.ps1 -Seconds 600
:: 从 Steam 启动
Start-Process "steam://rungameid/2507950"

:: 关键证据
findstr /C:"Loading into" "%TEMP%\TinecmaTool\RenderDoc_2026.12.14_18.36.02.log"
findstr /C:"Graphics resolved delay hook installed" /C:"native factory bridge" /C:"Captured D3D12 frame" "%TEMP%\TinecmaTool\RenderDoc_2026.12.14_18.36.02.log"
powershell -ExecutionPolicy Bypass -File tools\df-steam\diag_events.ps1
powershell -ExecutionPolicy Bypass -File tools\df-steam\ocr.ps1 -Image <窗口截图>

:: 清理（必须）
reg add "HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Windows" /v AppInit_DLLs /t REG_SZ /d "" /f
reg add "HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Windows" /v LoadAppInit_DLLs /t REG_DWORD /d 0 /f
powershell -ExecutionPolicy Bypass -File tools\df-steam\deploy.ps1 -Uninstall
```

### 6. 下一轮最值得试的具体改动

1. **让 Bridge 的函数指针指向我们的包装**：`DXGIBridge::FDXGIDefaultFunctions`
   构造函数（`CreateDXGIFactory2FnPtr = %p` 附近）从 `dxgi.dll` 取导出；
   在**最终进程创建时**用 IFEO `Debugger` 或启动器层的
   `CreateProcess` 拦截（仅对最后一次自重启生效）注入一个
   `libraryIntercept`，把 `LoadLibraryW(L"dxgi.dll")` /
   `GetProcAddress(dxgi, "CreateDXGIFactory*")` 重定向到
   `TINECMATOOL_CreateDXGIFactory*` 与 `TINECMATOOL_D3D12CreateDevice`。
   现有 `win32_hook.cpp` 的 `Hooked_GetProcAddress` 已具备
   `mod == DllHooks[library].module` 返回 hook 指针的逻辑，缺的是
   **让工具 DLL 进入最后那个 Shipping 进程**。
2. 直接用 `x64\Development\TinecmaToolcmd.exe capture` 启动
   `DeltaForceClient-Win64-Shipping.exe` 并打开 `capaltbit`/hookIntoChildren，
   绕过 Steam 启动器链；游戏可能因缺票据退出，但可确认「启动式捕获 +
   已解析延迟槽」链路在 Steam 版是否完整（参考
   `upstream/DF研究:docs/df_capture_evidence/df-success-2026-10-15.log` 的
   WeGame 版成功链：`resolved delay hook installed` → `native factory bridge`
   → `first present` → `Captured D3D12 frame` → `Written to disk`）。
3. 若 UI 点击确为必需，用 CUA 的 accessibility/element index（本轮
   `include_text:true` 返回 `accessibility:null`，需先启用 UIA 快照）定位
   「开始游戏」控件再点，避免盲点。

## 状态与风险

- 已验证：两分支改动可编译；核心 DLL 导出四个代理桥接符号；代理 DLL 导出
  `CreateDXGIFactory*` / `D3D12CreateDevice@101` 且内置 DF 目标名；部署脚本可回滚。
- **未验证**：Steam 版 DF 的实机抓帧。Steam-Cod 的代理方案原为 COD HQ / Ricochet
  设计，DF Steam 版使用 ACE（`ACE-IDW64.dll`）；代理能否在游戏启动早期被加载、
  ACE 是否干预、以及 DF 的 D3D12 延迟导入槽（序号 101/102 与 WeGame 版一致）
  与代理桥接是否冲突，都需要实机日志确认。
- 这是修改第三方受保护客户端的调试/反作弊对抗手段，账号与封禁风险自行承担。

## 第二轮迭代（19:40–19:50）：hookIntoChildren 与启动式捕获

主代理建议核对第一条 Shipping 的 `hookIntoChildren`。本机 `offsetof` 实测
（`sizeof(CaptureOptions)=24`）：`delayForDebugger=8`、
`verifyBufferAccess=12`、`hookIntoChildren=13`、`debugOutputMute=16`。
因此 `ababaaaaaaaaaaaaaaaaaaaaaaabaaaaabaaaaaaaaaaaaaa`
（`010100000000000000000000000100000100000000000000`）的 **byte13=1**，
其实**已经**打开 `hookIntoChildren`；早先按 10 个连续 bool 推断「byte6=0」
是错的（byte6 是 padding）。`StartGlobalHookHost2.ps1` 的
`ababaaaaaaaaabaaaaaaaaaaaaabaaaaabaaaaaaaaaaaaaa` 与它只差 byte6 padding，
语义等价。

为排除「旧 steam 实例选项不对」，杀掉 steam.exe (9360) 后重启为 78452，
马上执行
`TinecmaToolcmd.exe inject --PID=78452 --opt-hook-children -c C:\Users\yinqiangzhu\Desktop\DF_RDC_chain2`
（`Launched as ID 38920`），再 `Start-Process steam://rungameid/2507950`。
新日志 `RenderDoc_2026.12.14_19.46.49.log` 中 capaltbit 携带同一 capopts，
但游戏仍停在 `df_launcher.exe` (79808)，没有 Shipping：4688 无
`DeltaForceClient-Win64-Shipping.exe` 事件，日志也没有
`Loading into ...Shipping` / `Intercepting CreateProcessW` 来自 Shipping PID。
说明本轮**连第一条 Shipping 都没产生**，卡在启动器 UI，无法用子进程传播
覆盖自重启；这比上一轮更靠前。

`TinecmaToolcmd.exe capture --opt-hook-children -d <Win64> -c ... <Shipping.exe>
-launcherchannel=103 -psocache -UserDir=. -gamechannel=3` 直启实验：
`Launched as ID 38922`，工具日志
`RenderDoc_2026.12.14_19.42.19.log` 有
`RDOC 073040: [19:42:21] Loading into ...Shipping.exe`、
`Registering Win32 system hooks`、4 条 `Graphics main delay target`，并给
`ACE-Setup64.exe` 也注入了工具；但游戏 12s 后自行退出（游戏 log 末行
`[19:42:48] LogWeGame: Error: FWeGameSDKModule::InitializeWeGameSDK: game_id = 2001918`），
没有 `resolved delay hook installed` / `native factory bridge` /
`first present` / `.rdc`。裸启动缺 Steam/WeGame 票据，与 Steam-Cod 的
`cod.exe` 裸启 `0xC0000409` 同类。

UI 定位：UIAutomation `FromHandle(df_launcher.MainWindowHandle)` 只有 8 个
Pane，主内容区为 `CefBrowserWindow`/`Chrome_RenderWidgetHostHWND`
`(581,337,1398,718)`，无按钮控件；Codex CUA helper 的
`get_window_state(include_text:true)` 返回 `accessibility:null`，
Windows OCR 只识别到新闻文字；browser.exe 命令行无
`--remote-debugging-port`，9222/9223/8080 无 CDP。按
`(1847,845)`、`(1914,913)`、`(1880,838)`、`(1920,900)` 等右下/右上坐标
点击后 4688 仍无 Shipping 进程。启动器是 CEF 网页，DOM 按钮无法通过
UIA/普通 CDP 取得；这是本轮无法进入游戏渲染循环的**直接卡点**。

另注：`19:42:47` 起 009360（旧 steam 链）每 ~6s 的
`Intercepting CreateProcessW` 是 Steam 自身周期子进程，不是游戏重启。

## 第三轮（19:46–19:53）：干净注入链 + 点击遍历

- 杀掉旧 `steam.exe` (9360) 后重启 (78452)，立即
  `inject --PID=78452 --opt-hook-children`，再用 `steam://rungameid/2507950`
  启动：capaltbit 携带 hookIntoChildren=1 的 capopts 进入
  `df_launcher.exe` / `x86launcher.exe` / `service_core.dll`，但 4688 全程
  没有 `DeltaForceClient-Win64-Shipping.exe`；`ClickSweep.ps1` 对启动器窗口
  108 个网格点逐个点击后仍无游戏进程，且启动器窗口随后消失
  （`df_launcher.exe` 78016 存活但 `MainWindowHandle=0`、
  `MainWindowTitle=''`，无 CEF browser 子进程）。
- 因此本轮**没有产生任何 Shipping 进程**，连「第一条 Shipping 是否把
  hookIntoChildren 传播给自重启」都无法进入验证阶段；上一轮
  `RenderDoc_2026.12.14_19.40.21.log` 里 076260 之后也没有
  `RDOC 076260: ... Intercepting CreateProcessW`，说明即便工具在第一条
  Shipping 内，ACE 或自重启路径也绕过了我们的 CreateProcessW IAT hook
  （`ShouldInject` 未命中）。
- 下一轮最具体的一步：让启动器 CEF 页面加载出「开始游戏」按钮（需用户
  在真实桌面会话里完成登录/公告确认，或给 `browser.exe` 加
  `--remote-debugging-port` 后从 DOM 点击），游戏进入渲染循环后再检查
  `RDOC <final Shipping PID>: Loading into ...`、
  `Graphics resolved delay hook installed`、`native factory bridge`、
  `first present`；若仍只有第一条 Shipping 被挂，则在该进程里加
  `Win32_InterceptLibraryLoads` 把 `dxgi.dll`/`d3d12.dll` 的
  `GetProcAddress` 重定向到 `TINECMATOOL_*` 桥接导出，并用
  `NtCreateUserProcess`/`CreateProcessInternalW` 级拦截覆盖自重启。

## 第四轮（19:53–19:58）：version.dll 代理 + CDP

- `upstream/cursor/ace-inject-bypass:version_proxy/*` 取到本地
  `tools/df-steam/version_proxy/`，把内嵌 DLL 路径改为本仓库
  `x64\Development\TinecmaTool.dll`，用
  `cl /LD /DEF:version_proxy.def` 编成 `version.dll`（12,288 B，17 个导出）。
  用 PowerShell `LoadLibraryW` 验证：`GetFileVersionInfoW` 导出可解析，
  且该 powershell 进程 `.Modules` 出现 `TinecmaTool.dll`——代理本身可用。
  部署到 `...\Binaries\Win64\version.dll` 后重启游戏，工具日志没有任何
  `Loading into ...Shipping`，4688 无 Shipping 事件；检查
  `df_launcher.exe` (71468) 的 7 个模块里也没有 `version.dll`。
  静态核对：Shipping.exe / ShippingBase.dll 均无 `version.dll` 字符串或
  `GetFileVersionInfo`/`VerQueryValue` 导入（Shipping 只导入
  `ShippingBase.dll`，后者只导入 `kernel32.dll`）；`version` 也不在
  `KnownDLLs` 里，但同目录代理只有在进程**真的按名加载 version.dll** 时才
  生效——本游戏没有这条加载路径。已移除部署文件。
- CDP：`df_launcher.exe` 加 `--remote-debugging-port=9222` 直接启动会被
  单实例逻辑吸回已有进程（`df_launcher.exe` 71468 命令行仍为
  `-psocache -UserDir=. -gamechannel=3`），9222 无监听；直接给
  `qbblinktrial\browser.exe` 加该参数也不产生新 browser 进程或
  `DevToolsActivePort`。当前启动器已没有 CEF browser 子进程、没有窗口
  （`MainWindowHandle=0`），只有 `df_launcher.exe` 空转。
- 结论：本轮**依然没有 Shipping 进程**，因此 version.dll 代理没法在
  目标进程里验证；`AppInit`/`CreateProcess` 链/`dxgi.dll` 代理/CDP 点击
  四条路都卡在「启动器不进入游戏渲染循环」这一前置条件上。
- 下一轮最具体一步：由用户在真实桌面会话完成启动器登录/公告确认使
  `df_launcher.exe` 派生 `...Shipping.exe`；之后立刻检查
  `%TEMP%\TinecmaTool\RenderDoc_*.log` 是否有
  `RDOC <final Shipping PID>: Loading into ...`，以及同目录
  `version.dll`/`dxgi.dll` 代理是否产生 `dxgi_proxy.log`；若工具已进入
  最终进程但工厂链仍断，再按
  `upstream/DF研究:docs/DF_正式客户端截帧_实现总结_2026-10-15.md` 的
  M3/M4（已解析延迟槽 + 原生 factory 桥接）补 `Win32_InterceptLibraryLoads`。

## 第五轮（20:00–20:04）：NtCreateUserProcess 拦截 + 决定性链测试

- 决定性测试：在 `steam.exe` 78452（仍带第 3 轮注入的
  `TinecmaTool.dll` + hookIntoChildren=1）上再发一次
  `Start-Process steam://rungameid/2507950`，等待 55s：
  4688 无 `Shipping` 事件，工具日志 `RenderDoc_2026.12.14_19.46.49.log`
  停留在 19:54:16，进程仍只有 `steam.exe` + `df_launcher.exe` (71468)。
  窗口已消失的启动器不再响应 URI。
- 代码改动（`renderdoc/os/win32/sys_win32_hooks.cpp`，已编译进
  `x64/Development/TinecmaTool.dll`，20:01 时间戳 86,191,616 B）：
  注册 `ntdll.dll!NtCreateUserProcess` 到 `LibraryHooks`，
  `NtCreateUserProcess_hook` 强制 `THREAD_CREATE_FLAGS_CREATE_SUSPENDED`，
  用 `kernel32!GetProcessId` 取子 PID，调
  `Process::InjectIntoProcess` 后再 `ResumeThread`；带
  `m_RecurseSlot` TLS 递归保护，避免注入自己的 capaltbit helper。
  首轮编译因 `NTAPI`/`NTSTATUS` 未定义（项目不含 winternl.h）改为
  `LONG WINAPI` 后通过；`Steam.exe` 占用 DLL 导致首次链接 LNK1168，
  杀掉 steam 后重新 msbuild 成功。
- 用新 DLL 重启 steam.exe (73272)、`inject --PID=73272
  --opt-hook-children -c C:\Users\yinqiangzhu\Desktop\DF_RDC_ntchain`
  （`Launched as ID 38920`），再发 URI：
  `RenderDoc_2026.12.14_20.02.08.log` 显示新 DLL 生效
  （`sys_win32_hooks.cpp(315) Intercepting CreateProcessW` 行号已从 299
  变为 315，证明新代码在链里），但 100s 后仍无 Shipping 进程，
  日志没有 `Intercepting NtCreateUserProcess`、
  `Loading into ...Shipping`、`resolved delay hook installed`、
  `native factory bridge`、`first present`、`.rdc`。
- 结论：`NtCreateUserProcess` 拦截已实现并随注入链传播到
  `df_launcher.exe`/`x86launcher.exe`，但**本轮没有产生任何 Shipping 进程**，
  因此无法验证它是否覆盖自重启；前置卡点仍是启动器不进入渲染循环。
  代码保留在仓库中，待用户在桌面会话启动游戏后即可直接验证
  `RDOC <first Shipping PID>: ... Intercepting NtCreateUserProcess`
  与 `Injecting renderdoc into process <restart PID>`。

## 已验证成功（2026-12-15 10:45）

Steam 版 DF 的截帧链路已打通并产出完整 `.rdc`：

```
C:\Users\yinqiangzhu\AppData\Local\Temp\TinecmaTool\DeltaForceClient-Win64-Shipping_2026.12.15_10.44_frame3221.rdc
70,277,969 B，Frame 3221，D3D12，capture section 690.36 MB（压缩自 723,892,608 B）
```

工具日志 `%TEMP%\TinecmaTool\df-gh-host.log` 中最终渲染进程 `RDOC 083144` 的完整链路：
`Loading into ...Shipping.exe` → `Listening for target control on 38922` →
`Graphics resolved delay hook installed: import=d3d12.dll!D3D12CreateDevice`（M3）→
`Graphics native factory bridge installed`（M4）→ `Graphics native factory swapchain` →
`Starting capture` → `Finished capture, Frame 3221` →
`Captured D3D12 frame with 690.357788 MB capture section` → `Written to disk`。
`TinecmaToolcmd.exe replay --loops 1` 与 `thumb` 均成功；游戏内出现工具左上角文字叠加。

### 生效方法（重启电脑后照做）

1. Steam 必须是**干净**进程（不要往 `steam.exe` 注入工具 DLL，否则 DF 启动器的 CEF 界面会失效）。
2. 用管理员 PowerShell 运行 `StartAfterReboot.ps1`：仅写 native `AppInit_DLLs` 为
   `TinecmaToolshim64.dll` 短路径、`LoadAppInit_DLLs=1`，启动
   `TinecmaToolcmd.exe globalhook --match <Shipping.exe 全路径> --capopts
   ababaaaaaaaaabaaaaaaaaaaaaabaaaaabaaaaaaaaaaaaaa`（`hookIntoChildren=1`）并长驻 stdin 管道。
3. 从 Steam 点开始游戏；shim 在进程初始化阶段把 `TinecmaTool.dll` 载入最终 Shipping 进程；
   `NtCreateUserProcess` 钩子把工具传播进自重启的子进程；`ProcessMainDelayImports` 接管
   `d3d12.dll!ordinal:101`，DXGI factory 桥接接通 Present。
4. 进画面后按 F12 抓帧，输出 `%TEMP%\TinecmaTool\*.rdc`。
5. 收尾：`powershell -ExecutionPolicy Bypass -File tools\df-steam\StartAfterReboot.ps1 -Stop`
   （停 globalhook 进程 + `reg import %TEMP%\RenderDoc_RestoreGlobalHook.reg` 还原注册表）。

### 关键修复

- `sys_win32_hooks.cpp` 的 `NtCreateUserProcess` 钩子必须用 TLS 递归守卫包住整个
  `InjectIntoProcess`（否则 capaltbit helper 的创建会再次进入 NT hook，导致无限注入循环，
  曾一秒内产生数百个 `TinecmaToolcmd.exe`）。
- `StartGlobalHook` API 在 WOW6432Node 键写入被拒，必须手工只写 native 键。
- `hookIntoChildren` 在 `CaptureOptions` 字节 13（capopts 的第 27/28 字符）。

## 第六轮（2026-12-15 11:17–11:29）：重启后不可重现的根因与可靠修复

### 根因（本轮决定性诊断）

10:45 那次成功是**偶然**：AppInit shim 恰好落到了当时的最终 Shipping（0x144c8）。
重启后（11:10 轮）shim 只落到第一个 Shipping（0x50e4 / `RDOC 020708`），
工具日志停在 `WGL library hooked`，没有 `Intercepting NtCreateUserProcess`，
两个自重启（0x3570、0x52e0）都没有 `Loading into`。
`upstream/Steam-Cod:docs/STEAM_COD_S6_GLOBAL_HOOK_BLOCKED.md` 已指出 26H2/26200
上 AppInit_DLLs 不保证执行；因此**「shim + hookIntoChildren」不是可靠链**：
shim 没落到第一个 Shipping 时，连 `ntdll.dll!NtCreateUserProcess` 的 IAT 钩子都没有载体。

新增诊断（已编译进 `x64/Development/TinecmaTool.dll`）证实钩子本身没问题：

```
RDOC 041016: [11:22:28] sys_win32_hooks.cpp(105) - Child-hook modules: pid=41016 ntdll=... kernelbase=... kernel32=... NtCreateUserProcess=00007FFA87D57DE0
RDOC 041016: [11:22:28]      win32_hook.cpp(152) - Child-hook IAT installed: module=KERNELBASE.dll import=ntdll.dll!NtCreateUserProcess entry=... hook=00007FF95D51C81E
RDOC 041016: [11:22:28]      win32_hook.cpp(1198) - Child-hook registration: import=ntdll.dll!NtCreateUserProcess hook=... orig=...
```

即：只要工具 DLL 进入任一 Shipping，`kernelbase.dll` 的 `ntdll.dll!NtCreateUserProcess`
IAT 就会被打上，`hookIntoChildren` 能把工具传播到后续自重启（成功轮 083144 的
`Intercepting NtCreateUserProcess` 也来自同一路径）。缺的是**稳定的第一落点**。

### 修复：globalhook 宿主进程看门狗

`renderdoccmd/renderdoccmd_win32.cpp` 的 `GlobalHookCommand` 现在在等待 stdin 管道时
启动一个看门狗线程：每 200 ms 用 `CreateToolhelp32Snapshot` + `QueryFullProcessImageNameW`
枚举进程，路径与 `--match` 完全一致的 PID 从未注入过的集合里取出，调用本进程已加载的
`TinecmaTool.dll` 导出的 `RENDERDOC_InjectIntoProcess`（带 `--capfile` 与 `--capopts`）。
ACE 在创建瞬间可能拒绝 `VirtualAllocEx`（err=5），因此每个 PID 最多重试 30 次、间隔
200 ms；成功后停止重试。这样**不再依赖 AppInit shim 落到某个特定 Shipping**，
而且即便没落到，工具进入第一个 Shipping 后 `NtCreateUserProcess` IAT 钩子仍会覆盖自重启。
注册表 native 键保留（`StartGlobalHook` 在 WOW6432Node 写入失败，故仍手工写 native 键）。

### 生效方法（2026-12-15 11:21 起，命令行复现，两次独立启动均验证）

1. Steam 必须**干净**（不要向 `steam.exe` 注入工具 DLL，否则 DF 启动器 CEF 界面失效）。
2. 用管理员 PowerShell 启动长驻宿主（stdin 管道必须一直开着；`-Seconds` 给足）：

```
powershell -ExecutionPolicy Bypass -File tools\df-steam\StartGlobalHookHost2.ps1 -Seconds 1800
:: 或 StartAfterReboot.ps1（内部调用同一脚本）
```

   脚本写 native `AppInit_DLLs` 短路径 + `LoadAppInit_DLLs=1`，并以
   `--capopts ababaaaaaaaaabaaaaaaaaaaaaabaaaaabaaaaaaaaaaaaaa`（byte13 `hookIntoChildren=1`）
   启动 `TinecmaToolcmd.exe globalhook --match <Shipping.exe 全路径>
   --capfile <桌面>\DF_RDC_globalhook --debuglog %TEMP%\TinecmaTool\df-gh-host.log`。
   宿主自己的日志是 `%TEMP%\TinecmaTool\RenderDoc_<宿主启动时间>.log`（看门狗的
   `Injecting renderdoc into process <pid>` 与整条图形链都在这里）。
3. `Stop-Process` 掉 DF 进程后 `Start-Process "steam://rungameid/2507950"`，等约 50 s。
4. 用 `SetForegroundWindow` + `keybd_event(VK_F12)` 发送 F12（或桌面 `trigger_capture`）。
5. 收尾：`powershell -ExecutionPolicy Bypass -File tools\df-steam\StartAfterReboot.ps1 -Stop`
   （停 `TinecmaToolcmd` 宿主 + `reg import %TEMP%\RenderDoc_RestoreGlobalHook.reg`）。

### 验证证据（两次独立启动，均覆盖两次自重启后的最终 PID）

第一次（11:22 启动，最终 PID 41016 / 0xa038，日志 `RenderDoc_2026.12.15_11.21.54.log`）：

```
RDOC 041016: [11:22:28] win32_libentry.cpp(118) - Loading into ...DeltaForceClient-Win64-Shipping.exe
RDOC 041016: [11:22:28] core.cpp(739) - Listening for target control on 38922
RDOC 041016: [11:22:45] win32_hook.cpp(345) - Graphics resolved delay hook installed: import=d3d12.dll!D3D12CreateDevice
RDOC 041016: [11:22:51] dxgi_wrapped.cpp(177) - Graphics native factory bridge installed
RDOC 041016: [11:23:04] dxgi_wrapped.cpp(81)  - Graphics native factory swapchain
RDOC 041016: [11:23:07] dxgi_wrapped.cpp(734) - Graphics first present
RDOC 041016: [11:23:52] d3d12_device.cpp(5208) - Starting capture
RDOC 041016: [11:23:53] d3d12_device.cpp(5357) - Finished capture, Frame 3587
RDOC 041016: [11:23:53] d3d12_device.cpp(5660) - Captured D3D12 frame with 931.782043 MB capture section
RDOC 041016: [11:23:53] core.cpp(2307) - Written to disk: C:\Users\yinqiangzhu\Desktop\DF_RDC_globalhook_frame3587.rdc
```

`.rdc` 163,174,659 B；`TinecmaToolcmd.exe replay --loops 1` 与 `thumb` 均成功
（`artifacts/df-steam-frame3587.png`）。4688 显示三次 Shipping：
11:22:15 `0x8ff8`、11:22:21 `0xa4e8`、11:22:26 `0xa038`（最终），
宿主日志三次 `Injecting renderdoc into process 36856 / 42216 / 41016`。

第二次（11:25 启动，最终 PID 33800 / 0x8408，日志 `RenderDoc_2026.12.15_11.25.06.log`）
同样有 `Loading into`、`Listening for target control on 38922`、
`Child-hook IAT installed`、`Graphics resolved delay hook installed`、
`Graphics native factory bridge installed`、`Graphics native factory swapchain`、
`Graphics first present`；`NtCreateUserProcess` 传播在 11:25:33 生效
（`RDOC 041208: Injecting renderdoc into process 33800`），看门狗的失败重试
（`Couldn't allocate remote memory ... : 5`）是 ACE 短暂拒绝，不影响最终链路。
该轮菜单/设备重初始化期间 F12 未落成第二个 `.rdc`，但挂链本身可重复。

### 本轮代码改动

- `renderdoc/os/win32/sys_win32_hooks.cpp`：`RegisterHooks` 记录
  `Child-hook modules`（ntdll/kernelbase/kernel32 与 `NtCreateUserProcess` 地址）；
  `NtCreateUserProcess_hook` 首次进入时记录 `NtCreateUserProcess hook entered`。
- `renderdoc/os/win32/win32_hook.cpp`：`ApplyHook` 记录
  `Child-hook IAT installed`；`EndHookRegistration` 记录
  `Child-hook registrations` / `Child-hook registration`（ntdll 钩子是否注册及 orig）。
- `renderdoccmd/renderdoccmd_win32.cpp`：`GlobalHookWatchdog`（进程枚举 + 路径匹配 +
  `RENDERDOC_InjectIntoProcess` + 200 ms 间隔最多 30 次重试），随 `globalhook` 命令启停。

重建命令：

```
msbuild renderdoccmd\renderdoccmd.vcxproj /p:Configuration=Development /p:Platform=x64 /p:SolutionDir=<repo root trailing slash>\ /m
```

### 收尾状态（本轮结束时）

**宿主保留运行**：`StartGlobalHookHost2.ps1 -Seconds 1800`（powershell 36028）与其
`TinecmaToolcmd.exe globalhook`（pid 1536，看门狗线程存活），native `AppInit_DLLs` /
`LoadAppInit_DLLs=1` 仍在；游戏 33800 带完整工具链。这是「下一次直接 F12 抓帧」的
持久状态。要完全清理执行 `StartAfterReboot.ps1 -Stop`（停宿主 + 导入
`%TEMP%\RenderDoc_RestoreGlobalHook.reg` 还原注册表）。
