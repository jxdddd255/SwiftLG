"""Compile once during installation; normal runs never invoke a compiler."""
import os
from pathlib import Path
import subprocess


def build_native_tools():
    """Input util/native sources and vendored LEMON; output util/bin tools.

    Main placement uses O3/native on Linux; the retained memory kernels keep
    their verified O2 builds. Compilation runs sequentially to limit resources.
    """
    utility = Path(__file__).resolve().parent
    source = utility / "native"
    binary = utility / "bin"
    build = binary / "build"
    build.mkdir(parents=True, exist_ok=True)
    tools = [("reader", "reader", True), ("channel_geometry", "channel_geometry", True),
        ("nearest_channels", "nearest_channels", True), ("density_transport", "density_transport", True),
        ("legalize", "legalize", False), ("slots", "slots_memory", True),
        ("tail_return", "tail_return", True), ("joint_pins", "joint_shared", True),
        ("orientation_flip", "orientation_flip", True), ("row_refine", "row_refine", True),
        ("polish", "polish", True)]
    if os.name == "nt":
        vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
        installation = subprocess.check_output([str(vswhere), "-latest", "-property", "installationPath"], text=True).strip()
        setup = Path(installation) / "VC/Auxiliary/Build/vcvars64.bat"
        lines = ["@echo off", 'call "' + str(setup) + '" >nul', "if errorlevel 1 exit /b 1"]
        for name, target, shared in tools:
            output = binary / (target + (".dll" if shared else ".exe"))
            command = 'cl /nologo /O2 /EHsc /std:c++17 /utf-8 /DLEMON_ONLY_TEMPLATES'
            command += ' /I"' + str(source / "vendor") + '" /FI"' + str(source / "cxx14_compat.hpp") + '"'
            command += ' "' + str(source / (name + ".cpp")) + '" /Fo"' + str(build / (name + ".obj")) + '"'
            command += ' /Fe"' + str(output) + '"'
            if shared:
                command += " /LD"
            lines.extend([command, "if errorlevel 1 exit /b 1"])
        script = build / "compile.cmd"
        script.write_text("\n".join(lines) + "\n", encoding="utf-8")
        subprocess.run(["cmd.exe", "/d", "/c", str(script)], cwd=build, check=True)
    else:
        for name, target, shared in tools:
            output = binary / (target + (".so" if shared else ""))
            if name in ["slots", "joint_pins"]:
                output = binary / ("lib" + target + ".so")
            command = ["g++", "-O2", "-std=c++14", "-pthread", "-DLEMON_ONLY_TEMPLATES",
                "-I" + str(source / "vendor"), "-include", str(source / "cxx14_compat.hpp")]
            if name in ("legalize", "row_refine", "tail_return", "polish", "joint_pins"):
                command[1] = "-O3"
                command.extend(["-march=native", "-DNDEBUG"])
            if shared:
                command.extend(["-shared", "-fPIC"])
            command.extend([str(source / (name + ".cpp")), "-o", str(output)])
            subprocess.run(command, check=True)


if __name__ == "__main__":
    build_native_tools()
