# SwiftLP-LG：基于线性规划的高速通用合法化算法

王梓淇、刘绵哲，北京大学芯片设计与自动化课程项目。

SwiftLP-LG 面向混合行高标准单元布局。它以稀疏宽度流分配条带容量，借助压缩线性规划选择迁出单元，用最小费用流确定横坐标。对可由单侧边型决定的间距要求，算法在分配前预留空间。随后通过跨行重放、局部换序、空位搜索和合法镜像改善位移、引脚接入与线长。运行需要 Python、NumPy 和提前编译的 C++ 工具。

项目地址 https://github.com/jxdddd255/SwiftLP-LG。

## 实测结果

在 Intel Xeon E5-2620 v4 上逐例运行，每例最多 8 线程。仓库中的 16 个 ICCAD 2017 案例和 18 个外部案例均通过独立硬约束检查。34 例共用时 149.00 秒，间距违规为 0 对。

五种实现共同通过 29 例，其中竞赛 15 例、外部 14 例。得分和耗时仅在这 29 例上求和，均为越低越好。纯质量分计入位移、线长、密度和工艺违规。每例综合分将纯质量分乘以时间因子，时间参考值取五种实现该例实测耗时的中位数。所有案例使用同一组参数，算法和参数的选择参考过这组基准。

| 实现 | 通过数（全部 34 例） | 纯质量总分 | 综合总分 | 总耗时（秒） |
| --- | ---: | ---: | ---: | ---: |
| SwiftLP-LG | **34/34** | **42.4827** | **40.5161** | **121.26** |
| RippleLG | 33/34 | 61.4039 | 60.9772 | 182.62 |
| ColdNoodle | **34/34** | 1684.4956 | 1701.3658 | 426.83 |
| Ophidian | 33/34 | 8664.1563 | 9015.4922 | 257.66 |
| MCHLG | 31/34 | 43.0536 | 44.1814 | 1016.14 |

在 29 例共同集合上，SwiftLP-LG 比 RippleLG 节省 33.60% 的时间。两者的违规引脚分别为 473 个和 489 个。SwiftLP-LG 与 MCHLG 的平均位移分别为 0.728553 和 0.729186 行高。

在 15 例共同通过的 ICCAD 2017 案例上，SwiftLP-LG 的纯质量总分为 27.6166，含时间综合总分为 27.3081，耗时 93.46 秒。两个集合使用同一组算法参数。

<details>
<summary>SwiftLP-LG 逐例实测值</summary>

位移以基础行高计，ΔH 为相对全局布局的 HPWL 增幅。平均位移按单元统计，评分中的平均位移按高度组等权。共同集合以外的案例仅列出纯质量分。引脚列按发生违规的信号引脚去重。

