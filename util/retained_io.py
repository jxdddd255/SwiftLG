"""输入/输出候选：输入阶段保留原始DEF，输出阶段直接填入最终位置。"""
import ctypes
import json
import os
from pathlib import Path

import numpy as np

from util.optimize_slots import placement_orientations


LIBRARY = None


def preload_library():
    """预加载一次原生动态库；不读取任何案例数据。"""
    global LIBRARY
    if LIBRARY is None:
        name = 'def_io.dll' if os.name == 'nt' else 'def_io.so'
        library = ctypes.CDLL(str(Path(__file__).resolve().parent / name))
        library.read_design.argtypes = [ctypes.c_char_p] * 5
        library.read_design.restype = ctypes.c_void_p
        library.write_design.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int64), ctypes.c_char_p]
        library.write_design.restype = ctypes.c_int
        library.release_design.argtypes = [ctypes.c_void_p]
        library.release_design.restype = None
        library.last_error.argtypes = []
        library.last_error.restype = ctypes.c_char_p
        LIBRARY = library
    return LIBRARY


class DefBuffer:
    """拥有一个案例的原文字节和字段偏移；确保异常退出时同样释放内存。"""
    def __init__(self, library, handle):
        self.library = library
        self.handle = handle

    def close(self):
        if self.handle:
            self.library.release_design(self.handle)
            self.handle = None

    def __del__(self):
        self.close()


def read_input(input_files, working_directory):
    """输入四个Path；返回基线设计字典，额外持有当前案例的DefBuffer。"""
    library = preload_library()
    directory = working_directory / 'compact'
    directory.mkdir()
    arguments = []
    for key in ['tech_lef', 'cell_lef', 'input_def', 'placement_constraints']:
        arguments.append(str(input_files[key]).encode('utf-8'))
    arguments.append(str(directory).encode('utf-8'))
    handle = library.read_design(*arguments)
    if not handle:
        raise RuntimeError(library.last_error().decode('utf-8', errors='replace'))
    retained = DefBuffer(library, handle)
    metadata = json.loads((directory / 'metadata.json').read_text())
    names = json.loads((directory / 'names.json').read_text())
    arrays = {}
    for name in ['cell_xy', 'cell_index', 'original_xy', 'templates', 'fixed_xy',
                 'strips', 'row_ptr', 'row_pg', 'net_ptr', 'net_members']:
        arrays[name] = np.load(directory / (name + '.npy'), allow_pickle=False)
    codes = np.load(directory / 'row_orientations.npy', allow_pickle=False).ravel()
    orientations = np.asarray(['N', 'FS', 'FN', 'S', 'E', 'FE', 'W', 'FW'])
    return {'metadata': metadata, 'arrays': arrays, 'movable_names': names['movable'],
            'row_orientations': orientations[codes], 'input_def': Path(input_files['input_def']),
            'compact_directory': directory, 'def_buffer': retained}


def write_def(design, placement, output_file, working_directory):
    """输入int32[N,4]布局；由内存原文直接输出DEF，关闭后释放原文。"""
    metadata = design['metadata']
    orientations = placement_orientations(design, placement)
    pose = np.empty((len(placement), 3), dtype=np.int64)
    pose[:, 0] = metadata['origin'][0] + placement[:, 0].astype(np.int64) * metadata['pitch_dbu']
    pose[:, 1] = metadata['origin'][1] + placement[:, 1].astype(np.int64) * metadata['row_height_dbu']
    names = ['N', 'FS', 'FN', 'S', 'E', 'FE', 'W', 'FW']
    for code in range(len(names)):
        pose[orientations == names[code], 2] = code
    retained = design['def_buffer']
    try:
        status = retained.library.write_design(retained.handle, pose.ctypes.data_as(ctypes.POINTER(ctypes.c_int64)),
                                               str(output_file).encode('utf-8'))
        if status:
            raise RuntimeError(retained.library.last_error().decode('utf-8', errors='replace'))
    finally:
        retained.close()
