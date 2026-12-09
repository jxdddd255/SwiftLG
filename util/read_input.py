"""阶段一：调用C++字段提取器，读取本次运行的紧凑设计数据。"""

import json
from pathlib import Path
import re

import numpy as np

from util.native_tools import run_native


def read_input(input_files, working_directory):
    """
    目的：将四个原始文件转换为几何、连接与供电数据。
    输入：input_files为四个Path的字典；working_directory为临时目录Path。
    输出：design字典，含metadata、arrays、movable_names、原始DEF及临时数组目录。
    数值格式：GP位置float32[N,2]，模板int32[M,3]，连接成员为CSR整数数组。
    单位：横向以site宽度计，纵向以行高计；original_xy保留原始整数DBU。
    """
    compact_directory = working_directory / "compact"
    compact_directory.mkdir()
    run_native("extract_input", [
        input_files["tech_lef"],
        input_files["cell_lef"],
        input_files["input_def"],
        input_files["placement_constraints"],
        compact_directory,
    ])

    metadata = json.loads((compact_directory / "metadata.json").read_text())
    names = json.loads((compact_directory / "names.json").read_text())
    arrays = {}
    array_names = [
        "cell_xy", "cell_index", "original_xy", "templates", "fixed_xy",
        "strips", "row_ptr", "row_pg", "net_ptr", "net_members",
    ]
    for name in array_names:
        arrays[name] = np.load(compact_directory / (name + ".npy"), allow_pickle=False)

    original_text = input_files["input_def"].read_text()
    row_orientations = np.empty(metadata["rows"], dtype="<U2")
    for match in re.finditer(r"\bROW\s+([^;]+);", original_text):
        fields = match.group(1).split()
        first_y = int(fields[3])
        repeated_rows = int(fields[8])
        step_y = int(fields[11])
        for repeat in range(repeated_rows):
            y = first_y + repeat * step_y
            row = (y - metadata["origin"][1]) // metadata["row_height_dbu"]
            row_orientations[row] = fields[4]

    return {
        "metadata": metadata,
        "arrays": arrays,
        "movable_names": names["movable"],
        "row_orientations": row_orientations,
        "input_def": Path(input_files["input_def"]),
        "compact_directory": compact_directory,
    }
