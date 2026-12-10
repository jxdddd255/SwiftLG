"""阶段四：调用当前采用的FAST-order-refine原生后端。"""

import json
import numpy as np

from util.native_tools import run_native

EDGE_WEIGHT = 8
DISTANCE_WEIGHT = .08
CONGESTION_WEIGHT = 0
ACTIVATION_WEIGHT = .01
EVICTION_WEIGHT = .02
EVICTION_COUNT_WEIGHT = .25
SOLVER_THREADS = 8


def legalize(design, candidates, working_directory):
    """
    目的：完成候选改选、共享行约束传播、LEMON落位及相邻顺序改善。
    输入：设计字典、候选字典与本次临时目录Path。
    输出：int32[N,4]数组，每行为[x_site, row, channel_id, candidate_rank]。
    candidate_rank为-1表示使用了网络前16个候选之外的可用通道。
    """
    prediction_directory = working_directory / "predictions"
    prediction_directory.mkdir()
    np.save(prediction_directory / "ids.npy", candidates["channel_ids"])
    np.save(prediction_directory / "score_loss.npy", candidates["score_losses"])
    np.save(prediction_directory / "channel_table.npy", candidates["channel_table"])
    output_file = working_directory / "placement.npy"

    # N/4沿用已采用基线的事件预算；算法运行时不编译工具。
    cell_count = len(candidates["channel_ids"])
    detail = run_native("legalize", [design["compact_directory"], prediction_directory, output_file,
        cell_count // 4, EDGE_WEIGHT, DISTANCE_WEIGHT, CONGESTION_WEIGHT,
        ACTIVATION_WEIGHT, EVICTION_WEIGHT, EVICTION_COUNT_WEIGHT, SOLVER_THREADS, .5, 1])
    design['backend_statistics'] = json.loads(detail)
    return np.load(output_file, allow_pickle=False)
