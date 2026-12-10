# SPDX-License-Identifier: Apache-2.0
"""Device-aware integration checks for runtime controls.

Run directly with ETCPACK_CORE / ETCPACK_CANDIDATE pointing at a build, or let
CTest supply them. Raw planes avoid ImageMagick and oracle dependencies.
Every generated file, including cache/coordination/archive files, stays in
temporary directories. GPU compilation failures are failures;
only an unavailable device or a Metal-disabled build skips the archive case.
"""
import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import random
import re
import subprocess
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
CORE = Path(os.environ.get('ETCPACK_CORE', ROOT / 'build/bin/etcpack-core')).resolve()
CANDIDATE = Path(os.environ.get('ETCPACK_CANDIDATE', ROOT / 'build/bin/etcpack')).resolve()


def stats_rows(run, category):
    prefix = ('[etcpack-' + category + '] ').encode()
    return [json.loads(line[len(prefix):]) for line in run.stderr.splitlines()
            if line.startswith(prefix)]


class BackendControls(unittest.TestCase):
    def setUp(self):
        self.assertTrue(CORE.is_file(), f'build etcpack-core first: {CORE}')
        scratch = Path(tempfile.gettempdir())
        scratch.mkdir(exist_ok=True)
        self.temporary = tempfile.TemporaryDirectory(prefix='backend-controls-', dir=scratch)
        self.addCleanup(self.temporary.cleanup)
        self.work = Path(self.temporary.name)
        self.rgb = self.work / 'rgb.bin'
        self.alpha = self.work / 'alpha.bin'
        self.rgb.write_bytes(bytes((i * 73 + 11) % 256 for i in range(48)))
        self.alpha.write_bytes(bytes((i * 43 + 7) % 256 for i in range(16)))
        self.sequence = 0

    def run_core(self, controls=None, *, codec='etc2', fmt='RGB', metric='perceptual'):
        self.sequence += 1
        target = self.work / f'run-{self.sequence}.pkm'
        env = {k: v for k, v in os.environ.items() if not k.startswith('ETCPACK_')}
        env.update(ETCPACK_BACKEND='cpu', ETCPACK_THREADS='1', ETCPACK_STATS='1',
                   ETCPACK_COORDINATION_DIR=str(self.work / 'coordination'),
                   ETCPACK_METAL_ARCHIVE=str(self.work / 'default-metal.archive'),
                   TMPDIR=str(self.work), MAGICK_TEMPORARY_PATH=str(self.work))
        for key, value in (controls or {}).items():
            if value is None:
                env.pop(key, None)
            else:
                env[key] = value
        argv = [str(CORE), '--encode-planes', '4', '4', str(self.rgb),
                str(self.alpha) if fmt == 'RGBA' else '-', str(target),
                codec, fmt, 'slow', metric]
        run = subprocess.run(argv, cwd=self.work, env=env, capture_output=True, timeout=60)
        # Statistics must never pollute normal command output.
        self.assertNotIn(b'[etcpack-', run.stdout, run.stdout)
        return run, target.read_bytes() if target.is_file() else None

    def encoded(self, controls=None, **configuration):
        run, output = self.run_core(controls, **configuration)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIsNotNone(output)
        self.assertEqual(output[:4], b'PKM ')
        self.assertIn(len(output), (24, 32))
        return run, output

    def test_auto_without_device_matches_cpu_for_both_metrics_and_production_formats(self):
        for codec, fmt in [('etc1', 'RGB'), ('etc2', 'RGB'), ('etc2', 'RGBA')]:
            for metric in ('perceptual', 'nonperceptual'):
                with self.subTest(codec=codec, fmt=fmt, metric=metric):
                    _, expected = self.encoded(codec=codec, fmt=fmt, metric=metric)
                    run, actual = self.encoded({'ETCPACK_BACKEND': 'auto', 'ETCPACK_DISABLE_GPU': '1'},
                                               codec=codec, fmt=fmt, metric=metric)
                    self.assertEqual(actual, expected)
                    rows = stats_rows(run, 'metal')
                    self.assertEqual(len(rows), 1, run.stderr)
                    self.assertEqual(rows[0]['dispatches'], 0)
                    self.assertEqual(rows[0].get('searches', 0), 0)

    def test_explicit_metal_without_device_reports_an_error(self):
        run, _ = self.run_core({'ETCPACK_BACKEND': 'metal', 'ETCPACK_DISABLE_GPU': '1'})
        self.assertEqual(run.returncode, 1, run.stdout + run.stderr)
        self.assertIn(b'Metal requested', run.stderr)
        rows = stats_rows(run, 'metal')
        self.assertEqual(len(rows), 1, run.stderr)
        self.assertEqual(rows[0]['dispatches'], 0)

    def test_unset_backend_is_cpu_without_device_or_cache_initialization(self):
        rgb = self.work / 'default.rgb'
        generator = random.Random(401)
        pixels = bytes(generator.randrange(256) for _ in range(32 * 64 * 3))
        rgb.write_bytes(pixels)
        env = {k:v for k,v in os.environ.items() if not k.startswith('ETCPACK_')}
        home = self.work / 'isolated-home'
        env.update(HOME=str(home), TMPDIR=str(self.work), MAGICK_TEMPORARY_PATH=str(self.work),
                   ETCPACK_THREADS='1', ETCPACK_STATS='1', ETCPACK_GPU_MIN_MSE='0',
                   ETCPACK_COORDINATE='0', ETCPACK_METAL_ARCHIVE=str(self.work / 'must-not-exist.archive'))
        outputs = []
        for backend in ('cpu', None, ''):
            if backend is None:env.pop('ETCPACK_BACKEND',None)
            else:env['ETCPACK_BACKEND']=backend
            target = self.work / f'default-{len(outputs)}.pkm'
            run = subprocess.run([str(CORE),'--encode-planes','32','64',str(rgb),'-',str(target),
                                  'etc2','RGB','slow','perceptual'],env=env,capture_output=True,timeout=60)
            self.assertEqual(run.returncode,0,run.stderr)
            rows = stats_rows(run,'metal')
            self.assertEqual(rows[0]['backend'],'cpu')
            self.assertEqual(rows[0]['device'],'')
            self.assertEqual(rows[0].get('initialization_seconds',0),0)
            self.assertEqual(rows[0]['dispatches'],0)
            outputs.append(target.read_bytes())
        self.assertTrue(all(value==outputs[0] for value in outputs))
        source = self.work / 'default.ppm'
        source.write_bytes(b'P6\n32 64\n255\n'+pixels)
        output = self.work / 'wrapper-default'
        output.mkdir()
        env.pop('ETCPACK_BACKEND',None)
        run = subprocess.run([str(CANDIDATE),str(source),str(output),'-c','etc2','-f','RGB','-s','slow'],
                             env=env,capture_output=True,timeout=60)
        self.assertEqual(run.returncode,0,run.stderr)
        self.assertEqual((output/'default.pkm').read_bytes(),outputs[0])
        self.assertEqual(stats_rows(run,'metal')[0]['backend'],'cpu')
        self.assertEqual(stats_rows(run,'metal')[0]['device'],'')
        self.assertFalse(home.exists())
        self.assertFalse(list(self.work.glob('must-not-exist.archive*')))

    def test_help_documents_cpu_default_and_gpu_opt_ins(self):
        run = subprocess.run([str(CANDIDATE),'-help'],capture_output=True,timeout=10)
        self.assertEqual(run.returncode,0,run.stderr)
        self.assertIn(b'ETCPACK_BACKEND=cpu|auto|metal (default: cpu)',run.stdout)

    @unittest.skipUnless(os.environ.get('ETCPACK_TEST_METAL') == 'ON', 'enable ETCPACK_TEST_METAL for device tests')
    def test_warm_metal_archive_does_not_publish(self):
        directory = self.work / 'warm-cache'
        directory.mkdir()
        archive = directory / 'immutable-warm.archive'
        controls = {'ETCPACK_BACKEND':'metal','ETCPACK_METAL_ARCHIVE':str(archive)}
        cold, expected = self.run_core(controls)
        if cold.returncode:
            rows = stats_rows(cold,'metal')
            reason = rows[0].get('fallback_reason','') if rows else ''
            if reason in ('no usable Metal device is available','build has no Metal backend'):
                self.skipTest(reason)
        self.assertEqual(cold.returncode,0,cold.stderr)
        paths = (archive,Path(str(archive)+'.identity'),Path(str(archive)+'.lock'))
        def snapshot():
            return [(p.stat().st_ino,p.stat().st_mtime_ns,hashlib.sha256(p.read_bytes()).hexdigest()) for p in paths]
        before = snapshot()
        directory_mtime = directory.stat().st_mtime_ns
        _, actual = self.encoded(controls)
        self.assertEqual(actual,expected)
        self.assertEqual(snapshot(),before,'validated warm archive/identity must not be rewritten')
        self.assertEqual(directory.stat().st_mtime_ns,directory_mtime,'warm run must not publish temporary files')

    @unittest.skipUnless(os.environ.get('ETCPACK_TEST_METAL') == 'ON', 'enable ETCPACK_TEST_METAL for device tests')
    def test_default_metal_archive_uses_private_user_cache_and_tmp_fallback(self):
        # Each subprocess gets an isolated home; no real user cache is touched.
        home = self.work / 'home'
        temporary = self.work / 'fallback'
        temporary.mkdir()
        controls = {'ETCPACK_BACKEND':'metal','ETCPACK_METAL_ARCHIVE':None,
                    'HOME':str(home),'TMPDIR':str(temporary)}
        run, expected = self.run_core(controls)
        if run.returncode:
            rows = stats_rows(run,'metal')
            reason = rows[0].get('fallback_reason','') if rows else ''
            if reason in ('no usable Metal device is available','build has no Metal backend'):
                self.skipTest(reason)
        self.assertEqual(run.returncode,0,run.stderr)
        directory = home / 'Library/Caches/etcpack-turbo'
        self.assertTrue(directory.is_dir())
        self.assertEqual(directory.stat().st_mode & 0o777,0o700)
        self.assertEqual(len(list(directory.glob('*-v2.archive'))),1)
        self.assertFalse(list(temporary.glob('*.archive')))
        # A non-directory home makes persistent cache creation impossible.
        blocked = self.work / 'blocked-home'
        blocked.write_text('not a directory')
        controls['HOME']=str(blocked)
        _, actual = self.encoded(controls)
        self.assertEqual(actual,expected)
        self.assertEqual(len(list(temporary.glob('*-v2.archive'))),1)
        controls['TMPDIR']=str(self.work / 'nonexistent-temp')
        _, actual = self.encoded(controls)
        self.assertEqual(actual,expected)

    def test_invalid_backend_reports_a_normal_error(self):
        for value in ('gpu', 'CPU', 'auto,metal', ' '):
            for stats in ('1', None):
                with self.subTest(value=value, stats=stats):
                    run, _ = self.run_core({'ETCPACK_BACKEND': value, 'ETCPACK_STATS': stats})
                    self.assertEqual(run.returncode, 1, run.stdout + run.stderr)
                    self.assertIn(b'ETCPACK_BACKEND must be', run.stderr)
                    self.assertNotIn(b'terminating due to uncaught exception', run.stderr)

    def test_invalid_batch_reports_a_normal_error_even_with_cpu_backend(self):
        for value in ('', '0', '-1', '16385', '1x', '18446744073709551616'):
            with self.subTest(value=value):
                run, _ = self.run_core({'ETCPACK_GPU_BATCH': value})
                self.assertEqual(run.returncode, 1, run.stdout + run.stderr)
                self.assertIn(b'ETCPACK_GPU_BATCH must be', run.stderr)

    def test_invalid_sampling_control_reports_a_normal_error(self):
        for value in ('-1', '65026', 'nan', '', '256x'):
            with self.subTest(value=value):
                run,_=self.run_core({'ETCPACK_GPU_MIN_MSE':value})
                self.assertEqual(run.returncode,1,run.stdout+run.stderr)
                self.assertIn(b'ETCPACK_GPU_MIN_MSE must be',run.stderr)

    def test_valid_batch_limits_preserve_cpu_fallback_bytes(self):
        _, expected = self.encoded()
        for value in ('1', '16384'):
            with self.subTest(value=value):
                _, actual = self.encoded({'ETCPACK_BACKEND': 'auto', 'ETCPACK_DISABLE_GPU': '1',
                                          'ETCPACK_GPU_BATCH': value})
                self.assertEqual(actual, expected)

    @unittest.skipIf((os.cpu_count() or 1) < 4, 'requires four logical CPUs')
    def test_cpu_pool_grows_after_other_participants_finish(self):
        # The first progress event proves setup selected the one-worker share.
        # Releasing real participant locks then makes four workers available.
        # No elapsed-time speed assertion is needed: the final stats expose the
        # reclaimed pool and complete output bytes still match one-worker CPU.
        directory = self.work / 'growth-coordination'
        directory.mkdir()
        holders = []
        for index in range(3):
            holder = (directory / f'participant-test-{index}').open('wb')
            fcntl.flock(holder, fcntl.LOCK_EX | fcntl.LOCK_NB)
            holders.append(holder)
        self.addCleanup(lambda: [holder.close() for holder in holders])
        generator = random.Random(401)
        pixels = self.work / 'growth.rgb'
        pixels.write_bytes(bytes(generator.randrange(256) for _ in range(64 * 64 * 3)))
        target = self.work / 'growth.pkm'
        expected = self.work / 'growth-reference.pkm'
        env = {k:v for k,v in os.environ.items() if not k.startswith('ETCPACK_')}
        env.update(ETCPACK_BACKEND='cpu', ETCPACK_THREADS='4', ETCPACK_CPU_BUDGET='4',
                   ETCPACK_COORDINATION_DIR=str(directory), ETCPACK_STATS='1',
                   TMPDIR=str(self.work), MAGICK_TEMPORARY_PATH=str(self.work))
        argv = [str(CORE), '--encode-planes', '64', '64', str(pixels), '-',
                str(target), 'etc2', 'RGB', 'slow', 'perceptual', '--progress']
        progress_path = self.work / 'growth-progress.log'
        errors_path = self.work / 'growth-errors.log'
        with progress_path.open('wb') as progress, errors_path.open('wb') as errors:
            process = subprocess.Popen(argv, env=env, stdout=progress, stderr=errors)
            try:
                deadline = time.monotonic() + 30
                while b'[malitc-12]Compression progress:' not in progress_path.read_bytes():
                    self.assertIsNone(process.poll(), errors_path.read_text())
                    self.assertLess(time.monotonic(), deadline, 'no first block progress')
                    time.sleep(0.01)
                for holder in holders:
                    holder.close()
                self.assertEqual(process.wait(timeout=60), 0, errors_path.read_text())
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()
        rows = [json.loads(line.split('] ',1)[1]) for line in errors_path.read_text().splitlines()
                if line.startswith('[etcpack-cpu] ')]
        self.assertEqual(len(rows), 1, errors_path.read_text())
        self.assertEqual(rows[0]['threads'], 1)
        self.assertEqual(rows[0].get('peak_threads', rows[0]['threads']), 4)
        env.update(ETCPACK_THREADS='1', ETCPACK_COORDINATE='0')
        argv[6] = str(expected)
        reference = subprocess.run(argv, env=env, capture_output=True, timeout=60)
        self.assertEqual(reference.returncode, 0, reference.stderr)
        self.assertEqual(target.read_bytes(), expected.read_bytes())

    def test_persistent_cache_cold_warm_corrupt_and_full_key_checks(self):
        plain_run, expected = self.encoded(fmt='RGBA')
        plain = stats_rows(plain_run, 'system')
        self.assertEqual(len(plain), 1, plain_run.stderr)
        self.assertEqual(plain[0]['cache_hits'], 0)
        self.assertEqual(plain[0]['cache_writes'], 0)
        directory = self.work / 'cache'
        controls = {'ETCPACK_CACHE_DIR': str(directory)}
        cold_run, cold = self.encoded(controls, fmt='RGBA')
        warm_run, warm = self.encoded(controls, fmt='RGBA')
        self.assertEqual(cold, expected)
        self.assertEqual(warm, expected)
        cold_stats = stats_rows(cold_run, 'system')[0]
        warm_stats = stats_rows(warm_run, 'system')[0]
        self.assertEqual(cold_stats['cache_hits'], 0)
        self.assertGreater(cold_stats['cache_misses'], 0)
        self.assertGreater(cold_stats['cache_writes'], 0)
        self.assertEqual(warm_stats['cache_hits'], cold_stats['cache_writes'])
        self.assertEqual(warm_stats['cache_misses'], 0)
        self.assertEqual(warm_stats['cache_writes'], 0)
        records = list(directory.rglob('*.block'))
        self.assertEqual(len(records), cold_stats['cache_writes'])
        for record in records:
            record.write_bytes(b'truncated cache record')
        corrupt_run, recovered = self.encoded(controls, fmt='RGBA')
        self.assertEqual(recovered, expected)
        self.assertEqual(stats_rows(corrupt_run, 'system')[0]['cache_hits'], 0)
        # Retain a valid record checksum but alter its full key. A hash-path
        # collision must be a miss even when the record otherwise validates.
        for record in records:
            data = bytearray(record.read_bytes())
            self.assertGreater(len(data), 40)
            data[0] ^= 1
            data[-32:] = hashlib.sha256(data[:-32]).digest()
            record.write_bytes(data)
        collision_run, collision = self.encoded(controls, fmt='RGBA')
        self.assertEqual(collision, expected)
        self.assertEqual(stats_rows(collision_run, 'system')[0]['cache_hits'], 0)
        # Distinct metric configurations must not reuse an existing value.
        _, other_expected = self.encoded(fmt='RGBA', metric='nonperceptual')
        mode_run, mode_output = self.encoded(controls, fmt='RGBA', metric='nonperceptual')
        self.assertEqual(mode_output, other_expected)
        self.assertEqual(stats_rows(mode_run, 'system')[0]['cache_hits'], 0)
        self.assertGreater(stats_rows(mode_run, 'system')[0]['cache_writes'], 0)

    @unittest.skipUnless(os.environ.get('ETCPACK_TEST_METAL') == 'ON', 'enable ETCPACK_TEST_METAL for device tests')
    def test_metal_archive_cold_warm_and_corrupt_preserve_bytes(self):
        _, expected = self.encoded()
        archive = self.work / 'pipelines.archive'
        controls = {'ETCPACK_BACKEND': 'metal', 'ETCPACK_METAL_ARCHIVE': str(archive)}
        cold_run, cold = self.run_core(controls)
        if cold_run.returncode:
            rows = stats_rows(cold_run, 'metal')
            reason = rows[0].get('fallback_reason', '') if rows else ''
            if reason in ('no usable Metal device is available', 'build has no Metal backend'):
                self.skipTest(reason)
        self.assertEqual(cold_run.returncode, 0, cold_run.stdout + cold_run.stderr)
        self.assertEqual(cold, expected)
        self.assertTrue(archive.is_file(), 'Metal pipeline archive was not saved')
        self.assertGreater(archive.stat().st_size, 0)
        for state in ('warm', 'corrupt', 'truncated', 'foreign', 'missing'):
            with self.subTest(state=state):
                if state == 'corrupt':
                    archive.write_bytes(b'intentionally invalid Metal binary archive')
                elif state == 'truncated':
                    archive.write_bytes(archive.read_bytes()[:32])
                elif state == 'foreign':
                    archive.with_suffix('.archive.identity').write_text('foreign OS/device/source version')
                elif state == 'missing':
                    archive.unlink()
                run, output = self.encoded(controls)
                self.assertEqual(output, expected)
                rows = stats_rows(run, 'metal')
                self.assertEqual(len(rows), 1, run.stderr)
                self.assertTrue(rows[0]['device'], run.stderr)
                self.assertGreater(rows[0].get('searches', 0), 0)
                self.assertGreater(rows[0]['dispatches'], 0)
                self.assertNotEqual(archive.read_bytes(), b'intentionally invalid Metal binary archive')

        # The lock is a stable inode, and timeout must disable the cache, not
        # GPU encoding. An unusable output path must also be non-fatal.
        lock_path = Path(str(archive) + '.lock')
        with lock_path.open('a+b') as held:
            fcntl.flock(held, fcntl.LOCK_EX)
            before = archive.read_bytes()
            _, output = self.encoded(controls)
            self.assertEqual(output, expected)
            self.assertEqual(archive.read_bytes(), before)
        directory = self.work / 'archive-is-directory'
        directory.mkdir()
        for path in (directory, self.work / 'missing-parent' / 'archive'):
            _, output = self.encoded(dict(controls, ETCPACK_METAL_ARCHIVE=str(path)))
            self.assertEqual(output, expected)
        self.assertEqual(list(self.work.glob('pipelines.archive.??????')), [])

    @unittest.skipUnless(platform.system() == 'Darwin', 'Mach-O deployment metadata')
    def test_shipped_executables_target_macos_13_or_earlier(self):
        for binary in (CORE, CANDIDATE):
            with self.subTest(binary=binary):
                self.assertTrue(binary.is_file(), str(binary))
                load_commands = subprocess.check_output(['otool', '-l', str(binary)], text=True)
                versions = re.findall(r'\bminos\s+(\d+(?:\.\d+)*)', load_commands)
                self.assertTrue(versions, 'LC_BUILD_VERSION minos is absent')
                for version in versions:
                    number = tuple(int(part) for part in version.split('.'))
                    number += (0,) * (3 - len(number))
                    self.assertLessEqual(number, (13, 0, 0), (binary, version))


if __name__ == '__main__':
    unittest.main()
