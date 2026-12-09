"""阶段二：从紧凑原始数据构造现有网络需要的特征，不读取标签。"""

import ctypes

import numpy as np

from util.native_tools import load_geometry_library


GRID_COLUMNS = 128


def build_channels(strips, row_pointer):
    """
    目的：由每行可用区间的交集，生成1至4行高通道；C++保持原通道编号顺序。
    输入：strips为int32[S,3]，列为围栏编号、左端、右端；row_pointer为int32[R+1]。
    输出：int32[C,9]，列为起始行、高度、围栏、左右端、最多四个资源编号。
    """
    library = load_geometry_library()
    strips = np.ascontiguousarray(strips, dtype=np.int32)
    row_pointer = np.ascontiguousarray(row_pointer, dtype=np.int32)

    # h行交集最多有参与的h行区间总数个断点，因此1到4行合计不超过10S。
    output = np.empty((10 * len(strips), 9), dtype=np.int32)
    pointer_type = ctypes.POINTER(ctypes.c_int32)
    count = library.build_channels(
        strips.ctypes.data_as(pointer_type),
        row_pointer.ctypes.data_as(pointer_type),
        len(row_pointer) - 1,
        output.ctypes.data_as(pointer_type),
    )
    return output[:count].copy()


def rasterize_cells(x, y, widths, heights, regions, region_count, rows, chip_width):
    """输入GP矩形与围栏编号；返回float32[围栏数,行数,128]，表示矩形覆盖栅格的面积比例。"""
    output = np.zeros((region_count, rows, GRID_COLUMNS), np.float32)
    if len(x) == 0:
        return output
    bin_width = chip_width / GRID_COLUMNS
    left = np.floor(x / bin_width).astype(np.int64)
    bottom = np.floor(y).astype(np.int64)

    # 每次处理一整个NumPy数组，保留训练时的浮点累加顺序。
    for vertical_offset in range(int(np.ceil(heights.max())) + 1):
        row = bottom + vertical_offset
        vertical = np.maximum(0, np.minimum(y + heights, row + 1) - np.maximum(y, row))
        for horizontal_offset in range(int(np.ceil(widths.max() / bin_width)) + 1):
            column = left + horizontal_offset
            horizontal = np.maximum(
                0, np.minimum(x + widths, (column + 1) * bin_width) - np.maximum(x, column * bin_width)
            ) / bin_width
            covered = (
                (row >= 0) & (row < rows) & (column >= 0) & (column < GRID_COLUMNS)
                & (vertical > 0) & (horizontal > 0)
            )
            np.add.at(output, (regions[covered], row[covered], column[covered]), (horizontal * vertical)[covered])
    return output


def build_capacity_grid(strips, row_pointer, region_count, padded_rows, chip_width):
    """输入可用条带和几何尺寸；返回float32[围栏数,补齐行数,128]容量比例栅格。"""
    capacity = np.zeros((region_count, padded_rows, GRID_COLUMNS), np.float32)
    strip_rows = np.repeat(np.arange(len(row_pointer) - 1), np.diff(row_pointer))
    x = strips[:, 1]
    widths = strips[:, 2] - x
    bin_width = chip_width / GRID_COLUMNS
    left = np.floor(x / bin_width).astype(np.int64)
    steps = int(np.ceil(widths.max() / bin_width)) + 1
    column = left[None] + np.arange(steps)[:, None]
    horizontal = np.maximum(
        0, np.minimum(x + widths, (column + 1) * bin_width) - np.maximum(x, column * bin_width)
    ) / bin_width
    covered = (column >= 0) & (column < GRID_COLUMNS) & (horizontal > 0)
    region = np.broadcast_to(strips[:, 0], column.shape)
    row = np.broadcast_to(strip_rows, column.shape)
    np.add.at(capacity, (region[covered], row[covered], column[covered]), horizontal[covered])
    return capacity


