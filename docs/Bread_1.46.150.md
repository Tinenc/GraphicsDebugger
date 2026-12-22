# endfield/import 的 Bread 1.46.150

## 启动

从本分支根目录运行 `run_bread.ps1`，或打开 `x64\BreadDevelopment\qTinecmaTool.exe`。启动脚本可接受 `-Capture` 和抓帧路径。已有的 `x64\Development` 输出保持独立。需要验证版本时，检查实际启动的 EXE 和同目录核心 DLL。

本分支沿用 qTinecmaTool 用户配置与共享扩展。一次使用多个版本时，核实 Bread 连接的窗口、路径和会话 ID。切换版本前保存工作，关闭正在使用目标目录的进程。

## 版本范围

源自 [RenderDoc 1.46](https://github.com/baldurk/renderdoc/tree/v1.46) 和 [Bread 1.46.150](https://github.com/Straw1997/renderdocBread/commit/3906e66b19a30521cc5f6c8f486bd43de2eb9e80)，按 DF 研究分支的兼容方案移植，保留本分支的后端和程序标识。更新包括模型思考强度、最大输出、图片输入、圈选证据、跨对话草稿、Shader 诊断、内部服务端口回退和主窗口退出修复。可用模型选项取决于连接。未采用上游的自动升级替换、隐蔽注入、目标探测、痕迹清理或解除模型限制的功能。

## 构建与验证

本地使用 Visual Studio 2022 C++ 工具链、Python 3.12 和 .NET SDK 10.0.302。用 `build_bread.ps1 -PythonExecutable <Python路径> -DotNetExecutable <dotnet路径>` 构建。脚本校验中文翻译、编译 x64 和 Win32 组件，并检查冻结运行时。已存在本地构建时也要核对版本与源码指纹。

用构建环境的 Python 运行 `integrations/renderdoc-bread/verification/run_article_features.py --app x64/BreadDevelopment/qTinecmaTool.exe --output <仓库外的结果路径>`，默认尝试在独立配置下生成 D3D11 样本。也可追加 `--fixture <article_capture.rdc 路径>` 使用另一构建从本测试生成的样本，检查圈选、事件绑定和 Mesh/UV 视图。同目录有用于验证回放、常量与 Shader 回滚及冻结 MCP 的脚本。请将测试抓帧和本机账号文件留在仓库之外。

## Endfield 抓帧回归

本分支按应用程序文件名选择抓帧路径。原测试使用通用名称，独立 D3D11 设备没有进入抓帧状态，最后才报告 `EndFrameCapture failed`。同一份自建三角形程序按分支约定命名后，在原版 1.44 和本次 1.46 上均抓帧成功。脚本只运行在独立临时目录中新编译的测试程序，无需安装或启动游戏。

主要回归使用 Vulkan。在仓库根目录用构建环境的 Python 运行以下命令。

```powershell
python integrations/renderdoc-bread/verification/run_vulkan_smoke.py --app x64/BreadDevelopment/qTinecmaTool.exe --output "$env:TEMP/endfield-vulkan.json"
```

脚本为子进程生成唯一名称的显式层清单，按绝对路径核对实际加载的 DLL，并隔离冲突的隐式抓帧层及叠加层。默认通过 `VK_LAYER_PATH` 查找清单。管理员环境的 Vulkan 加载器可能忽略该变量。此时可在信任本地构建的前提下添加 `--temporary-registration`，脚本会在 HKLM 的 Vulkan ExplicitLayers 下短暂注册唯一的测试清单，样本退出时撤销，不改动已有隐式层。该测试不验证系统默认选择的层或游戏启动流程。

[验证记录](evidence/bread-1.46.150/verification.json)包含两轮 Vulkan 独立抓帧。每轮使用 `vkCmdFillBuffer` 写入 64 个 `0x1234abcd`，由独立的 qTinecmaTool 实例打开本轮生成的文件，在对应事件之后比对 256 字节，并确认抓帧文件哈希不变。D3D11 使用本分支新生成的样本完成 50 项界面检查、常量与 Shader 回滚及网格导出。D3D12 使用已有抓帧验证回放。MCP 检查覆盖工具枚举、连接及抓帧状态。未逐一调用所有工具，未验证游戏内实时抓帧和在线模型登录。
