# Plan: ADB USB 断连治本（scrcpy 幂等 `tcpip`）、VoxMic 同机 Wi-Fi 兜底与双路断连告警

- **Date**: 2026-12-25
- **Status**: Implemented & Verified（2026-12-25，待用户确认是否提交 git 或移入 `.plan/completed/`）
- **Scope**:
  1. `D:\GITHUB_melody0709\vox_mic\vox_mic`（VoxMic Windows 端代码、单测与文档）
  2. `C:\Users\kawae\OneDrive\Desktop\scrcpy-win64-v3.3.4`（外部关联的 scrcpy 启动器与单测）
  3. **手机端 Android App（`android_app/`）与 Magisk 模块：无需更新**（详见第 1.3 节）

---

> [!IMPORTANT]
> ## 外部关联目录提醒（后续排障与研究必看，避免盲目只查 VoxMic）
>
> 本机环境中，**VoxMic 与桌面 scrcpy 工具共用同一个 PC 侧 `adb.exe` server（`tcp:5037`，实际常驻进程为 `C:\Users\kawae\OneDrive\Desktop\scrcpy-win64-v3.3.4\runtime\v5.1\adb.exe`）**，且该目录里的脚本会直接操作 K30 Pro（`42f159a4` / `10.10.10.231:8888`）与 14 Pro（`83bcffef` / `10.10.10.230:8888`）的 `adbd`、USB 模式、VBUS 供电和 Wi-Fi ADB 端口。
>
> 以后排查 VoxMic 的 **ADB 掉线、`adb forward` 丢失、`adbd` 频繁重启、开机 USB 未枚举** 等问题时，**务必同步读取以下目录中的脚本与日志，避免盲目只查 VoxMic 仓库**：
>
> - **外部关联根目录**: `C:\Users\kawae\OneDrive\Desktop\scrcpy-win64-v3.3.4`
>   - `launcher_runtime.py`：K30 Pro 与 14 Pro 共用的启动/退出清理逻辑（`run_post_launch_cleanup()` 控制退出后的 `tcpip 8888` 与 `disconnect`）。
>   - `K30pro-launcher.pyw` / `K30pro/K30pro-auto.pyw`：K30 Pro 投屏主入口（桌面快捷方式 `K30pro Auto`）。
>   - `14pro-launcher.pyw`：14 Pro 投屏主入口（与 K30 Pro 共用 `launcher_runtime.py`）。
>   - `K30pro-usb-restore.bat`：开机/计划任务（`K30pro-usb-restore_on_wifi`）及手动恢复 K30 Pro USB ADB 的脚本（通过 Wi-Fi ADB 恢复 VBUS 并重置 USB gadget）。
>   - `K30pro-usb-idle.bat`：关机脚本（通过 Wi-Fi ADB 关闭 VBUS 充电并强制 Doze，Wi-Fi 不可用时回退 USB 开启 `tcpip 8888`）。
>   - `logs/`：`K30pro-unlock.log`、`14pro-unlock.log`、`K30pro-usb-restore-*.log`，可与 `%LOCALAPPDATA%\VoxMic\voxmic.log`、`%TEMP%\adb.log` 交叉对齐时间轴。

---

## 1. 问题背景、根因复盘与手机端核查

### 1.1 故障三环因果链（2026-12-25 15:02）
1. **源头诱因（scrcpy 退出清理）**：
   - 用户每天会在 K30 Pro 和 14 Pro 上多次反复开关 scrcpy。
   - 原本在 `launcher_runtime.py` 的 `run_post_launch_cleanup()` 中写了无条件 `adb -s <id> tcpip 8888`，初衷是**手机重启后插线连一次即可激活 Wi-Fi ADB `8888` 端口**（实测两台手机 `persist.adb.tcp.port` 均为空，且 14 Pro 无 root）。
   - 但该逻辑未检查当前是否已经是 `8888`，导致**每一次关闭 USB 模式 scrcpy 都强制重启手机 `adbd`**（两天内触发 9 次），反复清空 VoxMic 的 `adb forward`、踢断 USB 与 Wi-Fi 两条传输，也会打断 14 Pro 后台 ADB 脚本。
