# Troubleshooting & Log Diagnosis Guide

[简体中文](doc/zh-CN/TROUBLESHOOTING.md) | **English**

This guide documents how to diagnose common VoxMic audio, ADB, WASAPI, and companion dictation issues directly from runtime logs and Windows/Android diagnostics.

## 1. Runtime Log Locations

| Component | Path | Notes |
|-----------|------|-------|
| **VoxMic** | `%LOCALAPPDATA%\VoxMic\voxmic.log` | Always enabled (even with `DebugConsole=0`), thread-safe, 2 MB auto-rotation (`voxmic.log.1`). |
| **VoxMic Config** | `%LOCALAPPDATA%\VoxMic\config.ini` | Check `Serial`, `Port`, `DemandMode`, `AlwaysHot`, `DenoiseBackend`. |
| **VoxType** *(optional companion)* | `%TEMP%\voxtype_asr_runtime.log` | Active when `diagnosticAudioMode != off` or Debug Mode is enabled. |
| **ADB Server** *(optional)* | `%TEMP%\adb.log` | Open with `FileShare::ReadWrite` while `adb.exe` is running. |

### Reading `[Stats]` in `voxmic.log`

```text
[Stats] state=streaming request=1 sessions=1/2 corrections=0
        source(recv=1843 idleDrop=501 push=1342)
        level(inPeak=12450 inZero=0 outPeak=0.382)
        render(recv=1342 drop=0 underrun=39 idleSilence=2622 queue=2 stall=0)
        proc=43us lat=21.0ms denoise=rnnoise dpdf(...)
```

- **`state` / `request` / `sessions`**: Demand Mode state (`idle-sleep`, `idle-hot`, `streaming`, `adb-lost`, `recovering`), `g_micRequested`, and `active/tracked` capture sessions on `CABLE Output`.
- **`source(recv / idleDrop / push)`**: 10 ms PCM blocks (960 bytes = 480 frames @ 48 kHz) received from Android, discarded while idle, and pushed to the ring buffer.
- **`level(inPeak / inZero / outPeak)`** *(per-window peak, reset each `[Stats]` emission)*:
  - `inPeak`: max `abs(int16)` (0–32768) received over TCP from Android before DSP.
  - `inZero`: count of incoming PCM blocks that were 100% digital zero.
  - `outPeak`: max `abs(float)` written to WASAPI after DSP & gain.
- **`render(recv / drop / underrun / idleSilence / queue / stall)`**: WASAPI render loop counters; `stall` increments on 2 s `WAIT_TIMEOUT` events and triggers endpoint reinitialization at `3`.

---

## 2. Quick Triage Matrix

### Case A: Phone shows "Forwarding", but Windows apps record silence / no audio

Use the **three-stage amplitude bisection** from `voxmic.log` and client capture metrics:

