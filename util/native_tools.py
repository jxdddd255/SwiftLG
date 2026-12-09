"""项目内原生工具的位置；只定位和调用，不在运行时编译。"""

import ctypes
import os
from pathlib import Path
import subprocess


BIN_DIRECTORY = Path(__file__).resolve().parent / "bin"


def native_executable(name):
    """输入工具名，返回本平台已经编译好的程序路径。"""
    if os.name == "nt":
        return BIN_DIRECTORY / (name + ".exe")
    return BIN_DIRECTORY / name


def run_native(name, arguments):
    """输入工具名及参数列表；同步运行，失败保留原生错误，成功返回标准输出。"""
    command = [str(native_executable(name))]
    for argument in arguments:
        command.append(str(argument))
    result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode != 0:
        message = result.stderr.decode("utf-8", errors="replace")
        if not message:
            message = result.stdout.decode("utf-8", errors="replace")
        raise RuntimeError(name + " exited with code " + str(result.returncode) + ": " + message)
    return result.stdout.decode("utf-8")


def load_geometry_library():
    """加载条带生成动态库，返回ctypes库对象；不复制或生成案例缓存。"""
    if os.name == "nt":
        name = "channel_geometry.dll"
    else:
        name = "channel_geometry.so"
    library = ctypes.CDLL(str(BIN_DIRECTORY / name))
    integer_pointer = ctypes.POINTER(ctypes.c_int32)
    library.build_channels.argtypes = [integer_pointer, integer_pointer, ctypes.c_int32, integer_pointer]
    library.build_channels.restype = ctypes.c_int64
    return library