2. **偶发放大（Windows `adb server` 漏挂 USB）**：
   - `2026-12-25 15:02:09` 关闭 `K30pro Auto` 触发第 9 次 `adbd` 重启后，虽然 Windows PnP 于 `15:02:10` 重新枚举了 `USB\VID_18D1&PID_4EE7\42F159A4`（`Status=OK`、`D0`），手机端 `adbd` 与 `com.voxmic.source/.RecordService`（PID `5014`，已连续存活 3 天）也全部正常，但 PC 侧 `adb.exe` server 漏挂了 USB transport，`42f159a4` 从 `adb devices` 中消失，仅同机 Wi-Fi ADB `10.10.10.231:8888` 恢复在线。
3. **恢复缺口（VoxMic 无同机 Wi-Fi 兜底，且双路失联无显性提示）**：
   - `config.ini` 固定 `Serial=42f159a4`，`adb_helpers::selectTargetDevice()` 严格比对字符串以避免串机到 `83bcffef`（14 Pro）。
   - 当 `42f159a4` 离线（或用户拔掉数据线）时，即使同一台手机的 Wi-Fi ADB（`10.10.10.231:8888`，`ro.serialno=42f159a4`）在线，VoxMic 也不会用它顶上，一直停留在 `adb-lost`；同时界面上只有托盘图标变灰，缺乏明确的双路断连告警提示。

### 1.2 核心目标与约束
- **保留手机重启后自动激活 Wi-Fi `8888` 的能力**，但不允许在 `8888` 已激活的情况下反复重启 `adbd`（同时服务 K30 Pro 和无 root 的 14 Pro）。
- **VoxMic 策略**：**有 USB 优先 USB；USB 断连或拔线时自动切到同一台手机的 Wi-Fi ADB 顶上；USB 回归后在空闲时自动无感切回 USB**；绝不串机到 14 Pro。
- **双路均不可达时给出清晰、非侵入、防刷屏的错误提示**，避免用户说话时完全不知道麦克风已失联。
- **文档关联落地**：把 `scrcpy-win64-v3.3.4` 目录和关键脚本正式写入 VoxMic 文档，防止后续排查盲目只看单边仓库。

### 1.3 手机端 Android App 是否需要更新？**不需要**
实机核查 K30 Pro（`42f159a4`）与仓库状态：
1. **已是最新版本**：手机端已安装的 `com.voxmic.source` 为 `v0.7.5`（`versionCode=18`），Magisk 常驻模块 `voxmic_source_persistent` 也为 `v0.7.5`（`SYSTEM | PERSISTENT`），与仓库 `android_app/app/build.gradle` 完全一致，且 `android_app/` 与 `packaging/magisk/` 无未同步改动。
2. **传输层对 Android App 完全透明**：`RecordThread.java` 只监听手机本机抽象 UNIX 套接字 `LocalServerSocket("voxmicsource")`（`localabstract:voxmicsource`）；PC 端无论通过 USB ADB（`-s 42f159a4`）还是 Wi-Fi ADB（`-s 10.10.10.231:8888`）执行 `adb forward tcp:27183 localabstract:voxmicsource`，转发到手机端的都是同一个本地 socket，App 完全无感知。
3. **结论**：本次改造**无需修改 Java 代码、无需重编 APK、无需重刷 Magisk 模块**。

---

## 2. 详细改造方案

### Part A：`scrcpy-win64-v3.3.4` 幂等 `tcpip 8888` 改造（治本）

**目标文件**：
- `C:\Users\kawae\OneDrive\Desktop\scrcpy-win64-v3.3.4\launcher_runtime.py`
- `C:\Users\kawae\OneDrive\Desktop\scrcpy-win64-v3.3.4\test\test_cleanup_tcpip.py`（新增离线单元测试）

**具体设计**：
1. 在 `launcher_runtime.py` 顶部可调配置区新增常量（附简短中文注解，遵守该仓库 `AGENTS.md` 规范）：
   - `ADB_TCPIP_PORT = "8888"`：USB 退出清理阶段需要确保已开启的 Wi-Fi ADB 端口。
   - `ADB_TCPIP_CHECK_TIMEOUT_SECONDS = 2.0`：检查 `service.adb.tcp.port` 的超时时间。
