# SwiftLG · 基于数学规划与迭代几何优化的混合行高标准单元合法化算法

王梓淇、刘绵哲，北京大学芯片设计与自动化课程项目。

SwiftLG 将全局布局中的标准单元移到放置栅格上，消除重叠并满足围栏和供电要求。程序先给每个单元选出最近的两个兼容条带，优先使用最近的一个。多行高单元会同时占用多行的空间。算法沿各行的相邻关系检查冲突，先局部改选条带，再用线性规划求出需要让出的宽度，将涉及的单元整件迁出并重新放置。

[项目主页](https://github.com/jxdddd255/SwiftLP-LG) · [输入来源](INPUT_PROVENANCE.json)

## 两条并行路径与五种几何操作

确定参考条带后，主路用至多 7 个线程，按已有左右次序调用 LEMON 求横坐标，随后交换兼容槽位。另一个线程按面积从大到小，在空布局上重新安排单元。每个围栏区域分别选择一份完整布局。采用重放方案时，要求加权位移严格下降、超限单元数及这些单元的完整位移总和均不增加。峰值升高时还要检查整体位移代价。

合并后，算法反复使用找空位、联合腾位、槽位交换、横向换序和联合横移。远移单元优先寻找更近的连续空段。引脚违规单元还会尝试合法镜像和递归联合腾位。末段至多执行五遍位移改善，优先回访占用情况发生变化的邻域。

## 实测结果

在 Intel Xeon E5-2620 v4 上逐例运行，单例使用 8 个逻辑 CPU。SwiftLG 用同一组参数完成 16 个 ICCAD 2017 案例与 18 个外部案例，34 例均通过独立硬约束检查，合计 157.10 秒，间距违规共 0 对。

得分与耗时在五种实现共同通过的 29 例上比较，含竞赛 15 例、外部 14 例。纯质量分计入位移、线长、密度与工艺违规。以每例五种算法耗时的中位数计算时间因子，逐例乘以纯质量分再求和。分数和时间越小越好。算法参数的选择参考过这批案例。

| 实现 | 通过数（全部 34 例） | 纯质量总分 | 综合总分 | 总耗时（秒） |
| --- | ---: | ---: | ---: | ---: |
| SwiftLG | **34/34** | **41.9134** | **39.7388** | **111.52** |
| RippleLG | 33/34 | 61.4039 | 60.9779 | 182.62 |
| ColdNoodle | **34/34** | 1684.4956 | 1701.0381 | 426.83 |
| Ophidian | 33/34 | 8664.1563 | 9015.4635 | 257.66 |
| MCHLG | 31/34 | 43.0536 | 44.1600 | 1016.14 |

在共同 29 例上，SwiftLG 比 RippleLG 节省 38.94% 的时间。两者的违规引脚分别为 444 个和 489 个。SwiftLG 与 MCHLG 的平均位移分别为 0.726357 和 0.729186 行高。

| SwiftLG 分组 | 纯质量总分 | 综合总分 | 总耗时（秒） |
| --- | ---: | ---: | ---: |
| 竞赛 15 例 | 27.4351 | 26.9161 | 82.91 |
| 外部 14 例 | 14.4784 | 12.8228 | 28.61 |

<details>
<summary>SwiftLG 逐例实测值</summary>

位移以基础行高计，ΔH 为相对全局布局的 HPWL 增幅。平均位移按单元统计，评分中的平均位移按高度组等权。共同集合以外的案例仅列出纯质量分。引脚列按发生违规的信号引脚去重。

| 案例 | 判定 | 耗时（秒） | ΔH（%） | 平均位移 | 最大位移 | 违规引脚 | 纯质量分 | 综合分 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `des_perf_1` | PASS | 11.425 | 5.581 | 0.687 | 4.915 | 203 | 0.1907 | 0.1883 |
| `des_perf_a_md1` | PASS | 8.151 | 1.507 | 0.558 | 60.730 | 94 | 3.9775 | 3.8789 |
| `des_perf_a_md2` | PASS | 8.210 | 1.377 | 0.545 | 40.386 | 86 | 2.4820 | 2.3356 |
| `des_perf_b_md1` | PASS | 7.723 | 1.465 | 0.489 | 28.517 | 30 | 0.4085 | — |
| `des_perf_b_md2` | PASS | 5.635 | 0.821 | 0.520 | 18.909 | 0 | 0.7342 | 0.7069 |
| `edit_dist_1_md1` | PASS | 8.797 | 1.176 | 0.587 | 6.936 | 1 | 0.6867 | 0.6867 |
| `edit_dist_a_md2` | PASS | 8.559 | 0.444 | 0.536 | 16.400 | 0 | 0.7108 | 0.6997 |
| `edit_dist_a_md3` | PASS | 14.960 | 1.310 | 0.710 | 23.500 | 32 | 0.9183 | 0.8957 |
| `fft_2_md2` | PASS | 2.482 | 10.328 | 0.847 | 6.944 | 3 | 0.7850 | 0.7830 |
| `fft_a_md2` | PASS | 2.408 | 0.792 | 0.497 | 34.347 | 0 | 0.7379 | 0.7434 |
| `fft_a_md3` | PASS | 2.227 | 0.954 | 0.468 | 10.962 | 0 | 0.5780 | 0.5831 |
| `pci_bridge32_a_md1` | PASS | 1.388 | 1.873 | 0.607 | 42.572 | 0 | 0.9193 | 0.9193 |
| `pci_bridge32_a_md2` | PASS | 2.925 | 3.911 | 0.782 | 18.622 | 3 | 1.1125 | 1.1125 |
| `pci_bridge32_b_md1` | PASS | 1.894 | 1.795 | 0.626 | 51.407 | 2 | 1.1703 | 1.1617 |
| `pci_bridge32_b_md2` | PASS | 1.788 | 2.138 | 0.574 | 54.571 | 1 | 5.5854 | 5.4549 |
| `pci_bridge32_b_md3` | PASS | 2.059 | 2.704 | 0.633 | 50.822 | 19 | 6.8465 | 6.7664 |
| `asap7_ethmac_mbff` | PASS | 1.801 | 5.557 | 0.844 | 3.707 | 0 | 0.7760 | 0.6689 |
| `asap7_jpeg_mbff` | PASS | 1.377 | 7.196 | 0.770 | 3.337 | 0 | 0.7363 | 0.6302 |
| `asap7_mpeg2_idct_mbff` | PASS | 1.319 | 6.669 | 0.762 | 3.359 | 0 | 0.6901 | 0.5899 |
| `asap7_picorv32_mbff` | PASS | 0.446 | 3.569 | 0.622 | 3.226 | 0 | 0.7470 | 0.6290 |
| `asap7_tage_update_mbff` | PASS | 0.284 | 1.375 | 1.652 | 172.770 | 0 | 3.1695 | — |
| `chiplet_noc_pd3_v1` | PASS | 1.739 | 4.086 | 0.607 | 8.879 | 0 | 0.6882 | — |
| `dynamic_node_asap7_mbff_pg` | PASS | 0.443 | 5.367 | 0.992 | 3.126 | 0 | 0.7741 | 0.6667 |
| `ihp130_croc_mbff` | PASS | 0.960 | 3.324 | 0.575 | 3.578 | 0 | 0.8128 | 0.6529 |
| `ispd15_des_perf_a_4f` | PASS | 10.206 | 7.418 | 1.297 | 69.596 | 0 | 2.3637 | 2.3637 |
| `ispd15_des_perf_b_12f` | PASS | 3.681 | 0.654 | 0.411 | 7.644 | 0 | 0.4452 | 0.4235 |
| `ispd15_matrix_mult_b_3f` | PASS | 35.773 | 13.334 | 2.057 | 80.861 | 1 | 4.2166 | — |
| `ispd19_test5_3f` | PASS | 2.290 | 11.270 | 2.146 | 45.533 | 0 | 3.4746 | 3.1385 |
| `litedram_asap7_mbff_pg` | PASS | 0.542 | 4.941 | 0.687 | 2.400 | 0 | 0.6562 | 0.5506 |
| `openfasoc_tempsense_1f` | PASS | 0.049 | 6.945 | 0.723 | 5.747 | 0 | 0.8174 | 0.6539 |
| `openroad_upf_dual_aes` | PASS | 1.097 | 0.763 | 0.451 | 22.116 | 0 | 0.5547 | 0.4449 |
| `openroad_upf_dual_spm` | PASS | 0.068 | 2.183 | 0.583 | 2.419 | 0 | 0.6105 | — |
| `sha3_asap7_mbff_pg` | PASS | 0.841 | 0.768 | 0.658 | 2.678 | 0 | 0.5629 | 0.4803 |
| `so3_vga_l3` | PASS | 3.552 | 23.185 | 0.949 | 3.925 | 0 | 1.0673 | 0.9297 |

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

朝向优化单独处理原位镜像和候选落点的朝向。算法先比较允许的镜像能否减少固定金属遮挡，再尝试联合腾位。按高度组规模和超限代价限制修复预算，优先避免稀少高度组为修复个别引脚产生大位移。最后只对无需单侧预留的单元进行线长优化，接受 HPWL 下降且引脚违规数不增加的镜像。

`--flip-repair` 单独控制邻行优化后的额外固定坐标镜像扫描，默认值为 `off`，表中使用默认配置。设为 `on` 时，在无需间距预留且支持此路径的设计上调用 `refine_pins`。运行记录中的 `flip_statistics` 和 `flip_seconds` 对应这次额外扫描，`polish` 和 `polish_seconds` 对应后续的联合修复。

## 阶段接口与算法

`run_case(input_files, output_file, transport, flip_repair=False)` 接收四个文件的 `Path` 映射、一个输出 `Path` 和预加载接口返回的兼容参数。内部坐标以 site 列和行编号表示，模板大小为整数 site 宽度和行高；引脚几何保留半 DBU 精度。最终布局是 `int32[N,4]`，四列为横向 site、起始行、条带编号和候选排名。

| 阶段函数 | 目的及输入输出 |
| --- | --- |
| `input_io.read_input`、`prepare_design` | 一次解析四文件，保留 DEF 原文字节、放置字段偏移和供电/围栏/引脚矩形；返回设计字典。 |
| `finish.reserve` | 从边缘间距表提取可由单侧边型决定的预留宽度，同时更新工作坐标、引脚和线网端点偏移。一般成对规则仍按间距缺口计费。 |
| `geometry.build_channels`、`find_candidates` | 交叉每行可放区间，得到 1–4 行高条带；并行查询各单元最近的两个兼容条带。条带表为 `int32[C,9]`，包含起始行、高度、围栏、左右端及底层资源编号。 |
| `legalize.legalize` | 从最近条带开始，按高度从高到低检查共享行的容量与先后关系。局部重放与源侧压缩规划选出迁出单元，整件回放后确定条带和左右次序。主路用 LEMON 定序落位。 |
| `repair_tail.propose_batch` | 与主路的横向落位并行，用 1 个线程按占地面积降序重排。每个单元先查询传入的条带，再从全局布局位置附近搜索其他兼容条带。若找到位移更小的空位，就更新选择。 |
| `optimize_slots.optimize_slots` | 两路计算完成后，在主路布局中按工作尺寸、围栏、供电与朝向兼容性分组交换槽位。独立的兼容组并行处理。 |
| `repair_tail.repair_tail` | 逐围栏比较两路结果。重放方案需放齐区域内的单元、满足上述两项超限判据并降低加权位移，若峰值升高还需改善位移乘积。合并后按位移降序选前四分之一，纳入全部超限单元，再补入多行高和引脚违规单元。每件先找空位，再比较联合腾位。按位移、超限、增量 HPWL、引脚及间距代价选择方案，再对剩余超限单元执行协同重放。 |
| `optimize_slots.optimize_slots（第二次）` | 在长尾处理后再次调用同一分组与交换规则，允许兼容的不同模板互换。 |
| `optimize_pins.improve` | 缓存行内引脚接入风险，用链式动态规划联合横移。对没有违规引脚的单行段，在左右各一个行高的范围内优化位移与间距。在单行高单元间交替从左右两侧尝试相邻换序，最多四遍，无改善即停。 |
| `local_rows.refine` | 固定多行高单元，在兼容行内试插和交换单行高单元，允许相邻单元让位，并计算迁出后原行邻居回到全局布局位置的收益。按位移、线长、引脚、间距和密度的变化选择方案。最多交替扫描三遍。 |
| `flip_orientation.improve`（可选） | 原生8线程固定位置镜像；返回朝向字符串数组及计数，默认关闭。 |
| `finish.improve` | 联合选择朝向与位置。对引脚违规单元试移邻居、交换矩形块，必要时沿短链转移空位。按行并行建立位图，按位查询跨行连续空位，最后由增量线长选择合法镜像并恢复实体坐标。 |
| `input_io.write_def` | 在保留的原文上修改最终放置字段，只写出一次 DEF；其他字段沿用原文。 |

`config.json` 中的 `top` 决定初始候选数，整件重放时还可查找其他兼容条带。`distance`、`congestion`、`activation` 控制局部改选，`excess` 惩罚超限位移，`joint_*` 控制联合横移。`row_refinement` 指定单行调整与换行的权重、扫描轮数和邻居移动预算。顶层 `density`、`window` 和 `initial_*` 仅供独立宽度流模块使用，默认路径直接采用几何候选次序。

## 计时、线程与内存

单例计时从首次读取四文件开始，到唯一 DEF 写完关闭为止，包含该案例的解析、准备、临时数组读写、求解、修复和序列化。安装编译、与输入无关的一次性动态库预加载、独立指标计算及记录输出不计入。没有把每个案例特有的准备移到计时之外。`--all` 顺序运行案例，各阶段只在独立工作内部最多用 8 线程，不作多案例流水线并行。

正常执行不运行独立布局审计、输入哈希检查或重复解析；保留几何约束、求解器状态和读写失败传播，它们用于算法决策及避免输出不完整结果。独立合法性和软违规评估应在算法计时之外进行。

测量硬件为双路 Intel Xeon E5-2620 v4（2.10 GHz，合计 16 物理核/32 逻辑核），单次算法固定使用其中 8 个逻辑 CPU；Ubuntu 16.04、GCC 5.4、Python 3.9。最终流程只使用 CPU。内存上限按赛题要求为 16 GiB。

## 来源和依赖

- [ICCAD 2017 Problem C](https://www.iccad-contest.org/2017/Problems.html)：赛题与输入说明。
- [LEMON](https://lemon.cs.elte.hu/trac/lemon)：最小费用流工具；随仓库保留的许可证见 `util/native/vendor/LICENSE`。
