[简体中文](README.zh-CN.md) · English

# etcpack-turbo

A native Apple Silicon, command-line compatible replacement for **ETCPACK
v4.0.1**, compressing ETC1/ETC2 textures much faster while preserving the original
output bytes. Verified against the original ETCPACK v4.0.1 binary for all tested
modes. The default backend is CPU; exact Metal GPU search is optional.

Speed comes from block-parallel scheduling, exact identical-block deduplication,
lazy H/T tables, integer NEON search/precalculation/EAC alpha, optimized ETC1
differential search, an in-process pipeline, LTO and multi-process CPU budgeting.
These optimizations preserve quality, candidate selection and tie ordering.
Finite test coverage is evidence, not a proof for every possible input.

## Results

Headline Apple M5 measurements, slow search, default CPU backend. The original
v4.0.1 executable is x86_64 and runs under Rosetta on Apple Silicon.

| Input / mode | Original | Native CPU |
| --- | ---: | ---: |
| 1947×1019 RGBA UI atlas, ETC1 `-aa` | 7.99 s | 0.36 s |
| Same atlas, ETC2 RGBA | 9.80 s | 0.28 s |
| RGBA icon, ETC1 `-aa` | 1.60 s | 0.10 s |
| Same icon, ETC2 RGBA | 2.16 s | 0.12 s |
| 2640×1599 JPEG background, ETC1 | 62.7 s | 4.8 s |
| Same JPEG, ETC2 RGB | 386.6 s | 12.3 s |

40 textures, ETC1+ETC2, 10 concurrent jobs: **1090 s → ~116 s**. Full pipeline
including external astcenc/cwebp: **~124 s**. GPU `auto` added only **~3%** in
that pipeline. Results vary by workload and machine. See
[benchmarks and reproduction](docs/BENCHMARKS.md).

## Download

