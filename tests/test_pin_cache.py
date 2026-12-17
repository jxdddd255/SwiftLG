import unittest
from unittest.mock import patch

import numpy as np

from util.input_io import prepare_cached


class PinCacheTest(unittest.TestCase):
    def setUp(self):
        # Template 1 is a fixed SRAM. Movable cells reuse templates 0 and 2.
        self.pins = np.zeros((4, 8), dtype=np.int64)
        self.pins[:, 0] = [0, 1, 2, 2]
        self.pins[:, 7] = [270, 173600, 540, 810]
        self.fixed = np.ones((1, 8), dtype=np.int64)
        self.terminals = np.ones((1, 8), dtype=np.float64)

    def prepare(self, masters):
        arrays = dict(templates=np.zeros((3, 3)), cell_index=np.array(masters, dtype=np.int32)[:, None])
        design = dict(arrays=arrays, def_buffer=None)
        buffers = [self.pins, self.fixed, np.zeros((3, 1), dtype=np.int32), self.terminals]
        with patch("util.input_io.cached_array", side_effect=lambda _, kind, *args: buffers[kind]):
            prepare_cached(design, None)
        return design

    def test_skip_fixed_only_template_without_renumbering(self):
        design = self.prepare([2, 0, 2])
        np.testing.assert_array_equal(design["pin_rects"], self.pins[[0, 2, 3]])
        self.assertIs(design["pin_fixed"], self.fixed)
        self.assertIs(design["terminals"], self.terminals)

    def test_all_templates_used_reuses_borrowed_view(self):
        self.assertIs(self.prepare([0, 1, 2])["pin_rects"], self.pins)

    def test_no_movable_cells(self):
        self.assertEqual(self.prepare([])["pin_rects"].shape, (0, 8))
