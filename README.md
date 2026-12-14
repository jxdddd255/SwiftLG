# SwiftLP-LG：基于线性规划的高速通用合法化算法

王梓淇、刘绵哲，北京大学芯片设计与自动化课程项目。

SwiftLP-LG 是面向混合行高标准单元的 CPU 合法化算法，通过候选条带、双阶段线性规划、流式整数化、局部重放与最小费用流落位协调放置约束，再按占地面积批量重放，结合行内联合横移和邻行插入、交换，按位移、增量线长、密度和工艺违规优化布局质量。运行需要 Python、NumPy 和提前编译的 C++ 工具。

项目地址：https://github.com/jxdddd255/SwiftLP-LG。

## 实测结果

在 Intel Xeon E5-2620 v4 平台上逐例运行，每例最多 8 线程，使用同一配置，固定位置镜像关闭。SwiftLP-LG 在 16 个 ICCAD 2017 案例和 18 个外部案例上全部通过独立硬约束检查。34 例总耗时 120.32 秒。

五种实现共同通过 29 例，其中竞赛 15 例、外部 14 例。下表的纯质量分、综合分和耗时在这 29 例上求和，均为越低越好。纯质量分计入位移、线长、密度和工艺违规。每例综合分将纯质量分乘以时间因子，以五种实现该例的实测时间中位数为基准。

| 实现 | 通过数（全部 34 例） | 纯质量总分 | 综合总分 | 总耗时（秒） |
| --- | ---: | ---: | ---: | ---: |
| SwiftLP-LG | **34/34** | **42.1189** | **39.5390** | **99.59** |
| RippleLG | 33/34 | 61.4039 | 61.0357 | 182.62 |
| ColdNoodle | **34/34** | 1684.4956 | 1701.4128 | 426.83 |
| Ophidian | 33/34 | 8664.1563 | 9015.5399 | 257.66 |
| MCHLG | 31/34 | 43.0536 | 44.2069 | 1016.14 |

SwiftLP-LG 用时为 RippleLG 的 54.54%。相对 MCHLG，纯质量总分低 2.17%，逐例纯质量分在 17 例上领先，综合分在 28 例上领先。竞赛组和外部组的纯质量总分分别为 27.0013 和 15.1176，MCHLG 对应为 27.6987 和 15.3549。

<details>
<summary>SwiftLP-LG 逐例实测值</summary>

位移以基础行高为单位。ΔH 为相对全局布局的 HPWL 增幅。平均位移按单元统计，评分中的平均位移按高度组等权。共同集合以外的案例仅列出纯质量分。

