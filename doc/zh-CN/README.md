# VoxMic

**简体中文** | [English](../../README.md)

将 Android 手机麦克风用作 Windows 系统麦克风，通过 ADB + VB-CABLE + Raw WASAPI 实现。支持按需激活：有 Windows 应用使用 CABLE Output 时才推流，空闲时不走 DSP。降噪后端可在内置 RNNoise 与可选的 DPDFNet 48 kHz 模型之间切换。

## 工作原理

```
Android 手机麦克风 → [VoxMic Source App] → ADB → 本程序 → VB-CABLE → Windows 应用
                                                              ↓
                                    [Phase 3] 事件驱动门控 ← MicUsageMonitor (COM 回调)
                                    [DSP] RNNoise/DPDFNet → HPF → EQ → Comp → Limiter
```

## v0.7.6 同机 Wi-Fi ADB 自动兜底、右下角悬浮提示与常驻诊断日志

当固定序列号的 USB 手机断连或拔线时，VoxMic 会通过 `ro.serialno` 校验在线网络 ADB（或按记住的同机 `wlan0` 地址自动 `adb connect`）无缝切到同一台手机的 Wi-Fi ADB 顶上、绝不串机到其他设备，并在 USB 恢复后的空闲期自动切回 USB。状态切换与 USB/Wi-Fi 双路断连通过屏幕右下角暗黑紧凑悬浮提示卡（支持 `PerMonitorV2` 150% 高分屏缩放、不抢焦点、左侧 10 DIP 绿/蓝/红三色条）提醒，配合常驻滚动日志（`%LOCALAPPDATA%\VoxMic\voxmic.log`）与 WASAPI 端点自愈；详细排障与外部 `scrcpy` 关联脚本见 [`TROUBLESHOOTING.md`](TROUBLESHOOTING.md)。

## v0.7.5 按需录音可靠性

Windows 的 ADB 检查和恢复独立于音频连接。Android 端跨连接复用已停止的录音器，无界面启动无法建立监听时回到授权页面。外部调用录音服务需要 Android 的 `DUMP` 权限。

CapsLock 由语音输入法处理。语音输入法开始从 `CABLE Output` 录音时，VoxMic 才开始传递音频。排查偶尔无声时，可打开调试控制台，对照 `[Demand] requested=1` 和 `[DetectLatency]`。前者表示 Windows 检测到录音请求，后者表示桥接收到并接纳了该请求的首个音频块。

## v0.7.2 Android 后台保活、无感自愈与 Magisk 常驻模块

针对高内存压力下 Android 后台被杀与重连迟滞问题完成端到端加固：`RecordService` 改为 `START_STICKY` 并同步持久化 NS/AEC/AGC 配置，支持 `null intent` 系统重建；`RecordThread` 为 `LocalServerSocket` 绑定与 `AudioRecord` 抢占/异常增加退避重试和资源释放；`RecordService` 导出后，Windows 端 `voxmic.exe` 优先通过 `am start-foreground-service` 无界面拉起并支持 `DemandMode` 空闲存活探测与提前自愈。针对已 Root 设备，新增 `scripts/package_magisk.ps1`，可将 Release 签名 APK 打包为 Magisk 系统特权常驻模块（`voxmic-source-magisk-v0.7.2.zip`），挂载至 `/system/priv-app/` 并启用 `android:persistent="true"`（系统锁定 `oom_score_adj=-800`）。

## v0.7.1 设置窗口绘制修复

修复设置窗口偶尔以全白状态打开、必须移动或点击鼠标才刷新的问题。根因有两个：一是在 `WM_SHOWWINDOW` 中用 `RDW_NOCHILDREN` 重绘，而父窗口 `ShowWindow` 并不会给自身可见性未变化的子控件排入 `WM_PAINT`，于是窗口背景画好了、子控件始终空白；二是消息泵对每条消息都调用 `IsDialogMessageA`，它会吞掉 `WM_NOTIFY`，导致 `TCN_SELCHANGE` 从未送达窗口过程——切换 Tab 后 DSP 页永远空白。此外一并修复了隐藏页面上的动态文本残留，以及 `WM_NOTIFY` 中 `pData` 未判空的问题。现在「显示页面」与「使页面失效」在 `Layout::showPage()` 里是同一次操作，不再依赖系统副作用。

## v0.7.0 设置界面规则化、浅色主题与 C++23 现代化

设置界面实现彻底规则化，引入声明式字段表与 DPI 感知布局引擎。集成应用程序 manifest 启用 Common-Controls v6（现代 Win10/Win11 原生视觉样式）与 PerMonitorV2 高 DPI 缩放。落地基于设计 Token 的原生浅色主题、高对比度无障碍支持、标准键盘 Tab 导航环与规范字号阶梯（小节标题 15px、正文 14px、说明 12px）。项目代码升级至 ISO C++23 标准，消除全部全局 `extern` 声明（归零），采用 `std::jthread` / `stop_token` 加固有界退出，并实现 DPDFNet 神经网络降噪按需懒加载。

