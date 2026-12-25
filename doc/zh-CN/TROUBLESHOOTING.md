# 故障排查与日志诊断指南

**简体中文** | [English](../../TROUBLESHOOTING.md)

本文档沉淀了 VoxMic 在实际排障中总结的日志位置、三段式定界方法，以及 ADB、WASAPI、VB-CABLE 和无线键盘 USB 节电的核查步骤，方便后续遇到类似问题时快速回顾定位。

## 1. 日志文件位置

| 组件 | 路径 | 说明 |
|------|------|------|
| **VoxMic** | `%LOCALAPPDATA%\VoxMic\voxmic.log` | 始终开启（即便 `DebugConsole=0`），线程安全，2 MB 自动轮转为 `voxmic.log.1`。 |
| **VoxMic 配置** | `%LOCALAPPDATA%\VoxMic\config.ini` | 重点核对 `Serial`、`Port`、`DemandMode`、`AlwaysHot`、`DenoiseBackend`。 |
| **VoxType** *(联动语音输入法)* | `%TEMP%\voxtype_asr_runtime.log` | 在 `diagnosticAudioMode != off` 或开启 Debug Mode 时持续写入。 |
| **ADB 服务日志** *(可选)* | `%TEMP%\adb.log` | `adb.exe` 运行期会占用写入句柄，读取需用 `FileShare::ReadWrite`。 |

### 看懂 `voxmic.log` 里的 `[Stats]`

```text
[Stats] state=streaming request=1 sessions=1/2 corrections=0
        source(recv=1843 idleDrop=501 push=1342)
        level(inPeak=12450 inZero=0 outPeak=0.382)
        render(recv=1342 drop=0 underrun=39 idleSilence=2622 queue=2 stall=0)
        proc=43us lat=21.0ms denoise=rnnoise dpdf(...)
```

- **`state` / `request` / `sessions`**：按需桥接状态（`idle-sleep` / `idle-hot` / `streaming` / `adb-lost` / `recovering`）、`g_micRequested`、以及 `CABLE Output` 上 `活跃/已跟踪` 会话数。
- **`source(recv / idleDrop / push)`**：从手机收到的 10ms PCM 块数（每块 960 字节 = 480 帧 @ 48 kHz）、空闲丢弃块数、写入环形缓冲块数。
- **`level(inPeak / inZero / outPeak)`** *(每个统计周期重置)*：
  - `inPeak`：从手机 TCP 收到的原始 `int16` 峰值（0–32768），在 DSP 之前。
  - `inZero`：收到的 100% 全零静音块数。
  - `outPeak`：经 DSP 与增益后写入 WASAPI 的 `float` 峰值。
- **`render(recv / drop / underrun / idleSilence / queue / stall)`**：WASAPI 渲染线程统计；`stall` 在 2 秒无渲染事件超时时递增，达到 `3` 时自动触发端点重建。

---

## 2. 症状 → 日志判据速查表

### 场景 A：手机显示 Forwarding，但微信 / VoxType 等所有应用都录不到音（或录到全静音）

利用 `voxmic.log` 的 **`level(inPeak / inZero / outPeak)`** 配合客户端录音统计（如 VoxType 的 `zero_ratio`）做**三段式一刀切定位**：