| 案例 | 判定 | 耗时（秒） | ΔH（%） | 平均位移 | 最大位移 | 纯质量分 | 综合分 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `des_perf_1` | PASS | 7.625 | 6.439 | 0.661 | 4.954 | 0.1900 | 0.1821 |
| `des_perf_a_md1` | PASS | 7.298 | 2.461 | 0.564 | 60.730 | 4.0335 | 3.9013 |
| `des_perf_a_md2` | PASS | 7.848 | 2.267 | 0.547 | 40.386 | 2.4377 | 2.2859 |
| `des_perf_b_md1` | PASS | 7.527 | 2.265 | 0.494 | 38.769 | 0.4373 | — |
| `des_perf_b_md2` | PASS | 6.861 | 1.659 | 0.523 | 19.135 | 0.7100 | 0.6936 |
| `edit_dist_1_md1` | PASS | 11.162 | 1.559 | 0.578 | 6.907 | 0.6684 | 0.6719 |
| `edit_dist_a_md2` | PASS | 11.907 | 1.038 | 0.539 | 16.400 | 0.6816 | 0.6852 |
| `edit_dist_a_md3` | PASS | 9.597 | 1.483 | 0.680 | 23.300 | 0.8346 | 0.7874 |
| `fft_2_md2` | PASS | 2.025 | 8.557 | 0.732 | 5.894 | 0.7604 | 0.7473 |
| `fft_a_md2` | PASS | 1.908 | 1.297 | 0.503 | 34.347 | 0.7400 | 0.7400 |
| `fft_a_md3` | PASS | 1.949 | 1.458 | 0.474 | 10.962 | 0.5797 | 0.5797 |
| `pci_bridge32_a_md1` | PASS | 1.286 | 3.236 | 0.620 | 42.572 | 0.9198 | 0.9181 |
| `pci_bridge32_a_md2` | PASS | 1.850 | 4.804 | 0.777 | 18.066 | 0.9533 | 0.9293 |
| `pci_bridge32_b_md1` | PASS | 1.578 | 2.637 | 0.635 | 51.669 | 1.1493 | 1.1257 |
| `pci_bridge32_b_md2` | PASS | 1.659 | 2.915 | 0.579 | 54.571 | 5.5437 | 5.3843 |
| `pci_bridge32_b_md3` | PASS | 2.002 | 3.486 | 0.635 | 50.822 | 6.7992 | 6.7058 |
| `asap7_ethmac_mbff` | PASS | 1.947 | 10.130 | 0.855 | 3.833 | 0.8160 | 0.7080 |
| `asap7_jpeg_mbff` | PASS | 1.440 | 12.016 | 0.777 | 3.337 | 0.7739 | 0.6648 |
| `asap7_mpeg2_idct_mbff` | PASS | 1.265 | 11.339 | 0.770 | 3.800 | 0.7255 | 0.6180 |
| `asap7_picorv32_mbff` | PASS | 0.456 | 6.231 | 0.625 | 4.867 | 0.7801 | 0.6581 |
| `asap7_tage_update_mbff` | PASS | 0.282 | 2.148 | 1.658 | 172.770 | 3.2023 | — |
| `chiplet_noc_pd3_v1` | PASS | 1.822 | 4.997 | 0.611 | 8.879 | 0.6982 | — |
| `dynamic_node_asap7_mbff_pg` | PASS | 0.479 | 8.148 | 1.005 | 3.904 | 0.8008 | 0.6941 |
| `ihp130_croc_mbff` | PASS | 1.013 | 4.678 | 0.578 | 4.227 | 0.8286 | 0.6688 |
| `ispd15_des_perf_a_4f` | PASS | 4.752 | 9.164 | 1.351 | 71.596 | 2.5384 | 2.4377 |
| `ispd15_des_perf_b_12f` | PASS | 3.752 | 1.391 | 0.416 | 7.644 | 0.4536 | 0.4321 |
| `ispd15_matrix_mult_b_3f` | PASS | 11.030 | 14.177 | 2.089 | 78.590 | 4.2776 | — |
| `ispd19_test5_3f` | PASS | 1.337 | 13.324 | 2.189 | 45.533 | 3.6276 | 3.1359 |
| `litedram_asap7_mbff_pg` | PASS | 0.662 | 8.806 | 0.694 | 2.400 | 0.6826 | 0.5827 |
| `openfasoc_tempsense_1f` | PASS | 0.059 | 9.780 | 0.724 | 5.747 | 0.8410 | 0.6782 |
| `openroad_upf_dual_aes` | PASS | 1.229 | 1.753 | 0.453 | 22.116 | 0.5624 | 0.4558 |
| `openroad_upf_dual_spm` | PASS | 0.064 | 5.675 | 0.593 | 2.250 | 0.6403 | — |
| `sha3_asap7_mbff_pg` | PASS | 0.928 | 1.992 | 0.665 | 2.667 | 0.5723 | 0.4923 |
| `so3_vga_l3` | PASS | 3.719 | 27.050 | 0.986 | 5.633 | 1.1148 | 0.9747 |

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

编译依次执行，不在算法运行时调用编译器。主落位、长尾处理和邻行优化使用 `-O3 -march=native -DNDEBUG`，其他工具使用 `-O2`，均不启用 `fast-math`。`-march=native` 面向构建机器的 CPU，换机器后应重新编译。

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

## 可选轻量翻转接口

`--flip-repair off` 是所有运行方式的默认值，正式竞赛评测使用关闭配置。`--flip-repair on` 在邻行优化完成后、唯一一次 DEF 写出之前调用已有 C++ `refine_pins` 接口，最多8线程；复用首次解析缓存的引脚、固定金属及MACRO/SITE对称性，不重新解析输入，不写中间DEF。

该接口仅在固定坐标上选择合法的左右镜像，以减少被固定金属遮挡的信号引脚；开关不改变行、条带或坐标。输出记录包含 `flip_repair`、`flip_seconds` 和 `flip_statistics`。额外翻转时间纳入单例耗时。

基础行朝向缓存按所选基础SITE建立，重叠的高SITE行不会覆盖它。这项代码修复始终生效，与可选引脚镜像开关独立。

## 阶段接口与算法