def build_features(design):
    """
    目的：生成与101400步模型一致的推理输入。
    输入：read_input返回的design字典。
    输出：NumPy数组字典；features为float32[N+F,16]，net_features为float32[E,2]，
    static_grid为float32[8,H,128]，channel为int64[C,9]，其余索引为int64。
    N/F/E/C分别表示可移动单元、固定端点、net、通道数量；H为4的倍数。
    """
    arrays = design["arrays"]
    metadata = design["metadata"]
    xy = arrays["cell_xy"]
    index = arrays["cell_index"]
    templates = arrays["templates"]
    fixed = arrays["fixed_xy"]
    widths, heights, power_types = templates[index[:, 0]].T
    region = index[:, 1]
    strips = arrays["strips"]
    row_pointer = arrays["row_ptr"].ravel()
    row_power = arrays["row_pg"].ravel()
    rows = len(row_pointer) - 1
    padded_rows = (rows + 3) // 4 * 4
    chip_width = float(strips[:, 2].max())
    region_count = int(max(region.max(), strips[:, 0].max())) + 1
    count = len(xy)

    # 一、可用空间、不同高度的需求、固定端点以及归一化坐标。
    capacity = build_capacity_grid(strips, row_pointer, region_count, padded_rows, chip_width)
    grid = np.zeros((8, padded_rows, GRID_COLUMNS), np.float32)
    for height in range(1, 5):
        selected = heights == height
        demand = rasterize_cells(
            xy[selected, 0], xy[selected, 1], widths[selected], heights[selected],
            region[selected], region_count, padded_rows, chip_width,
        )
        grid[height - 1] = np.log1p(demand.sum(0))
    grid[4] = capacity.sum(0)
    centers = xy + np.stack([widths * 0.5, heights * 0.5], 1)
    points = np.concatenate([centers, fixed], 0)
    column = np.clip(np.floor(points[:, 0] / chip_width * GRID_COLUMNS).astype(np.int64), 0, GRID_COLUMNS - 1)
    row = np.clip(np.floor(points[:, 1]).astype(np.int64), 0, padded_rows - 1)
    np.add.at(grid[5], (row[count:], column[count:]), 1.0)
    grid[5] = np.log1p(grid[5])
    grid[6] = (np.arange(GRID_COLUMNS, dtype=np.float32)[None] + 0.5) / GRID_COLUMNS
    grid[7] = (np.arange(padded_rows, dtype=np.float32)[:, None] + 0.5) / rows

    # 二、连接关系按CSR展开；固定宏的引脚作为固定端点参与消息传递。
    members = arrays["net_members"].ravel()
    net_pointer = arrays["net_ptr"].ravel()
    net_ids = np.repeat(np.arange(len(net_pointer) - 1, dtype=np.int32), np.diff(net_pointer))
    degree = np.bincount(members, minlength=len(points)).astype(np.float32)
    net_degree = np.diff(net_pointer).astype(np.float32)
    fixed_fraction = np.bincount(net_ids, weights=members >= count, minlength=len(net_degree))
    fixed_fraction = fixed_fraction / np.maximum(1, net_degree)

    # 三、单元/固定端点的16维输入，与原模型字段及计算顺序一致。
    features = np.zeros((len(points), 16), np.float32)
    features[:, 0] = points[:, 0] / chip_width
    features[:, 1] = points[:, 1] / rows
    features[:count, 2] = np.log1p(widths) / np.log1p(chip_width)
    features[:count, 3] = heights / 4
    features[:count, 4] = power_types
    features[:, 5] = np.log1p(degree) / 10
    features[:, 6] = metadata["horizontal_vertical_ratio"]
    features[count:, 7] = 1
    features[:, 8:] = grid[:, row, column].T
    cell_bins = (row[:count] * GRID_COLUMNS + column[:count]).astype(np.int64)
    bin_counts = np.maximum(1, np.bincount(cell_bins, minlength=padded_rows * GRID_COLUMNS)).astype(np.float32)

    # 四、通道几何与空间池化范围；原生实现避免逐区间的Python对象循环。
    table = build_channels(strips, row_pointer)
    channel_power = row_power[table[:, 0]]
    channel_geometry = np.stack([
        table[:, 0] / rows, table[:, 3] / chip_width, table[:, 4] / chip_width,
        table[:, 1] / 4, channel_power,
        np.full(len(table), metadata["horizontal_vertical_ratio"]),
        (table[:, 4] - table[:, 3]) / chip_width,
        capacity.sum((1, 2))[table[:, 2]] / (padded_rows * GRID_COLUMNS),
    ], 1).astype(np.float32)
    rectangles = np.stack([
        table[:, 0], table[:, 0] + table[:, 1],
        np.floor(table[:, 3] / chip_width * GRID_COLUMNS),
        np.ceil(table[:, 4] / chip_width * GRID_COLUMNS),
    ], 1).astype(np.int64)
    rectangles[:, 2:] = np.clip(rectangles[:, 2:], 0, GRID_COLUMNS)

    # 五、按高度、围栏及偶数行高供电极性分组，候选必须来自兼容组。
    unique_groups = set()
    for cell_index in range(count):
        height = int(heights[cell_index])
        phase = -1
        if height % 2 == 0:
            phase = int(power_types[cell_index])
        unique_groups.add((height, int(region[cell_index]), phase))
    cell_groups = []
    channel_groups = []
    group_specs = []
    cell_group_pointer = [0]
    channel_group_pointer = [0]
    for height, fence, phase in sorted(unique_groups):
        cell_mask = (heights == height) & (region == fence)
        channel_mask = (table[:, 1] == height) & (table[:, 2] == fence)
        if phase >= 0:
            cell_mask = cell_mask & (power_types == phase)
            channel_mask = channel_mask & (channel_power == phase)
        cells = np.flatnonzero(cell_mask)
        channels = np.flatnonzero(channel_mask)
        cell_groups.append(cells)
        channel_groups.append(channels)
        group_specs.append([height, fence, phase])
        cell_group_pointer.append(cell_group_pointer[-1] + len(cells))
        channel_group_pointer.append(channel_group_pointer[-1] + len(channels))

    return {
        "features": features,
        "net_features": np.stack([np.log1p(net_degree) / 10, fixed_fraction], 1).astype(np.float32),
        "member": members.astype(np.int64),
        "member_net": net_ids.astype(np.int64),
        "degree": np.maximum(1, degree),
        "net_degree": np.maximum(1, net_degree),
        "static_grid": grid,
        "cell_bins": cell_bins,
        "bin_counts": bin_counts,
        "points": points[:count].astype(np.float32),
        "xy": xy,
        "width": widths.astype(np.float32),
        "height": heights.astype(np.int64),
        "region": region.astype(np.int64),
        "channel": table.astype(np.int64),
        "channel_geometry": channel_geometry,
        "rectangle": rectangles,
        "capacity": capacity,
        "scalar": np.asarray([count, rows, chip_width, metadata["horizontal_vertical_ratio"]], np.float32),
        "group_spec": np.asarray(group_specs, np.int32),
        "cell_group_ptr": np.asarray(cell_group_pointer, np.int64),
        "cell_group_ids": np.concatenate(cell_groups).astype(np.int64),
        "channel_group_ptr": np.asarray(channel_group_pointer, np.int64),
        "channel_group_ids": np.concatenate(channel_groups).astype(np.int64),
    }