## v0.6.8 Demand Mode 内存稳定性

Demand Mode 现在为每个 Windows 采集会话建立独立 observer。已有会话仅在初始化时枚举一次，后续会话通过 Core Audio 通知加入；200ms 周期校准只刷新已跟踪状态，以修复遗漏或乱序的状态回调。最后一个会话停止后保留 400ms 退出防抖，快速停止/重新开始不会把下一次录音丢弃。信号音量不再用于判断会话是否活跃，因此用户保持安静也不会错误关闭音频链路。

周期 Stats 会报告 active/tracked session、校准修正次数、源音频 received/discarded/pushed 以及 render underrun。安装更新后的 Android app 后，手机端还会每秒输出 PCM RMS、peak 和精确零样本比例。

## v0.6.5 DPDFNet worker 加固

DPDFNet worker 硬失败后现在会正确清除 ready 状态、停止空转，并在销毁处理器时快速退出。epoch 交接改为依据输入 block 自带的 epoch 标签：新 epoch 首块会先 reset 后处理，不再被旧 `workerEpoch` 误丢弃；已经被更新 epoch 替代的输入和推理结果仍会被过滤。模型返回非法长度、超大输出或 NaN/Inf 时会触发硬失败并回退 RNNoise。诊断和设置页也会把降噪关闭状态显示为 `off`，不再误报 RNNoise/DPDFNet 正在运行。

新增 failure smoke 覆盖失败 worker 生命周期、`setEpoch()` 短路和正常情况下小于 100ms 的析构路径。原生 DLL 调用永久不返回仍作为已知限制记录，不通过不安全的线程 detach 处理。

## v0.6.4 DPDFNet 稳定性优化

修复 DPDFNet 流切换时 worker 可能清掉新 epoch 首块的问题，并增加输出存活监控：每次 reset 最多容忍 4 个 10ms 的模型预热静音块；稳态连续 3 个 block 无输出时自动降级到 RNNoise，避免 worker 卡住后持续整块静音。设置页和周期诊断会显示 degraded 状态，点击 OK 可重试仍可用但卡住的 worker；真正的 session 硬失败需要重新 prepare。

## v0.6.2 修复

修复切换 RNNoise / DPDFNet 后，降噪后端状态文字未清除旧内容而发生重叠的问题；状态控件改为不透明重绘，并为两行可用性提示预留高度。

## v0.6.1 重点变化

| 特性 | 说明 |
|------|------|
| **降噪后端可切换** | 默认继续使用 RNNoise，也可以在 DSP 设置中选择 DPDFNet。 |
| **流式 DPDFNet 适配** | 固定使用 48 kHz / 480-sample 模型，通过 worker + FIFO 运行，不阻塞 WASAPI 渲染线程。 |
| **安全回退** | DLL、模型、ABI 符号、初始化失败或 worker 卡住时，程序继续使用 RNNoise。 |
| **可重建运行载荷** | 固定版本的 DPDFNet runtime、模型、C API 头文件、metadata 和 notices 位于 `third_party/dpdfnet`；删除 `build/` 后仍可重新生成。 |

## v0.5.0 核心特性

| 特性 | 说明 |
|------|------|
| **事件驱动 Monitor** | `IAudioSessionNotification` + `IAudioSessionEvents` 回调，零轮询零 COM 开销 |
| **Demand Mode 开关** | 右键托盘菜单控制按需激活，持久化到注册表 |
| **Socket 按需连接** | Always Hot OFF 时空闲 5s 断连，Android AudioRecord 停止，零耗电；重连仅 0.3-0.8ms |
| **Always Hot 开关** | 右键托盘菜单控制 socket 常连接，持久化到注册表 |
| **按需激活延迟** | ~200ms 冷启动，事件驱动即时检测 |
| **空闲 CPU 0-0.1%** | 事件驱动 + DSP 按需跳过，与 Python 版本持平 |
| **RNNoise 神经网络降噪** | 官方 xiph/rnnoise v0.2，3 层 GRU，22 Bark 频段独立降噪，BSD-3 |
| DSP 管线 | HPF 80Hz + 6-band EQ + RMS Compressor + Peak Limiter |
| 低延迟 | **~40ms** (实测) |

## 系统要求