| 日志特征 | 故障层 | 根因与处理 |
|----------|--------|------------|
| `source(recv)` 在涨，但 `level(inPeak=0 inZero>0 outPeak=0.000)` | **手机端 `AudioRecord`** | 手机发来的是全零静音（MIUI/系统后台麦克风权限拦截、被其他 App 抢占音频焦点）。查手机端 `dumpsys audio` / `RecordService`。 |
| `request=1` 且 `inPeak>0`，但 `outPeak=0.000` | **VoxMic 内部 DSP / 缓冲** | 检查 `denoise`、`dpdf(degraded=1)`、`gain`、`render(drop / underrun / stall)`。 |
| `inPeak>0` 且 `outPeak>0`，但客户端录到 `zero_ratio=1.0` | **VB-CABLE / Windows 音频** | 核对启动日志是否为 `[WASAPI] Found VB-CABLE: CABLE Input`（而不是 `WARNING: Using default render device`），核对 `CABLE Input/Output` 均为 48 kHz、未静音且 `LoopBack=1`。 |
| `[Bridge] Socket stalled (initial-audio, 2.0s)`、`Socket closed by peer (eof)` 或 `wsa=10054` | **ADB 转发 / 传输中断** | 僵尸转发或 USB 瞬断。VoxMic 会自动置 `forwardPrepared=false`、执行 `forward --remove` 后重建转发。若频繁出现，排查数据线与 USB 供电。 |
| `[ADB] Preferred USB device <serial> offline; falling back to same-device Wi-Fi transport <ip:port>` | **USB 掉线 → 同机 Wi-Fi 兜底** | 固定的 USB 设备离线（拔线或 USB ADB 脱管），VoxMic 核对 `ro.serialno` 确认为同一台手机后自动切到 Wi-Fi ADB 顶上；USB 恢复后会在空闲期自动切回（`Preferred USB device <serial> back online; switching back`）。 |
| `[ADB] Preferred device <serial> not online (attached=[...]); waiting` / `[Tray] Notification (tone=2): <serial> - USB & Wi-Fi off` | **USB + Wi-Fi 双路断连** | 固定 USB 与同机 Wi-Fi ADB 均不可达。VoxMic 刻意不串机劫持另一台手机（如 `83bcffef`），并在屏幕右下角弹出防刷屏红色悬浮告警卡（20s 冷启动宽限 / 5s 确认，或用户开麦按 30s 冷却提醒）并持续重试。检查数据线、USB 调试、局域网及下方关联 `scrcpy` 脚本。 |
| `[ADB] Health check failed (pinned=1 fallback=... online=... forward=... liveness=...)` | **ADB 链路或手机服务异常** | `online=0` = 传输离线；`forward=0` = 转发丢失；`liveness=1`（`Dead`）= 手机端 `RecordService` 被系统杀掉。 |
| `[WASAPI] Render error hr=0x...; reinitializing endpoint` | **WASAPI 端点 / 音频服务** | 音频服务重启、端点失效或连续 3 次 2s 超时（`0x80070102`）。确认紧随其后出现 `[WASAPI] Endpoint recovered`。 |

### 场景 B：按住语音快捷键（如 `CapsLock`）没反应，但手机短暂亮起 Forwarding

以 **VoxType** 为例：`CapsLock` 按下（`KEYDOWN`）时会立即执行 `BeginCaptureOnly()` 打开 `CABLE Output`，这会触发 VoxMic 的 `MicUsageMonitor`（`[MicSession] state=active` → `[Demand] requested=1`）并让手机进入 Forwarding；如果在长按阈值前就收到了 `KEYUP`，VoxType 会直接丢弃预采集（`event=capture_pending_discarded`），不触发识别。

检查 `%TEMP%\voxtype_asr_runtime.log` 中的 `event=capture_pending_discarded`：

| 日志特征 | 根因 | 处理建议 |
|----------|------|----------|
| 人还在按着键，日志却出现 `reason=short_tap held_ms=<很小，如 5~120> capture_ms=<很小>` | **无线键盘提前发出 `KEYUP`**（USB 3.x 射频干扰丢包、USB HID 节电休眠或轴体连击） | 将无线接收器换插到主板独立的**黑色 USB 2.0 口**，并在新端口实例上关闭 Windows 节电。 |
| `reason=short_tap held_ms=<接近 threshold_ms>` | 实际按压时长略短于长按阈值 | 适当调低 VoxType 的 `CapsLock` 长按阈值。 |
| `capture_ms >> held_ms` 或出现 `event=capture_pending_open_slow open_ms>=100` | 打开音频设备或 UI 消息队列卡顿 | 检查音频驱动/端点响应与系统负载。 |
| `reason=interrupted`、`reason=session_lock` 或 `event=hotkey_ignored_session_state` | 焦点切换、录入快捷键挂起或锁屏/会话断开 | 非麦克风或键盘硬件问题。 |

---

## 3. Windows 与 Android 快速核查命令（PowerShell 7 `pwsh`）

### 核查 ADB 设备、转发与手机端服务

```powershell
adb devices -l
adb forward --list
adb -s <serial> shell dumpsys activity services com.voxmic.source
adb -s <serial> logcat -d -t 50 -s RecordService RecordThread
```

### 核查 USB 端口拓扑与节电开关

> **重要经验**：无 USB 硬件序列号的无线键盘接收器，Windows 会按**端口号**生成实例 ID（如 `6&...`）。**每次把接收器换插到别的 USB 口，新端口实例的节电开关都会恢复默认开启**（`MSPower_DeviceEnable = True`、`EnhancedPowerManagementEnabled = 1`、`AllowIdleIrpInD3 = 1`）。换口后务必对新实例（以及若经过二级 Hub，对上级 Hub）重新关闭节电；优先插在主板独立的**黑色 USB 2.0 控制器直出口**。

