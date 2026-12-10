# Benchmarks

Headline measurements on an Apple M5, Release/LTO, default CPU backend, against
the original ETCPACK v4.0.1 binary. The original is x86_64 and runs under Rosetta
on Apple Silicon; the replacement is native arm64. These are supplied project
measurements, not results newly collected by cloning this export. Commands use
slow search and include command startup and image conversion.

| Input / mode | Original (s) | etcpack-turbo CPU (s) | Speedup |
| --- | ---: | ---: | ---: |
| 1947×1019 RGBA UI atlas, ETC1 `-aa` | 7.99 | 0.36 | 22.2× |
| Same atlas, ETC2 RGBA | 9.80 | 0.28 | 35.0× |
| RGBA icon, ETC1 `-aa` | 1.60 | 0.10 | 16.0× |
| Same icon, ETC2 RGBA | 2.16 | 0.12 | 18.0× |
| 2640×1599 JPEG background, ETC1 | 62.7 | 4.8 | 13.1× |
| Same JPEG, ETC2 RGB | 386.6 | 12.3 | 31.4× |

A production-like batch of **40 textures, 10 concurrent texture jobs**, encoding
both ETC1 and ETC2, went from **1090 s to approximately 116 s** (about 9.4×).
The full pipeline including astcenc and cwebp took about **124 s**. Opting into
GPU `auto` improved that full pipeline by only about **3%**. Metal can help noisy
inputs and regress coherent images substantially; CPU remains the default.
Other codecs are external tools and are not bundled or run by this project.

Input mix, ImageMagick version/delegates, process concurrency, caches, thermals,
OS and GPU affect timings. These figures are illustrative observations, not
performance guarantees or a claim that every workload benefits equally.
Compared compressed outputs were byte-identical to the original.

## Reproduce with your images

Build Release, then point the generic harness at any directory of images:

```sh
python3 tools/bench.py ./images --repeats 3
python3 tools/bench.py ./images --concurrency 10 --repeats 1
python3 tools/bench.py ./images --reference /path/to/original/etcpack --repeats 3
python3 tools/bench.py ./images --codec etc2 --backend auto --repeats 3
python3 tools/bench.py ./images --codec etc2 --flags="-c etc2 -f RGB -s slow"
```

`--candidate` defaults to `build/bin/etcpack`. `--reference` also accepts the
`ETCPACK_ORACLE` default. Without a reference it measures the candidate alone.
Each texture holds one concurrency slot and runs its codec commands sequentially.
PNG and other non-JPEG inputs use ETC1 `-aa` / ETC2 RGBA; JPEG uses ETC1 RGB /
ETC2 RGB. Override this assumption with `--flags` and a single `--codec`.

Every invocation creates a new directory below `build/bench` (override with
`--output`). Reports include fresh whole-batch wall time, per-command timings,
median command time, output hashes/sizes, and complete reference equality when
requested. Logs and temporary planes stay there. Timings are never reused.
Whole-batch speedup compares elapsed wall time, not summed concurrent jobs.
Persistent result caching is disabled by the harness. Set the same thread and
coordination controls for comparable runs; avoid competing benchmarks/builds.
The original binary requires Rosetta on Apple Silicon; default project tests
and the native command do not require it.
