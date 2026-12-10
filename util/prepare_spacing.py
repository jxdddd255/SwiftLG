"""从小型LEF属性表提取左右边类型和间距，供后端使用，不改变网络输入。"""
from decimal import Decimal, ROUND_CEILING
import json
import re

import numpy as np


def prepare_spacing(design, input_files):
    """输入设计与四文件路径；输出紧凑目录中的类型[N,2]、间距[T,T]和行镜像[R]。"""
    tech = input_files['tech_lef'].read_text()
    cells = input_files['cell_lef'].read_text()
    labels = {'DEFAULT': 0}
    rules = []
    pattern = r'\bEDGETYPE\s+(\S+)\s+(\S+)\s+(\d+(?:\.\d+)?)\s*(?=\n|;|\")'
    for left, right, distance in re.findall(pattern, tech):
        for label in [left, right]:
            if label not in labels:
                labels[label] = len(labels)
        rules.append((left, right, distance))
    template_sides = {}
    flip_y = {}
    for name, body in re.findall(r'\bMACRO\s+(\S+)(.*?)\bEND\s+\1(?=\s|$)', cells, re.S):
        sides = ['DEFAULT', 'DEFAULT']
        for side, label in re.findall(r'\bEDGETYPE\s+(LEFT|RIGHT)\s+(\S+)\s*;', body):
            if label not in labels:
                labels[label] = len(labels)
            index = 0 if side == 'LEFT' else 1
            sides[index] = label
        template_sides[name] = sides
        symmetry = re.search(r'\bSYMMETRY\s+([^;]+);', body)
        flip_y[name] = symmetry is not None and 'X' in symmetry[1].split()
    directory = design['compact_directory']
    names = json.loads((directory / 'names.json').read_text())
    templates = np.empty((len(names['masters']), 2), dtype=np.int32)
    allowed_flip = np.zeros(len(names['masters']), dtype=bool)
    for index, name in enumerate(names['masters']):
        sides = template_sides.get(name, ['DEFAULT', 'DEFAULT'])
        templates[index] = [labels[sides[0]], labels[sides[1]]]
        allowed_flip[index] = flip_y.get(name, False)
    design['template_flip_y'] = allowed_flip
    spacing = np.zeros((len(labels), len(labels)), dtype=np.int32)
    # DEF坐标单位在输入DEF头部指定；不用假设所有工艺都是1000 DBU/um。
    header = input_files['input_def'].open()
    units = None
    for line in header:
        match = re.search(r'UNITS\s+DISTANCE\s+MICRONS\s+(\d+)', line)
        if match:
            units = int(match[1])
            break
    header.close()
    pitch = design['metadata']['pitch_dbu']
    for left, right, distance in rules:
        sites = int((Decimal(distance) * units / pitch).to_integral_value(rounding=ROUND_CEILING))
        a, b = labels[left], labels[right]
        spacing[a, b] = sites
        spacing[b, a] = sites
    np.save(directory / 'edge_types.npy', templates[design['arrays']['cell_index'][:, 0]])
    np.save(directory / 'edge_spacing.npy', spacing)
    used_types = set(templates.ravel().tolist())
    largest_applied_spacing = 0
    for left_type in used_types:
        for right_type in used_types:
            largest_applied_spacing = max(largest_applied_spacing, int(spacing[left_type, right_type]))
    design['edge_rules_active'] = largest_applied_spacing > 0
    mirrors = np.isin(design['row_orientations'], ['FN', 'S']).astype(np.int32)
    np.save(directory / 'row_mirror.npy', mirrors)