```powershell
# 1. 查看当前 USB 设备与控制器挂接关系
Get-PnpDevice -Status OK | Where-Object { $_.InstanceId -match '^USB\\VID_' } |
    Select-Object InstanceId, FriendlyName

# 2. 检查 WMI「允许计算机关闭此设备以节约电源」状态
Get-CimInstance -Namespace root\wmi -ClassName MSPower_DeviceEnable |
    Where-Object { $_.InstanceName -match 'VID_24AE|ROOT_HUB|VID_174C|VID_05E3' } |
    Select-Object InstanceName, Enable

# 3. 核查当前电源方案的「USB 选择性暂停」是否为已禁用 (0x00000000)
powercfg /query SCHEME_CURRENT 2a737441-1930-4402-8d77-b2bebba308a3 48e6b7a6-50f5-4782-a5d4-53bb8f07e226
```

### 驱动排查要点

- **VB-Audio Virtual Cable（`vbaudio_cable64_win10.sys`）**：确认 `CABLE Input` 与 `CABLE Output` 采样率一致（48000 Hz）、未静音、无异常第三方音频增强（APO）。
- **手机 ADB 驱动**：许多旧版第三方 INF（如 `LeMobile` `oem*.inf`）实际通过 `Include=winusb.inf / Needs=WINUSB.NT` 调用 Windows 系统自带的 `C:\Windows\System32\drivers\WinUSB.sys`。删除旧 OEM INF 前务必先确认实际加载的内核驱动，且在没有备好替代 INF 前不要贸然卸载，以免破坏 ADB / scrcpy。
- **防止 WinUSB 空闲挂起**：在 `HKLM:\SYSTEM\CurrentControlSet\Enum\USB\VID_18D1&PID_4EE7\<serial>\Device Parameters` 下将 `DeviceIdleEnabled`、`DefaultIdleState`、`UserSetDeviceIdleEnabled` 设为 `0`（手机带硬件序列号，换插其他 USB 口仍自动复用同一项）。

---

## 4. 外部关联脚本（`scrcpy`）—— 排查 ADB 掉线必看

> **重要提醒**：本机中 VoxMic 与桌面 `scrcpy` 启动器、K30 Pro USB 开关机维护脚本**共用同一个 Windows `adb.exe` server**（`tcp:5037`，常驻路径 `C:\Users\kawae\OneDrive\Desktop\scrcpy-win64-v3.3.4\runtime\v5.1\adb.exe`）。后续排查 ADB 断连、`adbd` 重启、USB 未枚举或开机/关机状态异常时，**务必同步读取以下目录脚本，避免盲目只查 VoxMic 仓库**。

| 路径（`C:\Users\kawae\OneDrive\Desktop\scrcpy-win64-v3.3.4\...`） | 职责及与 VoxMic 的联动影响 |
|------------------------------------------------------------------|----------------------------|
| `launcher_runtime.py` | K30 Pro（`42f159a4`）与 14 Pro（`83bcffef`）共用启动与退出清理逻辑。`run_post_launch_cleanup()` 通过 `ensure_adb_tcpip_port()` 先检查 `getprop service.adb.tcp.port`，仅在非 `8888` 时才执行 `adb tcpip 8888`，避免关窗时反复重启 `adbd` 导致 VoxMic `forward` 被清或 USB 脱管。 |
| `K30pro-launcher.pyw` / `K30pro/K30pro-auto.pyw` | K30 Pro 投屏主入口（桌面快捷方式 `K30pro Auto`）。 |
| `14pro-launcher.pyw` | 14 Pro 投屏主入口，与 K30 Pro 共用 `launcher_runtime.py`。 |
| `K30pro-usb-restore.bat` | 开机/计划任务（`K30pro-usb-restore_on_wifi`）及手动恢复脚本，通过 Wi-Fi ADB（`10.10.10.231:8888`）恢复 VBUS 并重置 K30 Pro USB gadget，把脱管的 USB ADB 拉回在线。 |
| `K30pro-usb-idle.bat` | 关机维护脚本，通过 Wi-Fi ADB 关闭 VBUS 充电并进入 Doze（Wi-Fi 不可用时先走 USB 开启 `tcpip 8888`）。 |
| `logs/` | 存放 `K30pro-unlock.log`、`14pro-unlock.log`、`K30pro-usb-restore-*.log`，可与 `voxmic.log` 和 `%TEMP%\adb.log` 交叉比对时间线。 |
