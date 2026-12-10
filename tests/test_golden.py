# SPDX-License-Identifier: Apache-2.0
"""Complete compressed bytes and stable CLI output, independent of a reference installation."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from fixtures import create
from golden_cases import cases, signature

ROOT = Path(__file__).resolve().parents[1]
REFERENCE = '--reference' in sys.argv
if REFERENCE: sys.argv.remove('--reference')
BINARY = Path(os.environ.get('ETCPACK_ORACLE' if REFERENCE else 'ETCPACK_CANDIDATE',ROOT/'build/bin/etcpack')).resolve()

class GoldenTests(unittest.TestCase):
    def test_synthetic_compatibility_corpus(self):
        expected = json.loads((ROOT/'tests/golden.json').read_text())['cases']
        corpus = cases()
        self.assertEqual(set(expected),{c['name'] for c in corpus})
        with tempfile.TemporaryDirectory(prefix='etcpack-golden-test-') as directory:
            work = Path(directory)
            create(work)
            for case in corpus:
                with self.subTest(case=case['name'],argv=case['argv']):
                    self.assertEqual(signature(BINARY,case,work),expected[case['name']])

    @unittest.skipIf(REFERENCE,'malformed-input safety is a native guarantee')
    def test_invalid_inputs_fail_safely(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            create(work)
            for flag in ('-s','-f','-c','-e','-ext'):
                p = subprocess.run([str(BINARY),'sample.png','out',flag],cwd=work,capture_output=True)
                self.assertEqual(p.returncode,1,(flag,p.stdout,p.stderr))
            for suffix,data in [('pkm',b'PKM 20'),('ktx',b'\xabKTX 11\xbb\r\n\x1a\n')]:
                (work/('bad.'+suffix)).write_bytes(data)
                p = subprocess.run([str(BINARY),'bad.'+suffix,'out'],cwd=work,capture_output=True)
                self.assertEqual(p.returncode,1,p.stdout+p.stderr)

if __name__ == '__main__': unittest.main()
