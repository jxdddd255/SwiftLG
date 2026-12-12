"""Intersect row strips and query nearest compatible multi-height channels."""
import ctypes
import os
import numpy as np
from util.native_tools import BIN_DIRECTORY

CHANNELS = None
NEAREST = None

def preload():
    """Load geometry libraries once, before case-specific timing."""
    global CHANNELS, NEAREST
    suffix = ".dll" if os.name == "nt" else ".so"
    CHANNELS = ctypes.CDLL(str(BIN_DIRECTORY / ("channel_geometry" + suffix)))
    pointer = ctypes.POINTER(ctypes.c_int32)
    CHANNELS.build_channels.argtypes = [pointer, pointer, ctypes.c_int32, pointer]
    CHANNELS.build_channels.restype = ctypes.c_int64
    NEAREST = ctypes.CDLL(str(BIN_DIRECTORY / ("nearest_channels" + suffix)))
    integer = np.ctypeslib.ndpointer(dtype=np.int32, flags="C_CONTIGUOUS")
    real = np.ctypeslib.ndpointer(dtype=np.float32, flags="C_CONTIGUOUS")
    NEAREST.find_nearest_channels.argtypes = [integer, ctypes.c_int32, integer, real,
        integer, integer, ctypes.c_int32, ctypes.c_float, ctypes.c_int32, ctypes.c_int32, integer, real]
    NEAREST.find_nearest_channels.restype = None

def load_geometry_library():
    return CHANNELS

def build_channels(strips, row_pointer):
    """
    目的：由每行可用区间的交集，生成1至4行高通道；C++保持原通道编号顺序。
    输入：strips为int32[S,3]，列为围栏编号、左端、右端；row_pointer为int32[R+1]。
    输出：int32[C,9]，列为起始行、高度、围栏、左右端、最多四个资源编号。
    """
    library = load_geometry_library()
    strips = np.ascontiguousarray(strips, dtype=np.int32)
    row_pointer = np.ascontiguousarray(row_pointer, dtype=np.int32)

    # h行交集最多有参与的h行区间总数个断点，因此1到4行合计不超过10S。
    output = np.empty((10 * len(strips), 9), dtype=np.int32)
    pointer_type = ctypes.POINTER(ctypes.c_int32)
    count = library.build_channels(
        strips.ctypes.data_as(pointer_type),
        row_pointer.ctypes.data_as(pointer_type),
        len(row_pointer) - 1,
        output.ctypes.data_as(pointer_type),
    )
    return output[:count].copy()

def candidates_from_geometry(library, design, table, count, threads):
    """返回基线需要的N×16候选ID、分差和通道表。未用列以原有空槽格式填充。"""
    arrays = design["arrays"]
    xy = arrays["cell_xy"]
    ids = np.empty((len(xy), 16), np.int32)
    losses = np.empty(ids.shape, np.float32)
    library.find_nearest_channels(
        table, len(table), arrays["row_pg"], xy, arrays["cell_index"], arrays["templates"], len(xy),
        design["metadata"]["horizontal_vertical_ratio"], count, threads, ids, losses,
    )
    return {"channel_ids": ids, "score_losses": losses, "channel_table": table}

def find_candidates(design, channel_table, count, threads):
    """Return channel IDs/losses[N,16] and channels[C,9]; unused slots are -1.

    Height, fence, power and geometric fit determine compatibility. The initial
    count is two; subsequent conflict repair may use other compatible channels.
    """
    return candidates_from_geometry(NEAREST, design, channel_table, count, threads)
