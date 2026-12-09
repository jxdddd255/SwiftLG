# ChannelNet: 混合行高标准单元合法化

王梓淇（一作）、刘绵哲（二作） · 北京大学 VLSI CAD 课程项目

从全局布局的四个输入文件出发，通过连接图和空间网络预测候选通道，再用约束传播、候选改选及 LEMON 线性优化生成合法化 DEF。CPU 和 GPU 共用全部源码、FP32 权重及后端，只切换网络推理设备。

本发布固定为 **FAST-order-refine-20261209-portable + checkpoint 101400**。后续扩展数据训练是另一项实验，没有替换这里的已测模型。

[四页会议风格报告](report/paper.pdf) · [报告源码](report/paper.tex) · [逐案例结果](RUN_REPORT.md)。下载仓库后，用浏览器打开 `figures/index.html` 查看训练/验证分组图表。

## 目录与输入

```text
run.py                    顺序调用各阶段的入口
input/<case>/             每例四个竞赛输入
output/                   运行生成 <case>.def，不提交生成结果
model/                    推理权重及其来源
util/                     各阶段 Python 函数
util/native/              C++ 提取、通道几何、布局、槽位优化、DEF 写出
util/native/vendor/       LEMON 头文件及原许可证
util/bin/                 本机编译产物，不提交 Git
figures/index.html        16例图表；训练12例与验证4例分开展示
report/                   会议风格报告及可编辑源码
RESULTS.json              已记录的 CPU/GPU 耗时和质量
```

每个 `input/<case>/` 放以下四个文件：

|文件|内容|
|---|---|
|`tech.lef`|工艺层、站点和布局网格定义|
|`cells_modified.lef`|器件模板尺寸、引脚及供电信息|
|`placed.def`|全局布局位置、网络连接、围栏、固定物体和供电结构|
|`placement.constraints`|竞赛附加工艺约束|

仓库包含16个课程竞赛案例的输入。`fft_2_md2/placed.def` 的 VIAS 声明数由72最小修正为实际记录数69，布局和连接未改；原始及发布文件散列见 [INPUT_PROVENANCE.json](INPUT_PROVENANCE.json)。课程分享链接已过期，不能重新下载核对；64份本地文件已与冻结实验的散列逐项对齐。

## 安装和编译

在项目根目录执行。建议使用独立环境：

```bash
python -m venv .venv
# Linux:
source .venv/bin/activate
# Windows PowerShell: .venv/Scripts/Activate.ps1
pip install -r requirements.txt
python util/build_native.py
```

Windows 需要 Visual Studio 2022 C++ 工具链；Linux 需要支持 C++14 的 g++。构建在计时前执行一次，`run.py` 不会临时编译。GPU 运行请先安装与服务器驱动匹配的 PyTorch；旧驱动机器不能直接用最新 CUDA wheel。

## CPU 运行

```bash
python run.py --case pci_bridge32_a_md1 --device cpu
python run.py --all --device cpu
```

将 `--case` 后的名称替换为自己的案例文件夹名。结果是 `output/pci_bridge32_a_md1.def`。更换输入根目录、保留另一轮结果：

```bash
python run.py --case my_case --input-root /path/to/input --output-root /path/to/new_output --device cpu
```

## GPU 运行

原生布局仍在 CPU 上进行；只有网络推理使用 GPU。与 CPU 使用相同命令，切换设备：

```bash
CUDA_VISIBLE_DEVICES=6 python run.py --all --device cuda:0
```

这里 `6` 是宿主机 GPU 编号；`cuda:0` 是该进程可见的第一张卡。按实际空闲卡修改。此入口只运行有限时长推理，不启动训练或后台温控服务。

CPU/GPU 的浮点实现及 PyTorch 版本不同，少量候选评分可能不同，DEF 不保证逐字相同。两套实测质量均保存在 `RESULTS.json`，性能图按约定使用 CPU 结果。

## 按四个文件路径运行

```bash
python run.py -tech_lef /path/tech.lef -cell_lef /path/cells_modified.lef -input_def /path/placed.def -placement_constraints /path/placement.constraints -output_def /path/result.def --device cpu -cpu 4
```

`-cpu` 设置 PyTorch CPU 线程数。每次启动只加载一次模型。相同输出路径会被覆盖，需要留存时换 `--output-root` 或 `-output_def`。

## 各阶段函数

|顺序|函数|输出|
|---|---|---|
|1|`read_input()`|C++ 从四文件提取几何、供电和连接数组|
|2|`build_features()`|单元/net 特征、物理栅格和混合行高可放通道|
|3|`load_model()` / `predict_channels()`|每单元至多16候选及相对最高分的评分损失|
|4|`legalize()`|候选改选、共享行约束传播、LEMON 落位及相邻顺序改善|
|5|`optimize_slots()`|兼容合法槽位内的实例归属优化|
|6|`write_def()`|C++ 扫描原 DEF，只更新可移动实例位置和朝向|