| 案例 | 判定 | 耗时（秒） | ΔH（%） | 平均位移 | 最大位移 | 违规引脚 | 纯质量分 | 综合分 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `des_perf_1` | PASS | 14.384 | 6.073 | 0.687 | 4.954 | 200 | 0.1915 | 0.1915 |
| `des_perf_a_md1` | PASS | 9.393 | 1.664 | 0.560 | 60.730 | 67 | 4.0444 | 3.9855 |
| `des_perf_a_md2` | PASS | 9.527 | 1.570 | 0.548 | 40.386 | 59 | 2.5586 | 2.4351 |
| `des_perf_b_md1` | PASS | 8.278 | 1.638 | 0.489 | 38.769 | 26 | 0.4514 | — |
| `des_perf_b_md2` | PASS | 7.555 | 0.959 | 0.517 | 19.135 | 0 | 0.7378 | 0.7260 |
| `edit_dist_1_md1` | PASS | 10.900 | 1.179 | 0.582 | 6.460 | 0 | 0.6881 | 0.6905 |
| `edit_dist_a_md2` | PASS | 10.987 | 0.481 | 0.531 | 16.400 | 0 | 0.6992 | 0.6992 |
| `edit_dist_a_md3` | PASS | 12.607 | 1.409 | 0.706 | 23.300 | 13 | 0.8955 | 0.8625 |
| `fft_2_md2` | PASS | 2.514 | 10.542 | 0.849 | 7.452 | 2 | 0.8053 | 0.8040 |
| `fft_a_md2` | PASS | 2.505 | 0.801 | 0.493 | 34.347 | 0 | 0.7487 | 0.7564 |
| `fft_a_md3` | PASS | 2.476 | 0.959 | 0.466 | 10.962 | 0 | 0.5882 | 0.5979 |
| `pci_bridge32_a_md1` | PASS | 1.668 | 2.307 | 0.608 | 42.572 | 0 | 0.9423 | 0.9423 |
| `pci_bridge32_a_md2` | PASS | 2.524 | 4.382 | 0.784 | 18.066 | 9 | 1.0152 | 1.0124 |
| `pci_bridge32_b_md1` | PASS | 2.029 | 1.951 | 0.627 | 51.669 | 0 | 1.2029 | 1.2000 |
| `pci_bridge32_b_md2` | PASS | 2.114 | 2.197 | 0.574 | 54.571 | 3 | 5.6472 | 5.5835 |
| `pci_bridge32_b_md3` | PASS | 2.278 | 2.827 | 0.633 | 50.822 | 11 | 6.8516 | 6.8213 |
| `asap7_ethmac_mbff` | PASS | 2.105 | 6.101 | 0.846 | 3.781 | 0 | 0.7902 | 0.6900 |
| `asap7_jpeg_mbff` | PASS | 1.578 | 7.835 | 0.773 | 3.337 | 0 | 0.7431 | 0.6433 |
| `asap7_mpeg2_idct_mbff` | PASS | 1.460 | 7.241 | 0.764 | 3.800 | 0 | 0.7013 | 0.6046 |
| `asap7_picorv32_mbff` | PASS | 0.506 | 3.806 | 0.623 | 4.678 | 0 | 0.7602 | 0.6470 |
| `asap7_tage_update_mbff` | PASS | 0.259 | 1.431 | 1.655 | 172.770 | 0 | 3.1796 | — |
| `chiplet_noc_pd3_v1` | PASS | 1.951 | 4.143 | 0.608 | 8.879 | 0 | 0.6895 | — |
| `dynamic_node_asap7_mbff_pg` | PASS | 0.592 | 5.589 | 0.982 | 3.904 | 0 | 0.8309 | 0.7329 |
| `ihp130_croc_mbff` | PASS | 1.371 | 3.409 | 0.575 | 4.227 | 0 | 0.8268 | 0.6854 |
| `ispd15_des_perf_a_4f` | PASS | 6.881 | 8.743 | 1.347 | 71.296 | 109 | 2.5111 | 2.4785 |
| `ispd15_des_perf_b_12f` | PASS | 4.217 | 0.711 | 0.411 | 7.644 | 0 | 0.4456 | 0.4283 |
| `ispd15_matrix_mult_b_3f` | PASS | 17.189 | 14.474 | 2.086 | 78.590 | 264 | 4.2712 | — |
| `ispd19_test5_3f` | PASS | 1.930 | 12.392 | 2.171 | 45.533 | 0 | 3.5515 | 3.1643 |
| `litedram_asap7_mbff_pg` | PASS | 0.664 | 5.464 | 0.690 | 2.400 | 0 | 0.6618 | 0.5651 |
| `openfasoc_tempsense_1f` | PASS | 0.046 | 7.206 | 0.724 | 5.747 | 0 | 0.8213 | 0.6571 |
| `openroad_upf_dual_aes` | PASS | 1.364 | 0.806 | 0.452 | 22.116 | 0 | 0.5562 | 0.4549 |
| `openroad_upf_dual_spm` | PASS | 0.065 | 2.229 | 0.591 | 2.250 | 0 | 0.6174 | — |
| `sha3_asap7_mbff_pg` | PASS | 0.891 | 0.851 | 0.663 | 2.667 | 0 | 0.5651 | 0.4844 |
| `so3_vga_l3` | PASS | 4.195 | 23.450 | 0.940 | 3.903 | 0 | 1.1011 | 0.9723 |

</details>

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
- `placed.def` 提供全局布局位置、固定物体、围栏、固定端口及连接关系。程序保留连接原文，解析线网端点供增量 HPWL 计算使用。
- `placement.constraints`：位移上限、边缘间距及本赛题的其他放置约束。

仓库包含课程提供的16例ICCAD 2017输入与18例额外输入，共34例。仅对 `fft_2_md2/placed.def` 做了一个文本修正：VIAS 声明数从 72 改为实际的 69；没有改变记录、几何、全局布局位置或连接。`INPUT_PROVENANCE.json` 保留输入来源及这项修正。

## 额外18例输入与来源

额外案例与16个ICCAD 2017案例统一放在`input/<case>/`，每例均含`tech.lef`、`cells_modified.lef`、`placed.def`和`placement.constraints`。
下表列出上游设计或基准来源，以及本项目构造全局布局输入的方式。设计、工艺库和生成工具的版权及许可证归各上游项目。

