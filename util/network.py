"""现有ChannelNet的推理结构；参数名称与101400步checkpoint保持一致。"""

import math

import torch
from torch import nn
import torch.nn.functional as functional


def make_mlp(input_size, hidden_size, output_size):
    """输入三个维度，返回Linear→SiLU→Linear，用于消息和候选编码。"""
    return nn.Sequential(
        nn.Linear(input_size, hidden_size),
        nn.SiLU(),
        nn.Linear(hidden_size, output_size),
    )


class MessageRound(nn.Module):
    """一轮cell→net→cell的连接关系消息传递，所有隐向量维度均为64。"""

    def __init__(self):
        super().__init__()
        self.cell_message = nn.Linear(64, 64, bias=False)
        self.net_message = nn.Linear(64, 64, bias=False)
        self.net_update = make_mlp(128, 64, 64)
        self.cell_update = make_mlp(128, 64, 64)
        self.net_norm = nn.LayerNorm(64)
        self.cell_norm = nn.LayerNorm(64)

    def forward(self, cell, fixed, net, batch):
        """输入单元、固定端点、net编码及CSR索引；返回更新后的cell和net编码。"""
        endpoints = torch.cat([cell, fixed], 0)

        # 将各连接端点的消息按net汇总，再更新net表示。
        messages = self.cell_message(endpoints)[batch["member"]]
        pooled = net.new_zeros(net.shape).index_add(0, batch["member_net"], messages)
        pooled = pooled / batch["net_degree"][:, None]
        net = self.net_norm(net + self.net_update(torch.cat([net, pooled], 1)))

        # 将net消息送回可移动单元；固定端点仅提供固定上下文。
        messages = self.net_message(net)[batch["member_net"]]
        pooled = endpoints.new_zeros(endpoints.shape).index_add(0, batch["member"], messages)
        pooled = pooled[:len(cell)] / batch["degree"][:len(cell), None]
        cell = self.cell_norm(cell + self.cell_update(torch.cat([cell, pooled], 1)))
        return cell, net


class ConvBlock(nn.Sequential):
    """两层3×3卷积，用于处理芯片空间栅格。"""

    def __init__(self, input_channels, output_channels):
        super().__init__(
            nn.Conv2d(input_channels, output_channels, 3, padding=1, bias=False),
            nn.GroupNorm(8, output_channels),
            nn.SiLU(),
            nn.Conv2d(output_channels, output_channels, 3, padding=1, bias=False),
            nn.GroupNorm(8, output_channels),
            nn.SiLU(),
        )


class SmallUNet(nn.Module):
    """对静态空间特征和单元消息栅格做两级下采样、上采样。"""

    def __init__(self):
        super().__init__()
        self.first = ConvBlock(16, 32)
        self.down1 = ConvBlock(32, 64)
        self.down2 = ConvBlock(64, 96)
        self.up1 = ConvBlock(160, 64)
        self.up2 = ConvBlock(96, 32)

    def forward(self, image):
        """输入float32[1,16,H,128]，返回float32[1,32,H,128]空间编码。"""
        first = self.first(image)
        second = self.down1(functional.avg_pool2d(first, 2))
        third = self.down2(functional.avg_pool2d(second, 2))
        upsampled = functional.interpolate(third, size=second.shape[-2:], mode="bilinear", align_corners=False)
        second = self.up1(torch.cat([upsampled, second], 1))
        upsampled = functional.interpolate(second, size=first.shape[-2:], mode="bilinear", align_corners=False)
        return self.up2(torch.cat([upsampled, first], 1))