2. 新增工具函数：
   - `get_adb_tcpip_port(adb_exe, device_id, *, timeout=ADB_TCPIP_CHECK_TIMEOUT_SECONDS) -> str | None`：
     执行 `[adb_exe, "-s", device_id, "shell", "getprop", "service.adb.tcp.port"]`（argv 形式，禁用 `shell=True`）。
     - 成功返回去除首尾空白的字符串（如 `"8888"`、`""`、`"-1"`）；
     - 命令执行失败或超时返回 `None`。
   - `ensure_adb_tcpip_port(adb_exe, device_id, port=ADB_TCPIP_PORT) -> bool`：
     - 若 `current == str(port)`（已是 `"8888"`）：**直接跳过**，返回 `False`（不重启 `adbd`）。
     - 若 `current is None`（设备已离线或超时）：不盲目再发 `tcpip`，直接返回 `False`，避免退出卡顿。
     - 若 `current != str(port)`（如手机刚重启返回 `""`，或 `K30pro-usb-restore.bat` 走软重插返回 `"-1"`）：执行 `adb -s <device_id> tcpip 8888`，返回 `True`。
3. 在 `run_post_launch_cleanup()` 中替换无条件调用：
   - 原逻辑：`if connection_mode == "USB" and session_started: run_adb(adb_exe, [*device_args, "tcpip", "8888"], capture=False)`
   - 新逻辑：`if connection_mode == "USB" and session_started: ensure_adb_tcpip_port(adb_exe, device_id)`
4. **不动** `K30pro-usb-restore.bat`、`K30pro-usb-idle.bat` 及 `K30pro/` 快捷入口（保持绝对路径和计划任务完全不变）。

**边界行为表**：

| 场景 | `getprop service.adb.tcp.port` | 动作 | 是否重启 `adbd` |
|------|--------------------------------|------|-----------------|
| 平时已激活 Wi-Fi ADB，高频开关 scrcpy | `"8888"` | 跳过 | **否**（VoxMic 不断流，14 Pro 脚本不被踢） |
| 手机刚重启，首次插线用完 scrcpy | `""` | 执行 `adb tcpip 8888` | 是（仅此一次激活 Wi-Fi 通道） |
| `K30pro-usb-restore.bat` 走过软重插 | `"-1"` | 执行 `adb tcpip 8888` | 是（恢复 Wi-Fi 通道） |
| 关窗前设备已拔线 / 命令超时 | `None` | 跳过 | 否（快速结束清理，不卡死） |
| Wi-Fi 模式或 `session_started=False` | 不查询 | 沿用现有逻辑 | 否 |

---

### Part B：`vox_mic` 同机 Wi-Fi ADB 自动兜底 + 记忆地址重连 + USB 回归自动切回

**目标文件**：
- `src/adb_control_helpers.h`
- `src/adb_control.h` / `src/adb_control.cpp`
- `src/main.cpp`
- `tests/adb_control_helpers_test.cpp`

**具体设计**：

1. **纯逻辑判定（`src/adb_control_helpers.h`，全部可离线单测）**：
   - `isNetworkAdbSerial(std::string_view serial)`：判断是否为网络 ADB 传输标识（含 `:` 的 `ip:port` 形式，或包含 `_adb-tls-connect._tcp` 等 mDNS 形式）。
   - `parseWifiEndpointFromShell(std::string_view output)`：从单次合并只读 shell 输出解析 `(tcpPort, wlanIpv4)`，仅当端口在 `1..65535` 且为合法 IPv4 时拼出 `<ip>:<port>`（如 `10.10.10.231:8888`），否则返回空字符串。
   - `collectNetworkFallbackCandidates(devices, preferredSerial)`：仅提取在线的网络 ADB 候选设备（跳过所有非网络 USB 设备，杜绝探查或误连 `83bcffef`）。

2. **USB 在线时自动记住同机 Wi-Fi 地址（零配置，仅存内存）**：
   - 当 `ADBControl` 选中了固定的 USB serial（`!preferredSerial.empty() && !isNetworkAdbSerial(preferredSerial)`）且设备已就绪时，执行一次轻量只读探测（单条 shell，超时 800ms，失败不影响主流程）：
     `getprop service.adb.tcp.port` + `ip -f inet addr show wlan0`
   - 若解析出有效 `<ip>:<port>`（如 `10.10.10.231:8888`），记录为 `m_lastKnownWifiEndpoint` 并写日志：
     `[ADB] Learned fallback Wi-Fi endpoint for 42f159a4: 10.10.10.231:8888`
   - **不修改 `config.ini` schema**，不增加用户配置负担。