| Log Evidence | Fault Layer | Root Cause & Action |
|--------------|-------------|---------------------|
| `level(inPeak=0 inZero>0 outPeak=0.000)` while `source(recv)` increases | **Android (`AudioRecord`)** | Phone is sending digital silence (OEM background mic restriction, revoked mic permission, or another Android app holds audio focus). Inspect Android `dumpsys audio` / `RecordService`. |
| `level(inPeak>0 ... outPeak=0.000)` while `request=1` | **VoxMic DSP / RingBuffer** | Check `denoise`, `dpdf(degraded=1)`, `gain`, `render(drop / underrun / stall)`. |
| `level(inPeak>0 ... outPeak>0)` in `voxmic.log`, but client records `zero_ratio=1.0` | **VB-CABLE / Windows Audio** | Confirm `[WASAPI] Found VB-CABLE: CABLE Input` (not `WARNING: Using default render device`), verify `CABLE Input` and `CABLE Output` sample rate (48 kHz), unmuted state, and `LoopBack=1`. |
| `[Bridge] Socket stalled (initial-audio, 2.0s)` or `Socket closed by peer (eof)` or `wsa=10054` | **ADB Forward / Transport** | Stale forward or USB drop. VoxMic automatically clears `forwardPrepared`, runs `forward --remove` + recreate, and reconnects. Check cable/USB power if recurring. |
| `[ADB] Preferred USB device <serial> offline; falling back to same-device Wi-Fi transport <ip:port>` | **USB Drop -> Wi-Fi Fallback** | Pinned USB device disappeared (unplugged or ADB USB transport dropped), so VoxMic verified `ro.serialno` on the same phone's Wi-Fi ADB and took over without interrupting mic access. VoxMic automatically switches back to USB on idle once USB returns (`Preferred USB device <serial> back online; switching back`). |
| `[ADB] Preferred device <serial> not online (attached=[...]); waiting` / `[Tray] Notification (tone=2): <serial> - USB & Wi-Fi off` | **Dual-Path Disconnect (USB + Wi-Fi)** | Neither pinned USB nor same-device Wi-Fi ADB is reachable. VoxMic intentionally refuses to hijack another phone (`83bcffef`), raises an edge-triggered bottom-right warning toast (after 20s startup grace / 5s confirmation, or on mic press with 30s cooldown), and keeps retrying. Check cable, USB debugging, LAN, or companion `scrcpy` scripts below. |
| `[ADB] Health check failed (pinned=1 fallback=... online=... forward=... liveness=...)` | **ADB / Android Service** | `online=0` = transport offline; `forward=0` = forward missing; `liveness=1` (`Dead`) = Android `RecordService` was killed by OS. |
| `[WASAPI] Render error hr=0x...; reinitializing endpoint` | **WASAPI Endpoint / AudioSrv** | Audio service reset, device invalidation, or 3× `WAIT_TIMEOUT` (`0x80070102`). Confirm `[WASAPI] Endpoint recovered` follows. |

### Case B: Dictation hotkey (`CapsLock`) seems unresponsive, yet phone briefly flashes "Forwarding"

When a companion client like **VoxType** uses `CapsLock` long-press, it opens `CABLE Output` immediately on `KEYDOWN` (`BeginCaptureOnly()`). That activates `MicUsageMonitor` (`[MicSession] state=active` → `[Demand] requested=1`) and wakes the phone to "Forwarding" before the long-press timer expires. If `KEYUP` arrives early, VoxType discards the capture (`event=capture_pending_discarded`) without starting ASR.

Inspect `event=capture_pending_discarded` in `%TEMP%\voxtype_asr_runtime.log`:

| Log Pattern | Root Cause | Action |
|-------------|------------|--------|
| `reason=short_tap held_ms=<tiny, e.g. 5..120> capture_ms=<tiny>` while physically holding the key | **Hardware / wireless keyboard early `KEYUP`** (RF packet loss, USB 3.x interference, or USB HID power-saving / selective suspend) | Move wireless receiver to a **black USB 2.0 port** (isolated USB 2.0 host controller) and disable USB HID power management on that port instance. |
| `reason=short_tap held_ms=<near threshold>` | Key released just under `caps_lock_long_press_ms` | Lower the long-press threshold slightly in VoxType settings. |
| `capture_ms >> held_ms` or `event=capture_pending_open_slow open_ms>=100` | WASAPI open or UI message-loop stall | Check audio driver/endpoint health and system load. |
| `reason=interrupted` / `reason=session_lock` / `event=hotkey_ignored_session_state` | Focus change, shortcut edit suspend, or WTS session lock/disconnect | Not a microphone or keyboard hardware fault. |

---

## 3. Windows & Android Verification Commands (`pwsh`)

### Check ADB devices, forward, and Android service

```powershell
adb devices -l
adb forward --list
adb -s <serial> shell dumpsys activity services com.voxmic.source
adb -s <serial> logcat -d -t 50 -s RecordService RecordThread
```

### Check USB topology & disable HID / WinUSB power saving

> **Important**: Wireless dongles without a hardware USB serial number receive a **port-specific PnP instance ID** (e.g. `6&...`). Moving the receiver to a different USB port creates a new instance with Windows default power-saving enabled (`MSPower_DeviceEnable = True`, `EnhancedPowerManagementEnabled = 1`, `AllowIdleIrpInD3 = 1`). Re-check after moving ports, and check any intermediate USB hub.

