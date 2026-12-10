"""写DEF前，将少量远移单元尝试放回真实空段；不改变其他单元。"""
import ctypes
import os
from pathlib import Path
import re

import numpy as np

ENABLED = True
TAIL_FRACTION = 0.001
WIRE_WEIGHT = 0.0


def repair_empty_gaps(design, placement, candidates, input_files, edge_weight):
    """输入design、int32[N,4]布局及条带表；返回同格式布局。

    仅访问最远0.1%及移动超限单元，先由固定宏/围栏/PG/site算静态距离下界。
    目标为GP L1 + 边缘缺口软罚 + 相连net中心HPWL变化；每个接受移动严格缩短自身位移。
    不做引脚违规统计或惩罚，不读回DEF，不移动其他实例，不重复全局求解。
    """
    if not ENABLED:
        design['tail_statistics'] = {'enabled': False}
        return placement
    arrays = design['arrays']
    metadata = design['metadata']
    directory = design['compact_directory']
    maximum = re.search(r'maximum_movement\s*=\s*([\d.]+)', input_files['placement_constraints'].read_text())
    maximum_rows = float(maximum[1]) if maximum else float(metadata['rows'])
    edge_types = np.load(directory / 'edge_types.npy', allow_pickle=False)
    spacing = np.load(directory / 'edge_spacing.npy', allow_pickle=False)
    orientations = np.zeros(metadata['rows'], np.int32)
    for code, name in enumerate(['N', 'FS', 'FN', 'S']):
        orientations[design['row_orientations'] == name] = code
    channels = candidates['channel_table']
    shape = np.array([len(placement), len(arrays['templates']), metadata['rows'],
                      len(channels), len(arrays['strips']), len(arrays['net_ptr']) - 1,
                      len(arrays['fixed_xy']), len(spacing), metadata['origin'][0],
                      metadata['origin'][1], metadata['pitch_dbu'], metadata['row_height_dbu']], np.int64)
    flip_y = design['template_flip_y'].astype(np.int32)
    inputs = [shape, arrays['cell_index'], arrays['templates'], arrays['original_xy'], placement,
              arrays['strips'], channels, arrays['row_pg'], orientations, flip_y, edge_types,
              spacing, arrays['net_ptr'], arrays['net_members'], arrays['fixed_xy']]
    arguments = []
    for value in inputs:
        arguments.append(value.ctypes.data)
    output = placement.copy()
    statistics = np.zeros(16, np.float64)
    library_name = 'tail_return.dll' if os.name == 'nt' else 'tail_return.so'
    library = ctypes.CDLL(str(Path(__file__).resolve().parent / 'bin' / library_name))
    pointer = ctypes.c_void_p
    library.repair_tail.argtypes = [pointer] * 15 + [ctypes.c_double] * 4 + [pointer] * 2
    library.repair_tail.restype = None
    library.repair_tail(*arguments, maximum_rows, edge_weight, WIRE_WEIGHT, TAIL_FRACTION,
                        output.ctypes.data, statistics.ctypes.data)
    names = ['selected_cells', 'static_bound_tight_cells', 'compatible_channels', 'empty_queries',
             'moved_cells', 'sum_L1_dbu_before', 'sum_L1_dbu_after', 'max_L1_dbu_before',
             'max_L1_dbu_after', 'changed_row_cells', 'exceeding_before', 'exceeding_after',
             'lower_bound_seconds', 'index_seconds', 'search_seconds', 'reserved']
    record = {'enabled': True, 'tail_fraction': TAIL_FRACTION, 'wire_weight': WIRE_WEIGHT}
    for index, name in enumerate(names):
        record[name] = float(statistics[index])
    design['tail_statistics'] = record
    matched = candidates['channel_ids'] == output[:, 2, None]
    output[:, 3] = np.where(matched.any(1), matched.argmax(1), -1)
    return output


def repair_tail(design, placement, candidates, input_files, edge_weight):
    """输入设计及int32[N,4]布局；先修空段，再协同重放全部剩余超限单元。

    复用主后端的迁出、重插入与LEMON，保持网络和所有代价权重不变。
    只有Sam*Smm下降才采用；不增加结果审计或案例/宽度特判。
    tail_statistics对应空段修复阶段，coverage_statistics对应后续协同重放。
    """
    import json
    import util.legalize as backend
    from util.native_tools import run_native

    current = repair_empty_gaps(design, placement, candidates, input_files, edge_weight)
    count = int(design['tail_statistics']['exceeding_after'])
    design['coverage_statistics'] = {'selected': count}
    if not count:
        return current
    working = design['compact_directory'].parent
    seed = working / 'coverage_seed.npy'
    output = working / 'coverage_result.npy'
    np.save(seed, current)
    arguments = [design['compact_directory'], working / 'predictions', output, len(current) // 4,
                 edge_weight, backend.DISTANCE_WEIGHT, backend.CONGESTION_WEIGHT,
                 backend.ACTIVATION_WEIGHT, backend.EVICTION_WEIGHT, backend.EVICTION_COUNT_WEIGHT,
                 backend.SOLVER_THREADS, .5, 1, seed]
    detail = run_native('legalize', arguments)
    design['coverage_statistics']['statistics'] = json.loads(detail)
    return np.load(output, allow_pickle=False)
