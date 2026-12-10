# SPDX-License-Identifier: Apache-2.0
"""Phase 2 backend contract: exact files and real search dispatch, not tables."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from fixtures import png

ROOT = Path(__file__).resolve().parents[1]
CANDIDATE = Path(os.environ.get('ETCPACK_CANDIDATE', ROOT / 'build/bin/etcpack'))
ORACLE = Path(os.environ.get('ETCPACK_ORACLE', ''))

class GPUContract(unittest.TestCase):
    def test_searches_and_exact_files(self):
        with tempfile.TemporaryDirectory(prefix='etcpack-gpu-', dir='/tmp') as temporary:
            base = Path(temporary)
            source = base / 'fixture.png'
            png(source, 17, 13, 587)
            for codec in ('etc1', 'etc2'):
                for metric in ('perceptual', 'nonperceptual'):
                    flags = ['-s', 'slow', '-c', codec, '-e', metric]
                    flags += ['-aa'] if codec == 'etc1' else ['-f', 'RGBA']
                    expected = None
                    for backend in (('oracle',) if ORACLE.is_file() else ()) + ('cpu', 'metal', 'auto'):
                        out = base / f'{codec}-{metric}-{backend}'
                        out.mkdir()
                        env = {k:v for k,v in os.environ.items() if not k.startswith('ETCPACK_')}
                        env.update(ETCPACK_BACKEND='cpu' if backend == 'oracle' else backend,
                                   ETCPACK_STATS='1', ETCPACK_GPU_BATCH='1024')
                        run = subprocess.run([str(ORACLE if backend == 'oracle' else CANDIDATE), str(source), str(out), *flags],
                                             capture_output=True, env=env, timeout=240, cwd=out)
                        self.assertEqual(run.returncode, 0, run.stderr.decode(errors='replace'))
                        artifacts = {p.name:p.read_bytes() for p in out.iterdir() if p.is_file()}
                        self.assertTrue(artifacts)
                        if expected is None:
                            expected = artifacts
                        self.assertEqual(artifacts, expected, (codec,metric,backend))
                        if backend == 'metal':
                            stats = [json.loads(s.split('] ',1)[1]) for s in run.stderr.decode().splitlines() if s.startswith('[etcpack-metal] ')]
                            self.assertGreater(sum(s.get('searches',0) for s in stats),0,
                                               'Metal backend must execute exhaustive searches')

    def test_hybrid_uses_both_consumers(self):
        with tempfile.TemporaryDirectory(prefix='etcpack-hybrid-', dir='/tmp') as temporary:
            base = Path(temporary)
            source = base / 'noise.png'
            png(source, 64, 64, 401)
            for codec in ('etc1', 'etc2'):
                for metric in ('perceptual', 'nonperceptual'):
                    expected = None
                    for backend in (('oracle',) if ORACLE.is_file() else ()) + ('cpu', 'auto', 'recover', 'select_cpu'):
                        out = base / f'{codec}-{metric}-{backend}'
                        out.mkdir()
                        env = {k:v for k,v in os.environ.items() if not k.startswith('ETCPACK_')}
                        env.update(ETCPACK_BACKEND='cpu' if backend=='oracle' else 'auto' if backend in ('recover','select_cpu') else backend,
                                   ETCPACK_STATS='1',ETCPACK_THREADS=str(min(4,os.cpu_count() or 1)),ETCPACK_COORDINATE='0')
                        if backend=='recover':env['ETCPACK_TEST_GPU_FAIL_AFTER']='1'
                        if backend=='select_cpu':env['ETCPACK_GPU_MIN_MSE']='65025'
                        flags=['-c',codec,'-s','slow','-e',metric]
                        run=subprocess.run([str(ORACLE if backend=='oracle' else CANDIDATE),str(source),str(out),*flags],
                                           env=env,cwd=out,capture_output=True,timeout=240)
                        self.assertEqual(run.returncode,0,run.stderr.decode(errors='replace'))
                        artifacts={p.name:p.read_bytes() for p in out.iterdir() if p.is_file()}
                        if expected is None:expected=artifacts
                        self.assertEqual(artifacts,expected,(codec,metric,backend))
                        if backend=='auto':
                            stats=[json.loads(s.split('] ',1)[1]) for s in run.stderr.decode().splitlines()
                                   if s.startswith('[etcpack-system] ')]
                            self.assertGreater(sum(s['gpu_jobs'] for s in stats),0)
                            self.assertGreater(sum(s['cpu_jobs'] for s in stats),0)
                        if backend=='recover':
                            metal=[json.loads(s.split('] ',1)[1]) for s in run.stderr.decode().splitlines()
                                   if s.startswith('[etcpack-metal] ')]
                            self.assertTrue(any('injected' in s['fallback_reason'] for s in metal))
                        if backend=='select_cpu':
                            system=[json.loads(s.split('] ',1)[1]) for s in run.stderr.decode().splitlines()
                                    if s.startswith('[etcpack-system] ')]
                            metal=[json.loads(s.split('] ',1)[1]) for s in run.stderr.decode().splitlines()
                                   if s.startswith('[etcpack-metal] ')]
                            self.assertTrue(any(s['sample_count']==32 for s in system))
                            self.assertEqual(sum(s['searches'] for s in metal),0)
                            self.assertTrue(all(s['initialization_seconds']==0 for s in metal))

if __name__ == '__main__':
    probe = os.environ.get('ETCPACK_GPU_TEST')
    if probe and subprocess.run([probe, '--probe'], capture_output=True).returncode == 77:
        raise SystemExit(77)
    unittest.main()
