"""Use real gaps and local insertions before over-limit replay."""
import ctypes
import os
from pathlib import Path

import numpy as np
from util.native_tools import PARAMETERS, run_native
from util.legalize import legalizer_arguments

ENABLED = True
TAIL_FRACTION = PARAMETERS["tail_fraction"]


def repair_empty_gaps(design, placement, candidates, input_files, edge_weight):
    """Borrow cached terminal geometry for the single tail pass."""
    if not ENABLED:
        design['tail_statistics'] = {'enabled': False}
        return placement
    arrays = design['arrays']
    metadata = design['metadata']
    directory = design['compact_directory']
    maximum_rows = float(metadata['maximum_movement_rows'])
    if maximum_rows < 0:
        maximum_rows = float(metadata['rows'])
    edge_types = np.load(directory / 'edge_types.npy', allow_pickle=False)
    spacing = np.load(directory / 'edge_spacing.npy', allow_pickle=False)
    orientations = np.zeros(metadata['rows'], np.int32)
    for code, name in enumerate(['N', 'FS', 'FN', 'S']):
        orientations[design['row_orientations'] == name] = code
    channels = candidates['channel_table']
    shape = np.array([len(placement), len(arrays['templates']), metadata['rows'],
                      len(channels), len(arrays['strips']), len(spacing), metadata['origin'][0],
                      metadata['origin'][1], metadata['pitch_dbu'], metadata['row_height_dbu']], np.int64)
    flip_y = design['template_flip_y'].astype(np.int32)
    pins, fixed, terminals = design['pin_rects'], design['pin_fixed'], design['terminals']
    near = np.ascontiguousarray(candidates['channel_ids'][:, :2], dtype=np.int32)
    sizes = np.asarray([len(pins), len(fixed), len(terminals)], dtype=np.int64)
    inputs = [shape, arrays['cell_index'], arrays['templates'], arrays['original_xy'], placement,
              arrays['strips'], channels, arrays['row_pg'], orientations, flip_y, edge_types,
              spacing, pins, fixed, terminals, sizes, near, design['height_weights']]
    arguments = []
    for value in inputs:
        arguments.append(value.ctypes.data)
    output = placement.copy()
    statistics = np.zeros(73, np.float64)
    library_name = 'tail_return.dll' if os.name == 'nt' else 'tail_return.so'
    library = ctypes.CDLL(str(Path(__file__).resolve().parent / 'bin' / library_name))
    pointer = ctypes.c_void_p
    library.repair_tail.argtypes = [pointer] * len(inputs) + [ctypes.c_double] * 3 + [pointer] * 2
    library.repair_tail.restype = None
    library.repair_tail(*arguments, maximum_rows, edge_weight, TAIL_FRACTION,
                        output.ctypes.data, statistics.ctypes.data)
    names = ['selected_cells', 'static_bound_tight_cells', 'compatible_channels', 'empty_queries',
             'moved_cells', 'sum_L1_dbu_before', 'sum_L1_dbu_after', 'max_L1_dbu_before',
             'max_L1_dbu_after', 'changed_row_cells', 'exceeding_before', 'exceeding_after',
             'lower_bound_seconds', 'index_seconds', 'search_seconds', 'reserved',
             'hpwl_cache_seconds', 'pin_cache_seconds', 'seed_violations', 'after_violations',
             'gp_hpwl_dbu', 'seed_hpwl_dbu', 'after_hpwl_dbu', 'trials', 'insertions',
             'pushed_neighbors', 'extra_pin_cells', 'old_edges', 'new_edges',
             'spill_trials', 'spill_complete', 'spill_accepted',
             'interval_positions', 'interval_accepted','revisit_visits','revisit_accepts']
    for sweep in range(1, 6):
        names.extend(f'sweep_{sweep}_{field}' for field in ('accepts', 'seconds', 'price_drop'))
    names.extend(('extra_channel_trials', 'extra_channel_accepts'))
    names.extend(('contact_trials', 'contact_feasible', 'contact_accepts'))
    names.extend(('push_trials', 'push_feasible', 'push_accepts', 'push_seconds'))
    names.append('wire_bound_pruned')
    names.extend(('pin_row_trials','pin_row_accepts','pin_row_resolved','pin_row_seconds'))
    names.extend(("pack_before","pack_after","pack_over","pack_max","pack_tall_gain","pack_used","pack_seconds","pack_left"))
    record = {'enabled': True, 'tail_fraction': TAIL_FRACTION}
    for index, name in enumerate(names):
        record[name] = float(statistics[index])
    design['tail_statistics'] = record
    matched = candidates['channel_ids'] == output[:, 2, None]
    output[:, 3] = np.where(matched.any(1), matched.argmax(1), -1)
    return output


def repair_tail(design, placement, candidates, input_files, edge_weight):
    """输入设计及int32[N,4]布局；先修空段，再协同重放全部剩余超限单元。

    复用主后端的迁出、重插入与LEMON，保持候选和所有代价权重不变。
    只有Sam*Smm下降才采用；不增加结果审计或案例/宽度特判。
    tail_statistics对应空段修复阶段，coverage_statistics对应后续协同重放。
    """
    import json

    current = repair_empty_gaps(design, placement, candidates, input_files, edge_weight)
    count = int(design['tail_statistics']['exceeding_after'])
    design['coverage_statistics'] = {'selected': count}
    if not count:
        return current
    working = design['compact_directory'].parent
    seed = working / 'coverage_seed.npy'
    output = working / 'coverage_result.npy'
    np.save(seed, current)
    arguments = legalizer_arguments(design, working, output)
    arguments.append(seed)
    detail = run_native('legalize', arguments)
    design['coverage_statistics']['statistics'] = json.loads(detail)
    return np.load(output, allow_pickle=False)
