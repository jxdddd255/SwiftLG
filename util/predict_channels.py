"""阶段三：在同一FP32网络上进行CPU或GPU候选通道预测。"""

import numpy as np
import torch


def make_batch(network_input, device):
    """输入NumPy特征字典与设备字符串；返回网络encode/score所需的张量字典。"""
    scalar = network_input["scalar"]
    count = int(scalar[0])
    rows = int(scalar[1])
    chip_width = float(scalar[2])
    group_spec = network_input["group_spec"]
    cell_ids = network_input["cell_group_ids"]
    cell_pointer = network_input["cell_group_ptr"]
    channel_ids = network_input["channel_group_ids"]
    channel_pointer = network_input["channel_group_ptr"]
    group_fields = {
        "scalar", "group_spec", "cell_group_ids", "cell_group_ptr",
        "channel_group_ids", "channel_group_ptr",
    }
    batch = {}
    for name, values in network_input.items():
        if name not in group_fields:
            batch[name] = torch.from_numpy(values).to(device)
    batch["count"] = count
    batch["rows"] = rows
    batch["chip_width"] = chip_width
    batch["rho"] = float(scalar[3])

    groups = []
    for group_index in range(len(group_spec)):
        cells = cell_ids[cell_pointer[group_index]:cell_pointer[group_index + 1]]
        channels = channel_ids[channel_pointer[group_index]:channel_pointer[group_index + 1]]
        groups.append((torch.as_tensor(cells, device=device), torch.as_tensor(channels, device=device)))
    batch["groups"] = groups
    point = batch["points"]
    batch["sample"] = torch.stack([
        2 * point[:, 0] / chip_width - 1,
        2 * point[:, 1] / batch["static_grid"].shape[-2] - 1,
    ], 1)
    return batch


@torch.no_grad()
def predict_channels(model, network_input, device, candidate_count):
    """
    目的：为各单元输出最多K个可用通道及相对最高分的评分损失。
    输入：model、build_features的字典、设备字符串、K；不读取GT。
    输出：channel_ids为int32[N,K]，score_losses为float32[N,K]，channel_table为int32[C,9]。
    不足K个有效候选时用-1和inf填充，后端据此跳过；这是候选表达的一部分。
    当前发布版后端固定K=16，修改此数值需同时修改并重新构建原生后端。
    """
    batch = make_batch(network_input, device)
    query, key = model.encode(batch)
    channel_ids = torch.full((batch["count"], candidate_count), -1, dtype=torch.long, device=query.device)
    score_losses = query.new_full((batch["count"], candidate_count), float("inf"))

    # 分块仅限制评分矩阵的峰值内存，所有单元仍经过相同网络和候选集合。
    for all_cells, channels in batch["groups"]:
        for start in range(0, len(all_cells), 2048):
            cells = all_cells[start:start + 2048]
            scores = model.score(query, key, batch, cells, channels)
            selected_count = min(candidate_count, len(channels))
            values, local_ids = scores.topk(selected_count, 1)
            allowed = values > -5e8
            channel_ids[cells, :selected_count] = torch.where(allowed, channels[local_ids], torch.full_like(local_ids, -1))
            score_losses[cells, :selected_count] = torch.where(
                allowed, values[:, :1] - values, torch.full_like(values, float("inf"))
            )

    # 拷回CPU会等待GPU计算完成，使调用方计时覆盖实际推理和传输。
    return {
        "channel_ids": channel_ids.to(torch.int32).cpu().numpy(),
        "score_losses": score_losses.cpu().numpy(),
        "channel_table": network_input["channel"].astype(np.int32),
    }
