"""阶段六：换算坐标，由C++一次扫描原始DEF并更新可移动单元的放置字段。"""

import numpy as np

from util.native_tools import run_native
from util.optimize_slots import placement_orientations


def write_def(design, placement, output_file, working_directory):
    """
    目的：输出合法化DEF，只改可移动单元位置和朝向。
    输入：设计、int32[N,4]布局、输出DEF路径与临时目录Path。
    输出：无返回值；生成output_file。中间的pose数组为int64[N,3]，前两列单位DBU。
    """
    metadata = design["metadata"]
    orientations = placement_orientations(design, placement)
    pose = np.empty((len(placement), 3), dtype=np.int64)
    pose[:, 0] = metadata["origin"][0] + placement[:, 0].astype(np.int64) * metadata["pitch_dbu"]
    pose[:, 1] = metadata["origin"][1] + placement[:, 1].astype(np.int64) * metadata["row_height_dbu"]
    orientation_names = ["N", "FS", "FN", "S", "E", "FE", "W", "FW"]
    for code in range(len(orientation_names)):
        pose[orientations == orientation_names[code], 2] = code
    pose_file = working_directory / "final_pose.npy"
    np.save(pose_file, pose)
    run_native("write_def", [
        design["input_def"],
        design["compact_directory"] / "movable_names.txt",
        pose_file,
        output_file,
    ])
