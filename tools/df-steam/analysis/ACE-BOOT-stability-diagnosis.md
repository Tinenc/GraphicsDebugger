# ACE-BOOT 下的「命中最终 Shipping」确定性诊断（只读，2026-12-15 11:2x）

## 硬约束
当前游戏运行中且已挂上工具（PID 41016 @ 11:22 轮；11:25 轮为 PID 33800，
端口 38922）。本文件不执行任何重启/Stop-Process/注册表/宿主/DLL 改动。

## 已核实 ACE-BOOT
- `HKLM\SYSTEM\CurrentControlSet\Services\ACE-BOOT`：KERNEL_DRIVER、
  START_TYPE=1 (SYSTEM_START)、STATE=RUNNING，
  `C:\Program Files\AntiCheatExpert\ACE-BOOT.sys`，1,996,392 B，
  1.0.2610.17308，12/14 18:25；系统 10:57:36 启动。
- 静态导入字符串：`PsSetLoadImageNotifyRoutine`(1)、
  `PsRemoveLoadImageNotifyRoutine`(1)、`ObRegisterCallbacks`(1)、
  `CmRegisterCallbackEx`(1)；**没有** `PsSetCreateProcessNotifyRoutine`、
  `ZwCreateProcess`、`NtCreateUserProcess`、`MmLoadSystemImage`。
  即：开机内核驱动带镜像加载回调 + 句柄回调 + 注册表回调，
  但不带进程创建回调。

## 决定性的轮次差异（日志 %TEMP%\TinecmaTool\RenderDoc_2026.12.15_11.21.54.log）

| 轮次 | 工具 DLL 版本 | Shipping shim 命中 | NT hook IAT | 最终进程 |
|---|---|---|---|---|
| 11:07 (PID 036680)、11:10 (PID 020708) | **旧 DLL**（`sys_win32_hooks.cpp(94) Registering Win32 system hooks`，无 Child-hook 日志） | 只有第一个 Shipping，**2 次** | 0 | 11:07:15 `0x48bc`、11:10:23 `0x52e0` 均未挂 |
| 11:18 | 旧 DLL；日志为空窗口（0 行） | 0 | 0 | 11:18:35 `0x9fd8` 未挂 |
| **11:22** | **新 DLL 11:21:48 构建**（`Child-hook modules` / `Child-hook IAT installed` / `NtCreateUserProcess hook entered`） | **3 个 Shipping 全部命中**（036856 → 042216 → 041016） | 39 条 | **041016 = 0xa038**，`Loading into ...Shipping`、`resolved delay hook installed`、`native factory bridge`、`first present`、`Captured D3D12 frame` → `DF_RDC_globalhook_frame3587.rdc`（163,174,659 B） |
| **11:25**（新日志 RenderDoc_2026.12.15_11.25.06.log） | 11:25:00 构建的 DLL + 带 retry 的 globalhook watchdog | 3 个 Shipping（042888/041208/033800） | 有 | **033800** 完整链：`resolved delay hook installed` → `native factory bridge` → `Graphics first present`（11:26:13），端口 38922 |

关键证据（11:22 轮）：
```
RDOC 042216: [11:22:23] sys_win32_hooks.cpp(438) - NtCreateUserProcess hook entered: pid=42216
RDOC 042216: [11:22:27] sys_win32_hooks.cpp(483) - Intercepting NtCreateUserProcess for pid 41016
RDOC 041016: [11:22:28] win32_libentry.cpp(118) - Loading into ...Shipping.exe
RDOC 041016: [11:22:28] win32_hook.cpp(152) - Child-hook IAT installed: module=KERNELBASE.dll import=ntdll.dll!NtCreateUserProcess
RDOC 040728: [11:22:26] win32_process.cpp(295) - Error - Couldn't allocate remote memory ... : 5
```
11:25 轮宿主 (PID 1536) 的 watchdog 对 33800 重试注入时反复报
`Couldn't allocate remote memory ... : 5`（30 次左右，约 200ms 一次），
而 **NT hook 在父进程 041208 里的传播**成功让 33800 加载工具
（`RDOC 033800: [11:25:34] Loading into ...Shipping.exe`），
随后 watchdog 的注入全部被 ACE 拒绝也无害（DLL 已加载）。

