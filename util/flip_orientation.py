"""Optional native horizontal mirror repair before the only DEF write."""
import ctypes
import os
import time
import numpy as np
from util.native_tools import BIN_DIRECTORY
from util.orientation import placement_orientations

FUNCTION = None
ORIENTATIONS = np.asarray(["N", "FS", "FN", "S"])


def preload():
    """Load the input-independent native mirror interface before case timing."""
    global FUNCTION
    suffix = ".dll" if os.name == "nt" else ".so"
    library = ctypes.CDLL(str(BIN_DIRECTORY / ("orientation_flip" + suffix)))
    FUNCTION = library.refine_pins
    pointer, integer, wide = ctypes.c_void_p, ctypes.c_int, ctypes.c_int64
    FUNCTION.argtypes = [pointer, integer, pointer, integer, pointer, integer,
        integer, integer, wide, wide, wide, wide, ctypes.c_double, integer,
        ctypes.c_double, integer, pointer, pointer]
    FUNCTION.restype = None


def improve(design, placement):
    """Return orientation strings[N] and stage statistics for placement int32[N,4].

    MACRO and SITE symmetry permit the mirror. Coordinates stay fixed; a mirror
    is accepted only when it reduces distinct signal pins blocked by fixed metal.
    All geometry is borrowed from the single input parse.
    """
    started = time.perf_counter()
    arrays, metadata = design["arrays"], design["metadata"]
    original = placement_orientations(design, placement)
    pins, fixed = design["pin_rects"], design["pin_fixed"]
    if not len(pins) or not len(fixed):
        return original, dict(before_pins=0, new_pins=0, mirrored_cells=0,
            shifted_cells=0, seconds=time.perf_counter()-started)
    master = arrays["cell_index"][:, 0]
    flags = design["template_symmetry_flags"][master]
    cells = np.zeros((len(placement), 11), np.int64)
    cells[:, :2] = placement[:, :2]
    cells[:, 2] = master
    cells[:, 3:5] = arrays["templates"][master, :2]
    for code, name in enumerate(ORIENTATIONS):
        cells[original == name, 5] = code
    cells[:, 6] = ((flags & 1) != 0) & ((flags & 2) != 0)
    cells[:, 9:11] = arrays["original_xy"].astype(np.int64) * 2
    poses = np.empty((len(cells), 2), np.int64)
    statistics = np.zeros(4, np.int64)
    packed = time.perf_counter()
    limit = metadata["maximum_movement_rows"]
    if limit < 0:
        limit = metadata["rows"]
    FUNCTION(cells.ctypes.data, len(cells), pins.ctypes.data, len(pins),
        fixed.ctypes.data, len(fixed), len(arrays["templates"]), metadata["rows"],
        2*metadata["origin"][0], 2*metadata["origin"][1], 2*metadata["pitch_dbu"],
        2*metadata["row_height_dbu"], limit, 0, -1., 8,
        poses.ctypes.data, statistics.ctypes.data)
    finished = time.perf_counter()
    return ORIENTATIONS[poses[:, 1]], dict(before_pins=int(statistics[0]),
        new_pins=int(statistics[1]), mirrored_cells=int(statistics[2]),
        shifted_cells=int(statistics[3]), packing_seconds=packed-started,
        search_seconds=finished-packed, seconds=finished-started)
