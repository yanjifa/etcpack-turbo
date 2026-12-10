# Compatibility

The public command accepts the ETCPACK v4.0.1 CLI:

| Option | Supported behavior |
| --- | --- |
| `input output_directory` | Encode images or decode PKM/KTX; compatible filenames and mip chains |
| `-c etc1\|etc2` | ETC1 and ETC2 (`etc` is an ETC1 alias) |
| `-f R\|R_signed\|RG\|RG_signed\|RGB\|RGBA1\|RGBA8\|RGBA` | EAC, signed EAC, RGB, punchthrough and 8-bit alpha; RGBA8 aliases RGBA |
| `-s fast\|medium\|slow` | Original dispatch behavior; help retains the original fast/slow text |
| `-e perceptual\|nonperceptual` | Original error metrics and tie ordering |
| `-aa`, `-as`, `-ar` | ETC1 alpha atlas, separate compressed alpha, or raw alpha |
| `-mipmaps`, `-ktx` | Compatible mip dimensions/filtering; PKM files or KTX container |
| `-ext PPM\|PGM\|JPG\|JPEG\|PNG\|GIF\|BMP\|TIF\|TIFF\|PSD\|TGA\|RAW\|PCT\|SGI\|XPM` | Decode output format, subject to ImageMagick delegates |
| `-p` | PSNR/RMSE comparison; second argument is an image filename |
| `-v`, `-quiet`, `-progress` | Verbose diagnostics, quiet output and ordered progress |
| `-version`, `-help`, `-h` | Compatible version/help/alias behavior |

Option values are case sensitive, with the original validation and last-option
rules. The public CLI rejects `sRGB`, `sRGBA`, `sRGBA8` and `sRGBA1` spellings
as the original v4.0.1 does. The developer raw-plane helper exposes additional
sRGB formats for invariant tests; that helper is not the drop-in CLI.

## Identity and test coverage

Compressed PKM/KTX files are byte-identical to the original ETCPACK v4.0.1
binary for all tested cases. This includes complete headers, padding, alpha
outputs and mipmap payloads. Optimizations preserve candidate arithmetic,
admission thresholds, encounter-order ties and packing; there is no quality
setting silently reduced for speed. See [architecture](ARCHITECTURE.md) for
routine-specific limits, especially planar and individual search.

Default CTest needs no original binary or external images. `fixtures.py`
generates original deterministic synthetic images in temporary directories.
`golden.json` stores SHA-256 plus size for compressed files and binary decoded
planes, decoded RGBA16 signatures for metadata-bearing image formats, and exact
stable stdout or metrics where applicable. Only elapsed time is normalized;
help comparison permits the documented native backend appendix. The corpus
covers the format/speed/metric matrix, 16-bit channels, alpha modes, mipmaps,
odd dimensions, decode extensions, PSNR, console flags, aliases and error codes.
Noise, gradient and repeated-block images exercise exhaustive search and dedup.

The maintainer can regenerate expectations with the original binary:

```sh
ETCPACK_ORACLE=/path/to/original/etcpack python3 tools/make_golden.py
```

The script verifies the reference SHA-256 before writing data. Reconfigure with
`ETCPACK_ORACLE` set to register additional live differential tests. Set
`ETCPACK_SAMPLE_DIR` to register optional tests over your images. Metal device
tests require `-DETCPACK_TEST_METAL=ON`; absence of a device is reported as a
skip. Unit drivers retain scalar/NEON comparisons, eager/lazy comparisons,
thread/dedup invariance, process-budget/cache recovery and arm64 runtime checks.
All test writes go into the build directory or temporary directories.

## Limits and intentional differences

Finite testing supports identity for tested inputs; it does not prove identity
for every image, ImageMagick version, compiler or GPU driver. Lossless compressed
identity does not mean ETC compression itself is lossless. PNG/TIFF and other
decoded containers may include different timestamps or metadata, so those tests
compare decoded pixels. ImageMagick's color conversion, quantization, format
support and installed delegates affect both input and decoded output behavior.
Use matching ImageMagick versions when checking strict cross-machine identity.

Malformed/truncated files and missing option values produce errors instead of
reproducing crashes. Invalid-input diagnostic wording may differ. Shell-sensitive
filenames are passed as separate arguments and scratch files are isolated per
invocation. Timing values naturally differ. `-help` adds a native backend
appendix; opt-in statistics go to stderr. Unreachable standalone search calls
with uninitialized upstream state have no deterministic output guarantee.

ImageMagick is an external runtime dependency, accessed through `magick` when
available, otherwise the legacy `convert`/`composite` commands. Direct binary
PPM loading, raw-plane encoding/decoding and PKM/KTX assembly do not invoke a
reference executable. This project does not bundle ImageMagick or implement
a replacement color-management/delegate stack.