`run_case(input_files, output_file, transport, flip_repair=False)` 接收四个文件的 `Path` 映射、一个输出 `Path` 和一次性加载的运输求解库。内部坐标以 site 列和行编号表示，模板大小为整数 site 宽度和行高；引脚几何保留半 DBU 精度。最终布局是 `int32[N,4]`，四列为横向 site、起始行、通道编号和候选排名。

| 阶段函数 | 目的及输入输出 |
| --- | --- |
| `input_io.read_input`、`prepare_design` | 一次解析四文件，保留 DEF 原文字节、放置字段偏移和供电/围栏/引脚矩形；返回设计字典。 |
| `geometry.build_channels`、`find_candidates` | 交叉每行可放区间，得到 1–4 行高通道；并行查询各单元最近的两个兼容通道。通道表为 `int32[C,9]`，包含起始行、高度、围栏、左右端及底层资源编号。 |
| `allocate_channels.assign` | 将单元宽度作为供应量、通道宽度作为容量，求最小费用流；局部窗口拥挤通过付费溢出边软罚。宽度流可以分到多个候选，因此还要传播成整单元选择。输出重排的候选表。 |
| `legalize.legalize` | 通过约束传播、局部联动改选、源侧压缩 LP 和重插入处理冲突，调整共享行上的单元顺序，调用 LEMON 求解横坐标。 |
| `optimize_slots.optimize_slots` | 在长尾处理前交换同模板槽位。独立的兼容组并行处理。 |
| `repair_tail.repair_tail` | 按占地面积降序预留连续空间，允许相邻单元成组让位。逐围栏比较重放与原有布局，再对远移和引脚受遮挡的单元补查其他合法位置。按位移、超限、增量 HPWL、引脚及间距代价选择方案，再对剩余超限单元执行协同重放。 |
| `optimize_slots.optimize_slots(..., by_size=True)` | 在尺寸、围栏、供电和朝向兼容的槽位间进行第二次交换，允许不同模板互换。 |
| `optimize_pins.improve` | 缓存行内引脚接入风险，用链式动态规划联合横移。对没有违规引脚的单行段，在左右各一个行高的范围内优化位移与间距。在单行高单元间交替从左右两侧尝试相邻换序，最多四遍，无改善即停。 |
| `local_rows.refine` | 固定多行高单元，在兼容行内试插和交换单行高单元，允许相邻单元让位，并计算迁出后原行邻居回到全局布局位置的收益。按位移、线长、引脚、间距和密度的变化选择方案。最多交替扫描三遍。 |
| `flip_orientation.improve`（可选） | 原生8线程固定位置镜像；返回朝向字符串数组及计数，默认关闭。 |
| `input_io.write_def` | 在保留的原文上修改最终放置字段，只写出一次 DEF；其他字段沿用原文。 |

初始候选数为 2，冲突修复可以搜索其他兼容通道。LEMON 是最小费用流库；本工程没有依赖商业 LP/MILP 软件。`config.json` 的 `initial_*` 控制宽度分配，`distance/congestion/activation/eviction*` 等控制后端修复，`excess` 控制移动超限软罚，`joint_*` 控制横移修复。`row_refinement` 指定邻行优化的引脚、间距、线长和密度权重，以及扫描轮数、搜索半径和邻居移动预算。

## 计时、线程与内存

单例计时从首次读取四文件开始，到唯一 DEF 写完关闭为止，包含该案例的解析、准备、临时数组读写、求解、修复和序列化。安装编译、与输入无关的一次性动态库预加载、独立指标计算及记录输出不计入。没有把每个案例特有的准备移到计时之外。`--all` 顺序运行案例，各阶段只在独立工作内部最多用 8 线程，不作多案例流水线并行。

正常执行不运行独立布局审计、输入哈希检查或重复解析；保留几何约束、求解器状态和读写失败传播，它们用于算法决策及避免输出不完整结果。独立合法性和软违规评估应在算法计时之外进行。

测量硬件为双路 Intel Xeon E5-2620 v4（2.10 GHz，合计 16 物理核/32 逻辑核），单次算法固定使用其中 8 个物理核；Ubuntu 16.04、GCC 5.4、Python 3.9。最终流程只使用 CPU。内存上限按赛题要求为 16 GiB。

## 来源和依赖

- [ICCAD 2017 Problem C](https://www.iccad-contest.org/2017/Problems.html)：赛题与输入说明。
- [LEMON](https://lemon.cs.elte.hu/trac/lemon)：最小费用流工具；随仓库保留的许可证见 `util/native/vendor/LICENSE`。
