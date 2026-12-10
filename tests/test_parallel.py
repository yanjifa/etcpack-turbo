# SPDX-License-Identifier: Apache-2.0
"""Catch unsafe shared state, incomplete dedup keys and scheduler reordering."""
import itertools
import json
import os
from pathlib import Path
import random
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CORE = Path(os.environ.get('ETCPACK_CORE', ROOT / 'build/bin/etcpack-core'))


class ParallelEncoding(unittest.TestCase):
    def encode(self, root, codec, fmt, speed, metric, threads, dedup, progress=False):
        target = root / 'out.pkm'
        env = {**os.environ, 'ETCPACK_DEDUP': str(dedup), 'ETCPACK_CPU_STATS': '1',
               'ETCPACK_BACKEND': 'cpu'}
        env.pop('ETCPACK_THREADS', None)
        if threads:
            env['ETCPACK_THREADS'] = str(threads)
        args = [str(CORE), '--encode-planes', '13', '7',
                str(root / ('rg' if fmt.startswith('RG_') or fmt == 'RG' else 'rgb'))
                if fmt not in ('R', 'R_signed') else '-',
                str(root / ('a16' if fmt in ('R', 'R_signed') else 'alpha'))
                if fmt in ('R', 'R_signed', 'RGBA', 'RGBA1', 'sRGBA', 'sRGBA1') else '-',
                str(target), codec, fmt, speed, metric]
        if progress:
            args.append('--progress')
        result = subprocess.run(args, env=env, capture_output=True, timeout=120)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        stats = [json.loads(line[14:]) for line in result.stderr.splitlines()
                 if line.startswith(b'[etcpack-cpu] ')]
        self.assertEqual(len(stats), 1, result.stderr)
        return target.read_bytes(), stats[0]

    def fixture(self, root):
        rng = random.Random(401)
        # Eight blocks, including duplicates and padded rows. Same RGB with
        # different alpha catches an omitted RGBA1 alpha key. RG blue bytes
        # differ even when the two encoded channels agree.
        for name, stride in [('rgb', 3), ('rg', 6), ('alpha', 1), ('a16', 2)]:
            blocks = [bytes(rng.randrange(256) for _ in range(16 * stride)) for _ in range(3)]
            data = bytearray(16 * 8 * stride)
            for by in range(2):
                for bx in range(4):
                    block = blocks[(bx + by) % 3] if name != 'rgb' else blocks[bx % 2]
                    for y in range(4):
                        data[((by * 4 + y) * 16 + bx * 4) * stride:
                             ((by * 4 + y) * 16 + bx * 4 + 4) * stride] = block[y * 4 * stride:(y + 1) * 4 * stride]
            (root / name).write_bytes(data)

    def test_dedup_reduces_work_without_changing_bytes(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            self.fixture(root)
            plain, scalar = self.encode(root, 'etc1', 'RGB', 'fast', 'perceptual', 1, 0)
            shared, dedup = self.encode(root, 'etc1', 'RGB', 'fast', 'perceptual', 2, 1)
            self.assertEqual(plain, shared)
            self.assertEqual(scalar['jobs'], 8)
            self.assertEqual(dedup['jobs'], 2)
            self.assertEqual(dedup['threads'], 2)

    def test_progress_starts_while_block_jobs_are_still_running(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            self.fixture(root)
            _, stats = self.encode(root, 'etc1', 'RGB', 'fast', 'perceptual', 1, 0, progress=True)
            self.assertGreater(stats['first_progress_jobs'], 0)
            self.assertLess(stats['first_progress_jobs'], stats['jobs'])

    def test_threads_and_dedup_preserve_every_dispatch(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            self.fixture(root)
            formats = [('etc1', 'RGB')] + [('etc2', f) for f in
                       ('RGB', 'RGBA', 'RGBA1', 'R', 'RG', 'R_signed', 'RG_signed', 'sRGB', 'sRGBA', 'sRGBA1')]
            for (codec, fmt), speed, metric in itertools.product(formats, ('fast', 'medium', 'slow'), ('perceptual', 'nonperceptual')):
                with self.subTest(codec=codec, format=fmt, speed=speed, metric=metric):
                    expected, _ = self.encode(root, codec, fmt, speed, metric, 1, 0)
                    for threads, dedup in ((1, 1), (2, 0), (2, 1), (None, 0), (None, 1)):
                        actual, _ = self.encode(root, codec, fmt, speed, metric, threads, dedup)
                        self.assertEqual(actual, expected, (threads, dedup))


if __name__ == '__main__':
    unittest.main()
