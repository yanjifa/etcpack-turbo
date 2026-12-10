# SPDX-License-Identifier: Apache-2.0
"""Ensure a changed vendor loop fails closed instead of silently staying serial."""
from pathlib import Path
import sys
import os
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from adapt_cpu import adapt


class CpuAdapterTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = (Path(os.environ.get('ETCPACK_ERICSSON_VERIFIED_DIR', ROOT/'build/core/ericsson-source'))/'etcpack.cxx').read_text()

    def test_duplicate_application_is_rejected(self):
        with self.assertRaisesRegex(ValueError, 'already applied'):
            adapt(adapt(self.source))

    def test_missing_rng_reset_is_rejected(self):
        with self.assertRaisesRegex(ValueError, 'seed anchors'):
            adapt(self.source.replace('srand(10000);', 'srand(1);', 1))

    def test_changed_image_output_ownership_is_rejected(self):
        with self.assertRaisesRegex(ValueError, 'ownership anchor'):
            adapt(self.source.replace('if(f=fopen(dstfile,"wb"))', 'if (f=fopen(dstfile,"wb"))'))


if __name__ == '__main__':
    unittest.main()
