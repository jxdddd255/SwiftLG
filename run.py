"""Four competition inputs to one legalized DEF, without a learned model."""
import os
for name in ["OMP_NUM_THREADS", "MKL_NUM_THREADS", "OPENBLAS_NUM_THREADS", "NUMEXPR_NUM_THREADS"]:
    os.environ[name] = "8" if name == "OMP_NUM_THREADS" else "1"
os.environ["OMP_MAX_ACTIVE_LEVELS"] = "1"

import argparse
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import time

from util.input_io import read_raw, read_input, prepare_design, write_def
from util.native_tools import PARAMETERS, PROJECT_ROOT


def preload_libraries(flip_repair=False):
    """Explicit preload for callers of the original Python API."""
    from util.input_io import preload_library
    from util import finish, geometry, allocate_channels, optimize_slots, optimize_pins, flip_orientation, local_rows
    preload_library()
    geometry.preload()
    optimize_slots.preload()
    optimize_pins.preload(PARAMETERS["excess"])
    local_rows.preload()
    finish.preload()
    if flip_repair:
        flip_orientation.preload()
    return allocate_channels.load_library()


def run_case(input_files, output_file, transport=None, flip_repair=False):
    """Run one case and return timings; output_file receives the only DEF.

    input_files maps tech_lef/cell_lef/input_def/placement_constraints to Paths.
    Internal placement is int32[N,4]: x_site, row, channel_id, candidate_rank.
    Independent hard/soft evaluation is separate from normal execution.
    """
    output_file.parent.mkdir(parents=True, exist_ok=True)
    started = time.perf_counter()
    with TemporaryDirectory(prefix="geoflow_lg_") as temporary:
        working = Path(temporary)

        # Read once, keep raw DEF bytes, and borrow physical pin rectangles.
        # The native parser releases the GIL. Import NumPy and the Python
        # stages concurrently, before using the retained arrays in this thread.
        from concurrent.futures import ThreadPoolExecutor
        with ThreadPoolExecutor(max_workers=1) as reader:
            parsed = reader.submit(read_raw, input_files, working)
            from util import finish, geometry, optimize_slots, optimize_pins, flip_orientation, local_rows
            from util.legalize import legalize
            from util.repair_tail import repair_tail
            geometry.preload()
            optimize_slots.preload()
            optimize_pins.preload(PARAMETERS["excess"])
            local_rows.preload()
            finish.preload()
            if flip_repair:
                flip_orientation.preload()
            design = read_input(input_files, working, parsed.result())
        prepare_design(design, input_files)
        physical, padding = finish.reserve(design)
        read_finished = time.perf_counter()

        # Intersect physical strips and find nearby compatible channels.
        arrays = design["arrays"]
        table = geometry.build_channels(arrays["strips"], arrays["row_ptr"].ravel())
        channels_finished = time.perf_counter()
        candidates = geometry.find_candidates(design, table, int(PARAMETERS["top"]), 8)
        assignment = {}
        assigned = time.perf_counter()

        # Repair conflicts and solve fixed-row/order horizontal placement.
        placement = legalize(design, candidates, working)
        placed = time.perf_counter()

        # Independent compatibility groups use a borrowed-array native interface.
        placement = optimize_slots.optimize_slots(design, placement, candidates, working)
        swapped = time.perf_counter()

        # Use closer real gaps, then replay remaining over-limit cells.
        placement = repair_tail(design, placement, candidates, input_files, PARAMETERS["edge"])
        placement = optimize_slots.optimize_slots(design, placement, candidates, working)
        replayed = time.perf_counter()

        # Weight normalization and exact chain DP share a physical-risk cache.
        placement, pin_statistics = optimize_pins.improve(design, placement, candidates,
            PARAMETERS["joint_pin"], PARAMETERS["joint_edge"])
        shifted = time.perf_counter()
        row_config = PARAMETERS["row_refinement"]
        placement, row_detail = local_rows.refine(design, placement, candidates,
            [row_config[k] for k in ("pin", "edge", "wire", "density", "passes", "max_push")])
        refined = time.perf_counter()

        # Optional native mirror scan consumes the same retained input cache.
        final_orientations = None
        flip_statistics = None
        flip_finished = refined
        if flip_repair and padding is not None and not padding.any():
            final_orientations, flip_statistics = flip_orientation.improve(physical, placement)
            flip_finished = time.perf_counter()

        placement, final_orientations, polish_stats = finish.improve(
            physical, placement, candidates["channel_table"], padding, final_orientations)
        polished = time.perf_counter()

        # Preserve every other DEF field and release the retained buffer on close.
        write_def(design, placement, output_file, working, final_orientations)
        finished = time.perf_counter()

    # Assemble records only after the algorithm timer has stopped.
    return dict(case=input_files["input_def"].parent.name, output=str(output_file),
        cells=design["metadata"]["movable"], threads=8,
        extract_seconds=read_finished-started,
        geometry_seconds=channels_finished-read_finished,
        query_seconds=assigned-channels_finished,
        legalize_seconds=placed-assigned, slots_seconds=swapped-placed,
        post_slots=design["slot_statistics"], tail_seconds=replayed-swapped, joint_seconds=shifted-replayed,
        row_refinement_seconds=refined-shifted,
        row_refinement=dict(pins_before=int(row_detail[0]), pins_after=int(row_detail[1]),
            edge_delta=int(row_detail[8]), accepted=row_detail[15:18].astype(int).tolist()),
        flip_repair=flip_repair, flip_seconds=flip_finished-refined,
        flip_statistics=flip_statistics,
        polish_seconds=polished-flip_finished, polish=polish_stats,
        write_seconds=finished-polished, raw_files_to_def_seconds=finished-started,
        density=assignment, backend_statistics=design["backend_statistics"],
        tail_statistics=design["tail_statistics"],
        coverage_statistics=design["coverage_statistics"], joint_pins=pin_statistics)


