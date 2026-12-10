#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Benchmark runs real child processes and detects incomplete/corrupt comparisons."""
import importlib.util
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('bench',ROOT/'tools/bench.py')
bench = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bench)

class BenchmarkTests(unittest.TestCase):
    def test_image_flags(self):
        self.assertEqual(bench.production_flags(Path('a.png'),'etc1'),['-s','slow','-c','etc1','-aa'])
        self.assertEqual(bench.production_flags(Path('a.jpg'),'etc2'),['-s','slow','-c','etc2','-f','RGB'])

    def test_complete_file_comparison_rejects_missing_extra_and_corrupt(self):
        with tempfile.TemporaryDirectory() as name:
            a,b = Path(name)/'a',Path(name)/'b'
            a.mkdir(); b.mkdir()
            (a/'x.pkm').write_bytes(b'abc'); (b/'x.pkm').write_bytes(b'abc')
            self.assertTrue(bench.equal_artifacts(a,b))
            (b/'x.pkm').write_bytes(b'bad')
            self.assertFalse(bench.equal_artifacts(a,b))
            (b/'x.pkm').write_bytes(b'abc'); (b/'extra').write_bytes(b'')
            self.assertFalse(bench.equal_artifacts(a,b))
            (b/'extra').unlink(); (b/'x.pkm').unlink()
            self.assertFalse(bench.equal_artifacts(a,b))

    def test_batch_invokes_both_codecs_and_compares_whole_outputs(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            executable = root/'encoder'
            executable.write_text('#!/usr/bin/env python3\nimport pathlib,sys,os\nassert pathlib.Path(os.environ["TMPDIR"]).is_relative_to(pathlib.Path.cwd())\nassert os.environ["MAGICK_TEMPORARY_PATH"]==os.environ["TMPDIR"]\np=pathlib.Path(sys.argv[2]);(p/(pathlib.Path(sys.argv[1]).stem+".pkm")).write_bytes(b"exact")\n')
            executable.chmod(0o755)
            sources = [root/f'image-{i}.png' for i in range(4)]
            for source in sources: source.write_bytes(b'input')
            a = bench.run_batch(executable,sources,root/'a',concurrency=2)
            b = bench.run_batch(executable,sources,root/'b',concurrency=2)
            self.assertEqual(len(a['jobs']),8)
            self.assertGreater(a['wall_seconds'],0)
            self.assertTrue(bench.compare_runs(a,b))
            b['jobs'].pop()
            self.assertFalse(bench.compare_runs(a,b))

if __name__ == '__main__': unittest.main()