3. **USB 离线 / 拔线时的同机 Wi-Fi 自动兜底（`ADBControl::init()`）**：
   - **第一优先级（USB 原通道）**：若 `preferredSerial`（如 `42f159a4`）在 `adb devices` 中在线 → 直接选中，`m_usingFallback = false`。
   - **第二优先级（已在线的同机网络 ADB）**：若 `preferredSerial` 离线且本身是 USB serial：
     - 遍历 `adb devices` 中所有满足 `isNetworkAdbSerial(d)` 的设备；
     - 查内存缓存 `m_serialnoCache[d]`（TTL 30 秒，避免每 3 秒对 14 Pro 的 `10.10.10.230:8888` 反复起 adb 子进程）；未命中或过期时执行 `adb -s <d> shell getprop ro.serialno`（800ms 超时，响应 `m_stop`）；
     - 仅当 `ro.serialno == preferredSerial` 时选中 `<d>`，`m_usingFallback = true`，记录日志：
       `[ADB] Preferred USB device 42f159a4 offline; falling back to same-device Wi-Fi transport 10.10.10.231:8888`
   - **第三优先级（记忆地址自动 `adb connect`）**：若当前 `adb devices` 中尚无匹配的网络设备，但存在 `m_lastKnownWifiEndpoint`（例如之前 Wi-Fi scrcpy 关窗做过 `adb disconnect` 或开机后未手动 connect）：
     - 受冷却时间控制（每 15 秒最多尝试 1 次，避免手机真离网时高频阻塞）；
     - 执行 `adb connect <m_lastKnownWifiEndpoint>`（1500ms 超时，响应 `m_stop`），连接成功后再走一遍 `ro.serialno == preferredSerial` 校验（防 DHCP IP 漂移串到别的设备）；
     - 校验通过则选中并置 `m_usingFallback = true`。
   - **全部失败**：返回 `false`，进入 `BRIDGE_ADB_LOST`（并触发 Part C 的双路失联状态与告警判定）。

4. **USB 回归后空闲自动切回（`maintainAudioSource()` in `src/main.cpp`）**：
   - 在 `ready && !repair` 的 15 秒空闲健康检查中（此时保证 `!state.socketConnected.load()`，**绝不打断正在说话/录音的会话**）：
     - 若 `adb.isUsingFallback()` 且检测到 `adb.isDeviceOnline(cfg.serial)` 为 `true`：
       1. 打印日志：`[ADB] Preferred USB device 42f159a4 back online; switching back from 10.10.10.231:8888`；
       2. 清理 Wi-Fi 侧旧 `forward`（`adb.cleanup(cfg.port)`，best-effort）；
       3. 触发本轮 `recover` 切回 `cfg.serial`（`forceRefresh = true`），重建 USB `forward` 并置 `m_usingFallback = false`。
     - 若仍处于 Wi-Fi 兜底且 USB 未回来：对当前 `adb.selectedSerial()` 正常检查 `online + verifyForward + liveness`，一切正常则维持兜底就绪。
   - **行数控制**：绝大部分逻辑收敛在 `adb_control_helpers.h` 和 `adb_control.cpp`，`src/main.cpp` 仅增约 15～25 行（当前 609 行，远低于 664 行守卫上限）。

---

### Part C：USB 与 Wi-Fi 双路断连时的报错提示设计

**设计原则**：
- **不用阻塞弹窗 `MessageBox`**：不抢焦点、不阻塞 UI 消息泵、不堆叠确认窗。
- **托盘常驻状态 + 非侵入系统气球/通知（`Shell_NotifyIcon` `NIF_INFO`）**，所有托盘 UI 更新统一放到 UI 主线程（通过消息/定时器消费原子状态快照），同时消除原本后台线程直接改 `NOTIFYICONDATA` 的潜在竞态。

**目标文件**：
- `src/tray_icon.h` / `src/tray_icon.cpp`
- `src/main.cpp`

**具体体验设计**：
1. **常驻托盘 Tooltip（鼠标悬停随时可见）**：
   - 正常 USB：`VoxMic - Streaming (USB: 42f159a4)` / `VoxMic - Idle (USB: 42f159a4)`
   - Wi-Fi 兜底中：`VoxMic - Streaming (Wi-Fi: 10.10.10.231:8888)` / `VoxMic - Idle (Wi-Fi: 10.10.10.231:8888)`
   - 双路均断开：`VoxMic - Disconnected (USB & Wi-Fi offline: 42f159a4)`