def files_in(folder):
    """Map a case directory to the four competition filenames."""
    return dict(tech_lef=folder/"tech.lef", cell_lef=folder/"cells_modified.lef",
        input_def=folder/"placed.def", placement_constraints=folder/"placement.constraints")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    selection = parser.add_mutually_exclusive_group(required=True)
    selection.add_argument("--case", help="Case folder name below --input-root")
    selection.add_argument("--all", action="store_true", help="Run case folders sequentially")
    selection.add_argument("-input_def", type=Path)
    parser.add_argument("-tech_lef", type=Path)
    parser.add_argument("-cell_lef", type=Path)
    parser.add_argument("-placement_constraints", type=Path)
    parser.add_argument("-output_def", type=Path)
    parser.add_argument("--input-root", type=Path, default=PROJECT_ROOT/"input")
    parser.add_argument("--output-root", type=Path, default=PROJECT_ROOT/"output")
    parser.add_argument("--flip-repair", choices=["off", "on"], default="off",
                        help="Optional native fixed-position mirror repair (default: off)")
    arguments = parser.parse_args()
    jobs = []
    if arguments.input_def is not None:
        if arguments.tech_lef is None or arguments.cell_lef is None:
            parser.error("File mode requires -tech_lef and -cell_lef")
        if arguments.placement_constraints is None or arguments.output_def is None:
            parser.error("File mode requires -placement_constraints and -output_def")
        inputs = dict(tech_lef=arguments.tech_lef, cell_lef=arguments.cell_lef,
            input_def=arguments.input_def, placement_constraints=arguments.placement_constraints)
        jobs.append((inputs, arguments.output_def))
    elif arguments.all:
        for folder in sorted(arguments.input_root.iterdir()):
            if folder.is_dir():
                jobs.append((files_in(folder), arguments.output_root/(folder.name+".def")))
    else:
        folder = arguments.input_root/arguments.case
        jobs.append((files_in(folder), arguments.output_root/(arguments.case+".def")))
    flip_repair = arguments.flip_repair == "on"
    for inputs, output in jobs:
        record = run_case(inputs, output, flip_repair=flip_repair)
        print(json.dumps(record, ensure_ascii=False), flush=True)


if __name__ == "__main__":
    main()
