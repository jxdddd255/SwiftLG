"""以软窗口密度修正几何候选运输价格，沿用整单元推留传播。"""

import ctypes
import os
from pathlib import Path
import sys
import time

import numpy as np


from util.native_tools import BIN_DIRECTORY, PARAMETERS

def load_library():
    """输入无；返回本实验DLL，原传播算法只把候选槽位数扩为16。"""
    suffix = ".dll" if os.name == "nt" else ".so"
    library = ctypes.CDLL(str(BIN_DIRECTORY / ("density_transport" + suffix)))
    integer = np.ctypeslib.ndpointer(dtype=np.int32, flags="C_CONTIGUOUS")
    wide = np.ctypeslib.ndpointer(dtype=np.int64, flags="C_CONTIGUOUS")
    real = np.ctypeslib.ndpointer(dtype=np.float64, flags="C_CONTIGUOUS")
    library.solve_transport.argtypes = [ctypes.c_int32, ctypes.c_int32, integer, integer, integer, wide, wide, real]
    library.solve_transport.restype = ctypes.c_int32
    library.propagate.argtypes = [ctypes.c_int32, ctypes.c_int32, integer, integer, integer, wide, wide,
                                 ctypes.c_int32, integer, integer, real]
    library.propagate.restype = None
    library.solve_density_transport.argtypes = [ctypes.c_int32, ctypes.c_int32, integer, integer, integer,
        wide, ctypes.c_int32, integer, integer, integer, ctypes.c_int64, wide, real]
    library.solve_density_transport.restype = ctypes.c_int32
    return library


DISTANCE_WEIGHT = PARAMETERS["initial_distance"]
EXCESS_WEIGHT = PARAMETERS["excess"]
ACTIVATION_WEIGHT = PARAMETERS["initial_activation"]


def prepare(design, candidates, window_rows, pin_weight):
    """输入紧凑设计和N×16候选；输出宽度、价格及就近中心软窗口的容量关系。"""
    arrays = design["arrays"]
    metadata = design["metadata"]
    width = np.ascontiguousarray(arrays["templates"][arrays["cell_index"][:, 0], 0], np.int32)
    ids = np.ascontiguousarray(candidates["channel_ids"])
    table = candidates["channel_table"]
    valid = ids >= 0
    geometry = table[np.maximum(ids, 0)]
    xy = arrays["cell_xy"]
    nearest_x = np.clip(xy[:, 0, None], geometry[:, :, 3], geometry[:, :, 4] - width[:, None])
    ratio = metadata["horizontal_vertical_ratio"]
    distance = np.abs(nearest_x - xy[:, 0, None]) * ratio
    distance += np.abs(geometry[:, :, 0] - xy[:, 1, None])
    height = arrays['templates'][arrays['cell_index'][:,0],1]
    cost = DISTANCE_WEIGHT * distance * design['height_weights'][height,None]
    limit = metadata["maximum_movement_rows"]
    if limit > 0:
        cost += EXCESS_WEIGHT * np.maximum(0, distance - limit)
    cost[:, 1:] += ACTIVATION_WEIGHT
    prices = np.maximum(1, np.rint(cost * 10000)).astype(np.int64)
    prices[~valid] = 0
    capacity = np.ascontiguousarray(table[:, 4] - table[:, 3], np.int32)
    window_sites = max(1, int(round(window_rows / ratio)))
    window_index = np.floor((nearest_x + width[:, None] / 2) / window_sites).astype(np.int32)
    # 一维整数键保持原来的(条带编号,窗口编号)排序，避免二维逐字段去重。
    offset = int(window_index[valid].min())
    span = int(window_index[valid].max()) - offset + 1
    keys = ids[valid].astype(np.int64) * span + window_index[valid] - offset
    buckets, inverse = np.unique(keys, return_inverse=True)
    bucket_ids = np.full(ids.shape, -1, np.int32)
    bucket_ids[valid] = inverse
    bucket_channel = np.ascontiguousarray(buckets // span, np.int32)
    bucket_window = buckets % span + offset
    geometry = table[bucket_channel]
    left = np.maximum(geometry[:, 3], bucket_window * window_sites)
    right = np.minimum(geometry[:, 4], (bucket_window + 1) * window_sites)
    bucket_capacity = np.ascontiguousarray(right - left, np.int32)
    return width, ids, prices, capacity, bucket_ids, bucket_channel, bucket_capacity, window_sites


def assign(library, design, candidates, weight, window_rows, capture, pin_weight=0.):
    """输出首选重排后的N×16候选；窗口只是软费用，后端流程保持原样。"""
    started = time.perf_counter()
    width, ids, prices, capacity, bucket_ids, bucket_channel, bucket_capacity, window_sites = prepare(
        design, candidates, window_rows, pin_weight)
    prepared = time.perf_counter()
    flow = np.zeros(ids.shape, np.int64)
    statistics = np.zeros(4, np.float64)
    if weight == 0:
        status = library.solve_transport(len(width), len(capacity), width, ids, capacity, prices, flow, statistics)
    else:
        status = library.solve_density_transport(len(width), len(capacity), width, ids, capacity, prices,
            len(bucket_channel), bucket_ids, bucket_channel, bucket_capacity, round(weight * 10000),
            flow, statistics)
    solved = time.perf_counter()
    record = dict(status=int(status), weight=weight, window_rows=window_rows, window_sites=window_sites,
                  preparation_seconds=prepared - started, build_seconds=float(statistics[0]),
                  solve_seconds=float(statistics[1]), nodes=int(statistics[2]), arcs=int(statistics[3]),
                  buckets=len(bucket_channel))
    if status:
        return candidates, record
    selected, marks, measured = round_flow(library, width, ids, capacity, prices, flow, 8)
    order = np.empty(ids.shape, np.int64)
    order[:, 0] = selected
    rank = np.arange(15)
    order[:, 1:] = rank + (rank >= selected[:, None])
    slots = np.take_along_axis(ids, order, axis=1)
    result = dict(candidates, channel_ids=slots,
                  score_losses=np.where(slots >= 0, np.float32(0), np.float32(np.inf)))
    return result, record

def round_flow(library, width, ids, capacity, prices, flow, threads):
    selection = np.empty(len(width), np.int32)
    marks = np.empty(len(width), np.int32)
    statistics = np.zeros(10, np.float64)
    library.propagate(len(width), len(capacity), width, ids, capacity, flow, prices, threads,
                      selection, marks, statistics)
    return selection, marks, statistics
