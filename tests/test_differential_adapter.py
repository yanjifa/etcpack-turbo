# SPDX-License-Identifier: Apache-2.0
"""Differential scratch substitutions preserve the scalar roots verbatim."""
from pathlib import Path
import sys
import os
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from adapt_differential import adapt, root_span


class DifferentialAdapterTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = (Path(os.environ.get('ETCPACK_ERICSSON_VERIFIED_DIR', ROOT/'build/core/ericsson-source'))/'etcpack.cxx').read_text()
        cls.adapted = adapt(cls.source)

    def test_original_roots_preserved_verbatim(self):
        for stem in ('Differential','Individual'):
            for suffix in ('', 'Perceptual'):
                name = 'compressBlock'+stem+'Exhaustive' + suffix
                expected = root_span(self.source, name).group()
                actual = root_span(self.adapted, name + '_scalar_reference').group()
                self.assertEqual(expected, actual.replace(name + '_scalar_reference(', name + '(', 1))

    def test_only_allocation_and_free_sites_change(self):
        for suffix in ('', 'Perceptual'):
            name = 'compressBlockDifferentialExhaustive' + suffix
            body = root_span(self.adapted, name).group()
            self.assertEqual(body.count('etcpack_differential::Buffers'), 1)
            for variable in ('upper', 'lower', 'left', 'right'):
                self.assertIn('err_' + variable + ' = differential_buffers.' + variable + ';', body)
                self.assertNotIn('free(err_' + variable + ')', body)

    def test_pairing_uses_exact_window_with_scalar_ablation(self):
        for suffix in ('', 'Perceptual'):
            body = root_span(self.adapted, 'compressBlockDifferentialExhaustive' + suffix).group()
            self.assertIn('etcpack_differential::pair_search(', body)
            self.assertIn('if (!etcpack_differential::window_enabled())', body)

    def test_pairing_receives_sorted_admitted_colors_from_leaf_scores(self):
        for suffix in ('', 'Perceptual'):
            body = root_span(self.adapted, 'compressBlockDifferentialExhaustive' + suffix).group()
            self.assertIn('unsigned differential_admitted_count = 0;', body)
            self.assertIn('differential_admitted[differential_admitted_count++] = differential_index;', body)
            self.assertIn('differential_admitted,differential_admitted_count);', body)
            self.assertLess(body.index('score_subblocks('), body.index('differential_admitted[differential_admitted_count++]'))

    def test_exact_simd_subblock_scores_use_scalar_ablation(self):
        for stem in ('Differential', 'Individual'):
            for suffix in ('', 'Perceptual'):
                body = root_span(self.adapted, 'compressBlock'+stem+'Exhaustive' + suffix).group()
                self.assertIn('etcpack_differential::score_subblocks(', body)
                self.assertIn('etcpack_differential::precompute_r(', body)
                self.assertIn('etcpack_differential::precompute_rg(', body)

    def test_duplicate_application_fails_closed(self):
        with self.assertRaisesRegex(ValueError, 'already applied'):
            adapt(self.adapted)

    def test_changed_allocation_fails_closed(self):
        changed = self.source.replace('malloc(32*32*32*sizeof(unsigned int))', 'unexpected_malloc()')
        with self.assertRaisesRegex(ValueError, 'allocation'):
            adapt(changed)


if __name__ == '__main__':
    unittest.main()