2. **双路失联系统通知（防误报、防刷屏、开麦必知）**：
   - **冷启动宽限期（20 秒）**：刚开机启动时等计划任务 `K30pro-usb-restore.bat` 恢复 USB（实测约 10 秒），不弹误报。
   - **双路断连确认阈值**：进入 `BRIDGE_ADB_LOST` 持续达到 **5 秒**（USB 与 Wi-Fi 均经过至少 2 轮确认不可达）后，弹 **1 次** `NIIF_WARNING` 警告通知，明确提示 USB 与 Wi-Fi ADB 均无法连接、正在后台自动重试，请检查数据线/USB 调试/局域网。
   - **空闲不刷屏，主动开麦可复提醒**：
     - 空闲状态下整个断连周期只弹 1 次；
     - 若断连期间用户按下语音键触发 `micRequested=1`，且距离上次提示已超过 **30 秒冷却期**，立即再弹 1 次提醒，让用户明确知道为何无声。
   - **恢复通知（闭环）**：仅当本轮曾经弹过断连警告，重新连接成功后弹 **1 次** `NIIF_INFO` 通知告知已恢复（标明恢复自 USB 还是 Wi-Fi），并重置告警状态。
3. **编码安全注意事项**：
   - 现有 `tray_icon.cpp` 使用 ANSI 版 `NOTIFYICONDATAA` / `Shell_NotifyIconA`，而工程编译参数为 `/utf-8`。
   - 若通知文案采用**英文 ASCII**（与现有托盘菜单一致），直接沿用现有接口零编码风险；若采用**中文文案**，则将 `TrayIcon` 升级为 `NOTIFYICONDATAW` / `Shell_NotifyIconW`（宽字符 UTF-16）以彻底避免乱码。（见第 5 节待确认项）

---

### Part D：VoxMic 文档同步更新（关联 scrcpy 目录与新机制）

**目标文件**：
1. `TROUBLESHOOTING.md` 与 `doc/zh-CN/TROUBLESHOOTING.md`：
   - 新增「**外部关联工具与脚本（`scrcpy`）**」小节，明确记录目录 `C:\Users\kawae\OneDrive\Desktop\scrcpy-win64-v3.3.4` 及其关键脚本（`launcher_runtime.py`、`K30pro-launcher.pyw`、`14pro-launcher.pyw`、`K30pro-usb-restore.bat`、`K30pro-usb-idle.bat`、`logs/`）；
   - 记录共享 `adb.exe` server 与 `adb tcpip 8888` 重启 `adbd` 导致 USB 脱管的排查路径；
   - 在速查表中补充 **Wi-Fi 兜底切换、USB 回归切回、双路失联告警** 对应的 `voxmic.log` 关键字。
2. `ARCHITECTURE.md` 与 `doc/zh-CN/ARCHITECTURE.md`：
   - 更新 `adb_control.h/cpp` 与 `tray_icon.h/cpp` 职责表，记录同机 Wi-Fi 兜底、`ro.serialno` 校验缓存、记忆 IP 自动 `adb connect`、USB 回归切回及主线程托盘告警机制；
   - 添加指向 `TROUBLESHOOTING.md` 外部 `scrcpy` 关联说明的链接。
3. `AGENTS.md`：
   - **严守 145 行架构上限**（当前 145/145 行）：在不增加总行数的前提下，在 `Documentation Map` 的 `TROUBLESHOOTING.md` 行内直接标注其包含外部 `scrcpy` 关联脚本目录（`C:\Users\kawae\OneDrive\Desktop\scrcpy-win64-v3.3.4`），确保未来任何新会话加载 `AGENTS.md` 时第一时间就能看到关联提醒。

---

## 3. 架构守卫与边界检查

