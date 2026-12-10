# SPDX-License-Identifier: Apache-2.0
"""Complete-file CPU/Metal/oracle checks, with actual GPU dispatch evidence."""
import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

from fixtures import png

ROOT = Path(__file__).resolve().parents[1]
CANDIDATE = Path(os.environ.get('ETCPACK_CANDIDATE', ROOT / 'build/bin/etcpack'))
ORACLE = Path(os.environ.get('ETCPACK_ORACLE', ''))
PREFIX = '[etcpack-metal] '


class MetalCompatibility(unittest.TestCase):
    def run_encoder(self, binary, source, output, flags, backend):
        output.mkdir(parents=True)
        environment = dict(os.environ)
        environment.pop('ETCPACK_BACKEND', None)
        if backend:
            environment['ETCPACK_BACKEND'] = backend
        result = subprocess.run([str(binary), str(source), str(output), *flags],
                                cwd=output, env=environment, capture_output=True, timeout=120)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        artifacts = {path.name: path.read_bytes() for path in output.iterdir() if path.is_file()}
        self.assertTrue(artifacts)
        stats = [json.loads(line[len(PREFIX):]) for line in result.stderr.decode().splitlines()
                 if line.startswith(PREFIX)]
        self.assertNotIn(PREFIX, result.stdout.decode(errors='replace'))
        return artifacts, stats

    def compare_case(self, base, source, flags, expect_dispatch):
        cpu, cpu_stats = self.run_encoder(CANDIDATE, source, base / 'cpu', flags, 'cpu')
        metal, stats = self.run_encoder(CANDIDATE, source, base / 'metal', flags, 'metal')
        if ORACLE.is_file():
            oracle, _ = self.run_encoder(ORACLE, source, base / 'reference', flags, None)
            self.assertEqual(cpu, oracle)
        self.assertEqual(metal, cpu)
        hybrid, _ = self.run_encoder(CANDIDATE, source, base / 'auto', flags, 'auto')
        self.assertEqual(hybrid, cpu)
        self.assertEqual(cpu_stats, [])
        self.assertTrue(stats, 'explicit Metal request must report its actual work')
        self.assertTrue(all(item['backend'] == 'metal' for item in stats))
        dispatches = sum(item['dispatches'] for item in stats)
        if expect_dispatch:
            self.assertGreater(dispatches, 0, 'CPU-only output cannot satisfy the GPU test')
            self.assertTrue(all(item['device'] for item in stats if item['dispatches']))
        else:
            self.assertEqual(dispatches, 0, 'this operation has no GPU exhaustive search')

    def test_00_requires_real_dispatch(self):
        with tempfile.TemporaryDirectory(prefix='etcpack-metal-') as temporary:
            base = Path(temporary)
            source = base / 'noise.png'
            png(source, 4, 4, 401)
            self.compare_case(base / 'case', source, ['-s', 'slow', '-f', 'RGB'], True)

    def test_full_files_both_metrics_mipmaps_and_containers(self):
        with tempfile.TemporaryDirectory(prefix='etcpack-metal-matrix-') as temporary:
            base = Path(temporary)
            for metric in ['perceptual', 'nonperceptual']:
                for speed in ['slow', 'medium']:
                    for index, fmt in enumerate(['RGB', 'RGBA']):
                        for mipmaps in [False, True]:
                            label = f'{metric}-{speed}-{fmt}-{mipmaps}'
                            source = base / f'{label}.png'
                            png(source, 7 if mipmaps else 4, 9 if mipmaps else 4, 401 + index)
                            flags = ['-s', speed, '-f', fmt, '-e', metric]
                            if mipmaps:
                                flags += ['-mipmaps', '-ktx']
                            with self.subTest(case=label):
                                self.compare_case(base / label, source, flags, True)

    def test_unaccelerated_formats_retain_exact_cpu_behavior(self):
        with tempfile.TemporaryDirectory(prefix='etcpack-metal-other-') as temporary:
            base = Path(temporary)
            source = base / 'odd.png'
            png(source, 5, 3, 128)
            for index, flags in enumerate([
                ['-s', 'fast', '-f', 'RGB'],
                ['-s', 'slow', '-f', 'RGBA1'],
                ['-s', 'slow', '-f', 'R_signed'],
                ['-s', 'slow', '-f', 'RG', '-ktx'],
            ]):
                with self.subTest(flags=flags):
                    self.compare_case(base / str(index), source, flags, False)

    def test_etc1_both_metrics_and_alpha(self):
        with tempfile.TemporaryDirectory(prefix='etcpack-metal-etc1-') as temporary:
            base = Path(temporary)
            source = base / 'odd.png'
            png(source, 7, 9, 401)
            for metric in ('perceptual', 'nonperceptual'):
                for speed in ('slow', 'medium'):
                    self.compare_case(base / f'{metric}-{speed}', source,
                                      ['-c','etc1','-s',speed,'-aa','-e',metric], True)

    def test_odd_single_level_and_pkm_mip_chain(self):
        with tempfile.TemporaryDirectory(prefix='etcpack-metal-pkm-') as temporary:
            base = Path(temporary)
            source = base / 'odd.png'
            png(source, 17, 13, 587)
            for mipmaps in [False, True]:
                flags = ['-s', 'slow', '-f', 'RGBA', '-e', 'nonperceptual']
                if mipmaps:
                    flags.append('-mipmaps')
                self.compare_case(base / str(mipmaps), source, flags, True)



if __name__ == '__main__':
    probe = os.environ.get('ETCPACK_GPU_TEST')
    if probe and subprocess.run([probe, '--probe'], capture_output=True).returncode == 77:
        raise SystemExit(77)
    unittest.main()
