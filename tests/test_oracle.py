#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Full-file differential checks against the operator-selected 4.0.1 binary.

Catches argument translation, channel layout, container and mipmap regressions.
Expectations are produced by the original binary in an independent directory.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
ORACLE = Path(os.environ.get("ETCPACK_ORACLE", ""))
CANDIDATE = Path(os.environ.get("ETCPACK_CANDIDATE", ROOT / "build/bin/etcpack"))
RESULTS = []


def execute(binary, source, directory, flags):
    directory.mkdir(parents=True)
    working = directory.parent / (directory.name + "-cwd")
    working.mkdir()
    process = subprocess.run([str(binary), str(source), str(directory), *flags],
                             cwd=working, stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE, timeout=120)
    artifacts = {p.name: p.read_bytes() for p in directory.iterdir()
                 if p.is_file() and p.suffix.lower() in
                 {".pkm", ".ktx", ".ppm", ".pgm", ".png", ".jpg", ".tga", ".bmp"}}
    return process, artifacts


class Compatibility(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not ORACLE.is_file(): raise unittest.SkipTest('set ETCPACK_ORACLE for original-binary comparisons')
        cls.workspace = tempfile.TemporaryDirectory(prefix="etcpack-oracle-")
        cls.work = Path(cls.workspace.name)
        cls.inputs = {}
        for name, width, height in [("tiny", 1, 1), ("odd", 5, 3), ("aligned", 8, 8)]:
            rng = random.Random(401)
            pixels = bytes(rng.randrange(256) for _ in range(width * height * 3))
            path = cls.work / (name + ".ppm")
            path.write_bytes(f"P6\n{width} {height}\n255\n".encode() + pixels)
            cls.inputs[name] = path
        rgba = bytes((17, 31, 255, 0, 90, 0, 33, 127, 12, 240, 99, 128,
                      255, 90, 0, 255, 73, 44, 120, 240) * 3)
        png = cls.work / "alpha.png"
        subprocess.run(["magick", "-size", "5x3", "-depth", "8", "rgba:-", "PNG32:" + str(png)],
                       input=rgba, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        cls.inputs["alpha"] = png

    @classmethod
    def tearDownClass(cls):
        cls.workspace.cleanup()

    def compare(self, source, flags):
        self.assertTrue(CANDIDATE.is_file(), f"native compatible command missing: {CANDIDATE}")
        case = hashlib.sha256((str(source) + repr(flags)).encode()).hexdigest()[:12]
        base, expected = execute(ORACLE, source, self.work / case / "original", flags)
        new, actual = execute(CANDIDATE, source, self.work / case / "native", flags)
        RESULTS.append({"input": source.name, "flags": flags,
                        "oracle_exit": base.returncode, "native_exit": new.returncode,
                        "expected": {n: hashlib.sha256(b).hexdigest() for n, b in expected.items()},
                        "actual": {n: hashlib.sha256(b).hexdigest() for n, b in actual.items()}})
        self.assertEqual(new.returncode, base.returncode,
                         new.stdout.decode(errors="replace") + new.stderr.decode(errors="replace"))
        self.assertEqual(set(actual), set(expected), f"artifact names differ, flags={flags}")
        self.assertTrue(expected, f"oracle produced no artifacts: {base.stdout!r} {base.stderr!r}")
        for name, content in expected.items():
            self.assertEqual(actual[name], content, f"byte mismatch: {name}; flags={flags}")

    def test_rgb_encoding(self):
        for codec in ["etc1", "etc2"]:
            for speed in ["fast", "slow"]:
                for metric in ["perceptual", "nonperceptual"]:
                    with self.subTest(codec=codec, speed=speed, metric=metric):
                        self.compare(self.inputs["odd"], ["-c", codec, "-s", speed, "-e", metric])

    def test_all_channel_formats(self):
        for fmt in ["R", "R_signed", "RG", "RG_signed", "RGB", "RGBA1", "RGBA8", "RGBA"]:
            for speed in ["fast", "slow"]:
                with self.subTest(fmt=fmt, speed=speed):
                    self.compare(self.inputs["alpha"], ["-f", fmt, "-s", speed])

    def test_alpha_modes(self):
        for mode in ["-aa", "-as", "-ar"]:
            for container in [[], ["-ktx"]]:
                with self.subTest(mode=mode, container=container):
                    self.compare(self.inputs["alpha"], ["-c", "etc1", mode, *container])

    def test_mipmaps(self):
        for source in ["tiny", "odd", "aligned", "alpha"]:
            for fmt in (["RGB", "RGBA", "R", "RG_signed"] if source == "alpha" else ["RGB"]):
                for container in [[], ["-ktx"]]:
                    with self.subTest(source=source, fmt=fmt, container=container):
                        self.compare(self.inputs[source], ["-f", fmt, "-mipmaps", *container])

    def test_alpha_mipmaps(self):
        for mode in ["-aa", "-as", "-ar"]:
            for container in [[], ["-ktx"]]:
                with self.subTest(mode=mode, container=container):
                    self.compare(self.inputs["alpha"], ["-c", "etc1", mode, "-mipmaps", *container])


if __name__ == "__main__":
    program = unittest.main(exit=False)
    report = os.environ.get("ETCPACK_TEST_REPORT")
    if report:
        Path(report).write_text(json.dumps(RESULTS, indent=2))
    raise SystemExit(not program.result.wasSuccessful())
