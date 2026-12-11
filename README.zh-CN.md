[English](README.md) · 简体中文

# etcpack-turbo

面向 Apple Silicon 的原生 **ETCPACK v4.0.1 命令行兼容替代工具**，用于 ETC1/ETC2
纹理压缩。它大幅提高速度，同时保留原版输出字节；所有已测试模式均已与原版
ETCPACK v4.0.1 二进制验证一致。默认使用 CPU，可选启用精确的 Metal GPU 搜索。

加速来自块级并行调度、相同块精确去重、惰性 H/T 表、整数 NEON 搜索/预计算/EAC
alpha、优化的 ETC1 差分搜索、进程内流水线、LTO 和多进程 CPU 预算协调。
优化保留质量、候选选择和同分处理顺序。有限测试是兼容性证据，不能证明所有输入。

## 性能

以下为 Apple M5、slow 搜索、默认 CPU 后端的项目测量结果。原版 v4.0.1 是 x86_64
程序，在 Apple Silicon 上通过 Rosetta 运行。

| 输入 / 模式 | 原版 | 原生 CPU |
| --- | ---: | ---: |
| 1947×1019 RGBA UI 图集，ETC1 `-aa` | 7.99 s | 0.36 s |
| 同一图集，ETC2 RGBA | 9.80 s | 0.28 s |
| RGBA 图标，ETC1 `-aa` | 1.60 s | 0.10 s |
| 同一图标，ETC2 RGBA | 2.16 s | 0.12 s |
| 2640×1599 JPEG 背景，ETC1 | 62.7 s | 4.8 s |
| 同一 JPEG，ETC2 RGB | 386.6 s | 12.3 s |

40 张纹理、ETC1+ETC2、10 个并发任务：**1090 s → 约 116 s**。
包括外部 astcenc/cwebp 的完整流水线约 **124 s**，GPU `auto` 在该流水线中仅增加
约 **3%** 的收益。速度因输入和机器而异。参见[性能与复现](docs/BENCHMARKS.md)。

## 下载

