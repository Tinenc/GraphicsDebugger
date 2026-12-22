# endfield/import 的 Bread 1.46.150

## 启动

从本分支根目录运行 `run_bread.ps1`，或打开 `x64\BreadDevelopment\qTinecmaTool.exe`。启动脚本可接受 `-Capture` 和抓帧路径。已有的 `x64\Development` 输出保持独立。需要验证版本时，检查实际启动的 EXE 和同目录核心 DLL。

本分支沿用 qTinecmaTool 用户配置与共享扩展。一次使用多个版本时，核实 Bread 连接的窗口、路径和会话 ID。切换版本前保存工作，关闭正在使用目标目录的进程。

## 版本范围

源自 [RenderDoc 1.46](https://github.com/baldurk/renderdoc/tree/v1.46) 和 [Bread 1.46.150](https://github.com/Straw1997/renderdocBread/commit/3906e66b19a30521cc5f6c8f486bd43de2eb9e80)，按 DF 研究分支的兼容方案移植，保留本分支的后端和程序标识。更新包括模型思考强度、最大输出、图片输入、圈选证据、跨对话草稿、Shader 诊断、内部服务端口回退和主窗口退出修复。可用模型选项取决于连接。未采用上游的自动升级替换、隐蔽注入、目标探测、痕迹清理或解除模型限制的功能。

## 构建与验证

本地使用 Visual Studio 2022 C++ 工具链、Python 3.12 和 .NET SDK 10.0.302。用 `build_bread.ps1 -PythonExecutable <Python路径> -DotNetExecutable <dotnet路径>` 构建。脚本校验中文翻译、编译 x64 和 Win32 组件，并检查冻结运行时。已存在本地构建时也要核对版本与源码指纹。

用构建环境的 Python 运行 `integrations/renderdoc-bread/verification/run_article_features.py --app x64/BreadDevelopment/qTinecmaTool.exe --output <仓库外的结果路径>`，默认尝试在独立配置下生成 D3D11 样本。也可追加 `--fixture <article_capture.rdc 路径>` 使用另一构建从本测试生成的样本，检查圈选、事件绑定和 Mesh/UV 视图。同目录有用于验证回放、常量与 Shader 回滚及冻结 MCP 的脚本。请将测试抓帧和本机账号文件留在仓库之外。

## 本次验证范围

[验证记录](evidence/bread-1.46.150/verification.json)列出版本、构建文件哈希、专项测试计数及 D3D11 和 D3D12 回放结果。D3D11 使用自建三角形样本，D3D12 使用同一份已有抓帧。MCP 校验覆盖工具枚举、连接和当前抓帧状态。未逐个调用所有工具，未测试各游戏内实时抓帧及在线模型登录。

本分支原 1.44 和新 1.46 DLL 在独立三角形程序中均返回 `EndFrameCapture failed`。本次 D3D11 回放和界面测试使用 DF 构建生成的测试样本，未验证 Endfield 新建抓帧成功。
