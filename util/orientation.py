"""Convert row and power alignment into final DEF orientations."""
import numpy as np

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