预编译的 arm64 安装包（macOS 13+）在 [Releases 页面](https://github.com/yanjifa/etcpack-turbo/releases)：

- **Nightly**：每次推送到 `main` 都会自动构建、测试并更新：
  [etcpack-turbo-macos-arm64.tar.gz](https://github.com/yanjifa/etcpack-turbo/releases/download/nightly/etcpack-turbo-macos-arm64.tar.gz)
- **正式版本**：推送 `v*` 标签时自动发布。

解压后直接使用 `bin/etcpack`；读取 PNG/JPEG 仍需 `PATH` 中有 ImageMagick。可用
`shasum -a 256 -c SHA256SUMS` 校验下载文件。安装包包含 Ericsson ETCPACK 代码，适用
Ericsson 的许可协议（见包内 `licenses/`）。维护者发布版本：
`git tag v0.1.0 && git push origin v0.1.0`。

二进制没有经过 Apple 公证。用浏览器下载时，macOS 可能拒绝运行 `etcpack`（提示"无法验证
开发者"）。校验 `SHA256SUMS` 无误后，解除下载隔离标记即可：

```sh
xattr -dr com.apple.quarantine etcpack-turbo-macos-arm64
```

用 `curl` 或 `gh release download` 下载的文件不会被标记，无需此步骤。

## 依赖

- macOS 13+，Apple Silicon（arm64）；原生程序无需 Rosetta。
- Xcode Command Line Tools（`xcode-select --install`）。
- CMake ≥ 3.20 和 Python 3（用于构建适配脚本及测试）。
- `PATH` 上的 ImageMagick：`magick`，或 ImageMagick 6 的 `convert`、`composite`，
  用于 PNG/JPEG 等图像读写。本项目不捆绑 ImageMagick。
- 首次配置需要网络，或提供经过验证的离线 ETCPACK 检出目录。

安装 Homebrew 后可运行 `brew install cmake python imagemagick` 获取公开工具。
Metal 使用系统框架，离线 Metal 编译器是可选项；没有它时在运行时编译内嵌着色器源码。

## 构建、测试与安装

在克隆的仓库中执行：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/bin/etcpack -version
cmake --install build --prefix "$PWD/install"
```

默认测试不需要原版可执行文件或私有图片，使用脚本生成的合成图片、紧凑的原版黄金
结果，以及标量/NEON、线程/去重、原生运行、多进程预算和缓存测试。

CMake 仅从公开的
[Ericsson/ETCPACK](https://github.com/Ericsson/ETCPACK/tree/14a64d9d19318fb9f81ce339b7103ffa0f1781d7)
获取 `source/etcpack.cxx`、`source/etcdec.cxx`、`source/image.cxx`、`source/image.h`
和 `licence.txt`，固定提交为 `14a64d9d19318fb9f81ce339b7103ffa0f1781d7`。
每个文件均按[来源清单](core/vendor/ericsson/provenance.json)验证 SHA-256。
下载与生成的适配文件只写入构建目录，已验证的下载会被复用；哈希不符时配置失败。

离线构建使用具有同样固定字节的检出目录：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DETCPACK_ERICSSON_SOURCE_DIR=/path/to/ETCPACK
```

该目录必须包含 `source/` 和 `licence.txt`，只读访问并执行同样的哈希验证。
本仓库不提交 Ericsson 源文件。**构建目录包含 Ericsson 代码，构建或打包的二进制
也包含该代码，适用 Ericsson 自己的 SLA。** 参见 [NOTICE](NOTICE)。

可选原版对比和自有图片测试，在配置时设置对应环境变量后注册：

```sh
ETCPACK_ORACLE=/path/to/original/etcpack cmake -S . -B build
ETCPACK_ORACLE=/path/to/original/etcpack ctest --test-dir build --output-on-failure
ETCPACK_SAMPLE_DIR=/path/to/images cmake -S . -B build
ETCPACK_SAMPLE_DIR=/path/to/images ctest --test-dir build --output-on-failure
```

这些可选对比运行原版 x86_64 程序，需要 Rosetta。维护者可通过
`ETCPACK_ORACLE=/path/to/original/etcpack python3 tools/make_golden.py` 重新生成黄金结果。

Metal 测试需要主动开启并具备 Metal 设备：

```sh
cmake -S . -B build -DETCPACK_TEST_METAL=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
```

设备不可用时报告跳过。`-DETCPACK_ENABLE_METAL=OFF` 可完全关闭 Metal 后端；
`-DBUILD_TESTING=OFF` 关闭 CTest 注册。使用
`python3 tools/package.py --build build --output dist` 打包 arm64 程序，包含本项目
许可声明和经验证的 Ericsson SLA，整个打包过程无需 Git。

## 用法与替换

沿用 ETCPACK 4.0.1 的参数：

```sh
./build/bin/etcpack image.png output -c etc1 -s slow -aa
./build/bin/etcpack image.png output -c etc2 -f RGBA -s slow
./build/bin/etcpack image.png output -f RG_signed -mipmaps -ktx
./build/bin/etcpack output/image.ktx decoded -ext PNG
./build/bin/etcpack original.ppm decoded.ppm -p
./build/bin/etcpack -help
```

将流水线的 ETCPACK 路径设为 `install/bin/etcpack`，或将其目录放到 `PATH` 前部，
并确保这些任务可调用 ImageMagick。切换生产流水线前，先验证有代表性的自有输入。
`etcpack-core` 原始平面辅助程序用于开发；公开的兼容替代命令是 `etcpack`。

输出一致性涵盖已测试的完整压缩文件，包括 mipmap 和 alpha 模式。无效输入安全报错，
诊断文字可能不同；帮助附加原生后端选项。解码图像可能像素相同而容器元数据不同。
公开 CLI 与 v4.0.1 一样拒绝 sRGB 格式拼写；ImageMagick 版本及 delegate 会影响转换。
参见[兼容性](docs/COMPATIBILITY.md)和[架构](docs/ARCHITECTURE.md)。

## 环境变量

修改变量后启动新进程。布尔优化开关使用 `0` 关闭、`1` 开启；以下默认值已按代码核对。

| 变量 | 默认值 | 含义 |
| --- | --- | --- |
| `ETCPACK_BACKEND` | `cpu` | `cpu`、`auto`（混合调度并可回退 CPU）、`metal`（显式请求适用的 GPU 搜索）；未设或空值保持 CPU，不初始化 Metal |
| `ETCPACK_THREADS` | 逻辑 CPU 数 | 请求工作线程数，1…逻辑 CPU 数；受唯一任务数与进程预算约束 |
| `ETCPACK_DEDUP` | `1` | 图像范围的精确块去重 |
| `ETCPACK_STATS` / `ETCPACK_CPU_STATS` | `0` | 向 stderr 输出搜索/系统或 CPU 队列统计 |
| `ETCPACK_COORDINATE` | `1` | 多进程 CPU/GPU 租约协调 |
| `ETCPACK_CPU_BUDGET` | 逻辑 CPU 数 | 共享正整数预算，不超过本机 CPU 数 |
| `ETCPACK_COORDINATION_DIR` | `/tmp/etcpack-<uid>-coord-v1` | 共同参与者/租约目录；协作进程必须一致 |
| `ETCPACK_LEASE_BATCH` / `ETCPACK_FAIR_REMAINDER` | `1` | 有限批次复用租约 / 允许使用余下 CPU 名额 |
| `ETCPACK_CACHE_DIR` | 未设（关闭） | 可选精确持久化块缓存；不自动淘汰 |
| `ETCPACK_GPU_BATCH` | auto ETC2：256；其他：1024 | GPU 队列批量领取上限，1…16384 |
| `ETCPACK_GPU_MIN_MSE` | ETC1：64；ETC2：256 | `auto` 采样门槛，0…65025；0 关闭采样门控 |
| `ETCPACK_METAL_ARCHIVE` | 私有用户缓存，其次 `TMPDIR` | 覆盖归档路径；空值禁用；热命中只读 |
| `ETCPACK_DISABLE_GPU` | `0` | 禁用设备，用于回退/错误测试 |
| `ETCPACK_GPU_TILES` / `ETCPACK_GPU_DIFF_PRUNE` | `1` | 精确分块 H/T / 差分剪枝；0 使用参考路径 |
| `ETCPACK_LAZY_TABLES`, `ETCPACK_NEON_PRECALC`, `ETCPACK_NEON_SEARCH`, `ETCPACK_NEON_ALPHA`, `ETCPACK_NEON_SUBBLOCKS` | `1` | 精确惰性/NEON CPU 路径；0 使用对比路径 |
| `ETCPACK_REUSE_DIFF`, `ETCPACK_DIFF_WINDOW`, `ETCPACK_DIFF_SPARSE` | `1` | 临时空间复用与精确窗口/稀疏差分搜索 |
| `ETCPACK_SEARCH_PROFILE` / `ETCPACK_DIFF_STATS` | `0` | 详细性能分析 / 差分计数，可能影响耗时 |

Metal 默认归档位于 `~/Library/Caches/etcpack-turbo/`（权限 0700）。编码器运行时不要删除
其归档锁或协调文件。`auto`/`metal` 加速适用的 slow/medium ETC1 RGB、ETC2 RGB/RGBA
整数搜索；fast、EAC alpha 和 punchthrough 仍使用 CPU。GPU 速度依赖输入；精确性不代表
必然更快。

## 许可与致谢

本项目自有代码采用 **Apache License 2.0**，Copyright 2026 The etcpack-turbo Authors。
参见 [LICENSE](LICENSE) 和 [NOTICE](NOTICE)。Ericsson ETCPACK 按 Ericsson 自己的
Software License Agreement 获取，**不属于 Apache-2.0 授权范围**。其 SLA 限制源码
再分发，请勿将构建生成的源码当作 Apache 许可代码发布。二进制包包含 Ericsson 代码
及其 SLA。ImageMagick 是采用独立许可的运行时依赖，本项目不捆绑它。

感谢 Ericsson 提供 ETCPACK 及其纹理压缩实现。
