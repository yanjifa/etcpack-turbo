# SPDX-License-Identifier: Apache-2.0
"""Concurrent cold Metal archive initialization must not crash or change bytes."""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import subprocess
import tempfile
import threading
import unittest

from test_matrix import png

ROOT = Path(__file__).resolve().parents[1]
CANDIDATE = Path(os.environ.get('ETCPACK_CANDIDATE', ROOT / 'build/bin/etcpack')).resolve()
PROBE = Path(os.environ.get('ETCPACK_GPU_TEST', ROOT / 'build/bin/etcpack-gpu-test')).resolve()


class ConcurrentMetalArchive(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='metal-archive-', dir=tempfile.gettempdir())
        self.addCleanup(self.temporary.cleanup)
        self.work = Path(self.temporary.name)
        self.env = {k: v for k, v in os.environ.items() if not k.startswith('ETCPACK_')}
        self.env.update(TMPDIR=str(self.work), MAGICK_TEMPORARY_PATH=str(self.work),
                        ETCPACK_THREADS='1', ETCPACK_STATS='1', ETCPACK_GPU_MIN_MSE='0',
                        ETCPACK_COORDINATE='0',
                        ETCPACK_METAL_ARCHIVE=str(self.work / 'probe.archive'))
        probe = subprocess.run([str(PROBE), '--probe'], env=self.env, capture_output=True, timeout=120)
        if probe.returncode == 77:
            self.skipTest('no Metal device')
        self.assertEqual(probe.returncode, 0, probe.stderr.decode(errors='replace'))

    def encode(self, source, output, env):
        output.mkdir()
        run = subprocess.run([str(CANDIDATE), str(source), str(output),
                              '-s', 'slow', '-c', 'etc2', '-f', 'RGBA'],
                             cwd=self.work, env=env, capture_output=True, timeout=180)
        files = {p.name: p.read_bytes() for p in output.iterdir() if p.is_file()}
        return run, files

    def cold_concurrent(self, backend):
        # Noise guarantees the automatic backend has >=128 unique RGB jobs.
        noise = self.work / 'noise.png'
        png(noise, 32, 64, 401)
        sources = [noise]
        for source in sources:
            with self.subTest(backend=backend, source=source.name):
                reference, expected = self.encode(source, self.work / (source.stem + '-cpu'),
                                                  dict(self.env, ETCPACK_BACKEND='cpu'))
                self.assertEqual(reference.returncode, 0, reference.stderr)
                self.assertTrue(expected)
                # Each source/backend starts with a genuinely missing archive.
                archive = self.work / (source.stem + '.archive')
                self.assertFalse(archive.exists())
                env = dict(self.env, ETCPACK_BACKEND=backend, ETCPACK_METAL_ARCHIVE=str(archive))
                for wave in ('cold', 'warm', 'warm-again'):
                    gate = threading.Barrier(16)

                    def launch(index):
                        gate.wait(timeout=30)
                        return self.encode(source, self.work / f'{source.stem}-{wave}-{index}', env)

                    with ThreadPoolExecutor(max_workers=16) as workers:
                        runs = list(workers.map(launch, range(16)))
                    exits = [run.returncode for run, _ in runs]
                    print(json.dumps({'backend': backend, 'source': source.name,
                                      'wave': wave, 'exits': exits}), flush=True)
                    self.assertEqual(exits, [0] * 16,
                                     '\n'.join(run.stderr.decode(errors='replace') for run, _ in runs if run.returncode))
                    for index, (run, actual) in enumerate(runs):
                        self.assertEqual(actual, expected, f'process {index}: compressed bytes differ')
                        rows = [json.loads(line.split('] ', 1)[1]) for line in run.stderr.decode().splitlines()
                                if line.startswith('[etcpack-metal] ')]
                        self.assertTrue(rows)
                        if source == noise:
                            self.assertGreater(sum(row['dispatches'] for row in rows), 0,
                                               'every noise process must exercise Metal initialization')
                if source == noise or backend == 'metal':
                    self.assertTrue(archive.is_file(), 'cold archive was not published')

    def test_cold_metal_16_processes(self):
        self.cold_concurrent('metal')

    def test_cold_auto_16_processes(self):
        self.cold_concurrent('auto')


if __name__ == '__main__':
    if subprocess.run([str(PROBE), '--probe'], capture_output=True).returncode == 77:
        raise SystemExit(77)
    unittest.main()
