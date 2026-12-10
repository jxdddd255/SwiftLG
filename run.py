"""项目入口：按顺序执行四文件输入到合法DEF的完整流程。"""

import time

PROCESS_STARTED = time.perf_counter()

import os
for name in ["OMP_NUM_THREADS", "MKL_NUM_THREADS", "OPENBLAS_NUM_THREADS", "NUMEXPR_NUM_THREADS"]:
    os.environ[name] = "8"
os.environ["OMP_MAX_ACTIVE_LEVELS"] = "1"

import argparse
import json
from pathlib import Path
from tempfile import TemporaryDirectory

import torch

from util.read_input import read_input
from util.build_features import build_features
from util.network import load_model
from util.predict_channels import predict_channels
from util.legalize import legalize
from util.optimize_slots import optimize_slots
from util.write_def import write_def
from util.prepare_spacing import prepare_spacing
from util.repair_tail import repair_tail
from util.retained_io import preload_library
import util.legalize as backend


PROJECT_ROOT = Path(__file__).resolve().parent
CAPTURE_GEOMETRY = False


def run_case(model, device, input_files, output_file):
    """运行一个案例；输入为四文件路径字典，输出为指定路径的DEF及阶段耗时。"""
    started = time.perf_counter()
    output_file.parent.mkdir(parents=True, exist_ok=True)

    with TemporaryDirectory(prefix="legalizer_") as temporary_directory:
        working_directory = Path(temporary_directory)

        # 提取原始几何、连接关系和供电信息。
        design = read_input(input_files, working_directory)
        prepare_spacing(design, input_files)
        extracted = time.perf_counter()

        # 构造与当前checkpoint一致的输入，不读取任何GT标签。
        network_input = build_features(design)
        prepared = time.perf_counter()

        # CPU与GPU调用同一网络，均使用FP32和16个候选。
        candidates = predict_channels(model, network_input, device, 16)
        predicted = time.perf_counter()

        # 原生后端完成改选、约束传播、LEMON落位和相邻顺序改善。
        placement = legalize(design, candidates, working_directory)
        placed = time.perf_counter()

        # 只在兼容的合法槽位之间调整单元归属。
        placement = optimize_slots(design, placement, candidates, working_directory)
        optimized = time.perf_counter()

        # 仅让少量远移单元进入更近的真实空段，不新增全局重解。
        placement = repair_tail(design, placement, candidates, input_files, backend.EDGE_WEIGHT)
        repaired = time.perf_counter()

        # 将结果写回原始DEF，其余内容保持原样。
        write_def(design, placement, output_file, working_directory)
        finished = time.perf_counter()

    result = {
        "case": input_files["input_def"].parent.name,
        "cells": design["metadata"]["movable"],
        "device": device,
        "output": str(output_file),
        "extract_seconds": extracted - started,
        "features_seconds": prepared - extracted,
        "inference_seconds": predicted - prepared,
        "legalize_seconds": placed - predicted,
        "slots_seconds": optimized - placed,
        "tail_seconds": repaired - optimized,
        "write_seconds": finished - repaired,
        "raw_files_to_def_seconds": finished - started,
        "backend_statistics": design['backend_statistics'],
        "tail_statistics": design['tail_statistics'],
        "tail_statistics_scope": "Empty-gap repair, before coverage replay",
        "coverage_statistics": design['coverage_statistics'],
        "edge_rules_active": design['edge_rules_active'],
        "solver_threads": backend.SOLVER_THREADS,
        "inference_threads": torch.get_num_threads(),
    }
    if CAPTURE_GEOMETRY:
        # 仅实验runner在finished计时之后读取，用于粗扫几何检查，产品入口不开启。
        result['_geometry'] = {'arrays': design['arrays'], 'channels': candidates['channel_table'],
                               'placement': placement, 'metadata': design['metadata']}
    return result


def main():
    """解析案例选择或竞赛文件参数，加载一次模型后顺序处理案例。"""
    parser = argparse.ArgumentParser(description=__doc__)
    selection = parser.add_mutually_exclusive_group(required=True)
    selection.add_argument("--case", help="input目录中的案例文件夹名称")
    selection.add_argument("--all", action="store_true", help="运行input中的全部案例")
    selection.add_argument("-input_def", type=Path)
    parser.add_argument("-tech_lef", type=Path)
    parser.add_argument("-cell_lef", type=Path)
    parser.add_argument("-placement_constraints", type=Path)
    parser.add_argument("-output_def", type=Path)
    parser.add_argument("--input-root", type=Path, default=PROJECT_ROOT / "input")
    parser.add_argument("--output-root", type=Path, default=PROJECT_ROOT / "output")
    parser.add_argument("--model", type=Path, default=PROJECT_ROOT / "model/channelnet_101400.pt")
    parser.add_argument("--device", default="cpu", help="cpu 或 cuda:0；GPU由CUDA_VISIBLE_DEVICES选择")
    parser.add_argument("-cpu", "--threads", type=int, default=8, choices=range(1, 9))
    parser.add_argument("--edge-weight", type=float, default=8)
    parser.add_argument("--inference-threads", type=int, choices=range(1, 9))
    arguments = parser.parse_args()
    import util.legalize as backend
    backend.EDGE_WEIGHT = arguments.edge_weight

    backend.SOLVER_THREADS = arguments.threads
    # Windows的旧结果以4线程推理冻结；远程Linux按已验收的8线程运行。
    inference_threads = arguments.inference_threads
    if inference_threads is None:
        inference_threads = min(arguments.threads, 4) if os.name == 'nt' else arguments.threads
    torch.set_num_threads(inference_threads)
    torch.set_num_interop_threads(1)
    preload_library()
    model = load_model(arguments.model, arguments.device)
    initialized = time.perf_counter()
    jobs = []

    if arguments.input_def is not None:
        if arguments.tech_lef is None or arguments.cell_lef is None:
            parser.error("文件模式需要-tech_lef和-cell_lef")
        if arguments.placement_constraints is None or arguments.output_def is None:
            parser.error("文件模式需要-placement_constraints和-output_def")
        input_files = {
            "tech_lef": arguments.tech_lef.resolve(),
            "cell_lef": arguments.cell_lef.resolve(),
            "input_def": arguments.input_def.resolve(),
            "placement_constraints": arguments.placement_constraints.resolve(),
        }
        jobs.append((input_files, arguments.output_def.resolve()))
    else:
        case_directories = []
        if arguments.all:
            for directory in sorted(arguments.input_root.iterdir()):
                if directory.is_dir():
                    case_directories.append(directory)
        else:
            case_directories.append(arguments.input_root / arguments.case)

        for directory in case_directories:
            input_files = {
                "tech_lef": directory / "tech.lef",
                "cell_lef": directory / "cells_modified.lef",
                "input_def": directory / "placed.def",
                "placement_constraints": directory / "placement.constraints",
            }
            output_file = arguments.output_root / (directory.name + ".def")
            jobs.append((input_files, output_file))

    records = []
    for input_files, output_file in jobs:
        result = run_case(model, arguments.device, input_files, output_file)
        records.append(result)

    # 在打印或保存实验记录前冻结计时；独立评估由开发工具在运行后执行。
    process_finished = time.perf_counter()
    for result in records:
        print(json.dumps(result, ensure_ascii=False), flush=True)

    print(json.dumps({
        "completed_cases": len(jobs),
        "initialization_seconds": initialized - PROCESS_STARTED,
        "process_seconds": process_finished - PROCESS_STARTED,
    }), flush=True)


if __name__ == "__main__":
    main()
