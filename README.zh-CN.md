<div align="center">

# bambu-scan-macos

在 Apple 芯片的 Mac 上运行 Windows 版 **Bambu Scan**，CUDA 计算由 Metal 完成。

[English](README.md) · **简体中文**

[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
![Platform](https://img.shields.io/badge/platform-Apple%20Silicon-lightgrey)
![Status](https://img.shields.io/badge/status-experimental-orange)

</div>

> [!WARNING]
> 这是非官方的社区项目，与拓竹（Bambu Lab）没有关联，也未获其认可或支持。使用中的问题请不要反馈给拓竹客服。

本项目基于 [Zhujingxi/bambu-scan-macport](https://github.com/Zhujingxi/bambu-scan-macport) `v0.1.2`，上游已经让 Bambu Scan 能在 macOS 上运行。这个分支加快了大点云的 Metal 计算，并修复了闪退、误报内存不足和内存泄漏。

它是兼容层，不是原生 macOS 客户端。仓库不含任何拓竹的代码，官方 Windows 安装包需要你自己准备。

## 工作原理

```mermaid
flowchart LR
  A["Windows 版 Bambu Scan<br/>x86_64，Wine + Rosetta 2"] -->|CUDA 调用| B["cudart64_12 桥接"]
  B -->|本地套接字 + 共享内存| C["bambuscan-engine<br/>原生 arm64"]
  C --> D["Metal GPU"]
  A -->|OpenGL 4.6| E["Mesa zink + KosmicKrisp"]
  E --> D
  A -->|USB / Wi-Fi| F["IOKit / CoreWLAN"]
```

CUDA 内核、OpenGL 绘制、纹理修复和超分辨率都通过 Metal 在 GPU 上运行。扫描 SDK 自身的 CPU 计算仍是 x86_64 代码，由 Rosetta 2 转译执行；在一次耗时 12.4 秒的“完成扫描”中，这部分约占 70%。

## 这个分支改了什么

**速度**，在 24 GB 内存的 MacBook Air M5 上测得：

| 环节 | 优化前 | 优化后 |
| --- | ---: | ---: |
| 实时预览绘制，2,000,003 个合成点，2940 × 1530（GPU 中位数） | 15.4 ms | 5.6 ms |
| 邻居搜索，165 万个真实点（GPU 中位数） | 439 ms | 255 ms |
| 完成扫描，411,027 点（三轮中位数） | 25.1 s | 21.7 s |

第一行和最后一行对比的是本分支的优化路径与自带的回退路径，不是与上游对比。“完成扫描”各轮耗时有重叠，不保证每次都快这么多。

**稳定性**

- 大模型分配到约第 247 块独立显存时，不再无视剩余内存、必然报“显存不足”。
- 修复读回大点云时显示驱动闪退。
- 细化网格不再因 macOS 交换空间的统计方式误报内存不足。
- 修复窗口表面泄漏，原先空闲时每小时约多占 430 MB。
- 机器过热时，引擎自动停止用于防止 GPU 降频的空任务。

这些结果没有靠降低预览分辨率或减少点数取得。测试方法、原始数据和未采用的尝试见 [实测文档](docs/m5-validation.md)。

## 当前状态

测试环境：Bambu Scan `01.00.00.50`，一台 Apple M5，macOS 27.3。

| 功能 | 状态 |
| --- | --- |
| 打开、恢复、保存和重开项目 | ✅ 已用真实项目副本测试 |
| 重新融合点云，输入约 200 万点 | ✅ 约 15 轮，每轮 10–12 秒 |
| 生成和细化网格，最多 360 万面 | ✅ 已测试 |
| 连接扫描仪实时扫描 | ⚠️ 较早版本扫出过 165 万点的点云，最新修复后尚未复测 |
| 从全新克隆构建 DMG，安装并从空白环境启动 | ✅ 已在同一台 Mac 上测试 |
| Intel Mac | ❌ 不支持 |

## 系统要求

- Apple 芯片的 Mac，macOS 26 或更新版本，已安装 Rosetta 2。本分支没有在 M5 以外的芯片上测试过。
- 官方 Bambu Scan Windows 安装包，版本 `01.00.00.50`
- 至少 8 GB 可用磁盘空间，扫描项目另计

## 安装

1. 从 [Releases](https://github.com/AAirLin/bambu-scan-macos/releases/latest) 下载 `.dmg`，打开后把 **Bambu Scan M5 Lab** 拖到“应用程序”。
2. 应用没有经过 Apple 公证，首次打开会被 macOS 拦截。运行一次下面的命令解除隔离：

   ```sh
   xattr -dr com.apple.quarantine "/Applications/Bambu Scan M5 Lab.app"
   ```

3. 打开应用，按提示选择 Windows 安装包。
4. 等待首次启动编译着色器，在测试机上约 7 分钟。之后启动约 12 秒。

如果已经装过 **Bambu Scan M5 Lab**，退出后直接替换应用即可，项目和设置会保留。

应用数据（包括扫描项目）在 `~/Library/Application Support/BambuScanM5Lab/`。换用新构建前请先备份项目。

## 从源码构建

还需要：

- Xcode 命令行工具，macOS 26 或更新的 SDK
- [Rust](https://rustup.rs/)、Python 3 和 [`uv`](https://docs.astral.sh/uv/)
- Wine Stable 11.0，放在 `/Applications/Wine Stable.app`，或用 `BAMBUSCAN_WINE_SRC` 指向它的 `Contents/Resources/wine` 目录。发布版使用的是 [这个构建](https://github.com/Gcenx/macOS_Wine_builds/releases/tag/11.0_1)。
- Homebrew 依赖：`brew install mingw-w64 bison llvm spirv-llvm-translator libclc spirv-tools pkgconf`

```sh
git clone https://github.com/AAirLin/bambu-scan-macos.git
cd bambu-scan-macos
bash scripts/build_dmg.sh          # 构建全部组件（包括 Mesa），输出到 dist/
bash scripts/verify_clean_dist.sh  # 检查应用和磁盘映像
```

如果只想替换已有应用中的引擎和桥接库，先退出应用，再运行 `zsh scripts/update-lab.zsh "/path/to/Bambu Scan M5 Lab.app"`。

## 测试

```sh
zsh scripts/test-metal.zsh --no-cache   # 不需要 Windows 应用或扫描仪
zsh scripts/test-metal.zsh              # 完整测试，需要应用在本机生成的着色器缓存
```

完整测试需要支持 `MTLGPUFamilyApple9` 或更新系列的 GPU。

## 常见问题

运行 `python3 tools/scan_status.py --seconds 3` 可以查看本地日志摘要，输出不含路径、序列号和登录信息。各字段的含义见 [诊断说明](docs/diagnostics.md)。

| 问题 | 处理办法 |
| --- | --- |
| 首次启动像是卡住了 | 多半是在编译着色器，可查看应用数据目录中的 `Logs/prewarm.log`。 |
| 更新 macOS 后着色器报错 | 在菜单栏选择 **Clear Metal Shader Cache**，然后重新启动。 |
| 多次重新融合后内存变大 | Windows 应用每轮约有 70 MB 不释放，重启应用即可恢复。 |

## 目录结构

| 路径 | 内容 |
| --- | --- |
| [`macos-app/`](macos-app/) | Swift 启动器和 Wine 环境配置 |
| [`native/`](native/) | arm64 引擎、Metal 运行时、超分辨率和 Wi-Fi |
| [`crates/ptx2msl/`](crates/ptx2msl/) | CUDA PTX 到 Metal 的翻译器 |
| [`wine-dlls/`](wine-dlls/) | 替换用的 Windows DLL、USB 驱动和 Mesa 补丁 |
| [`tools/`](tools/)、[`scripts/`](scripts/) | 诊断、补丁和构建脚本 |
| [`tests/`](tests/) | 回归测试 |
| [`docs/`](docs/) | 实测数据、诊断说明和测试清单 |

## 参与贡献

提交前请运行 `bash scripts/verify_clean_dist.sh --repo-only` 和上面的测试。性能改动请附上输入、测试命令、分位耗时和正确性检查。

不要提交或上传厂商二进制文件、扫描项目、着色器缓存、原始 Wine 日志或登录回调地址。

## 许可证

[MIT](LICENSE)。上游的原始声明保留在 [LICENSE.upstream](LICENSE.upstream)，[上游 README](README.upstream.md) 仅供参考。

构建出的应用中，第三方组件沿用各自的许可证：[Wine](packaging/WINE_NOTICE.txt)（LGPL-2.1 或更新版本）、[Mesa 与 LLVM](packaging/MESA_NOTICE.txt)。Bambu Scan 应用及其库和模型仍受拓竹的条款约束。“Bambu Lab”和“Bambu Scan”是其所有者的商标，这里仅用于指明本项目所运行的软件。
