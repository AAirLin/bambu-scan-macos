# bambu-scan-macos · M5 Lab

在 Apple Silicon 上运行 Windows 版 Bambu Scan 的实验性移植。Swift 启动器管理独立的 Wine 环境；x86_64 兼容层把计算请求发给 arm64 Metal 引擎。这里维护的是移植层、构建脚本和测试，不是扫描仪厂商的应用源码，也不是全原生 macOS 客户端。

**当前验证目标**：Apple M5、Bambu Scan Windows `01.00.00.50`。已完成真实暂停项目的离线恢复、后处理、保存和重开；合成数据把绘制、排序、去重分别测到了 2,000,003 点。仍需在真机上连续采集到百万点，特别是检查连接保持、长尾帧和峰值内存。详见 [实测与复现条件](docs/m5-validation.md)。

## 从这里开始

- **已经有 M5 Lab**：关闭应用后按下方命令更新引擎和桥接库即可，不需要第二套 Wine 或第二份安装。更新脚本不操作项目目录。首次运行新版可能需要重新准备部分着色器。
- **从源码构建完整应用**：参见下方构建要求。首次运行时由用户提供 Windows 安装程序。应用数据默认位于 `~/Library/Application Support/BambuScanM5Lab/`；不要把它作为工作树或同步到 Git。
- **只想验证代码**：使用 `--no-cache`，不需要安装 Windows 应用，也不会连接扫描仪。完整 Metal 测试需要本机匹配版本的着色器缓存。

```sh
# 在仓库根目录运行；测试会构建两个架构的运行时组件。
zsh scripts/test-metal.zsh --no-cache
zsh scripts/test-metal.zsh

# 仅读取本地日志，间隔 3 秒取两次桥接事件序号，不输出路径、序列号和登录信息。
python3 tools/scan_status.py --seconds 3

# 仅适用于已有的 local.bambuscan.m5lab 应用，不是通用安装器。
zsh scripts/update-lab.zsh "/path/to/Bambu Scan M5 Lab.app"
```

`engine_running=false` 时报告的是留存日志。`bridge_events` 是桥接事件数，不是成品点数；没有活动也可能是暂停、CPU 计算或等待设备。每份日志只统计最近 4 MiB，环形记录只有 512 条。较早事件可能已移出窗口。

- `native_draw_ready`、`stamp_ready`、`fusion_stack_ready` 表示匹配或编译成功；`native_point_seen`、`stamp_seen`、`fusion_stack_seen` 表示观察到对应绘制或计算请求。融合列表中的 `128` 和 `3088` 分别代表场数据、光线投射的每线程局部字节数。准备成功不等于实际用到，编码过也不等于设备端没有丢帧。
- `kd_stack_ready`、`kd_stack_seen` 同理，对应 KD-tree 和平滑内核。`slow_batches` 汇总超过 250 ms 的命令缓冲，默认开启；`wall_ms` 远大于 `gpu_ms` 时应先查内存换页或排队，而不是内核。
- `finish_compute_s` 是上一次结束扫描从进度开始到 SDK 报完成的秒数；`finish_to_ui_s` 是界面收到同一任务完成通知的秒数，通知先到时记 0。两者都需要日志中有对应的起止标记。某项缺失可能只是日志被截断，不等于正在等待。
- 要定位某个阶段，完全退出后可用 `BAMBUSCAN_METAL_PROFILE=1 "/path/to/Bambu Scan M5 Lab.app/Contents/MacOS/BambuScanLauncher"` 启动，再运行 `python3 tools/scan_status.py --seconds 0`。`recent_batches` 按阶段汇总 Metal 命令缓冲；`mixed` 只计一次。`wall_ms` 包含排队、执行和完成回调，不是纯等待。多队列可并行，不能直接相加当作界面总耗时。逐批记录默认关闭。

## 做了哪些改动