```powershell
# 1. Inspect active USB keyboard/phone parent chain and controller
Get-PnpDevice -Status OK | Where-Object { $_.InstanceId -match '^USB\\VID_' } |
    Select-Object InstanceId, FriendlyName

# 2. Check WMI "Allow the computer to turn off this device to save power"
Get-CimInstance -Namespace root\wmi -ClassName MSPower_DeviceEnable |
    Where-Object { $_.InstanceName -match 'VID_24AE|ROOT_HUB|VID_174C|VID_05E3' } |
    Select-Object InstanceName, Enable

# 3. Verify active power plan USB selective suspend is Disabled (0x00000000)
powercfg /query SCHEME_CURRENT 2a737441-1930-4402-8d77-b2bebba308a3 48e6b7a6-50f5-4782-a5d4-53bb8f07e226
```

### Driver Sanity Notes

- **VB-Audio Virtual Cable (`vbaudio_cable64_win10.sys`)**: Ensure `CABLE Input` and `CABLE Output` both run at **48000 Hz**, unmuted, with no unexpected third-party APOs.
- **Phone ADB USB driver**: Older OEM ADB INFs (e.g. `LeMobile` `oem*.inf`) typically delegate via `Include=winusb.inf / Needs=WINUSB.NT` to Windows inbox `C:\Windows\System32\drivers\WinUSB.sys`. Verify the active kernel driver before uninstalling any OEM INF, and never remove it without a staged replacement INF.
- **WinUSB idle prevention**: Under `HKLM:\SYSTEM\CurrentControlSet\Enum\USB\VID_18D1&PID_4EE7\<serial>\Device Parameters`, setting `DeviceIdleEnabled=0`, `DefaultIdleState=0`, `UserSetDeviceIdleEnabled=0` prevents WinUSB idle suspend across ports (Android devices have hardware serials, so this key follows the phone across USB ports).

---

## 4. Companion External Scripts (`scrcpy`) — Read First on ADB Drops

> **Important**: On this machine, VoxMic shares the same Windows `adb.exe` server (`tcp:5037`, served from `C:\Users\kawae\OneDrive\Desktop\scrcpy-win64-v3.3.4\runtime\v5.1\adb.exe`) with the desktop `scrcpy` launchers and K30 Pro USB lifecycle scripts. Always inspect both repos when investigating ADB disconnects, `adbd` restarts, missing USB transports, or boot/shutdown USB state changes.

| Path (`C:\Users\kawae\OneDrive\Desktop\scrcpy-win64-v3.3.4\...`) | Role & Interaction with VoxMic |
|------------------------------------------------------------------|--------------------------------|
| `launcher_runtime.py` | Shared launcher/cleanup runtime for both K30 Pro (`42f159a4`) and 14 Pro (`83bcffef`). `run_post_launch_cleanup()` calls `ensure_adb_tcpip_port()` to check `getprop service.adb.tcp.port` before running `adb tcpip 8888`, avoiding needless `adbd` restarts (which drop `adb forward` and can trigger WinUSB re-enumeration misses). |
| `K30pro-launcher.pyw` / `K30pro/K30pro-auto.pyw` | K30 Pro scrcpy entrypoints (Desktop shortcut `K30pro Auto`). |
| `14pro-launcher.pyw` | 14 Pro scrcpy entrypoint sharing `launcher_runtime.py`. |
| `K30pro-usb-restore.bat` | Boot / scheduled-task (`K30pro-usb-restore_on_wifi`) and manual recovery helper that restores VBUS and resets the K30 Pro USB gadget over Wi-Fi ADB (`10.10.10.231:8888`) when USB ADB fails to enumerate. |
| `K30pro-usb-idle.bat` | Shutdown helper that puts K30 Pro into VBUS-disabled Doze over Wi-Fi ADB (enabling `tcpip 8888` over USB first if needed). |
| `logs/` | Contains `K30pro-unlock.log`, `14pro-unlock.log`, and `K30pro-usb-restore-*.log` for timeline correlation against `voxmic.log` and `%TEMP%\adb.log`. |
