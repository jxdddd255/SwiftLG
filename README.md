# SwiftLP-LG：基于线性规划的高速通用合法化算法

王梓淇、刘绵哲，北京大学 VLSI CAD 课程项目。

SwiftLP-LG 是面向混合行高标准单元的 CPU 合法化算法，通过候选条带、双阶段线性规划、流式整数化、局部重放与最小费用流落位协调放置约束，并以长尾处理和联合横移优化布局质量。运行需要 Python、NumPy 和提前编译的 C++ 工具。

项目地址：https://github.com/jxdddd255/SwiftLP-LG。

## 目录

```text
run.py                    按顺序调用每个阶段
config.json               当前采用的算法参数
input/<case>/             每个案例的四个输入文件
output/                   运行后生成 <case>.def，不提交 Git
util/*.py                 各阶段接口及数据组织
util/native/              C++ 实现
util/native/vendor/       LEMON 头文件及许可证
util/bin/                 安装时编译生成，不提交 Git
```

四个输入分别是：

- `tech.lef`：工艺层、放置站点及基础网格。
- `cells_modified.lef`：单元模板尺寸、引脚矩形、对称性及电源信息。
- `placed.def`：全局布局位置、固定物体、围栏、固定端口及连接关系。连接原文会保留，当前算法不生成神经网络连接特征。
- `placement.constraints`：位移上限、边缘间距及本赛题的其他放置约束。

仓库包含课程提供的 16 例 ICCAD 2017 输入。仅对 `fft_2_md2/placed.def` 做了一个文本修正：VIAS 声明数从 72 改为实际的 69；没有改变记录、几何、全局布局位置或连接。`INPUT_PROVENANCE.json` 保留输入来源及这项修正。原网盘链接已过期，不能据此声称重新核对过远端压缩包。

## 安装与提前编译

已验证的执行环境是 Linux x86-64。使用支持 C++14 的 g++、pthread 和 Python 3.9 或更新版本：

```bash
python3 -m venv .venv
source .venv/bin/activate
python -m pip install -r requirements.txt
python util/build_native.py
```

编译依次执行，不在算法运行时调用编译器。主落位程序使用 `-O3 -march=native -DNDEBUG`，其他工具使用 `-O2`，均不启用 `fast-math`。`-march=native` 面向构建机器的 CPU，换机器后应重新编译。

构建脚本也包含 Windows/MSVC 路径，需要 Visual Studio 的桌面 C++ 工具链；**当前精简版本尚未完成 Windows 全流程验证**，请以 Linux 路径复现。

## 运行及替换自己的路径

```bash
# 单个案例；将案例名替换成 input 下自己的文件夹名称
python run.py --case fft_2_md2

# 所有案例，逐个运行；每个案例最多使用 8 个算法线程
python run.py --all

# 使用自己的输入和输出根目录
python run.py --case my_case --input-root /path/to/input --output-root /path/to/output
```

最后一条命令需要把 `/path/to/input` 和 `/path/to/output` 替换成自己的目录；四个输入放在 `/path/to/input/my_case/`，结果写到 `/path/to/output/my_case.def`。输出目录会自动创建。

也可以直接指定四个文件，不要求它们在同一个文件夹：

```bash
python run.py \
  -tech_lef /path/to/tech.lef \
  -cell_lef /path/to/cells_modified.lef \
  -input_def /path/to/placed.def \
  -placement_constraints /path/to/placement.constraints \
  -output_def /path/to/result.def
```

把每一个 `/path/to/...` 替换成实际文件路径。运行后的标准输出是阶段耗时和算法统计；输出 DEF 不包含这些统计。默认读取 `config.json` 中的参数，无需模型加载或设备选择。

## 阶段接口与算法

`run_case(input_files, output_file, transport)` 接收四个文件的 `Path` 映射、一个输出 `Path` 和一次性加载的运输求解库。内部坐标以 site 列和行编号表示，模板大小为整数 site 宽度和行高；引脚几何保留半 DBU 精度。最终布局是 `int32[N,4]`，四列为横向 site、起始行、通道编号和候选排名。

| 阶段函数 | 目的及输入输出 |
| --- | --- |
| `input_io.read_input`、`prepare_design` | 一次解析四文件，保留 DEF 原文字节、放置字段偏移和供电/围栏/引脚矩形；返回设计字典。 |
| `geometry.build_channels`、`find_candidates` | 交叉每行可放区间，得到 1–4 行高通道；并行查询各单元最近的两个兼容通道。通道表为 `int32[C,9]`，包含起始行、高度、围栏、左右端及底层资源编号。 |
| `allocate_channels.assign` | 将单元宽度作为供应量、通道宽度作为容量，求最小费用流；局部窗口拥挤通过付费溢出边软罚。宽度流可以分到多个候选，因此还要传播成整单元选择。输出重排的候选表。 |
| `legalize.legalize` | 约束传播、局部联动改选、源侧压缩 LP 与重插入处理冲突，再由 LEMON 求固定行和横向顺序下的位置。初始容量 LP 是松弛，不能单独保证几何无重叠；本阶段保留修复。 |
| `optimize_slots.optimize_slots` | 兼容组内作批量槽位交换；独立组最多 8 线程，降低位移。 |
| `repair_tail.repair_tail` | 先查询较近的真实空段，再对剩余超限单元作一次协同重放，复用主落位器。以移动质量项改善决定是否接受。 |
| `optimize_pins.improve` | 缓存引脚接入风险，用链式动态规划联合横移，在位移、引脚遮挡和边缘间距之间权衡。 |
| `input_io.write_def` | 在保留的原文上修改最终放置字段，只写出一次 DEF；其他字段沿用原文。 |

初始候选数为 2，冲突修复可以搜索其他兼容通道，不能将本算法理解为硬限制在 Top-2。LEMON 是最小费用流库；本工程没有依赖商业 LP/MILP 软件。`config.json` 的 `initial_*` 控制宽度分配，`distance/congestion/activation/eviction*` 等控制后端修复，`excess` 控制移动超限软罚，`joint_*` 控制横移修复。它们属于不同阶段的代价，不能直接相加解释成一个全局目标。

## 计时、线程与内存

单例计时从首次读取四文件开始，到唯一 DEF 写完关闭为止，包含该案例的解析、准备、临时数组读写、求解、修复和序列化。安装编译、与输入无关的一次性动态库预加载、独立指标计算及记录输出不计入。没有把每个案例特有的准备移到计时之外。`--all` 顺序运行案例，各阶段只在独立工作内部最多用 8 线程，不作多案例流水线并行。

正常执行不运行独立布局审计、输入哈希检查或重复解析；保留几何约束、求解器状态和读写失败传播，它们用于算法决策及避免输出不完整结果。独立合法性和软违规评估应在算法计时之外进行。

测量硬件为双路 Intel Xeon E5-2620 v4（2.10 GHz，合计 16 物理核/32 逻辑核），单次算法固定使用其中 8 个物理核；Ubuntu 16.04、GCC 5.4、Python 3.9。最终流程只使用 CPU，服务器显卡不参与计算。内存上限按赛题要求为 16 GiB。

## 来源和依赖

- [ICCAD 2017 Problem C](https://www.iccad-contest.org/2017/Problems.html)：赛题与输入说明。
- [LEMON](https://lemon.cs.elte.hu/trac/lemon)：最小费用流工具；随仓库保留的许可证见 `util/native/vendor/LICENSE`。

本工程是课程项目的独立实现，不是 OpenROAD 原生合法化器，也不是官方评估器。仓库仅发布复现必需的输入、代码、配置与说明，不放生成布局、实验统计、论文或幻灯片。