| 路径 | 内容 |
| --- | --- |
| [点与网格绘制](native/metal-runtime/bs_draw.inc) | 对特定 MSL 摘要和参数布局使用原生 64 位 `atomic_min`，把深度和颜色作为一个值提交。直接绘制使用每队列的上一层快照，避免把原有等深度像素覆盖掉。 |
| [大点云预览](native/metal-runtime/bs_stamp.inc) | 把方形点覆盖范围拆成 3×3 中心和窄边两层，按像素合并最近深度及其颜色。仅在满足点数、视口和点径条件时启用；小场景或双层缓冲分配失败继续直接绘制。 |
| [场计算与光线投射](native/metal-runtime/bs_fusion.inc) | 对两段匹配的翻译结果使用 Metal 线程局部存储和明确的地址空间。场计算中的[双精度除法与平方根](native/metal-runtime/bs_fusion_math.inc)用整数余数校正估计值，保留原舍入流程。插点保持原实现。 |
| [KD-tree 与网格平滑](native/metal-runtime/bs_stack.inc) | 五个内核的逐线程栈从显存移到 Metal 线程空间，只改存储位置，不改运算。原翻译按整个网格申请，30 万点时单次平滑约 3 GiB、单次滤波约 620 MiB。结构或摘要不符、编译失败时回退原翻译。 |
| [融合回退](native/metal-runtime/bs_scratch.inc) | 不匹配或编译失败时走原始翻译，保留按队列隔离、按需增长、有预算上限的临时缓冲复用。 |
| [排序](native/metal-runtime/bs_radix.inc) / [相邻去重](native/metal-runtime/bs_unique.inc) | 用分阶段 Metal 计算替代目标 CUB/Thrust 内核的跨线程组等待，保持键序及有效负载。不是通用 CUDA 实现。 |
| [桥接](wine-dlls/cudart64_12/cudart64_12_unix.c) / [服务端](native/metal-runtime/bs_metal_runtime.mm) | 获取与请求对应的完成凭据，再释放进程级锁。调用方仍等待真实 GPU 结果。清空、复制和释放都不再持锁等待；大块复制在锁外执行，用引用计数阻止途中解除映射。KD-tree 模块按“空闲显存”决定临时表大小，因此只对它上报有上限的数值，其余模块仍得到原值。`Mesh.dll` 的内存检查不再把 macOS 已用的交换空间算作占用。新旧进程的 IPC 版本不可混用。 |
| [显示驱动](tools/fix_zink.py) | 修补随包 Mesa zink 的两个缺陷：等待的批次已被回收时读空指针而闪退；窗口未绘制就关闭时，交换链和图像不释放。只接受已知构建；从源码重编驱动时需在 `zink_context.c` 做同样的修改。 |
| [USB](wine-dlls/wineusb/pdo_lock.h) / [启动器](macos-app/AppDelegate.swift) | Wine 设备枚举互斥修复，独立目录，支持 `bambu-scan` 登录回调和可切换的 Retina 2×。 |

没有通过降分辨率、截断点数、跳过同步或伪造进度规避卡顿。相同深度的同批次片元使用确定性的颜色顺序，不承诺与原竞争顺序逐字节一致。未识别的绘制模块不做字符串替换；对于已匹配但参数不合法的排序调用，返回错误而不进入已知可能长时间等待的路径。

## 构建要求

Metal 测试需要 Apple Silicon、可用的 Metal 设备及对应 SDK、Apple Clang、Rust/Cargo、Python 3 和可执行 x86_64 进程的系统环境。完整绘制与融合测试要求 `MTLGPUFamilyApple9` 或更新的兼容设备。`BAMBU_TEST_CACHE` 可指定本机 `Cache/Metal`；缓存不随仓库分发。仅构建运行时用 `zsh scripts/build-metal.zsh`；桥接的 Windows 端用 `LLVM_MINGW=/path/to/llvm-mingw zsh scripts/build-cudart-llvm.zsh`，安装脚本检测到产物才会替换。现有本机构建环境可选用被忽略的 `build/local-rust`、`build/local-cargo`，公开源码不依赖绝对路径。

完整 DMG 构建沿用上游的 macOS 26+ SDK、Wine Stable、MinGW-w64、`uv`、Bison 3、LLVM 及 Mesa 依赖，具体见 [上游构建说明](README.upstream.md#build-from-source) 和 [Mesa 构建文件](wine-dlls/mesa-kk/Makefile)。可用 `BAMBUSCAN_WINE_SRC` 指向 Wine 的运行时目录。LLVM-MinGW 单独重建 USB 驱动可用 `LLVM_MINGW=/path/to/llvm-mingw zsh scripts/build-usb-llvm.zsh`。

```sh
bash scripts/build_dmg.sh
bash scripts/verify_clean_dist.sh
```

这两条是发布前的构建和检查入口，不代表本分支已经通过完整 DMG 发布验证。上游的 Homebrew 安装指令、应用路径及自动发布工作流不适用于本项目。

## 贡献与来源

从 [Zhujingxi/bambu-scan-macport](https://github.com/Zhujingxi/bambu-scan-macport) `v0.1.2` 源码起步，保留 [原始 MIT 声明](LICENSE.upstream) 与 [本项目许可证](LICENSE)。[上游文档快照](README.upstream.md) 仅供对照。此分支不包含 Windows 安装包、厂商二进制、账户数据、真实扫描项目或生成的着色器。

提交前运行 `bash scripts/verify_clean_dist.sh --repo-only` 和 `git diff --cached --check`。真实扫描、缓存、日志和构建输出只在本地使用；提交回归时请给出合成输入、测试命令、分位耗时和正确性断言。不要上传原始 Wine 日志或含票据的回调地址。