| 守卫项 | 约束 | 本方案情况 |
|--------|------|-----------|
| `vox_mic/AGENTS.md` | `<= 145` 行 | 原地微调描述，严格维持 `<= 145` 行 |
| `vox_mic/src/main.cpp` | `<= 664` 行 | 当前 609 行，预计增至 ~630 行 |
| `MaxExternTotal` / `MaxU8Literals` | `0` / `0` | 全部走 `g_appState` 或内部成员，不使用 `extern` / `u8""` |
| `MaxBareThreads` | `<= 3` | 不新增裸 `std::thread` |
| RT 音频线程红线 | 零堆分配、零日志 | 所有 ADB / 兜底 / 告警均在 `adbWorker` 与 UI 主线程，不触碰 WASAPI 渲染热路径 |
| Android App / Magisk | 不动 | 实测已是 `v0.7.5 (versionCode=18)`，与 Wi-Fi ADB 转发天然兼容 |
| `scrcpy` 入口稳定性 | 不移动/改名根目录 `.pyw`/`.bat` | 仅修改 `launcher_runtime.py` 并在 `test/` 新增测试 |
| Git 纪律 | 不擅自 `add`/`commit`/`push` | 改完汇报完整改动清单；现有 `12-23` 未提交改动保持不动 |

---

## 4. 实施与验证步骤（审核通过后执行）

1. **实施 Part A（`scrcpy-win64-v3.3.4`）**：
   - 修改 `launcher_runtime.py` 并新增 `test/test_cleanup_tcpip.py`；
   - 运行 `test/test_cleanup_tcpip.py`、`test/test_k30_unlock.py` 与 `.\tools\verify-runtime.ps1`；
   - 实机验证 K30 Pro 开关窗（若 14 Pro 当时无后台脚本运行再视情况验证 14 Pro）：确认窗口正常显示、无控制台弹窗、关窗后 `service.adb.tcp.port` 保持 `8888` 且 `%TEMP%\adb.log` 无 `42f159a4` 断连、VoxMic `forward` 不断开。
2. **实施 Part B + Part C（`vox_mic`）**：
   - 修改 `adb_control_helpers.h`、`adb_control.h/.cpp`、`tray_icon.h/.cpp`、`main.cpp` 与 `tests/adb_control_helpers_test.cpp`；
   - 停止旧 `voxmic.exe`，运行 `build.bat`（增量编译 + 架构守卫 + 布局校验）与 `ctest`；
   - 启动新 `voxmic.exe`，实机验证 USB 优先、记忆 Wi-Fi endpoint 日志、Wi-Fi 兜底与回切、双路失联通知。
3. **实施 Part D（文档同步）**：
   - 更新 `TROUBLESHOOTING.md`、`doc/zh-CN/TROUBLESHOOTING.md`、`ARCHITECTURE.md`、`doc/zh-CN/ARCHITECTURE.md`、`AGENTS.md`；
   - 重跑 `scripts/check_architecture.ps1` 确认全绿。

---

## 5. 审核决议与实测验证结果（2026-12-25，已归档至 `v0.7.6` / `scrcpy 1.0.1`）

- **用户确认项**：① 托盘/告警文案采用英文 ASCII；② USB 掉线切到 Wi-Fi 兜底与 USB 回归时均弹出轻量提示；③ 采用方案 1B 自绘暗黑右下角 Toast（统一 `232×48 DIP`、10 DIP 绿/蓝/红三色条、6s/8s 停留、PerMonitorV2 150% 缩放）；④ 授权对 K30 Pro 做 3 轮真实开关窗测试。
- **审查加固**：修复 `maintainAudioSource` 极端超时 `detach` 时访问 `g_appState.trayIcon` 的潜在 UAF（改为通过 `shared_ptr<AdbWorkerState>` 转交 `audioBridgeThread`）；修复 `adb connect` 成功后清除同地址负缓存的延迟边界。
- **验证结果**：
  - `scrcpy-win64-v3.3.4`（`v1.0.1`）：16/16 离线单测通过，`tools/verify-runtime.ps1` 全绿；K30 Pro 3 轮真实开关 `K30pro-auto.pyw`（6s 停留 / 8s 间隔）`3/3` 成功（平均 `2703ms`，`0` 控制台弹窗），全程 `adbd` PID 未变、`42f159a4 tcp:27183` 零中断。
  - `vox_mic`（`v0.7.6` / `versionCode=19`）：`scripts/check_architecture.ps1`、`build.bat`、`validate_build_layout.ps1`、全部 4 项单测与实机拔线/插线 Wi-Fi 兜底 + USB 自动切回全通过。
