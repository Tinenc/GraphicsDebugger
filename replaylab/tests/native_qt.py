"""Compile isolated Windows test programs against the same Qt as qrenderdoc."""

from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]


def build_native_qt(tmp_path_factory, name, *sources, asan=False):
    if sys.platform != "win32":
        pytest.skip("Windows native configuration build")
    directory = tmp_path_factory.mktemp(name)
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    installation = subprocess.check_output(
        [
            str(vswhere),
            "-latest",
            "-requires",
            "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
            "-property",
            "installationPath",
        ],
        text=True,
    ).strip()
    if not installation:
        pytest.skip("Visual Studio C++ toolchain is unavailable")
    devcmd = Path(installation) / "Common7/Tools/VsDevCmd.bat"
    script = directory / "compiler-env.cmd"
    script.write_text(
        f'@echo off\ncall "{devcmd}" -no_logo -arch=x64 >nul\nif errorlevel 1 exit /b 1\nset\n',
        encoding="utf-8",
    )
    values = subprocess.check_output(["cmd", "/d", "/u", "/c", str(script)], encoding="utf-16-le")
    environment = {key.upper(): value for key, value in os.environ.items()}
    environment.update(
        {
            key.upper(): value
            for key, value in (
                line.split("=", 1)
                for line in values.splitlines()
                if "=" in line and not line.startswith("=")
            )
        }
    )
    environment["VSLANG"] = "1033"
    qt = ROOT / "qrenderdoc/3rdparty/qt"
    executable = directory / f"{name}.exe"
    args = [
        shutil.which("cl.exe", path=environment["PATH"]),
        "/nologo",
        "/EHsc",
        "/std:c++14",
        "/MD",
        "/utf-8",
        "/Zi",
        "/DQT_NO_CAST_FROM_ASCII",
        "/DQT_NO_CAST_TO_ASCII",
        "/DNOMINMAX",
        "/I" + str(ROOT / "qrenderdoc"),
        "/I" + str(qt / "include"),
        "/I" + str(qt / "include/QtCore"),
        "/I" + str(qt / "include/QtNetwork"),
        *(str(ROOT / source) for source in sources),
        "/Fe:" + str(executable),
        "/link",
        "/LIBPATH:" + str(qt / "x64/lib"),
        "Qt5Core.lib",
        "Qt5Network.lib",
        "advapi32.lib",
    ]
    if asan:
        args.insert(1, "/fsanitize=address")
    compiled = subprocess.run(
        args, env=environment, cwd=directory, encoding="utf-8", errors="replace", capture_output=True
    )
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    environment["PATH"] = str(qt / "x64/bin") + os.pathsep + environment["PATH"]
    return executable, environment
