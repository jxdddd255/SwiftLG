# ChannelNet：混合行高标准单元合法化

王梓淇（一作）、刘绵哲（二作），北京大学 VLSI CAD 课程项目。

当前源码基线为 **FAST-coverage-replay-20261210**，使用 checkpoint 101400；网络结构与权重未改。CPU/GPU共用源码，仅网络推理设备不同。仓库提供输入、源码、模型权重、运行依赖和本说明；输出DEF、实验记录、图表与报告不在当前发布文件树中。

## 目录

```text
run.py                 按顺序调用各处理阶段
input/<case>/          每个竞赛案例的四个原始输入
util/                  Python阶段函数
util/native/           C++实现和LEMON头文件及许可证
requirements.txt       Python依赖
```

`model/channelnet_101400.pt`为配套权重；`output/`和`util/bin/`由使用者运行或构建生成，不提交。

每个输入目录包括：`tech.lef`（工艺、站点和网格），`cells_modified.lef`（单元模板、尺寸及引脚），`placed.def`（全局布局、连接、围栏和固定物体），`placement.constraints`（移动限制和工艺约束）。输入来自课程提供的ICCAD 2017数据。`fft_2_md2/placed.def`仅将VIAS声明数72改为实际记录数69，几何和连接不变。

## 安装与编译

```bash
python -m venv .venv
# Linux
source .venv/bin/activate
# Windows PowerShell使用 .venv/Scripts/Activate.ps1
pip install -r requirements.txt
python util/build_native.py
```

Windows需要Visual Studio 2022 C++工具链；Linux需要支持C++14的g++和pthread。编译只在安装时执行，正常运行不调用编译器。GPU环境请安装与驱动相容的PyTorch版本；不能直接假定旧驱动支持最新CUDA wheel。

仓库已包含`model/channelnet_101400.pt`，默认直接使用它；也可用`--model`指定其他兼容checkpoint。该模型SHA256为`b1f7cf1dd9dcad6db963b0b0d39b10d475a6ad3949f56b06dd10b955f63c6c93`。

## 运行

```bash
# CPU；8线程为上限，Windows默认4线程推理以复现冻结结果
python run.py --case des_perf_a_md2 --device cpu --threads 8 --model model/channelnet_101400.pt
# 全部案例
python run.py --all --device cpu --model model/channelnet_101400.pt
# GPU只用于网络推理；原生后端仍使用CPU
CUDA_VISIBLE_DEVICES=6 python run.py --all --device cuda:0 --model model/channelnet_101400.pt
```

将`--case`后的名称替换成自己的输入文件夹名。结果默认写到`output/<case>.def`。更换输入和输出根目录时增加`--input-root /path/to/input --output-root /path/to/output`；更换CPU推理线程用`--inference-threads 8`。Linux默认8线程推理，Windows默认4线程；浮点归约差异可能改变少量候选选择，CPU/GPU质量应分别实测。

也支持四个文件直接输入：

```bash
python run.py -tech_lef /path/tech.lef -cell_lef /path/cells_modified.lef -input_def /path/placed.def -placement_constraints /path/placement.constraints -output_def /path/result.def --model model/channelnet_101400.pt --device cpu
```

## 流程与函数

1. `read_input`：提取四文件的几何和连接，保留DEF原文字节及字段偏移。
2. `build_features`、`predict_channels`：构造网络特征，预测每个单元的16个候选通道和相对评分。
3. `legalize`：约束传播、局部候选改选、源侧压缩LP选择迁出单元、剩余单元重插入，最后由LEMON求固定行和顺序下的横向位置。源侧LP并非全局单元到通道的整数指派模型。
4. `optimize_slots`：同模板、同围栏和同实际朝向的槽位交换，降低两单元总位移并控制二者最大位移。
5. `repair_tail`：先将少量远移单元放入更近的真实空段；对全部剩余超限单元执行一次协同重放，复用主后端和LEMON，仅当移动质量项Sam*Smm下降时采用。`tail_statistics`记录前半段，`coverage_statistics`记录后半段。
6. `write_def`：使用输入阶段保留的内存直接改写最终位置，不重复读取DEF。

LEMON按独立约束连通分量最多8线程求解，不做阶段间流水并行。输出计时从每例开始读取四文件到DEF写完关闭；仅排除跨案例共享的模型/动态库预加载、安装编译、外部独立评估和记录输出。生产流程保留求解所需的几何可行性约束与求解状态判断，不执行完整外部布局审计。

默认代价系数：网络1、距离0.08、拥挤0、激活0.01、迁出0.02、迁出数量0.25、边缘间距8；长尾线长权重0。本基线不包含后续尚在探索的分阶段超限软惩罚。

## 工作环境

本地：Windows 11、Intel Core Ultra 9 185H、Python 3.12、PyTorch 2.2、NumPy 1.26、MSVC 19.44。服务器：Ubuntu 16.04、双路Xeon E5-2620 v4、GTX 1080 Ti、Python 3.9、PyTorch 1.8.1+cu101、GCC 5.4。CPU线程上限8，GPU只负责推理，不改CPU后端。

## 依赖

LEMON许可证见`util/native/vendor/LICENSE`。课程输入保留来源；本项目不是OpenROAD原生合法化算法或官方竞赛评估器。