| 案例目录 | 上游来源 | 本项目输入构造 |
| --- | --- | --- |
| `asap7_ethmac_mbff` | [ORFS](https://github.com/The-OpenROAD-Project/OpenROAD-flow-scripts/tree/58710a4b342a6f8b3e4b1a87b51def0e2121bcc6/flow/designs/src/ethmac) | Ethernet MAC RTL经Yosys综合、ASAP7多位触发器聚类后生成GP。 |
| `asap7_jpeg_mbff` | [ORFS](https://github.com/The-OpenROAD-Project/OpenROAD-flow-scripts/tree/58710a4b342a6f8b3e4b1a87b51def0e2121bcc6/flow/designs/src/jpeg) | JPEG RTL经Yosys综合、ASAP7多位触发器聚类后生成GP。 |
| `asap7_mpeg2_idct_mbff` | [mpeg2fpga](https://github.com/OldRepoPreservation/mpeg2fpga/blob/2d51ffc21d5a8372cbfaa6be9dfde4a5b863245a/rtl/mpeg2/idct.v) | 提取MPEG-2 IDCT模块，在ASAP7上生成含1/2/4行高单元的GP。 |
| `asap7_picorv32_mbff` | [ORFS](https://github.com/The-OpenROAD-Project/OpenROAD-flow-scripts/tree/58710a4b342a6f8b3e4b1a87b51def0e2121bcc6/flow/designs/src/picorv32) | PicoRV32 RTL经Yosys综合、ASAP7多位触发器聚类后生成GP。 |
| `asap7_tage_update_mbff` | [ORFS](https://github.com/The-OpenROAD-Project/OpenROAD-flow-scripts/tree/58710a4b342a6f8b3e4b1a87b51def0e2121bcc6/flow/designs/asap7/tage_update) | TAGE medium配置在ASAP7上重建GP，保留固定宏。 |
| `chiplet_noc_pd3_v1` | [Chiplet SoC](https://github.com/SriKondapaturi/upf-multivoltage-chiplet-soc) | 沿用多电压Chiplet SoC门级设计，在Nangate45上重建GP，保留三个围栏。 |
| `dynamic_node_asap7_mbff_pg` | [OPDB](https://github.com/PrincetonUniversity/OPDB/tree/c623b6e3fb67fc8931f6f3208fb58ca7b8dacb33)、[ORFS](https://github.com/The-OpenROAD-Project/OpenROAD-flow-scripts/tree/0a50d3f18e509052c9fc29a717d82c33e21db406/flow/designs/src/dynamic_node) | 经ORFS使用OPDB Dynamic Node RTL，在ASAP7上重建GP及M1供电条带。 |
| `ihp130_croc_mbff` | [croc](https://github.com/pulp-platform/croc/tree/e9a7744a115869db338876a47eb3924217e08d43) | PULP Croc的IHP130/EZ130流程经多位触发器聚类后重新生成GP。 |
| `ispd15_des_perf_a_4f` | [ISPD 2015](https://www.ispd.cc/contests/15/web/downloads.html) | 由ISPD 2015 mgc_des_perf_a物理输入和归档GP构造，保留四个围栏。 |
| `ispd15_des_perf_b_12f` | [ISPD 2015](https://www.ispd.cc/contests/15/web/downloads.html) | 由ISPD 2015 mgc_des_perf_b物理输入和归档GP构造，保留十二个围栏。 |
| `ispd15_matrix_mult_b_3f` | [ISPD 2015](https://www.ispd.cc/contests/15/web/downloads.html) | 由ISPD 2015 mgc_matrix_mult_b物理输入和归档GP构造，保留三个围栏。 |
| `ispd19_test5_3f` | [ISPD 2019](https://www.ispd.cc/contests/19/)、[ISPD 2019 test5 tgz](https://www.ispd.cc/contests/19/benchmarks/ispd19_test5.tgz) | 由ISPD 2019 test5构造GP，保留三个围栏并补齐同源供电LEF信息。 |
| `litedram_asap7_mbff_pg` | [VLSIDA/HighTide](https://github.com/VLSIDA/HighTide/tree/6a2b3b4237451765936318a5561d076574444fa9/designs/src/litedram) | LiteDRAM控制器RTL在ASAP7上构建整片GP及供电布局。 |
| `openfasoc_tempsense_1f` | [OpenFASOC](https://github.com/idea-fasoc/OpenFASOC/tree/main/openfasoc/generators/temp-sense-gen)、[OpenFASoC documentation](https://openfasoc.readthedocs.io/en/latest/flow-tempsense.html) | 按OpenFASoC温度传感器生成器配置构建Sky130HD网表与GP，编码电压域围栏。 |
| `openroad_upf_dual_aes` | [OpenROAD](https://github.com/The-OpenROAD-Project/OpenROAD/blob/da6ac25647d2da4f8165aa5e09bb8f46814caaae/test/upf_aes.tcl) | 沿用OpenROAD的AES网表与双电源域配置，在Sky130HD上重建GP。 |
| `openroad_upf_dual_spm` | [OpenROAD](https://github.com/The-OpenROAD-Project/OpenROAD/tree/da6ac25647d2da4f8165aa5e09bb8f46814caaae) | 沿用OpenROAD region01物理配置与双电源域，保留固定对象并恢复归档GP。 |
| `sha3_asap7_mbff_pg` | [FreeCores SHA-3](https://github.com/freecores/sha3/tree/c25a5befc75e8f8392fdbff040165428b2f54bfd/high_throughput_core) | SHA-3 high_throughput_core在ASAP7上构建整片GP及供电布局。 |
| `so3_vga_l3` | [RoaLogic VGA/LCD](https://github.com/RoaLogic/vga_lcd)、[SO3-Cell](https://github.com/ckchengucsd/SO3-Cell) | 使用RoaLogic VGA/LCD RTL与SO3-Cell L3物理库构建GP。 |

这些输入保留配套工艺库、固定对象、围栏和供电配置。`EXTERNAL_INPUTS.json`记录逐例来源及补齐的运行参数；原始输入未声明的密度或位移上限采用兼容默认值，评分时按原始约束是否声明来统计。

```bash
# 直接运行一个额外案例
python run.py --case ihp130_croc_mbff

# 顺序运行全部34例
python run.py --all
```

## 安装与提前编译

已验证的执行环境是 Linux x86-64。使用支持 C++14 的 g++、pthread 和 Python 3.9 或更新版本：

```bash
python3 -m venv .venv
source .venv/bin/activate
python -m pip install -r requirements.txt
python util/build_native.py
```

编译依次执行，不在算法运行时调用编译器。主落位、长尾处理、邻行优化和联合修复使用 `-O3 -march=native -DNDEBUG`，其他工具使用 `-O2`，均不启用 `fast-math`。`-march=native` 面向构建机器的 CPU，换机器后应重新编译。

构建脚本也包含 Windows/MSVC 路径，需要 Visual Studio 的桌面 C++ 工具链；**当前精简版本尚未完成 Windows 全流程验证**，请以 Linux 路径复现。

## 运行及替换自己的路径

```bash
# 单个案例；将案例名替换成 input 下自己的文件夹名称
python run.py --case fft_2_md2

# 所有案例，逐个运行；每个案例最多使用 8 个算法线程
python run.py --all

# 可选轻量翻转：默认对全部案例关闭；on启用原生8线程镜像扫描
python run.py --case fft_2_md2 --flip-repair on
python run.py --all --flip-repair off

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

## 镜像与引脚修复

默认配置在联合修复中探索合法朝向。算法先比较允许的镜像能否减少固定金属遮挡，再尝试联动腾位。按高度组规模和超限代价限制修复预算，优先避免稀少高度组为修复个别引脚产生大位移。最后只对无需单侧预留的单元进行线长优化，接受 HPWL 下降且引脚违规数不增加的镜像。

`--flip-repair` 单独控制邻行优化后的额外固定坐标镜像扫描，默认值为 `off`，上表使用默认配置。设为 `on` 时，在无需间距预留且支持此路径的设计上调用 `refine_pins`。运行记录中的 `flip_statistics` 和 `flip_seconds` 对应这次额外扫描，`polish` 和 `polish_seconds` 对应后续的联合修复。

## 阶段接口与算法

`run_case(input_files, output_file, transport, flip_repair=False)` 接收四个文件的 `Path` 映射、一个输出 `Path` 和一次性加载的运输求解库。内部坐标以 site 列和行编号表示，模板大小为整数 site 宽度和行高；引脚几何保留半 DBU 精度。最终布局是 `int32[N,4]`，四列为横向 site、起始行、通道编号和候选排名。

| 阶段函数 | 目的及输入输出 |
| --- | --- |
| `input_io.read_input`、`prepare_design` | 一次解析四文件，保留 DEF 原文字节、放置字段偏移和供电/围栏/引脚矩形；返回设计字典。 |
| `finish.reserve` | 从边缘间距表提取可由单侧边型决定的预留宽度，同时更新工作坐标、引脚和线网端点偏移。一般成对规则仍按间距缺口计费。 |
| `geometry.build_channels`、`find_candidates` | 交叉每行可放区间，得到 1–4 行高通道；并行查询各单元最近的两个兼容通道。通道表为 `int32[C,9]`，包含起始行、高度、围栏、左右端及底层资源编号。 |
| `allocate_channels.assign` | 将单元宽度作为供应量、通道宽度作为容量，求最小费用流；局部窗口拥挤通过付费溢出边软罚。宽度流可以分到多个候选，因此还要传播成整单元选择。输出重排的候选表。 |
| `legalize.legalize` | 通过约束传播、局部联动改选、源侧压缩 LP 和重插入处理冲突，调整共享行上的单元顺序，根据全局布局坐标和相邻间距收紧可选区间，再调用 LEMON 求解横坐标。 |
| `optimize_slots.optimize_slots` | 在长尾处理前交换同模板槽位。独立的兼容组并行处理。 |
| `repair_tail.repair_tail` | 按占地面积降序预留连续空间，允许相邻单元成组让位。逐围栏比较重放与原有布局，再对远移和引脚受遮挡的单元补查其他合法位置。按位移、超限、增量 HPWL、引脚及间距代价选择方案，再对剩余超限单元执行协同重放。 |
| `optimize_slots.optimize_slots(..., by_size=True)` | 在尺寸、围栏、供电和朝向兼容的槽位间进行第二次交换，允许不同模板互换。 |
| `optimize_pins.improve` | 缓存行内引脚接入风险，用链式动态规划联合横移。对没有违规引脚的单行段，在左右各一个行高的范围内优化位移与间距。在单行高单元间交替从左右两侧尝试相邻换序，最多四遍，无改善即停。 |
| `local_rows.refine` | 固定多行高单元，在兼容行内试插和交换单行高单元，允许相邻单元让位，并计算迁出后原行邻居回到全局布局位置的收益。按位移、线长、引脚、间距和密度的变化选择方案。最多交替扫描三遍。 |
| `flip_orientation.improve`（可选） | 原生8线程固定位置镜像；返回朝向字符串数组及计数，默认关闭。 |
| `finish.improve` | 联合选择朝向与位置。对受阻单元试移邻居、交换矩形块，必要时沿短链转移空位。按行并行建立位图，按位查询跨行连续空位，最后由增量线长选择合法镜像并恢复实体坐标。 |
| `input_io.write_def` | 在保留的原文上修改最终放置字段，只写出一次 DEF；其他字段沿用原文。 |

初始候选数为 2，冲突修复可以搜索其他兼容通道。LEMON 是最小费用流库；本工程没有依赖商业 LP/MILP 软件。`config.json` 的 `initial_*` 控制宽度分配，`distance/congestion/activation/eviction*` 等控制后端修复，`excess` 控制移动超限软罚，`joint_*` 控制横移修复。`row_refinement` 指定邻行优化的引脚、间距、线长和密度权重，以及扫描轮数、搜索半径和邻居移动预算。

## 计时、线程与内存

单例计时从首次读取四文件开始，到唯一 DEF 写完关闭为止，包含该案例的解析、准备、临时数组读写、求解、修复和序列化。安装编译、与输入无关的一次性动态库预加载、独立指标计算及记录输出不计入。没有把每个案例特有的准备移到计时之外。`--all` 顺序运行案例，各阶段只在独立工作内部最多用 8 线程，不作多案例流水线并行。

正常执行不运行独立布局审计、输入哈希检查或重复解析；保留几何约束、求解器状态和读写失败传播，它们用于算法决策及避免输出不完整结果。独立合法性和软违规评估应在算法计时之外进行。

测量硬件为双路 Intel Xeon E5-2620 v4（2.10 GHz，合计 16 物理核/32 逻辑核），单次算法固定使用其中 8 个物理核；Ubuntu 16.04、GCC 5.4、Python 3.9。最终流程只使用 CPU。内存上限按赛题要求为 16 GiB。

## 来源和依赖

- [ICCAD 2017 Problem C](https://www.iccad-contest.org/2017/Problems.html)：赛题与输入说明。
- [LEMON](https://lemon.cs.elte.hu/trac/lemon)：最小费用流工具；随仓库保留的许可证见 `util/native/vendor/LICENSE`。
