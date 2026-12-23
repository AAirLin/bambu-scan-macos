# 诊断与实现说明

## 查看运行状态

```sh
# 只读取本地日志，不输出路径、序列号和登录信息。
python3 tools/scan_status.py --seconds 3
```

`engine_running=false` 时报告的是留存日志。`bridge_events` 是桥接事件数，不是成品点数；没有活动也可能是暂停、CPU 计算或等待设备。每份日志只统计最近 4 MiB，环形记录只有 512 条。较早事件可能已移出窗口。

- `native_draw_ready`、`stamp_ready`、`fusion_stack_ready` 表示匹配或编译成功；`native_point_seen`、`stamp_seen`、`fusion_stack_seen` 表示观察到对应绘制或计算请求。融合列表中的 `128` 和 `3088` 分别代表场数据、光线投射的每线程局部字节数。准备成功不等于实际用到，编码过也不等于设备端没有丢帧。
- `kd_stack_ready`、`kd_stack_seen` 同理，对应 KD-tree 和平滑内核。`slow_batches` 汇总超过 250 ms 的命令缓冲，默认开启；`wall_ms` 远大于 `gpu_ms` 时应先查内存换页或排队，而不是内核。
- `finish_compute_s` 是上一次结束扫描从进度开始到 SDK 报完成的秒数；`finish_to_ui_s` 是界面收到同一任务完成通知的秒数，通知先到时记 0。两者都需要日志中有对应的起止标记。某项缺失可能只是日志被截断，不等于正在等待。
- 要定位某个阶段，完全退出后可用 `BAMBUSCAN_METAL_PROFILE=1 "/path/to/Bambu Scan M5 Lab.app/Contents/MacOS/BambuScanLauncher"` 启动，再运行 `python3 tools/scan_status.py --seconds 0`。`recent_batches` 按阶段汇总 Metal 命令缓冲；`mixed` 只计一次。`wall_ms` 包含排队、执行和完成回调，不是纯等待。多队列可并行，不能直接相加当作界面总耗时。逐批记录默认关闭。

`finish_breakdown` 列出上一次结束扫描中各阶段的 GPU 时间、引擎空闲时间、最高热压级别和其他程序的 GPU 时间。`allocation_failures` 是显存分配失败次数。诊断开关见 [实测文档末尾](m5-validation.md)。

## 做了哪些改动

| 路径 | 内容 |
| --- | --- |
| [点与网格绘制](../native/metal-runtime/bs_draw.inc) | 对特定 MSL 摘要和参数布局使用原生 64 位 `atomic_min`，把深度和颜色作为一个值提交。直接绘制使用每队列的上一层快照，避免把原有等深度像素覆盖掉。 |
| [大点云预览](../native/metal-runtime/bs_stamp.inc) | 把方形点覆盖范围拆成 3×3 中心和窄边两层，按像素合并最近深度及其颜色。仅在满足点数、视口和点径条件时启用；小场景或双层缓冲分配失败继续直接绘制。 |
| [场计算与光线投射](../native/metal-runtime/bs_fusion.inc) | 对两段匹配的翻译结果使用 Metal 线程局部存储和明确的地址空间。场计算中的[双精度除法与平方根](../native/metal-runtime/bs_fusion_math.inc)用整数余数校正估计值，保留原舍入流程。插点保持原实现。 |
| [KD-tree 与网格平滑](../native/metal-runtime/bs_stack.inc) | 五个内核的逐线程栈从显存移到 Metal 线程空间，只改存储位置，不改运算。原翻译按整个网格申请，30 万点时单次平滑约 3 GiB、单次滤波约 620 MiB。结构或摘要不符、编译失败时回退原翻译。 |
| [融合回退](../native/metal-runtime/bs_scratch.inc) | 不匹配或编译失败时走原始翻译，保留按队列隔离、按需增长、有预算上限的临时缓冲复用。 |
| [排序](../native/metal-runtime/bs_radix.inc) / [相邻去重](../native/metal-runtime/bs_unique.inc) | 用分阶段 Metal 计算替代目标 CUB/Thrust 内核的跨线程组等待，保持键序及有效负载。不是通用 CUDA 实现。 |
| [桥接](../wine-dlls/cudart64_12/cudart64_12_unix.c) / [服务端](../native/metal-runtime/bs_metal_runtime.mm) | 获取与请求对应的完成凭据，再释放进程级锁。调用方仍等待真实 GPU 结果。清空、复制和释放都不再持锁等待；大块复制在锁外执行，用引用计数阻止途中解除映射。KD-tree 模块按“空闲显存”决定临时表大小，因此只对它上报有上限的数值，其余模块仍得到原值。`Mesh.dll` 的内存检查不再把 macOS 已用的交换空间算作占用。新旧进程的 IPC 版本不可混用。 |
| [显示驱动](../tools/fix_zink.py) | 修补随包 Mesa zink 的两个缺陷：等待的批次已被回收时读空指针而闪退；窗口未绘制就关闭时，交换链和图像不释放。只接受已知构建，供 `update-lab.zsh` 更新旧应用；源码构建使用等价的 [补丁](../wine-dlls/mesa-kk/zink-context-lifetime.patch)。 |
| [USB](../wine-dlls/wineusb/pdo_lock.h) / [启动器](../macos-app/AppDelegate.swift) | Wine 设备枚举互斥修复，独立目录，支持 `bambu-scan` 登录回调和可切换的 Retina 2×。 |

没有通过降分辨率、截断点数、跳过同步或伪造进度规避卡顿。相同深度的同批次片元使用确定性的颜色顺序，不承诺与原竞争顺序逐字节一致。未识别的绘制模块不做字符串替换；对于已匹配但参数不合法的排序调用，返回错误而不进入已知可能长时间等待的路径。
