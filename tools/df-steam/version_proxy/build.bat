@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
cd /d "C:\Users\yinqiangzhu\AppData\Local\Temp\GraphicsDebugger-DF\tools\df-steam\version_proxy"
cl.exe /nologo /O2 /MD /W3 /LD version_proxy.cpp /Fe:version.dll /link /DEF:version_proxy.def /DLL /MACHINE:X64 kernel32.lib /SUBSYSTEM:WINDOWS
