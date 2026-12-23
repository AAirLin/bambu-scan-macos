<div align="center">

# bambu-scan-macos

Run the Windows version of **Bambu Scan** on Apple Silicon Macs, with its CUDA compute on Metal.

**English** · [简体中文](README.zh-CN.md)

[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
![Platform](https://img.shields.io/badge/platform-Apple%20Silicon-lightgrey)
![Status](https://img.shields.io/badge/status-experimental-orange)

</div>

> [!WARNING]
> This is an unofficial community project. It is not affiliated with, endorsed by or supported by Bambu Lab. Please don't report problems with this port to Bambu Lab.

This project builds on [Zhujingxi/bambu-scan-macport](https://github.com/Zhujingxi/bambu-scan-macport) `v0.1.2`, which made Bambu Scan run on macOS. This fork adds faster Metal code for large point clouds and fixes for crashes, false out-of-memory errors and memory leaks.

It is a compatibility layer, not a native macOS client. The repository contains no Bambu Lab code: you supply the official Windows installer yourself.

## How it works

```mermaid
flowchart LR
  A["Bambu Scan for Windows<br/>x86_64, Wine + Rosetta 2"] -->|CUDA calls| B["cudart64_12 bridge"]
  B -->|local socket + shared memory| C["bambuscan-engine<br/>native arm64"]
  C --> D["Metal GPU"]
  A -->|OpenGL 4.6| E["Mesa zink + KosmicKrisp"]
  E --> D
  A -->|USB / Wi-Fi| F["IOKit / CoreWLAN"]
```

CUDA kernels, OpenGL rendering, texture restoration and super-resolution run on the GPU through Metal. The scanning SDK's own CPU work still runs as x86_64 code under Rosetta 2. In one measured 12.4-second finish step, that was about 70% of the time.

## What this fork changes

**Speed**, measured on a MacBook Air M5 with 24 GB:

| Step | Before | After |
| --- | ---: | ---: |
| Live preview drawing, 2,000,003 synthetic points at 2940 × 1530 (GPU median) | 15.4 ms | 5.6 ms |
| Neighbor search, 1.65 million real points (GPU median) | 439 ms | 255 ms |
| Finish scan, 411,027 points (median of three runs) | 25.1 s | 21.7 s |

The first and last rows compare this fork's optimized path with its own fallback, not with upstream. The finish-scan runs overlap, so don't expect that gain every time.

**Stability**

- Large models no longer fail with "out of memory" at about the 247th separate GPU allocation, regardless of free memory.
- Fixed a display driver crash when reading back large point clouds.
- Mesh refinement no longer reports false out-of-memory errors caused by macOS swap accounting.
- Fixed a window surface leak of about 430 MB per hour while idle.
- The engine stops its GPU keep-warm work when the Mac is under thermal pressure.

Preview resolution and point counts are not reduced to get these results. Methods, raw numbers and failed experiments are in the [validation notes](docs/m5-validation.md) (Chinese).

## Status

Tested with Bambu Scan `01.00.00.50` on one Apple M5 running macOS 27.3.

| Area | Status |
| --- | --- |
| Open, restore, save and reopen projects | ✅ Tested on copies of real projects |
| Re-fuse point clouds, about 2 million input points | ✅ About 15 rounds, 10–12 s each |
| Generate and refine meshes, up to 3.6 million triangles | ✅ Tested |
| Live scanning with a scanner attached | ⚠️ An earlier build produced a scan of 1.65 million points; not yet retested with the latest fixes |
| Build the DMG from a fresh clone, install it and start from an empty profile | ✅ Tested on the same Mac |
| Intel Macs | ❌ Not supported |

## Requirements

- An Apple Silicon Mac with macOS 26 or newer and Rosetta 2. Other chips than M5 are untested in this fork.
- The official Bambu Scan Windows installer, version `01.00.00.50`
- At least 8 GB of free disk space, plus space for projects

## Install

1. Download the `.dmg` from [Releases](https://github.com/AAirLin/bambu-scan-macos/releases/latest), open it and drag **Bambu Scan M5 Lab** to `/Applications`.
2. The app is not notarized by Apple, so macOS blocks it at first. Clear the quarantine flag once:

   ```sh
   xattr -dr com.apple.quarantine "/Applications/Bambu Scan M5 Lab.app"
   ```

3. Open the app and select the Windows installer when asked.
4. Wait for the first launch to compile shaders. This took about 7 minutes on the test machine. Later launches took about 12 seconds.

If you already have **Bambu Scan M5 Lab**, quit it and replace the app. Your projects and settings are kept.

App data, including projects, is in `~/Library/Application Support/BambuScanM5Lab/`. Back up your projects before trying a new build.

## Build from source

You also need:

- Xcode Command Line Tools with a macOS 26 or newer SDK
- [Rust](https://rustup.rs/), Python 3 and [`uv`](https://docs.astral.sh/uv/)
- Wine Stable 11.0 at `/Applications/Wine Stable.app`, or set `BAMBUSCAN_WINE_SRC` to its `Contents/Resources/wine` directory. The release uses [this build](https://github.com/Gcenx/macOS_Wine_builds/releases/tag/11.0_1).
- Homebrew packages: `brew install mingw-w64 bison llvm spirv-llvm-translator libclc spirv-tools pkgconf`

```sh
git clone https://github.com/AAirLin/bambu-scan-macos.git
cd bambu-scan-macos
bash scripts/build_dmg.sh          # builds everything, including Mesa, into dist/
bash scripts/verify_clean_dist.sh  # checks the app and disk image
```

To replace only the engine and bridge in an app you already have, quit it and run `zsh scripts/update-lab.zsh "/path/to/Bambu Scan M5 Lab.app"`.

## Test

```sh
zsh scripts/test-metal.zsh --no-cache   # no Windows app or scanner needed
zsh scripts/test-metal.zsh              # full run; needs the app's local shader cache
```

The full run needs a GPU that supports `MTLGPUFamilyApple9` or newer.

## Troubleshooting

Run `python3 tools/scan_status.py --seconds 3` for a summary of the local logs without paths, serial numbers or sign-in data. The [diagnostics guide](docs/diagnostics.md) (Chinese) explains each field.

| Problem | What to do |
| --- | --- |
| The first launch seems stuck | It is probably compiling shaders. Check `Logs/prewarm.log` in the app data folder. |
| Shader errors after a macOS update | Choose **Clear Metal Shader Cache** in the menu bar, then relaunch. |
| Memory grows after repeated re-fusing | The Windows app keeps about 70 MB per round. Restart it to release the memory. |

## Repository layout

| Path | Contents |
| --- | --- |
| [`macos-app/`](macos-app/) | Swift launcher and Wine setup |
| [`native/`](native/) | arm64 engine, Metal runtime, super-resolution and Wi-Fi |
| [`crates/ptx2msl/`](crates/ptx2msl/) | CUDA PTX to Metal translator |
| [`wine-dlls/`](wine-dlls/) | Replacement Windows DLLs, USB driver and Mesa patches |
| [`tools/`](tools/), [`scripts/`](scripts/) | Diagnostics, patches and builds |
| [`tests/`](tests/) | Regression tests |
| [`docs/`](docs/) | Measurements, diagnostics and test checklists |

## Contributing

Before you submit a change, run `bash scripts/verify_clean_dist.sh --repo-only` and the tests above. For a performance change, include the input, command, timing percentiles and a correctness check.

Never commit or upload vendor binaries, scan projects, shader caches, raw Wine logs or sign-in callback URLs.

## License

[MIT](LICENSE). The original upstream notice is kept in [LICENSE.upstream](LICENSE.upstream), and the [upstream README](README.upstream.md) is kept for reference.

Third-party components in a built app keep their own licenses: [Wine](packaging/WINE_NOTICE.txt) (LGPL-2.1-or-later) and [Mesa with LLVM](packaging/MESA_NOTICE.txt). The Bambu Scan app, its libraries and models remain under Bambu Lab's terms. "Bambu Lab" and "Bambu Scan" are trademarks of their owner and only identify the software this project runs.
