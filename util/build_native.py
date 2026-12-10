"""安装时构建当前缓存/分量并行版本；运行项目时不调用编译器。"""
import os
from pathlib import Path
import subprocess


def build_native_tools():
    """输入util/native源码和LEMON头文件；输出当前平台程序与动态库。"""
    utility = Path(__file__).resolve().parent
    source = utility / 'native'
    binary = utility / 'bin'
    build = binary / 'build'
    build.mkdir(parents=True, exist_ok=True)
    tools = [('legalize', False), ('optimize_slots', False), ('channel_geometry', True),
             ('tail_return', True), ('def_io', True)]
    if os.name == 'nt':
        vswhere = Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio/Installer/vswhere.exe'
        installation = subprocess.check_output([str(vswhere), '-latest', '-property', 'installationPath'], text=True).strip()
        setup = Path(installation) / 'VC/Auxiliary/Build/vcvars64.bat'
        commands = ['@echo off', 'call "' + str(setup) + '" >nul']
        for name, shared in tools:
            output = utility / 'def_io.dll' if name == 'def_io' else binary / (name + ('.dll' if shared else '.exe'))
            command = 'cl /nologo /O2 /EHsc /std:c++17 /utf-8 /DLEMON_ONLY_TEMPLATES'
            command += ' /I"' + str(source / 'vendor') + '" "' + str(source / (name + '.cpp')) + '"'
            command += ' /Fo"' + str(build / (name + '.obj')) + '" /Fe"' + str(output) + '"'
            if shared:
                command += ' /LD'
            commands.extend([command, 'if errorlevel 1 exit /b 1'])
        script = build / 'compile.cmd'
        script.write_text('\n'.join(commands) + '\n', encoding='utf-8')
        subprocess.run(['cmd.exe', '/d', '/c', str(script)], cwd=build, check=True)
    else:
        for name, shared in tools:
            output = utility / 'def_io.so' if name == 'def_io' else binary / (name + ('.so' if shared else ''))
            command = ['g++', '-O2', '-std=c++14', '-pthread', '-DLEMON_ONLY_TEMPLATES', '-I' + str(source / 'vendor')]
            if shared:
                command.extend(['-shared', '-fPIC'])
            command.extend([str(source / (name + '.cpp')), '-o', str(output)])
            subprocess.run(command, check=True)


if __name__ == '__main__':
    build_native_tools()
