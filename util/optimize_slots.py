"""Compatible-slot exchanges through one borrowed-array native call, without NPY IO."""
import ctypes
import os
from pathlib import Path
import time

import numpy as np
from util.orientation import placement_orientations
from util.native_tools import BIN_DIRECTORY, PARAMETERS

FUNCTION = None
EXCESS_WEIGHT = PARAMETERS["excess"]


def preload():
    global FUNCTION
    filename = "slots_memory.dll" if os.name == "nt" else "libslots_memory.so"
    FUNCTION = ctypes.CDLL(str(BIN_DIRECTORY / filename)).optimize_slots
    pointer = ctypes.c_void_p
    FUNCTION.argtypes = [pointer] * 4 + [ctypes.c_int, ctypes.c_double, ctypes.c_double] + [pointer] * 2
    FUNCTION.restype = None


def optimize_slots(design, placement, candidates, working_directory, by_size=False):
    """Input int32[N,4] placement and cached design; return the same placement format.

    The last pass groups compatible dimensions and supply classes. Each independent
    group uses the original two passes and strict displacement acceptance rule.
    All input-dependent packing and computation remain within the case timer.
    """
    started = time.perf_counter()
    arrays = design["arrays"]
    metadata = design["metadata"]
    names = placement_orientations(design, placement)
    orientations = np.empty(len(placement), dtype=np.int32)
    for code, name in enumerate(["N", "FS", "FN", "S"]):
        orientations[names == name] = code
    original = np.ascontiguousarray(arrays["original_xy"], dtype=np.int64)
    slots = np.empty((len(placement), 2), dtype=np.int64)
    slots[:, 0] = metadata["origin"][0] + placement[:, 0].astype(np.int64) * metadata["pitch_dbu"]
    slots[:, 1] = metadata["origin"][1] + placement[:, 1].astype(np.int64) * metadata["row_height_dbu"]
    if by_size:
        # Keep an actual master for downstream pin, edge and net calculations.
        # Here the slot index only needs the geometry and admissible rail patterns.
        cell_index = np.array(arrays["cell_index"], dtype=np.int32, order="C", copy=True)
        classes = {}
        labels = []
        for (width, height, power), can_flip in zip(arrays["templates"], design["template_flip_y"]):
            key = (width, height, power, bool(can_flip))
            labels.append(classes.setdefault(key, len(classes)))
        masters = cell_index[:, 0]
        can_flip = np.asarray(design["template_flip_y"], dtype=bool)[masters]
        orientations[can_flip] &= 2
        cell_index[:, 0] = np.asarray(labels, dtype=np.int32)[masters]
    else:
        cell_index = np.ascontiguousarray(arrays["cell_index"], dtype=np.int32)
    assignment = np.empty(len(placement), dtype=np.int32)
    measured = np.zeros(7, dtype=np.float64)
    limit = metadata["maximum_movement_rows"] * metadata["row_height_dbu"]
    packed = time.perf_counter()
    FUNCTION(original.ctypes.data, slots.ctypes.data, cell_index.ctypes.data,
        orientations.ctypes.data, len(placement), limit, EXCESS_WEIGHT,
        assignment.ctypes.data, measured.ctypes.data)
    result = placement[assignment].copy()
    matched = candidates["channel_ids"] == result[:, 2, None]
    result[:, 3] = np.where(matched.any(1), matched.argmax(1), -1)
    design["slot_statistics"] = dict(algorithm_seconds=float(measured[6]),
        swaps=int(measured[0]), changed_instances=int(measured[1]),
        sum_L1_dbu_before=int(measured[2]), sum_L1_dbu_after=int(measured[3]),
        max_L1_dbu_before=int(measured[4]), max_L1_dbu_after=int(measured[5]),
        packing_seconds=packed-started, seconds=time.perf_counter()-started)
    return result