- Windows 10/11
- Android 设备 (已开启 USB 调试)
- [VB-Audio Virtual Cable](https://vb-audio.com/Cable/) 已安装
- ADB 已加入 PATH

## 使用

直接启动，程序自动隐藏到系统托盘：

```cmd
build\run\x64-release\voxmic.exe
```

- **左键托盘图标** → 弹出设置窗口
- **右键托盘图标** → Demand Mode / Always Hot / Settings / Exit 菜单
- **关闭窗口 [X]** → 隐藏到托盘（不退出）
- 在 Windows 应用中选择 **CABLE Output** 作为麦克风。

## 构建

### Windows

```cmd
git lfs pull
build.bat
build.bat --dpdfnet --test-dpdfnet
build.bat --rnnoise-only
build.bat --package
```

需要 Visual Studio 2022 (C++ 桌面开发)。

`build.bat` 默认生成启用 DPDFNet 的完整开发载荷。模型/runtime 载荷保存在 `third_party/dpdfnet/`，并使用 Git LFS 管理；clone 后先执行一次 `git lfs pull`，将模型和 DLL 实体化。构建会校验仓库内文件，并把它们暂存到 `build/cmake/x64-release/_deps/dpdfnet` 后再配置 CMake，因此清空 `build/` 后也可以离线重新生成。使用 `build.bat --rnnoise-only` 可生成明确的单 EXE 载荷，使用 `build.bat --package` 可生成默认的 Portable 与 MSI。仅当仓库依赖目录不可用时，准备脚本才保留经过 SHA-256 校验的下载/缓存回退路径。

仓库内载荷包括 sherpa-onnx C API 头文件、三个 Windows x64 runtime DLL 和 `dpdfnet2_48khz_hr.onnx`；对应 SHA-256 记录在 `third_party/dpdfnet/metadata.json`。第三方许可证说明位于 `third_party/DPDFNET_THIRD_PARTY_NOTICES.txt`。

### Android App

```cmd
cd android_app
.\gradlew.bat assembleDebug --no-daemon --console=plain
adb -s <serial> install -r "app\build\outputs\apk\debug\VoxMic_Source-v0.7.5.apk"
```

对于已 Root（Magisk）设备，在完成 `assembleRelease` 后也可打包系统特权常驻模块：

```powershell
pwsh -NoProfile -File scripts\package_magisk.ps1
```

已安装常驻模块的设备，请通过 Magisk 更新 ZIP，重启并解锁手机后新版生效。

## 性能

| 指标 | v0.7.2 |
|------|--------|
| CPU 空闲 | **0-0.1%** |
| CPU 激活 | ~0.1% (DSP) |
| 内存 | ~15 MB |
| 端到端延迟 | **~40ms** |
| 冷启动延迟 | **~200ms** |
| 二进制 | ~1.5 MB |

参考机器上的 DPDFNet streaming smoke test 显示 worker 推理 EMA 约 1.7ms/480-sample block；这是适配器测量值，不代表所有 Windows 机器的端到端延迟承诺。pipeline switch smoke 还覆盖 RNNoise ↔ DPDFNet 切换、重复 epoch reset 和 worker 卡住时的降级路径。

## 延迟预算

| 组件 | 延迟 |
|------|------|
| Android ADC + HAL | ~10ms |
| AudioRecord read (480fr) | ~10ms |
| ADB + Socket | ~2ms |
| 环形缓冲 | ~10ms (1-2 块) |
| RNNoise + EQ + Comp + Lim | ~50µs |
| DPDFNet worker 推理 | smoke test EMA 约 1.7ms；reset 预热最多保留 4 个 10ms 静音块，超时安全回退 |
| WASAPI 缓冲 | ~11ms |
| VB-CABLE | ~3ms |
| **总计** | **~40ms** |

## 管线效果

| 阶段 | 参数 | 目的 |
|------|------|------|
| RNNoise | 22 频段 GRU 神经网络 | 背景降噪 + 人声保留 |
| DPDFNet | 48 kHz 在线 ONNX 模型，worker + FIFO + watchdog | 可选降噪后端；`NR Strength` 仅对 RNNoise 生效；worker 卡住时安全使用 RNNoise |
| HPF 80Hz | 12dB/oct | 切除风噪/震动 |
| Bass Cut | 120Hz shelf + 250Hz 衰减 (可调 -6~0dB) | 减少浑浊 |
| Presence | 2.5kHz + 3.2kHz 提升 (可调 0~6dB) | 辅音清晰度 |
| Compressor | 3:1, 5ms attack, 50ms release | 响度均匀 |
| Limiter | -1dBFS ceiling | 防削波 |

## 文档

[ARCHITECTURE.md](ARCHITECTURE.md) | [AGENTS.md](../../AGENTS.md) | [BUILD.md](../../BUILD.md) | [CHANGELOG.md](CHANGELOG.md) | [FUTURE_ROADMAP.md](FUTURE_ROADMAP.md) | [.plan/completed/](../../.plan/completed/) (历史计划)