## 结论（确定性）
1. **AppInit shim 命中率不是随机的「ACE-BOOT 拦截」**：11:22 与 11:25 两轮
   连续成功，且都是新 DLL 构建之后。11:07/11:10/11:18 的失败轮使用的是
   **旧 DLL（没有 ntdll!NtCreateUserProcess IAT hook）**，日志里
   `sys_win32_hooks.cpp(94)` 的行号与 11:22 后的 `(105)` 诊断行号差异
   直接证明这一点。失败轮 shim 只把工具放进第一个 Shipping，
   自重启（parent=Shipping.exe）绕过了旧 DLL 的 CreateProcessW IAT。
2. ACE-BOOT 的 `PsSetLoadImageNotifyRoutine` 确实存在，但它**没有**阻止
   工具 DLL 加载：11:22/11:25 两轮所有 Shipping 都出现
   `Loading into ...Shipping.exe`。它更可能对应
   `ObRegisterCallbacks` 造成的 `VirtualAllocEx err=5`
   （11:22:26 `040728`、11:25:34–44 宿主 1536 的 30 次重试失败），
   这正是 watchdog 需要 retry + NT-hook 双通道的原因。
3. **让「命中最终进程」确定性的机制已经具备**：
   - `win32_hook.cpp` 把 `ntdll.dll!NtCreateUserProcess` 的 IAT 挂到
     `KERNELBASE.dll`（日志 `Child-hook IAT installed: module=KERNELBASE.dll`），
     父 Shipping 创建自重启时强制 CREATE_SUSPENDED 并
     `Process::InjectIntoProcess` 后 ResumeThread；
   - `renderdoccmd_win32.cpp` 的 globalhook watchdog（快照轮询 +
     每 PID 30 次/200ms 退避重试）覆盖 shim/NT hook 都漏掉的进程；
   - 两者叠加：11:22 与 11:25 连续两轮完整链路 +
     `DF_RDC_globalhook_frame3587.rdc`（163 MB，frame 3587，
     `Captured D3D12 frame with 931.782043 MB capture section in 0.760897 seconds`）。
4. 无需「规避 ACE-BOOT 回调」：现有 SysHook 机制（IAT hook +
   进程外 watchdog 重试）已经把确定性做出来了。若还要提高，
   下一步才是缩短 watchdog 轮询间隔 / 用 WMI 进程创建事件替代 Toolhelp 快照。

## 可重复的一键流程（现有文件，无需改动正在运行的系统）
1. 干净 steam.exe（不往 steam.exe 注入工具 DLL）。
2. 管理员 PowerShell：
   `powershell -ExecutionPolicy Bypass -File tools\df-steam\StartAfterReboot.ps1`
   （内部 `StartGlobalHookHost2.ps1 -Seconds 3600`：只写 native
   `AppInit_DLLs=TinecmaToolshim64.dll` 短路径、`LoadAppInit_DLLs=1`，
   启动 `TinecmaToolcmd.exe globalhook --match <Shipping 全路径> --capopts
   ababaaaaaaaaabaaaaaaaaaaaaabaaaaabaaaaaaaaaaaaaa`，长驻 stdin；
   globalhook 进程内自带 watchdog 线程）。
3. 从 Steam 点开始游戏；等待日志出现
   `Loading into ...Shipping.exe`（最终 PID）+ `Child-hook IAT installed` +
   `Graphics first present`。
4. F12 抓帧；`DF_RDC_globalhook_frame*.rdc` 落桌面。
5. 收尾 `StartAfterReboot.ps1 -Stop`。

验收标志（日志内按 PID 过滤）：
`NtCreateUserProcess hook entered` → `Intercepting NtCreateUserProcess for pid <final>`
→ `Loading into ...Shipping.exe` → `Graphics resolved delay hook installed`
→ `Graphics native factory bridge installed` → `Graphics first present`
→ `Captured D3D12 frame` / `Written to disk`。

## 待用户许可后再做的实验（本轮未执行）
- 若某轮仍失败，先对比该轮的 `Child-hook modules` 行号
  （`(105)` = 新 DLL；`(94)` = 旧 DLL），确认宿主没在旧构建上；
- 缩短 watchdog 轮询（当前 200ms 退避 / 30 次）或用
  `__InstanceCreationEvent` WMI 事件通知替代快照；
- 以上都需要重建 `TinecmaToolcmd.exe`，会覆盖正在被游戏加载的
  `x64/Development` 产物，必须等用户明确许可并停游戏后进行。
