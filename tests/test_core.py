# SPDX-License-Identifier: Apache-2.0
"""Real-executable differential tests for the independent scalar algorithm core.

Breaks caught: changed candidate search/tie order, channel packing, edge extension,
input bit depth or container serialization changes a complete oracle artifact.
ETCPACK_CORE selects the helper; ETCPACK_ORACLE selects the read-only oracle.
ETCPACK_CORE_ARTIFACTS retains commands, logs, inputs and binaries for each case.
"""
import hashlib
import itertools
import json
import os
import re
import random
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CORE = Path(os.environ.get("ETCPACK_CORE", ROOT / "build/bin/etcpack-core"))
ORACLE = Path(os.environ.get("ETCPACK_ORACLE", ""))
ORACLE_SHA256 = "2e60f02a47a4d3f9baa404307bcd979a651766b11a8d3f2e935a5bc9db1a987a"


def rgb_fixture(width, height, kind="gradient", depth=8):
    pixels = []
    for y in range(height):
        for x in range(width):
            if kind == "constant":
                pixels.extend((13, 82, 171))
            elif kind == "checker":
                pixels.extend((255, 0, 255) if (x + y) % 2 else (0, 255, 0))
            else:
                pixels.extend(((x * 73 + y * 11) % 256, (x * 17 + y * 83) % 256, (x * 59 + y * 41) % 256))
    data = bytes(pixels) if depth == 8 else b"".join(struct.pack(">H", value * 257) for value in pixels)
    return f"P6\n{width} {height}\n{255 if depth == 8 else 65535}\n".encode() + data


def alpha_fixture():
    # Uncompressed top-left BGRA TGA: 0/127/128/255 cover punchthrough boundary.
    header = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, 4, 4, 32, 0x28)
    return header + b"".join(bytes(((i * 41) % 256, (i * 83) % 256, (i * 17) % 256, (0, 127, 128, 255)[i % 4])) for i in range(16))


def channel_fixture(channels, depth=16):
    values = (0, 1, 127, 128, 255, 1023, 32767, 32768, 65534, 65535, 4096, 8192, 16384, 49152, 21845, 43690)
    if depth == 8:
        values = tuple(value >> 8 for value in values)
    samples = []
    for i, value in enumerate(values):
        samples.extend((value,) if channels == 1 else (value, values[(i * 7 + 3) % 16], 0))
    data = bytes(samples) if depth == 8 else b"".join(struct.pack(">H", value) for value in samples)
    return f"{'P5' if channels == 1 else 'P6'}\n4 4\n{255 if depth == 8 else 65535}\n".encode() + data


class NativeCoreTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not CORE.is_file():
            raise AssertionError(f"missing native core: {CORE}; build it first")
        if not ORACLE.is_file():
            raise unittest.SkipTest(f"oracle unavailable: {ORACLE}")
        if hashlib.sha256(ORACLE.read_bytes()).hexdigest() != ORACLE_SHA256:
            raise AssertionError("oracle does not match the pinned SHA-256")

    def compare(self, label, source_name, fixture, options, extension="pkm"):
        artifact_root = os.environ.get("ETCPACK_CORE_ARTIFACTS")
        temporary = tempfile.TemporaryDirectory(prefix="etcpack-core-test-") if not artifact_root else None
        root = Path(temporary.name) if temporary else Path(artifact_root).resolve() / label
        root.mkdir(parents=True, exist_ok=True)
        try:
            source = root / source_name
            source.write_bytes(fixture)
            results = {}
            for role, executable in (("oracle", ORACLE), ("core", CORE)):
                directory = root / role
                directory.mkdir(exist_ok=True)
                target = directory if role == "oracle" else directory / (source.stem + "." + extension)
                oracle_extra = ["-ktx"] if role == "oracle" and extension == "ktx" else []
                argv = [str(executable), str(source), str(target), *options, *oracle_extra]
                process = subprocess.run(argv, cwd=directory, capture_output=True, timeout=120)
                (directory / "stdout.log").write_bytes(process.stdout)
                (directory / "stderr.log").write_bytes(process.stderr)
                output = directory / (source.stem + "." + extension)
                results[role] = {"argv": argv, "returncode": process.returncode, "exists": output.is_file(), "sha256": hashlib.sha256(output.read_bytes()).hexdigest() if output.is_file() else None}
            (root / "result.json").write_text(json.dumps(results, indent=2) + "\n")
            for role in ("oracle", "core"):
                self.assertEqual(results[role]["returncode"], 0, f"{label}/{role}: {results[role]}; logs at {root}")
                self.assertTrue(results[role]["exists"], f"{label}/{role}: missing output; logs at {root}")
            expected = (root / "oracle" / (source.stem + "." + extension)).read_bytes()
            actual = (root / "core" / (source.stem + "." + extension)).read_bytes()
            self.assertEqual(actual, expected, f"{label}: complete file differs; artifacts at {root}")
            if extension == "pkm":
                self.assertEqual(actual[:4], b"PKM ")
                self.assertEqual(len(actual[:16]), 16)
            else:
                self.assertEqual(actual[:12], b"\xabKTX 11\xbb\r\n\x1a\n")
                self.assertEqual(struct.unpack_from("<I", actual, 12)[0], 0x04030201)
        finally:
            if temporary:
                temporary.cleanup()

    def test_rgb_pkm_matches_original_bytes(self):
        for codec, speed, metric, fixture in itertools.product(("etc1", "etc2"), ("fast", "slow"), ("perceptual", "nonperceptual"), ("constant", "checker", "gradient")):
            with self.subTest(codec=codec, speed=speed, metric=metric, fixture=fixture):
                label = "-".join((fixture, codec, speed, metric))
                self.compare(label, "tiny.ppm", rgb_fixture(4, 4, fixture), ["-c", codec, "-f", "RGB", "-s", speed, "-e", metric])

    def test_rgb_tiny_odd_and_16bit_inputs(self):
        for width, height, depth in ((1, 1, 8), (5, 7, 8), (4, 4, 16)):
            for extension in ("pkm", "ktx"):
                with self.subTest(width=width, height=height, depth=depth, extension=extension):
                    self.compare(f"rgb-{width}x{height}-{depth}-{extension}", "tiny.ppm", rgb_fixture(width, height, depth=depth), ["-c", "etc2", "-f", "RGB", "-s", "fast", "-e", "perceptual"], extension)

    def test_noisy_block_packing_boundaries(self):
        # Real slow searches exercise full-width indices, zero-width no-op
        # fields and negative planar deltas. Run this suite with a UBSan core
        # as well as Release: byte checks alone cannot detect signed-shift UB.
        generator = random.Random(401)
        pixels = bytes(generator.randrange(256) for _ in range(4 * 4 * 4))
        header = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, 4, 4, 32, 0x28)
        for metric in ("perceptual", "nonperceptual"):
            with self.subTest(metric=metric):
                self.compare("packing-noise-" + metric, "noise.tga", header + pixels,
                             ["-c", "etc2", "-f", "RGBA", "-s", "slow", "-e", metric])

    def test_alpha_formats_match_original_bytes(self):
        for fmt, speed, metric, extension in itertools.product(("RGBA", "RGBA8", "RGBA1"), ("fast", "slow"), ("perceptual", "nonperceptual"), ("pkm", "ktx")):
            with self.subTest(format=fmt, speed=speed, metric=metric, extension=extension):
                self.compare(f"alpha-{fmt}-{speed}-{metric}-{extension}", "alpha.tga", alpha_fixture(), ["-c", "etc2", "-f", fmt, "-s", speed, "-e", metric], extension)

    def test_signed_and_unsigned_eac_formats_match_original_bytes(self):
        for fmt, extension, depth in itertools.product(("R", "R_signed", "RG", "RG_signed"), ("pkm", "ktx"), (8, 16)):
            with self.subTest(format=fmt, extension=extension, depth=depth):
                channels = 2 if fmt.startswith("RG") else 1
                self.compare(f"eac-{fmt}-{depth}-{extension}", "channel.pgm" if channels == 1 else "channel.ppm", channel_fixture(channels, depth), ["-c", "etc2", "-f", fmt, "-s", "fast", "-e", "nonperceptual"], extension)

    def test_preprocessed_planes_match_oracle(self):
        # Direct planes must preserve every channel's representation without
        # invoking ImageMagick, a shell converter, or the legacy image reader.
        formats = ("RGB", "RGBA", "RGBA8", "RGBA1", "R", "R_signed", "RG", "RG_signed")
        for fmt, extension, speed, metric in itertools.product(formats, ("pkm", "ktx"), ("fast", "slow"), ("perceptual", "nonperceptual")):
            with self.subTest(format=fmt, extension=extension, speed=speed, metric=metric), tempfile.TemporaryDirectory(prefix="etcpack-core-planes-") as name:
                root = Path(name)
                if fmt in ("RGBA", "RGBA8", "RGBA1"):
                    source = root / "alpha.tga"
                    source.write_bytes(alpha_fixture())
                    rgb_data = b"".join(bytes(((i * 17) % 256, (i * 83) % 256, (i * 41) % 256)) for i in range(16))
                    alpha_data = bytes((0, 127, 128, 255)[i % 4] for i in range(16))
                elif fmt in ("R", "R_signed"):
                    source = root / "channel.pgm"
                    source.write_bytes(channel_fixture(1))
                    rgb_data = None
                    alpha_data = channel_fixture(1).split(b"\n", 3)[3]
                elif fmt in ("RG", "RG_signed"):
                    source = root / "channel.ppm"
                    source.write_bytes(channel_fixture(2))
                    rgb_data = channel_fixture(2).split(b"\n", 3)[3]
                    alpha_data = None
                else:
                    source = root / "tiny.ppm"
                    source.write_bytes(rgb_fixture(4, 4))
                    rgb_data = rgb_fixture(4, 4).split(b"\n", 3)[3]
                    alpha_data = None
                rgb_path, alpha_path = "-", "-"
                if rgb_data is not None:
                    rgb_path = str(root / "rgb.bin")
                    Path(rgb_path).write_bytes(rgb_data)
                if alpha_data is not None:
                    alpha_path = str(root / "alpha.bin")
                    Path(alpha_path).write_bytes(alpha_data)
                expected_dir = root / "oracle"
                expected_dir.mkdir()
                options = ["-c", "etc2", "-f", fmt, "-s", speed, "-e", metric]
                extra = ["-ktx"] if extension == "ktx" else []
                expected = subprocess.run([str(ORACLE), str(source), str(expected_dir), *options, *extra], capture_output=True, cwd=expected_dir, timeout=60)
                self.assertEqual(expected.returncode, 0)
                actual = root / ("output." + extension)
                result = subprocess.run([str(CORE), "--encode-planes", "4", "4", rgb_path, alpha_path, str(actual), "etc2", fmt, speed, metric], capture_output=True, cwd=root, env={**os.environ, "PATH": "/nonexistent"}, timeout=60)
                self.assertEqual(result.returncode, 0, result.stdout.decode(errors="replace") + result.stderr.decode(errors="replace"))
                self.assertTrue(actual.exists(), "direct-plane encoder did not produce output")
                self.assertEqual(actual.read_bytes(), (expected_dir / (source.stem + "." + extension)).read_bytes())

    def test_preprocessed_rgb_edge_extension_and_etc1(self):
        for width, height, codec in ((1, 1, "etc2"), (5, 7, "etc2"), (4, 4, "etc1")):
            with self.subTest(width=width, height=height, codec=codec), tempfile.TemporaryDirectory(prefix="etcpack-core-edges-") as name:
                root = Path(name)
                fixture = rgb_fixture(width, height)
                source = root / "edge.ppm"
                source.write_bytes(fixture)
                rgb = fixture.split(b"\n", 3)[3]
                ew, eh = (width + 3) // 4 * 4, (height + 3) // 4 * 4
                plane = root / "rgb.bin"
                plane.write_bytes(b"".join(rgb[3 * (min(y, height - 1) * width + min(x, width - 1)):3 * (min(y, height - 1) * width + min(x, width - 1)) + 3] for y in range(eh) for x in range(ew)))
                expected_dir = root / "oracle"
                expected_dir.mkdir()
                result = subprocess.run([str(ORACLE), str(source), str(expected_dir), "-c", codec, "-f", "RGB"], capture_output=True, cwd=expected_dir, timeout=60)
                self.assertEqual(result.returncode, 0)
                target = root / "output.pkm"
                result = subprocess.run([str(CORE), "--encode-planes", str(width), str(height), str(plane), "-", str(target), codec, "RGB", "fast", "perceptual"], capture_output=True, cwd=root, timeout=60)
                self.assertEqual(result.returncode, 0, result.stderr.decode(errors="replace"))
                self.assertEqual(target.read_bytes(), (expected_dir / "edge.pkm").read_bytes())

    def test_preprocessed_planes_reject_incorrect_lengths_and_options(self):
        # A short plane must fail before the legacy compressor can read past it.
        with tempfile.TemporaryDirectory(prefix="etcpack-core-invalid-") as name:
            root = Path(name)
            plane = root / "rgb.bin"
            target = root / "output.pkm"
            plane.write_bytes(bytes(48))
            base = [str(CORE), "--encode-planes", "4", "4", str(plane), "-", str(target), "etc2", "RGB", "fast", "perceptual"]
            for index, value in ((2, "0"), (3, "65533"), (7, "unknown"), (8, "unknown"), (9, "unknown"), (10, "unknown")):
                with self.subTest(index=index, value=value):
                    argv = base.copy()
                    argv[index] = value
                    result = subprocess.run(argv, capture_output=True, cwd=root, timeout=60)
                    self.assertEqual(result.returncode, 1)
                    self.assertFalse(target.exists())
            for length in (0, 47, 49):
                with self.subTest(length=length):
                    plane.write_bytes(bytes(length))
                    result = subprocess.run(base, capture_output=True, cwd=root, timeout=60)
                    self.assertEqual(result.returncode, 1)
                    self.assertFalse(target.exists())

    def test_rgba1_raw_planes_threshold_alpha_before_compression(self):
        # Raw alpha127/128/240 must be thresholded as legacy readAlpha does;
        # otherwise candidate selection differs even when decoded opacity agrees.
        with tempfile.TemporaryDirectory(prefix="etcpack-core-rgba1-") as name:
            root = Path(name)
            rgba = bytes((17,31,255,0, 90,0,33,127, 12,240,99,128, 255,90,0,255, 73,44,120,240) * 3)
            source = root / "sample.tga"
            header = struct.pack("<BBBHHBHHHHBB", 0,0,2,0,0,0,0,0,5,3,32,0x28)
            source.write_bytes(header + b"".join(bytes((rgba[i+2],rgba[i+1],rgba[i],rgba[i+3])) for i in range(0,len(rgba),4)))
            rgb = bytes(rgba[i+c] for i in range(0,len(rgba),4) for c in range(3))
            alpha = rgba[3::4]
            def pad(data, components):
                return b"".join(data[(min(y,2)*5+min(x,4))*components:(min(y,2)*5+min(x,4)+1)*components] for y in range(4) for x in range(8))
            rgb_path, alpha_path = root / "rgb.bin", root / "alpha.bin"
            rgb_path.write_bytes(pad(rgb,3)); alpha_path.write_bytes(pad(alpha,1))
            for speed in ("fast", "slow"):
                with self.subTest(speed=speed):
                    expected_dir = root / speed
                    expected_dir.mkdir()
                    expected = subprocess.run([str(ORACLE),str(source),str(expected_dir),"-f","RGBA1","-s",speed],capture_output=True,cwd=expected_dir,timeout=60)
                    self.assertEqual(expected.returncode,0)
                    actual = root / (speed + ".pkm")
                    result = subprocess.run([str(CORE),"--encode-planes","5","3",str(rgb_path),str(alpha_path),str(actual),"etc2","RGBA1",speed,"perceptual"],capture_output=True,cwd=root,timeout=60)
                    self.assertEqual(result.returncode,0)
                    self.assertEqual(actual.read_bytes(),(expected_dir / "sample.pkm").read_bytes())

    def test_raw_encoder_reports_completed_block_progress(self):
        # Three real blocks catch rounded or synthetic percentages (must floor).
        with tempfile.TemporaryDirectory(prefix="etcpack-core-progress-") as name:
            root = Path(name)
            source = root / "sample.ppm"
            fixture = rgb_fixture(12,4)
            source.write_bytes(fixture)
            plane = root / "rgb.bin"
            plane.write_bytes(fixture.split(b"\n",3)[3])
            expected_dir = root / "oracle"
            expected_dir.mkdir()
            expected = subprocess.run([str(ORACLE),str(source),str(expected_dir),"-progress"],capture_output=True,cwd=expected_dir,timeout=60)
            self.assertEqual(expected.returncode,0)
            target = root / "output.pkm"
            argv = [str(CORE),"--encode-planes","12","4",str(plane),"-",str(target),"etc2","RGB","fast","perceptual"]
            actual = subprocess.run([*argv,"--progress"],capture_output=True,cwd=root,timeout=60)
            self.assertEqual(actual.returncode,0,actual.stderr.decode(errors="replace"))
            marker = rb"\[malitc-12\]Compression progress: (\d+) %"
            self.assertEqual(re.findall(marker,expected.stdout),[b"33",b"66",b"100"])
            self.assertEqual(re.findall(marker,actual.stdout),[b"33",b"66",b"100"])
            self.assertEqual(target.read_bytes(),(expected_dir/"sample.pkm").read_bytes())
            silent = subprocess.run(argv,capture_output=True,cwd=root,timeout=60)
            self.assertEqual(silent.returncode,0)
            self.assertNotIn(b"[malitc-12]",silent.stdout)

    def test_decoded_planes_match_oracle(self):
        # RGB/RGBA decode cannot discard alpha; signed EAC must retain all 16 bits.
        cases = [(fmt, ext, 4, 4) for fmt, ext in itertools.product(("RGB", "RGBA", "RGBA1", "R", "R_signed", "RG", "RG_signed"), ("pkm", "ktx"))]
        cases.extend(("RGB", ext, 5, 7) for ext in ("pkm", "ktx"))
        for fmt, ext, width, height in cases:
            with self.subTest(format=fmt, extension=ext, width=width, height=height), tempfile.TemporaryDirectory(prefix="etcpack-core-decode-") as name:
                root = Path(name)
                if fmt in ("RGBA", "RGBA1"):
                    source = root / "sample.tga"
                    source.write_bytes(alpha_fixture())
                elif fmt in ("R", "R_signed"):
                    source = root / "sample.pgm"
                    source.write_bytes(channel_fixture(1))
                elif fmt in ("RG", "RG_signed"):
                    source = root / "sample.ppm"
                    source.write_bytes(channel_fixture(2))
                else:
                    source = root / "sample.ppm"
                    source.write_bytes(rgb_fixture(width, height))
                encoded_dir = root / "compressed"
                encoded_dir.mkdir()
                extra = ["-ktx"] if ext == "ktx" else []
                encoded = subprocess.run([str(ORACLE), str(source), str(encoded_dir), "-f", fmt, *extra], capture_output=True, cwd=encoded_dir, timeout=60)
                self.assertEqual(encoded.returncode, 0)
                compressed = encoded_dir / ("sample." + ext)
                rgb_path = "-" if fmt in ("R", "R_signed") else str(root / "rgb.bin")
                alpha_path = str(root / "alpha.bin") if fmt in ("R", "R_signed", "RGBA", "RGBA1") else "-"
                metadata = root / "metadata.json"
                result = subprocess.run([str(CORE), "--decode-planes", str(compressed), rgb_path, alpha_path, str(metadata)], capture_output=True, cwd=root, env={**os.environ, "PATH": "/nonexistent"}, timeout=60)
                self.assertEqual(result.returncode, 0, result.stdout.decode(errors="replace") + result.stderr.decode(errors="replace"))
                self.assertTrue(metadata.is_file(), "direct-plane decoder did not produce metadata")
                details = json.loads(metadata.read_text())
                self.assertEqual((details["width"], details["height"]), (width, height))
                self.assertEqual(details["format"], fmt)
                self.assertEqual(details["signed"], fmt.endswith("_signed"))
                for plane, image_ext, bits, channels in ((rgb_path, "PPM", 16 if fmt.startswith("RG") and fmt not in ("RGB", "RGBA", "RGBA1") else 8, 3), (alpha_path, "PGM", 16 if fmt in ("R", "R_signed") else 8, 1)):
                    if plane == "-":
                        continue
                    decoded_dir = root / image_ext
                    decoded_dir.mkdir()
                    decoded = subprocess.run([str(ORACLE), str(compressed), str(decoded_dir), "-ext", image_ext], capture_output=True, cwd=decoded_dir, timeout=60)
                    self.assertEqual(decoded.returncode, 0, decoded.stdout.decode(errors="replace"))
                    image = (decoded_dir / ("sample." + image_ext.lower())).read_bytes()
                    magic, dimensions, maximum, pixels = image.split(b"\n", 3)
                    self.assertEqual(magic, b"P6" if channels == 3 else b"P5")
                    self.assertEqual(tuple(map(int, dimensions.split())), (width, height))
                    self.assertEqual(int(maximum), (1 << bits) - 1)
                    self.assertEqual(Path(plane).read_bytes(), pixels)

    def test_legacy_srgb_formats_are_not_oracle_cli_formats(self):
        # The 2.74 CLI accepts extra sRGB spellings that 4.0.1 rejects.
        for fmt in ("sRGB", "sRGBA", "sRGBA8", "sRGBA1"):
            with self.subTest(format=fmt), tempfile.TemporaryDirectory(prefix="etcpack-core-srgb-") as name:
                root = Path(name)
                source = root / "alpha.tga"
                source.write_bytes(alpha_fixture())
                oracle_dir = root / "oracle"
                oracle_dir.mkdir()
                actual = root / "output.ktx"
                reference = subprocess.run([str(ORACLE), str(source), str(oracle_dir), "-f", fmt], capture_output=True, cwd=oracle_dir, timeout=60)
                result = subprocess.run([str(CORE), str(source), str(actual), "-f", fmt], capture_output=True, cwd=root, timeout=60)
                self.assertEqual(reference.returncode, 1)
                self.assertFalse(any(oracle_dir.glob("*.pkm")))
                self.assertEqual(result.returncode, 0)
                self.assertTrue(actual.is_file())


if __name__ == "__main__":
    unittest.main()
