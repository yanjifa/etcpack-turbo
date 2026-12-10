# SPDX-License-Identifier: Apache-2.0
"""Catch an ignored Metal backend request or falsely reported GPU execution."""
import json, os, pathlib, re, subprocess, tempfile, unittest
ROOT = pathlib.Path(__file__).resolve().parents[1]
CORE = pathlib.Path(os.environ.get('ETCPACK_CORE', ROOT / 'build/bin/etcpack-core'))
class DispatchTest(unittest.TestCase):
    def test_requested_h_search_dispatches_actual_gpu_work(self):
        with tempfile.TemporaryDirectory(prefix='etcpack-metal-dispatch-') as name:
            root=pathlib.Path(name); rgb=root/'rgb.bin'
            rgb.write_bytes(bytes((i*73+11)%256 for i in range(48)))
            result=subprocess.run([str(CORE),'--encode-planes','4','4',str(rgb),'-',str(root/'out.pkm'),'etc2','RGB','slow','perceptual'],env={**os.environ,'ETCPACK_BACKEND':'metal'},capture_output=True,timeout=60)
            self.assertEqual(result.returncode,0,result.stderr.decode())
            rows=re.findall(rb'^\[etcpack-metal\] (.*)$',result.stderr,re.M)
            self.assertTrue(rows,'requested Metal backend produced no dispatch statistics; environment was ignored')
            stats=json.loads(rows[-1]); self.assertEqual(stats['backend'],'metal')
            self.assertGreater(stats['dispatches'],0,'covered H search performed no actual GPU dispatch')
            self.assertGreater(stats['blocks'],0); self.assertTrue(stats['device'])
            self.assertIn('initialization_seconds',stats,'initialization/compile cost was not reported')
            self.assertGreater(stats['initialization_seconds'],0)
if __name__=='__main__':unittest.main()
