"""安装阶段单独编译原生工具；正常run.py不会导入或调用本文件。"""

import os
from pathlib import Path
import shutil
import subprocess


def build_native_tools():
    """
    目的：从项目内源码生成当前平台的提取器、布局后端、槽位优化器、DEF写出器和通道动态库。
    输入：使用util/native中的源码及vendor中的LEMON头文件。
    输出：程序写入util/bin；构建中间文件放util/bin/build，可安全再生。
    """
    utility_directory = Path(__file__).resolve().parent
    source_directory = utility_directory / "native"
    binary_directory = utility_directory / "bin"
    build_directory = binary_directory / "build"
    build_directory.mkdir(parents=True, exist_ok=True)
    include_directory = source_directory / "vendor"
    tools = ["extract_input", "legalize", "optimize_slots", "write_def", "channel_geometry"]

    if os.name == "nt":
        vswhere = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)"))
        vswhere = vswhere / "Microsoft Visual Studio/Installer/vswhere.exe"
        installation = subprocess.check_output([
            str(vswhere), "-latest", "-property", "installationPath",
        ], text=True).strip()
        compiler_setup = Path(installation) / "VC/Auxiliary/Build/vcvars64.bat"
        commands = ["@echo off", 'call "' + str(compiler_setup) + '" >nul']
        for name in tools:
            source = source_directory / (name + ".cpp")
            command = 'cl /nologo /O2 /EHsc /std:c++17 /utf-8 /DLEMON_ONLY_TEMPLATES'
            command += ' /I"' + str(include_directory) + '"'
            command += ' /Fo"' + str(build_directory / (name + ".obj")) + '"'
            command += ' "' + str(source) + '"'
            if name == "channel_geometry":
                command += ' /LD /Fe"' + str(binary_directory / (name + ".dll")) + '"'
            else:
                command += ' /Fe"' + str(binary_directory / (name + ".exe")) + '"'
            commands.append(command)
            commands.append("if errorlevel 1 exit /b 1")
        script = build_directory / "compile.cmd"
        script.write_text("\n".join(commands) + "\n")
        subprocess.run(["cmd.exe", "/d", "/c", str(script)], cwd=build_directory, check=True)
    else:
        compiler = shutil.which("g++")
        for name in tools:
            # 原生源码只依赖C++14；旧GPU服务器的GCC 5.4也可直接构建。
            command = [compiler, "-O2", "-std=c++14", "-DLEMON_ONLY_TEMPLATES", "-I" + str(include_directory)]
            if name == "channel_geometry":
                command.extend(["-shared", "-fPIC"])
                output = binary_directory / (name + ".so")
            else:
                output = binary_directory / name
            command.extend([str(source_directory / (name + ".cpp")), "-o", str(output)])
            subprocess.run(command, cwd=build_directory, check=True)


if __name__ == "__main__":
    build_native_tools()