Prebuilt arm64 packages (macOS 13+) are on the
[Releases page](https://github.com/yanjifa/etcpack-turbo/releases):

- **Nightly** — rebuilt and tested automatically on every push to `main`:
  [etcpack-turbo-macos-arm64.tar.gz](https://github.com/yanjifa/etcpack-turbo/releases/download/nightly/etcpack-turbo-macos-arm64.tar.gz)
- **Versioned releases** — published when a `v*` tag is pushed.

Extract the archive and use `bin/etcpack`; ImageMagick must still be on `PATH`
for PNG/JPEG input. Check the download with `shasum -a 256 -c SHA256SUMS`.
Packages include Ericsson ETCPACK code under Ericsson's license (see
`licenses/`). Maintainers publish a version with
`git tag v0.1.0 && git push origin v0.1.0`.

The binaries are not notarized by Apple. If you downloaded the archive with a
browser, macOS may refuse to run `etcpack` ("cannot be verified" / "unidentified
developer"). After checking `SHA256SUMS`, remove the download quarantine flag:

```sh
xattr -dr com.apple.quarantine etcpack-turbo-macos-arm64
```

Downloads made with `curl` or `gh release download` are not quarantined.

## Requirements

- macOS 13+ on Apple Silicon (arm64); native execution needs no Rosetta.
- Xcode Command Line Tools (`xcode-select --install`).
- CMake ≥ 3.20 and Python 3 (build adapters and tests).
- ImageMagick on `PATH`: `magick`, or ImageMagick 6 `convert` and `composite`,
  for PNG/JPEG and other image I/O. It is not bundled.
- Network access on the first configure, or a verified offline ETCPACK checkout.

With Homebrew installed, `brew install cmake python imagemagick` supplies the
public build/runtime tools. Metal uses the system frameworks; a separate offline
Metal compiler is optional. Without it the backend compiles embedded shader
source at runtime.

## Build, test and install

From your cloned repository:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/bin/etcpack -version
cmake --install build --prefix "$PWD/install"
```

Default tests require neither the original executable nor private images. They
use generated synthetic fixtures and compact original-binary golden data,
plus scalar/NEON, threading/dedup, runtime and process-budget/cache tests.

CMake fetches only `source/etcpack.cxx`, `source/etcdec.cxx`, `source/image.cxx`,
`source/image.h` and `licence.txt` from public
[Ericsson/ETCPACK](https://github.com/Ericsson/ETCPACK/tree/14a64d9d19318fb9f81ce339b7103ffa0f1781d7),
pinned at `14a64d9d19318fb9f81ce339b7103ffa0f1781d7`, verifying each SHA-256
against [our provenance manifest](core/vendor/ericsson/provenance.json).
Downloads and generated adaptations stay in the build directory. Verified
cached downloads are reused. Hash mismatches are errors.

For an offline checkout with the same pinned bytes:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DETCPACK_ERICSSON_SOURCE_DIR=/path/to/ETCPACK
```

That directory must contain `source/` and `licence.txt`. It is read only and
verified with the same hashes. No Ericsson source files are committed here.
**The build directory contains Ericsson code, and binaries built or packaged
from this project include it under Ericsson's own SLA.** See [NOTICE](NOTICE).

Optional original-binary and user-image tests are registered when configuring
with the corresponding environment variables:

```sh
ETCPACK_ORACLE=/path/to/original/etcpack cmake -S . -B build
ETCPACK_ORACLE=/path/to/original/etcpack ctest --test-dir build --output-on-failure
ETCPACK_SAMPLE_DIR=/path/to/images cmake -S . -B build
ETCPACK_SAMPLE_DIR=/path/to/images ctest --test-dir build --output-on-failure
```

The original x86_64 binary requires Rosetta for these optional comparisons.
Maintain goldens with `ETCPACK_ORACLE=/path/to/original/etcpack python3 tools/make_golden.py`.

Metal tests are opt-in and need a Metal device:

```sh
cmake -S . -B build -DETCPACK_TEST_METAL=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Unavailable devices produce skips. `-DETCPACK_ENABLE_METAL=OFF` omits the backend;
`-DBUILD_TESTING=OFF` disables CTest registration. Package an arm64 build with
`python3 tools/package.py --build build --output dist`; this includes both
project notices and the verified Ericsson SLA, without invoking Git.

## Usage and drop-in replacement

Use the same arguments as ETCPACK 4.0.1:

```sh
./build/bin/etcpack image.png output -c etc1 -s slow -aa
./build/bin/etcpack image.png output -c etc2 -f RGBA -s slow
./build/bin/etcpack image.png output -f RG_signed -mipmaps -ktx
./build/bin/etcpack output/image.ktx decoded -ext PNG
./build/bin/etcpack original.ppm decoded.ppm -p
./build/bin/etcpack -help
```

Point your build pipeline's ETCPACK executable setting at `install/bin/etcpack`,
or prepend its directory to `PATH`. Keep ImageMagick available to those jobs.
Compare your representative inputs before switching a production pipeline.
The `etcpack-core` raw-plane helper is for development; the public drop-in
command is `etcpack`.

Output identity covers tested complete compressed files, including mipmaps and
alpha modes. Malformed inputs fail safely; diagnostic wording for invalid
inputs can differ, and help adds native controls. Decoded container metadata
can differ while pixels match. Public CLI sRGB spellings are rejected as in
v4.0.1. ImageMagick versions/delegates affect conversion. See
[compatibility](docs/COMPATIBILITY.md) and [architecture](docs/ARCHITECTURE.md).

## Environment controls

Use a fresh process after changing controls. Boolean optimization controls use
`0` to disable, `1` to enable. Defaults below are implemented in the code.

| Variable | Default | Effect |
| --- | --- | --- |
| `ETCPACK_BACKEND` | `cpu` | `cpu`, `auto` (hybrid with CPU fallback), or `metal` (explicit eligible GPU search); unset/empty stays CPU with no Metal initialization |
| `ETCPACK_THREADS` | logical CPU count | Worker request, 1…logical CPUs; capped by unique jobs and process budget |
| `ETCPACK_DEDUP` | `1` | Exact image-scoped block reuse |
| `ETCPACK_STATS` / `ETCPACK_CPU_STATS` | `0` | Search/system or CPU queue statistics on stderr |
| `ETCPACK_COORDINATE` | `1` | Cooperating-process CPU/GPU leases |
| `ETCPACK_CPU_BUDGET` | logical CPU count | Positive shared budget, capped at host count |
| `ETCPACK_COORDINATION_DIR` | `/tmp/etcpack-<uid>-coord-v1` | Common participant/lease directory; processes must agree |
| `ETCPACK_LEASE_BATCH` / `ETCPACK_FAIR_REMAINDER` | `1` | Bounded lease reuse / allow remainder CPU slots |
| `ETCPACK_CACHE_DIR` | unset (off) | Optional exact persistent block cache; no automatic eviction |
| `ETCPACK_GPU_BATCH` | auto ETC2: 256; otherwise 1024 | GPU queue claim limit, 1…16384 |
| `ETCPACK_GPU_MIN_MSE` | ETC1: 64; ETC2: 256 | `auto` sample cutoff, 0…65025; 0 disables sample gating |
| `ETCPACK_METAL_ARCHIVE` | private user cache, then `TMPDIR` | Archive path override; empty disables archives; warm hits remain read only |
| `ETCPACK_DISABLE_GPU` | `0` | Disable device use (fallback/error testing) |
| `ETCPACK_GPU_TILES` / `ETCPACK_GPU_DIFF_PRUNE` | `1` | Exact tiled H/T / differential pruning; 0 selects reference paths |
| `ETCPACK_LAZY_TABLES`, `ETCPACK_NEON_PRECALC`, `ETCPACK_NEON_SEARCH`, `ETCPACK_NEON_ALPHA`, `ETCPACK_NEON_SUBBLOCKS` | `1` | Exact lazy/NEON CPU paths; 0 enables comparison paths |
| `ETCPACK_REUSE_DIFF`, `ETCPACK_DIFF_WINDOW`, `ETCPACK_DIFF_SPARSE` | `1` | Scratch reuse and exact neighborhood/sparse differential search |
| `ETCPACK_SEARCH_PROFILE` / `ETCPACK_DIFF_STATS` | `0` | Detailed profiling / differential counters; can perturb timings |

Default Metal archives live in `~/Library/Caches/etcpack-turbo/` (mode 0700).
Archive/coordination files must not be removed while encoders use them.
`auto`/`metal` accelerate eligible slow/medium ETC1 RGB and ETC2 RGB/RGBA integer
search. Fast, EAC alpha and punchthrough work stays on CPU. GPU speed depends
on the input; exactness does not imply a speedup.

## License and acknowledgements

Our code: **Apache License 2.0**, Copyright 2026 The etcpack-turbo Authors.
See [LICENSE](LICENSE) and [NOTICE](NOTICE). Ericsson ETCPACK is fetched under
Ericsson's own Software License Agreement and is **not covered by Apache-2.0**.
Its SLA restricts source redistribution; do not publish generated build sources
as if they were Apache-licensed. Binary packages include Ericsson code and its
SLA. ImageMagick is a separately licensed runtime dependency, not bundled.

Thanks to Ericsson for ETCPACK and its texture compression implementation.
