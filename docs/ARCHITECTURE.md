# Architecture

The public CLI implements the ETCPACK v4.0.1 argument, image, container, mipmap,
decode, metric and diagnostic behavior. It links the encoder in process;
`etcpack-core` is a raw-plane test interface. Neither invokes the original
ETCPACK executable. ImageMagick supplies image conversion and alpha extraction;
the project handles its own area-filtered mipmaps, edge padding and PKM/KTX
assembly. Levels and alpha planes are processed sequentially within one image.

CMake obtains five hash-pinned Ericsson files, verifies them, and runs the
`tools/adapt_*.py` adapters on copies in the build directory. Adapters fail if
expected source anchors change. Portability changes make signed arithmetic and
bit operations explicit. Release builds target arm64 Apple M1 instructions,
macOS 13, and LTO, with `-fno-fast-math -ffp-contract=off` for search code.

## Scheduling, ownership and deduplication

An image coordinator owns immutable configuration and padded input planes.
`BlockQueue` copies compact 4×4 inputs, atomically hands out disjoint jobs, and
owns the result slots. CPU workers claim single jobs so expensive searches
balance across performance and efficiency cores. GPU consumers claim bounded
batches from the same queue. All consumers join before ordered serialization.
Progress counts only the completed prefix whose required color/alpha jobs exist.

Deduplication is image scoped. Separate RGB, alpha8 and alpha16 keys allow
independent reuse; RGBA1 combines color with thresholded alpha. Keys contain
actual padded bytes, including 16-bit channels and alpha edge behavior. Hash
collisions require full input equality. The image configuration cannot change
while these keys are live. An order map expands shared results back into the
original block and plane sequence. Disabling dedup changes work, not bytes.

The native image API serializes coordinators because the upstream configuration
is global. Lookup tables and alpha state are initialized before workers start
and remain read only until they join. Scratch and pixel state are local to each
worker; H/T and differential buffers use thread-local storage. LBG randomness
uses thread-local Darwin-compatible `rand_r` state, retaining every seed reset
to 10000. Completion, errors and progress are synchronized, including cleanup
after worker or thread-creation errors. No block shares mutable RNG state.

## Exact CPU search

Lazy H/T tables compute full RGB rows on first use. Per-block generation tags
prevent reuse across different inputs; allocations persist within a worker.
NEON integer precalculation, score minima/sums, subblock search and EAC alpha
retain the original weights, clipping, admissibility and strict-improvement
ties. Alpha preserves the original asymmetric early stop on clipped palettes.
Preserved scalar functions support direct differential tests.

ETC1/ETC2 differential search reuses four 32³ half-error arrays. Exact R/RG
bounds avoid unnecessary full-color work. Admitted first colors are recorded in
ascending order. Up to 256 admitted colors use the original clipped second-color
neighborhood; larger lists use separable neighborhood minima carrying the
original color index. Both preserve orientation and encounter-order ties.
Individual-mode half minima, sentinels and RG-bucket threshold updates remain
in their original order. Scalar, eager-table and allocation controls permit
independent comparisons without changing the intended result.

## Multiple processes and persistent results

Cooperating invocations use kernel file-lock leases. Every process keeps a
primary worker. Extra workers are bounded by the requested count, live process
share and shared CPU budget; leases cover at most a one-millisecond burst or
the current block. Participant files are locked before publication. Stale
unlocked files are removed; process death releases locks without PID guesses.
Shares refresh during encoding and pools can grow as peers finish. This is
best-effort sustained coordination, not an instantaneous limit on all OS work.
Unusable coordination storage falls back to one CPU worker. A separate lease
bounds GPU submissions; contention permits CPU progress even in `metal` mode.

The persistent result cache is off unless `ETCPACK_CACHE_DIR` is set. Its
105-byte canonical key contains a version namespace, codec/format/speed/metric,
signed/alpha configuration, block kind and all 64 input bytes. Backend choice
is excluded because CPU and GPU promise the same result. A SHA-256 filename is
only an index: each 145-byte record must match the entire key, exact length and
key/value integrity digest. Corruption and collisions become misses. Writers
publish complete records by same-directory temporary file and atomic rename.
Cache failure cannot prevent encoding. There is no eviction; remove an inactive
cache when needed. A cache namespace change is required if encoding semantics
or the record format change.

## Metal and exactness boundaries

CPU is the default and creates no Metal device or archive. Explicit `auto`
samples up to 32 unique RGB first guesses and uses GPU search only above its
residual cutoff and with enough pending work. Explicit `metal` bypasses that
sample gate. Eligible slow/medium ETC1 RGB and ETC2 RGB/RGBA searches use Metal
H, T, differential, individual and planar kernels; fast, alpha/EAC and
punchthrough remain on CPU. Automatic mode restarts affected work on CPU after
GPU failure. Eligible explicit requests report device errors.

CPU code retains floating-point first guesses, RNG, mode priority, final
modifier and selector ties, and packing. GPU requests capture integer thresholds
and preparation state. CPU replay checks the entire request before consuming
its result. Explicit encounter indices break ties independently of GPU execution
order. Metrics use integer weights (1,1,1) or (299,587,114); the maximum weighted
16-pixel total is 1,040,400,000, within uint32. Interpolation fits int32.

H/T strict improvement admits a lexicographic `(error, encounter index)`
reduction below the captured bound, retaining the CPU first-guess fallback.
The other routines require more than an unconstrained mathematical minimum:

- Nonperceptual differential has separate total-admission and mode-result
  thresholds. It can improve its first guess while returning an error above
  the incoming total threshold. Original quadrant gates and sentinels matter.
- Individual retains four half minima and tightens its total bound after an
  entire RG bucket, not after each blue candidate. Equal orientation sums
  select left/right. Independent unconstrained half minima are insufficient.
- Planar uses fixed channel bounds, an OH admission test with `<=`, and original
  partial-score returns at two leaf checkpoints. A partial error can win even
  when its full error is larger. GPU reduction uses those same returned scores,
  with no decreasing shared bound, and retains perceptual early black returns.
  Impossible standalone thresholds can leave upstream endpoints uninitialized;
  missing GPU indices fall back to scalar behavior. Such undefined standalone
  cases do not establish a deterministic byte contract.

Metal binary archives default to a private, current-user cache directory, then
`TMPDIR`, then no archive. A stable lock covers validation, loading, pipeline
population, serialization and object lifetime. Identity includes shader source,
OS, device and archive digest. Missing/corrupt/incompatible records are misses;
validated warm hits remain read only. Lock timeout skips the archive, without
disabling Metal. Never delete its lock while encoders run.

These contracts explain the exactness design. Finite golden, scalar/NEON,
CPU/GPU, concurrency and complete-file tests supply evidence for tested cases;
they cannot prove every possible image, threshold, toolchain or GPU driver.
