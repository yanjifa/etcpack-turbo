#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Reject incompatible generated sources and retain verbatim scalar roots."""
from pathlib import Path
import sys
import os
import unittest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
from adapt_search import adapt,root_span,strip_metal

class SearchAdapterTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source=(Path(os.environ.get('ETCPACK_ERICSSON_VERIFIED_DIR', ROOT/'build/core/ericsson-source'))/'etcpack.cxx').read_text()
        cls.adapted=adapt(cls.source)

    def test_scalar_references_preserve_all_original_body_text(self):
        for mode in ('58H','59T'):
            for suffix in ('','Perceptual'):
                name=f'compressBlockTHUMB{mode}Exhaustive{suffix}'
                expected=strip_metal(root_span(self.source,name).group())
                actual=root_span(self.adapted,name+'_scalar_reference').group()
                self.assertEqual(expected,actual.replace(name+'_scalar_reference(',name+'(',1))

    def test_scalar_score_leaves_remain_verbatim(self):
        for suffix in ('','perceptual1000'):
            for stage in ('R','RG','RGB'):
                h='calculateErrorFromPrecalc'+('' if stage=='RGB' else stage)+'58H'+suffix
                t='calculateError59TusingPrecalc'+stage+suffix
                for name in (h,t):
                    self.assertEqual(root_span(self.source,name).group(),root_span(self.adapted,name).group())

    def test_duplicate_application_fails_closed(self):
        with self.assertRaisesRegex(ValueError,'already applied'):
            adapt(self.adapted)

    def test_changed_precalculation_anchor_fails_closed(self):
        changed=self.source.replace('precalcError59T_col0_RGB(block, colorRGB444_packed, precalc_err_col0_RGB);','unknown_precalc();')
        with self.assertRaisesRegex(ValueError,'anchor'):
            adapt(changed)

if __name__=='__main__':unittest.main()
