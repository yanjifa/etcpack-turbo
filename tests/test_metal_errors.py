# SPDX-License-Identifier: Apache-2.0
"""A real disabled backend must keep failure statistics off normal stdout."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CANDIDATE = Path(os.environ.get('ETCPACK_CANDIDATE', ROOT / 'build/bin/etcpack'))
DISABLED_CANDIDATE = os.environ.get('ETCPACK_CANDIDATE_DISABLED')
PREFIX = b'[etcpack-metal] '


@unittest.skipUnless(DISABLED_CANDIDATE, 'set ETCPACK_CANDIDATE_DISABLED to a Metal-disabled CLI')
class MetalFailureStreams(unittest.TestCase):
    def test_failed_metal_statistics_only_reach_stderr_and_diagnostic_survives(self):
        with tempfile.TemporaryDirectory(prefix='etcpack-metal-error-') as temporary:
            base = Path(temporary)
            binary = base / 'etcpack'
            shutil.copy2(DISABLED_CANDIDATE, binary)
            source = base / 'source.ppm'
            source.write_bytes(b'P6\n4 4\n255\n' + bytes((i * 73 + 11) % 256 for i in range(48)))
            output = base / 'out'
            output.mkdir()
            result = subprocess.run([str(binary), str(source), str(output), '-s', 'slow', '-f', 'RGB'],
                                    cwd=base, env={**os.environ, 'ETCPACK_BACKEND': 'metal'},
                                    capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 1)
            self.assertIn(b'Error:', result.stdout)
            self.assertIn(b'Metal requested but no usable Metal search backend is available', result.stdout)
            self.assertNotIn(PREFIX, result.stdout)
            stats = [json.loads(line[len(PREFIX):]) for line in result.stderr.splitlines()
                     if line.startswith(PREFIX)]
            self.assertEqual(len(stats), 1, result.stderr)
            self.assertEqual(stats[0]['backend'], 'metal')
            self.assertEqual(stats[0]['dispatches'], 0)
            self.assertEqual(list(output.iterdir()), [])


if __name__ == '__main__':
    unittest.main()
