"""固定条带的精确横移和相邻交换，共享输入缓存。"""

import ctypes
import os
from pathlib import Path
import time

import numpy as np
from util.orientation import placement_orientations
from util.native_tools import BIN_DIRECTORY

HERE = Path(__file__).resolve().parent
FUNCTION = None


def preload(excess_weight):
    global FUNCTION
    filename = "joint_shared.dll" if os.name == "nt" else "libjoint_shared.so"
    library = ctypes.CDLL(str(BIN_DIRECTORY / filename))
    library.set_excess_weight.argtypes = [ctypes.c_double]
    library.set_excess_weight(excess_weight)
    FUNCTION = library.joint_shared
    pointer, integer, wide = ctypes.c_void_p, ctypes.c_int, ctypes.c_int64
    FUNCTION.argtypes = [pointer, integer, pointer, integer, pointer, integer,
        pointer, pointer, integer, integer, integer, wide, wide, wide, wide,
        ctypes.c_double, integer, integer, pointer, pointer]
    FUNCTION.argtypes += [ctypes.c_double]*3 + [pointer]*2
    FUNCTION.restype = None


def improve(design, placement, candidates, pin_weight, edge_weight):
    """输入N×4格点布局，输出新布局和计数/耗时。保持行、条带和朝向。"""
    started = time.perf_counter()
    arrays = design["arrays"]
    metadata = design["metadata"]
    height = arrays["templates"][arrays["cell_index"][:,0],1]
    x = metadata["origin"][0] + placement[:,0].astype(np.float64)*metadata["pitch_dbu"]
    y = metadata["origin"][1] + placement[:,1].astype(np.float64)*metadata["row_height_dbu"]
    distance = (np.abs(x-arrays["original_xy"][:,0]) + np.abs(y-arrays["original_xy"][:,1]))/metadata["row_height_dbu"]
    sam = 0.
    for h in [1,2,3,4]:
        selected = distance[height==h]
        if len(selected): sam += selected.mean()/4
    normalized = time.perf_counter()
    arrays, metadata = design["arrays"], design["metadata"]
    master = arrays["cell_index"][:, 0]
    channels = candidates["channel_table"][placement[:, 2]]
    cells = np.zeros((len(placement), 11), np.int64)
    cells[:, :2] = placement[:, :2]
    cells[:, 2] = master
    cells[:, 3:5] = arrays["templates"][master, :2]
    orientations = placement_orientations(design, placement)
    for code, name in enumerate(("N", "FS", "FN", "S")):
        cells[orientations == name, 5] = code
    cells[:, 7] = channels[:, 3]
    cells[:, 8] = channels[:, 4] - cells[:, 3]
    cells[:, 9:11] = arrays["original_xy"].astype(np.int64) * 2
    directory = design["compact_directory"]
    edge_types = np.load(directory / "edge_types.npy", allow_pickle=False)
    spacing = np.load(directory / "edge_spacing.npy", allow_pickle=False)
    pins, fixed = design["pin_rects"], design["pin_fixed"]
    positions = np.empty(len(cells), np.int64)
    statistics = np.zeros(10, np.int64)
    native_times = np.zeros(7, np.float64)
    packed = time.perf_counter()
    limit = metadata["maximum_movement_rows"]
    if limit < 0:
        limit = metadata["rows"]
    FUNCTION(cells.ctypes.data, len(cells), pins.ctypes.data, len(pins), fixed.ctypes.data, len(fixed),
        edge_types.ctypes.data, spacing.ctypes.data, len(spacing), len(arrays["templates"]), metadata["rows"],
        2 * metadata["origin"][0], 2 * metadata["origin"][1], 2 * metadata["pitch_dbu"],
        2 * metadata["row_height_dbu"], limit, 0, 0,
        positions.ctypes.data, statistics.ctypes.data, sam, pin_weight, edge_weight,
        design["height_weights"].ctypes.data, native_times.ctypes.data)
    result = placement.copy()
    result[:, 0] = positions
    names = ("single_seed_pins", "single_new_pins", "shifted_cells", "improved_chains",
             "objective_reduction_half_dbu", "dp_states", "fixed_tall_pins",
             "adjacent_exchanges", "resolved_by_exchange", "motion_only_exchanges")
    measured = dict(zip(names, statistics.tolist()))
    measured.update(seconds=time.perf_counter() - started, packing_seconds=packed-started,
                    pin_weight=float(native_times[3]), edge_weight=int(native_times[4]))
    measured["normalization"] = dict(S_am_seed=float(sam),seed_pins=int(native_times[0]),
        cells=len(cells),single_height_cells=int(np.count_nonzero(height==1)),
        continuous_weight=float(native_times[1]),applied_weight=float(native_times[2]),
        risk_seconds=float(native_times[5]),scale_seconds=normalized-started+float(native_times[5]),
        proxy="Sam*(1+Nv/N), pin-only Sv estimate; excludes HPWL and max-movement derivatives")
    measured["seconds"] = time.perf_counter()-started-measured["normalization"]["scale_seconds"]
    measured["packing_seconds"] = packed-normalized
    measured["shared_profile_seconds"] = float(native_times[5])
    measured["dp_seconds"] = float(native_times[6])
    return result, measured