class ChannelNet(nn.Module):
    """连接消息与空间上下文共同为可用通道评分，不预测单元横向最终坐标。"""

    def __init__(self):
        super().__init__()
        self.cell_encoder = nn.Sequential(make_mlp(16, 64, 64), nn.LayerNorm(64))
        self.net_encoder = nn.Linear(2, 64)
        self.rounds = nn.ModuleList([MessageRound(), MessageRound()])
        self.grid_projection = nn.Linear(64, 8)
        self.spatial = SmallUNet()
        self.query = make_mlp(96, 64, 32)
        self.key = make_mlp(40, 64, 32)

        # 所有候选共享的末层偏置会在相对评分中抵消，沿用原模型无偏置结构。
        self.key[-1].bias = None
        self.relative_weights = nn.Parameter(torch.tensor([0.0, -0.05, -0.05, 0.0]))
        self.log_temperature = nn.Parameter(torch.tensor(math.log(math.expm1(0.95))))

    def encode(self, batch):
        """输入推理张量字典；返回单元query[N,32]和通道key[C,32]。"""
        count = batch["count"]
        endpoints = self.cell_encoder(batch["features"])
        cell = endpoints[:count]
        fixed = endpoints[count:]
        net = self.net_encoder(batch["net_features"])
        for layer in self.rounds:
            cell, net = layer(cell, fixed, net, batch)

        # 将连接消息汇总到物理栅格，结合固定空间特征计算局部上下文。
        height, width = batch["static_grid"].shape[-2:]
        grid = cell.new_zeros((height * width, 8))
        grid = grid.index_add(0, batch["cell_bins"], self.grid_projection(cell))
        grid = grid / batch["bin_counts"][:, None]
        grid = grid.reshape(height, width, 8).permute(2, 0, 1)
        image = self.spatial(torch.cat([grid, batch["static_grid"]], 0)[None])
        sampled = functional.grid_sample(image, batch["sample"][None, None], align_corners=False)
        sampled = sampled[0, :, 0].T

        # 前缀和在常数次索引内得到每个通道范围内的空间特征均值。
        prefix = functional.pad(image[0].cumsum(1).cumsum(2), (1, 0, 1, 0))
        row_start, row_end, column_start, column_end = batch["rectangle"].T
        pooled = (
            prefix[:, row_end, column_end] - prefix[:, row_start, column_end]
            - prefix[:, row_end, column_start] + prefix[:, row_start, column_start]
        ).T
        pooled = pooled / ((row_end - row_start) * (column_end - column_start))[:, None]
        query = self.query(torch.cat([cell, sampled], 1))
        key = self.key(torch.cat([pooled, batch["channel_geometry"]], 1))
        return query, key

    def score(self, query, key, batch, cells, channel_ids):
        """输入一组单元和兼容通道编号；返回float32[单元数,通道数]评分矩阵。"""
        channel = batch["channel"][channel_ids]
        left = channel[:, 3].float()
        right = channel[:, 4].float()
        cell_width = batch["width"][cells, None]

        # 宽度限制是算法候选的硬条件，不属于可删除的输入格式检查。
        allowed = right[None] - left[None] >= cell_width
        initial = batch["xy"][cells]
        nearest_x = torch.maximum(left[None], torch.minimum(initial[:, 0, None], right[None] - cell_width))
        vertical_distance = (channel[None, :, 0] - initial[:, 1, None]) / 4
        horizontal_distance = (nearest_x - initial[:, 0, None]).abs() * batch["rho"] / 4
        slack = (right[None] - left[None] - cell_width) / batch["chip_width"]
        weights = self.relative_weights
        scores = query[cells].matmul(key[channel_ids].T) / math.sqrt(32)
        scores = (
            scores + weights[0] * vertical_distance + weights[1] * vertical_distance.abs()
            + weights[2] * horizontal_distance + weights[3] * slack
        )
        scores = scores / (functional.softplus(self.log_temperature) + 0.05)
        return scores.masked_fill(~allowed, -1e9)


def load_model(checkpoint_file, device):
    """输入checkpoint路径与设备字符串；返回已加载相同权重、处于eval模式的模型。"""
    model = ChannelNet()
    checkpoint = torch.load(checkpoint_file, map_location="cpu")
    model.load_state_dict(checkpoint["model"])
    model.to(device)
    model.eval()
    return model
