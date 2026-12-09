"""阶段五：在同模板、同围栏、同实际朝向的槽位间调整单元归属。"""

import numpy as np

from util.native_tools import run_native


def placement_orientations(design, placement):
    """输入设计及int32[N,4]布局；返回每个可移动单元的DEF朝向字符串数组。"""
    arrays = design["arrays"]
    templates = arrays["templates"][arrays["cell_index"][:, 0]]
    heights = templates[:, 1]
    power_types = templates[:, 2]
    rows = placement[:, 1]
    row_power = arrays["row_pg"].ravel()[rows]

    # 奇数行高可上下翻转对齐供电；偶数行高的可用起始行已由候选限制。
    orientations = np.where((heights % 2 != 0) & (power_types != row_power), "FS", "N")
    single_height = heights == 1
    orientations[single_height] = design["row_orientations"][rows[single_height]]
    return orientations


def optimize_slots(design, placement, candidates, working_directory):
    """
    目的：复用当前基线的两遍兼容槽位置换，降低位移且不增大两单元最大位移。
    输入：设计、int32[N,4]布局、网络候选及临时目录。
    输出：同格式的新布局；槽位几何保持不变，单元只在兼容组内交换。
    """
    arrays = design["arrays"]
    metadata = design["metadata"]
    orientations = placement_orientations(design, placement)
    group_numbers = {}
    groups = np.empty(len(placement), dtype=np.int32)
    for cell_index in range(len(placement)):
        master = int(arrays["cell_index"][cell_index, 0])
        region = int(arrays["cell_index"][cell_index, 1])
        group_key = (master, region, str(orientations[cell_index]))
        if group_key not in group_numbers:
            group_numbers[group_key] = len(group_numbers)
        groups[cell_index] = group_numbers[group_key]

    slots = np.empty((len(placement), 2), dtype=np.int64)
    slots[:, 0] = metadata["origin"][0] + placement[:, 0].astype(np.int64) * metadata["pitch_dbu"]
    slots[:, 1] = metadata["origin"][1] + placement[:, 1].astype(np.int64) * metadata["row_height_dbu"]
    slot_directory = working_directory / "slots"
    slot_directory.mkdir()
    np.save(slot_directory / "original.npy", arrays["original_xy"].astype(np.int64))
    np.save(slot_directory / "slots.npy", slots)
    np.save(slot_directory / "groups.npy", groups)
    assignment_file = slot_directory / "assignment.npy"
    run_native("optimize_slots", [slot_directory, assignment_file])
    assignment = np.load(assignment_file, allow_pickle=False)
    optimized = placement[assignment].copy()
    matched_candidates = candidates["channel_ids"] == optimized[:, 2, None]
    optimized[:, 3] = np.where(matched_candidates.any(1), matched_candidates.argmax(1), -1)
    return optimized
