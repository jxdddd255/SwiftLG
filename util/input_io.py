"""Single-read retained input and single-write DEF output."""
import ctypes
import json
import os
from pathlib import Path
from util.native_tools import PARAMETERS, BIN_DIRECTORY

LIBRARY = None

def preload_library():
    """Load input-independent native code once; do not read a case here."""
    global LIBRARY
    if LIBRARY is None:
        suffix = ".dll" if os.name == "nt" else ".so"
        library = ctypes.CDLL(str(BIN_DIRECTORY / ("reader" + suffix)))
        library.read_design.argtypes = [ctypes.c_char_p] * 5
        library.read_design.restype = ctypes.c_void_p
        library.write_design.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int64), ctypes.c_char_p]
        library.write_design.restype = ctypes.c_int
        library.release_design.argtypes = [ctypes.c_void_p]
        library.release_design.restype = None
        library.last_error.restype = ctypes.c_char_p
        library.cached_data.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.POINTER(ctypes.c_size_t)]
        library.cached_data.restype = ctypes.c_void_p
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

def read_raw(input_files, working_directory):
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
    return DefBuffer(library, handle)

def read_input(input_files, working_directory, retained=None):
    import numpy as np
    if retained is None:
        retained = read_raw(input_files, working_directory)
    directory = working_directory / 'compact'
    metadata = json.loads((directory / 'metadata.json').read_text())
    arrays = {}
    for name in ['cell_xy', 'cell_index', 'original_xy', 'templates',
                 'strips', 'row_ptr', 'row_pg']:
        arrays[name] = np.load(directory / (name + '.npy'), allow_pickle=False)
    codes = np.load(directory / 'row_orientations.npy', allow_pickle=False).ravel()
    orientations = np.asarray(['N', 'FS', 'FN', 'S', 'E', 'FE', 'W', 'FW'])
    return {'metadata': metadata, 'arrays': arrays, 
            'row_orientations': orientations[codes], 'input_def': Path(input_files['input_def']),
            'compact_directory': directory, 'def_buffer': retained}

def write_def(design, placement, output_file, working_directory, orientations=None):
    """输入int32[N,4]布局；由内存原文直接输出DEF，关闭后释放原文。"""
    import numpy as np
    from util.orientation import placement_orientations
    metadata = design['metadata']
    if orientations is None:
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

def cached_array(buffer, kind, ctype, width):
    """返回借用句柄的数组视图；句柄在唯一DEF写出之后释放。"""
    import numpy as np
    count = ctypes.c_size_t()
    address = buffer.library.cached_data(buffer.handle, kind, ctypes.byref(count))
    if not count.value:
        dtype = np.int64 if width == 8 else np.int32
        return np.empty((0, width), dtype=dtype)
    array_type = ctype * (count.value * width)
    return np.ctypeslib.as_array(array_type.from_address(address)).reshape(count.value, width)

def prepare_cached(design, input_files):
    """附接半DBU引脚/固定矩形与模板对称标记；间距表由同一读取器提供。"""
    import numpy as np
    buffer = design["def_buffer"]
    pins = cached_array(buffer, 0, ctypes.c_int64, 8)
    # 仅可移动单元查询引脚风险。固定 SRAM 的高引脚会扩大每行的障碍搜索范围。
    arrays = design["arrays"]
    used = np.zeros(len(arrays["templates"]), dtype=bool)
    used[arrays["cell_index"][:, 0]] = True
    keep = used[pins[:, 0]]
    design["pin_rects"] = pins if keep.all() else pins[keep]
    design["pin_fixed"] = cached_array(buffer, 1, ctypes.c_int64, 8)
    design["terminals"] = cached_array(buffer, 3, ctypes.c_double, 8)
    flags = cached_array(buffer, 2, ctypes.c_int32, 1).ravel()
    design["template_symmetry_flags"] = flags
    design["template_flip_y"] = (flags & 4) != 0

def prepare_design(design, input_files):
    """Attach movable pin rectangles and height weights to the parsed design.

    The returned design keeps its retained DEF buffer alive until write_def.
    Coordinates use site columns and row indices; pins use half-DBU rectangles.
    """
    import numpy as np
    prepare_cached(design, input_files)
    arrays = design["arrays"]
    heights = arrays["templates"][arrays["cell_index"][:, 0], 1]
    counts = np.bincount(heights, minlength=5)
    total = len(heights)
    weights = np.ones(5, np.float64)
    denominator = 0.
    for height in range(1, 5):
        if counts[height]:
            weights[height] = (total / counts[height]) ** PARAMETERS["contrast"]
            denominator += counts[height] / total * weights[height]
    for height in range(1, 5):
        if counts[height]:
            weights[height] *= PARAMETERS["mean"] / denominator
    design["height_weights"] = weights
    np.save(design["compact_directory"] / "height_weights.npy", weights)
    return design
