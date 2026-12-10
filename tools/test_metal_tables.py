# SPDX-License-Identifier: Apache-2.0
"""Run original-scalar/all-entry comparison plus real dispatch/cache assertions."""
import json, os, pathlib, re, subprocess, unittest
ROOT=pathlib.Path(__file__).resolve().parents[1]
HARNESS=pathlib.Path(os.environ.get('ETCPACK_METAL_TABLE_TEST',ROOT/'build/bin/etcpack-metal-table-test'))
class TableTest(unittest.TestCase):
    def test_complete_tables_and_bounded_cache_match_original_scalar(self):
        result=subprocess.run([str(HARNESS)],capture_output=True,timeout=120)
        self.assertEqual(result.returncode,0,result.stderr.decode())
        rows=[json.loads(line) for line in result.stdout.splitlines()]
        for metric in ('perceptual','nonperceptual'):
            selected=[row for row in rows if row.get('metric')==metric]
            self.assertEqual(len(selected),2)
            self.assertEqual(sum(row['entries_compared'] for row in selected),17*524288)
        self.assertTrue(rows[-1]['generation_reset'])
        stats=[json.loads(row) for row in re.findall(rb'^\[etcpack-metal\] (.*)$',result.stderr,re.M)]
        self.assertEqual(len(stats),2)
        self.assertGreaterEqual(stats[0]['dispatches'],12)
        self.assertGreater(stats[0]['cache_hits'],8)
        self.assertEqual(stats[1]['dispatches'],1)
        self.assertEqual(stats[1]['cache_hits'],0)
        self.assertTrue(all(row['device'] for row in stats))
        print(result.stdout.decode(),end='');print(result.stderr.decode(),end='')
if __name__=='__main__':unittest.main()
