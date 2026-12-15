"""Reserve separable edge gaps before assignment and refine feasible layouts."""

import ctypes
import os
import numpy as np
from .native_tools import BIN_DIRECTORY, PARAMETERS
from .orientation import placement_orientations

KERNEL = None
ORIENTATIONS = np.array(["N", "FS", "FN", "S"])


def preload():
    global KERNEL
    if KERNEL is None:
        KERNEL = ctypes.CDLL(
            str(BIN_DIRECTORY / ("polish.dll" if os.name == "nt" else "polish.so"))
        ).polish
        KERNEL.argtypes = [ctypes.c_void_p] * 15
        KERNEL.restype = ctypes.c_int


def reserve(d):
    """Keep physical geometry for evaluation. All placement stages share the padded geometry."""
    z = d["compact_directory"]
    a = d["arrays"]
    g = np.load(z / "edge_spacing.npy")
    n = len(a["cell_index"])
    if not g.any():
        return d, np.zeros(n, np.int32)
    e = np.load(z / "edge_types.npy")
    types = np.unique(e)
    if not g[np.ix_(types, types)].any():
        return d, np.zeros(n, np.int32)
    required = g[np.ix_(np.unique(e[:, 1]), np.unique(e[:, 0]))]
    # A single left guard exactly represents a table independent of the
    # preceding edge. Mirroring moves the guard to the opposite side.
    if not np.all(required == required[:1]) or np.any(np.isin(d["row_orientations"], ["S", "FN"])):
        return d, None
    master = a["cell_index"][:, 0]
    pad = g[e[0, 1], e[:, 0]]
    padding = np.zeros(len(a["templates"]), np.int32)
    padding[master] = pad
    if not np.array_equal(padding[master], pad):
        return d, None
    original = d.copy()
    original["arrays"] = a.copy()
    for key in ("templates", "cell_xy", "original_xy"):
        a[key] = a[key].copy()
    pitch = d["metadata"]["pitch_dbu"]
    a["templates"][:, 0] += padding
    a["original_xy"][:, 0] -= pad * pitch
    a["cell_xy"][:, 0] -= pad
    for key in ("templates", "cell_xy", "original_xy"):
        np.save(z / (key + ".npy"), a[key])
    np.save(z / "edge_spacing.npy", np.zeros_like(g))
    pins = d["pin_rects"].copy()
    pins[:, [4, 6]] += 2 * pitch * padding[pins[:, 0], None]
    d["pin_rects"] = pins
    terminals = d["terminals"].copy()
    owners = terminals[:, 1].astype(int)
    terminals[:, [4, 6]] += pitch * np.where(owners >= 0, pad[owners], 0)[:, None]
    d["terminals"] = terminals
    return original, pad


def improve(d, p, ch, pad, orientations=None):
    if pad is None:
        return p, orientations, {}
    m = d["metadata"]
    a = d["arrays"]
    pose = p.copy()
    pose[:, 0] += pad
    if orientations is None:
        orientations = placement_orientations(d, pose)
    ro = np.zeros(m["rows"], np.int32)
    for code, name in enumerate(ORIENTATIONS):
        pose[orientations == name, 2] = code
        ro[d["row_orientations"] == name] = code
    pins = d["pin_rects"]
    fixed = d["pin_fixed"]
    term = d["terminals"]
    shape = np.array(
        [
            len(p),
            len(a["templates"]),
            m["rows"],
            len(ch),
            *m["origin"],
            m["pitch_dbu"],
            m["row_height_dbu"],
            len(pins),
            len(fixed),
            len(term),
        ],
        np.int64,
    )
    limit = m["maximum_movement_rows"]
    polish = PARAMETERS["polish"]
    params = np.array([
        limit if limit >= 0 else m["rows"], m["utilization"],
        polish["sweeps"], polish["min_distance"], polish["group_weight"],
        polish["density_weight"], polish["repair_attempts"], polish["repair_budget"],
    ], np.float64)
    report = np.zeros(24, np.float64)
    inputs = [
        shape,
        a["cell_index"],
        a["templates"],
        a["original_xy"],
        pose,
        ch,
        a["row_pg"],
        ro,
        d["template_symmetry_flags"],
        pad,
        pins,
        fixed,
        term,
        params,
        report,
    ]
    rc = KERNEL(*(v.ctypes.data for v in inputs))
    if rc:
        raise RuntimeError(f"Invalid placement in joint refinement ({rc})")
    final = p.copy()
    final[:, :2] = pose[:, :2]
    return (
        final,
        ORIENTATIONS[pose[:, 2]],
        dict(pins_before=int(report[1]), pins_after=int(report[6]), mirrored=int(report[12])),
    )