网络不读取 GT 或以前生成的合法布局。单元模板长宽、底部供电极性等已展开进输入特征；横向单位为 site，纵向单位为行高。后端返回 `int32[N,4]`，依次为横坐标、起始行、通道编号、候选序号；序号 `-1` 表示采用前16候选之外的合法通道。

这是已验证的 FAST 启发式流程，包含通用可行核和重新插入路径，不是“全局整数指派必有解”的算法。候选兼容、容量、相对顺序与求解器状态属于计算主干。独立合法性评估不嵌入正常运行。

## 实测结果和计时口径

|16例合计|CPU|GPU|
|---|---:|---:|
|四文件读取到 DEF 写完|89.882 s|68.527 s|
|含一次导入/加载及临时目录清理的程序时间|95.297 s|73.534 s|
|单元数加权平均 L1 位移|1.013286 行高|1.014285 行高|
|全部案例最大 L1 位移|79.721 行高|79.721 行高|
|HPWL 合计|30,752,717.374 µm|30,753,586.991 µm|

案例计时**包含 DEF 导出**，不含编译、独立检查、指标计算或实验记录写盘。独立启动每一例时还应计入该次程序启动与模型加载，不能把批处理共享初始化隐藏到比赛单例计时之外。原始记录的15例检查通过，FFT2因原输入计数问题为 UNKNOWN；发布副本只修正该计数，并另做检查及16例输出对齐复测，见 `RELEASE_VERIFICATION.json`。检查覆盖声明的几何、网格、围栏和供电规则，不等同官方 Olympus 工艺违规认证。

图表中的16例等权平均：每例时间 CPU 5.618 s、GPU 4.283 s、Ripple 8.136 s；HPWL 相对 Ripple 高1.05%，平均位移高36.75%，每例最大位移均值高11.07%。T8 是本地冻结的 v0.3.7 实现，其历史时间不可当作同机同环境公平测速。

### 训练与验证

发布模型有460,013个参数。12个训练案例和4个验证案例固定隔离；验证为 `des_perf_a_md2`、`pci_bridge32_b_md3`、`fft_a_md3`、`edit_dist_a_md3`。同一家族可能跨集合，因此不是未见设计家族的泛化检验。

|101400步，同一标签口径、逐案例等权|训练12例|验证4例|
|---|---:|---:|
|Top-1 通道命中率|92.09%|69.94%|
|Top-4 通道命中率|99.96%|98.53%|
|标签交叉熵|0.0808|2.4429|

验证集平均位移约为 Ripple 的1.99倍，说明 Top-4 候选召回率高仍不足以保证良好的一阶排序与最终布局。当前模型泛化能力有明显不足，不能宣称已达到90%的验证选行目标。验证结果见 `MODEL_EVALUATION.json`。

### 硬件和软件

|项目|本地 CPU 测试|服务器 GPU 测试|
|---|---|---|
|CPU|Intel Core Ultra 9 185H，16核22线程|双路 Intel Xeon E5-2620 v4，32逻辑线程|
|推理设备|CPU，4线程|NVIDIA GeForce GTX 1080 Ti（GPU5）|
|系统|Windows 11 x64|Ubuntu 16.04 x86-64|
|Python / PyTorch / NumPy|3.12.13 / 2.2.2 / 1.26.4|3.9 / 1.8.1+cu101 / 1.24.4|
|原生编译器|MSVC 19.44|GCC 5.4；通过等价兼容语法编译|

以上是异机单轮实测，不能把时间差全归因于 GPU。原生源码可用 C++14 构建；Windows 的 MSVC 使用 C++17 模式。所附推理包不是已适配2017评测旧系统的单一可执行文件。

## 参考与第三方代码

- W.-K. Chow, C.-W. Pui, E. F. Y. Young. [Legalization Algorithm for Multiple-Row Height Standard Cell Design](https://doi.org/10.1145/2897937.2898038), DAC 2016.
- H. Li et al. [Routability-Driven and Fence-Aware Legalization for Mixed-Cell-Height Circuits](https://doi.org/10.1145/3195970.3196107), DAC 2018.
- Z. Zhu et al. [Mixed-Cell-Height Legalization Considering Technology and Region Constraints](https://doi.org/10.1109/TCAD.2020.2976674), IEEE TCAD 2020.

LEMON 依赖的许可见 `util/native/vendor/LICENSE`；竞赛输入保留原文件内容与来源说明。库中的课程报告不代表 ACM 正式出版物。
