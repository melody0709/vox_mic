# Architecture

[简体中文](doc/zh-CN/ARCHITECTURE.md) | **English**

## Data Flow

```
Android Phone Microphone (48000Hz/Mono/int16)
    |
VoxMic Source App (DEFAULT source + optional NS/AEC/AGC)
    | USB ADB
ADB Forward (tcp:27183)
    | TCP (960 bytes/block = 480 frames)
voxmic.exe
    +-- MicUsageMonitor Thread (per-session events + 200ms reconciliation)
    |       +-> g_micRequested (atomic<bool>)
    |
    +-- Socket Receive Thread (On-demand connection: idle 5s disconnect, connect ~0.4ms measured)
    |       |   recvExact(960) -> g_micRequested ? push : discard
    |       |
    |   SPSC Lock-free Ring Buffer (128 blocks x 960 bytes)
    |       int16 -> float32 (480 frames)
    |           |
    |   +---------------------------------------------+
    |   |  DSP Pipeline (src/dsp/)                    |
    |   |  1. Selected denoiser: RNNoise or DPDFNet   |
    |   |  2. HPF 80Hz BiQuad IIR                     |
    |   |  3. EQ 6-band (Presence/Bass Cut adj.)      |
    |   |  4. RMS Compressor (3:1, 5ms/50ms)          |
    |   |  5. Peak Limiter (-1dBFS)                   |
    |   +---------------------------------------------+
    |           |
    +-- WASAPI Event-driven Render Thread (ratio=1.0 passthrough + Gain)
            |
    VB-CABLE Input (48000Hz/Stereo)
            |
    VB-CABLE Output
            |
    Windows Applications (Zoom, Teams, Sound Recorder, Voice Input)
```

## Source File Overview

| File | Responsibility |
|------|---------------|
| `main.cpp` | Entry point, main window creation (modeless), bridge thread (Always Hot), monitor thread, stats timer (with `inPeak`/`inZero`/`outPeak` level telemetry), DSP atomic variable sync |
| `wasapi_output.h/cpp` | WASAPI event-driven init, render loop, Gain + DSP pipeline injection, QPC timing, lock-free `renderPeakMilli`, and endpoint self-healing on `FAILED(hr)` or 3x `WAIT_TIMEOUT` |
| `device_enum.h/cpp` | WASAPI device enumeration, VB-CABLE lookup |
| `ring_buffer.h` | Lock-free SPSC ring buffer (consumer-safe `discard()` used on render recovery) |
| `socket_client.h/cpp` | Winsock2 TCP client (`waitForData`, `SO_RCVTIMEO`, `lastError()`) |
| `adb_control.h/cpp` | ADB commands, USB-first device selection with same-device Wi-Fi ADB fallback (`ro.serialno` verified + cached, learned `wlan0` endpoint auto-`adb connect`, idle switch-back to USB; never hijacks another phone), headless `RecordService` launch (with `MainActivity` fallback), liveness probe (`adb_control_helpers.h`), verified port forwarding & `refreshForward()` (**CreateProcess + CREATE_NO_WINDOW**, no flicker) |
| `runtime_paths.h/cpp` | Executable / mutable data directory resolution (`%LOCALAPPDATA%\VoxMic`), legacy `config.ini` migration, `LogPath()` |
| `runtime_log.h/cpp` | Thread-safe rolling runtime log (`%LOCALAPPDATA%\VoxMic\voxmic.log`, 2 MB rollover, shutdown-safe; never called on RT render hot path) |
| `tray_icon.h/cpp` | System tray + context menu (includes gray version number), UI-thread-marshalled status tooltip (`USB` / `Wi-Fi` / `Disconnected`) and edge-triggered fallback / dual-path disconnect notifications |
| `toast_popup.h/cpp` | DPI-aware, focus-safe (`WS_EX_NOACTIVATE`), Win32 GDI bottom-right floating notification card (semantic blue/teal/red accent bar, click-to-dismiss & auto-dismiss) |
| `config.h/cpp` | config.ini persistence (**20 fields**) |
| `settings_dialog.h/cpp` | **Main window** GUI (device/network/app/audio/DSP/Debug, modeless persistent window) |
| **`mic_usage_monitor.h/cpp`** | One-time session bootstrap, event-driven session discovery, tracked-state reconciliation, Demand Mode debounce/fail-open policy |
| **`mic_session_state.h`** | Identity-aware, idempotent capture-session activity tracker used by the monitor and regression test |
| **`dsp/biquad.h`** | BiQuad IIR (HPF/LowShelf/Peak/HighShelf) |
| **`dsp/pipeline.h`** | DSP chain scheduling (RNNoise/DPDFNet->HPF->EQ->Comp->Limiter) |
| **`dsp/dpdfnet_processor.h/cpp`** | Optional pinned-header sherpa-onnx C ABI loader, worker thread, epoch reset/watchdog, and 480-sample FIFO adapter |
| **`dsp/rnnoise/` (27 files)** | Official RNNoise v0.2 source + pre-generated model (from werman fork) |

## DSP Pipeline Details

```
480 frames float32[] input
    |
[1] Selected denoiser <- g_nrEnabled + DenoiseBackend control
    - RNNoise: rnnoise_process_frame(st, out, in), adjustable `NR Strength`
    - DPDFNet: 48 kHz online ONNX model on a dedicated worker; variable API output is buffered into fixed 480-sample blocks
    - New-epoch input is reset and processed using its own tag; old-tagged or superseded input/result blocks are discarded without entering the active FIFO
    - DPDFNet DLL/model/ABI failure or worker stall falls back to RNNoise without stopping the audio path
    - Malformed, oversized, or non-finite model output hard-fails the session before FIFO insertion
    - At reset, up to four empty 10ms blocks are allowed for model context; three consecutive steady-state empty blocks mark the worker degraded and use RNNoise
    - 3-layer GRU (96+96+96), 22 Bark bands, 85KB quantized weights
    - Per-band independent gain + comb filtering + VAD probability
    - Latency: 10ms (one frame)
    |
[2] HPF: Biquad 80Hz 12dB/oct  <- always active
    |
[3] EQ 6-band:  <- g_eqEnabled control
    - 120Hz LowShelf (eqBassCut)
    - 250Hz Peaking (0.5xBassCut)
    - 2.5kHz Peaking (eqPresence)
    - 3.2kHz Peaking (0.6xPresence)
    - 8kHz HighShelf (+1.5dB)
    |
[4] RMS Compressor:  <- g_compressorEnabled control
    - -18dBFS threshold, 3:1 ratio, 6dB soft knee
    - 5ms attack, 50ms release, +5dB makeup
    |
[5] Peak Limiter: -1dBFS  <- always active
    |
480 frames float32[] output -> Gain -> Interpolation -> Stereo -> WASAPI
```

## DSP Parameter Configuration

| Parameter | Default | Atomic Variable | Settings |
|-----------|---------|-----------------|----------|
| NR Enable | true | `g_nrEnabled` | checkbox |
| Denoise Backend | `rnnoise` | `g_denoiseBackend` / `DenoiseBackend` | RNNoise or DPDFNet combo |
| EQ Enable | true | `g_eqEnabled` | checkbox |
| Presence | +3.0 dB | `g_eqPresence` | slider 0-6dB |
| Bass Cut | -3.0 dB | `g_eqBassCut` | slider -6-0dB |
| Comp Enable | true | `g_compressorEnabled` | checkbox |

`NR Strength` is preserved in `config.ini` for RNNoise compatibility and is disabled in the UI when DPDFNet is selected. When NR is disabled, the effective backend is `off`; the requested backend remains persisted and is applied again when NR is enabled. The requested backend also remains persisted when DPDFNet resources are unavailable; the effective backend is reported separately and remains RNNoise until a fresh prepare succeeds. `g_dpdfnetDegraded` distinguishes a ready-but-stalled worker from a missing runtime and is cleared for a retry at the next stream reset. DPDFNet's online API does not expose a model-strength slider; VoxMic pins the 48 kHz `dpdfnet2_48khz_hr` model, CPU provider, one inference thread, and debug off. Those are packaging/developer choices, not Settings controls.

## Phase 3+8: On-demand Activation + Event-driven

| Parameter | Value | Atomic Variable | Thread |
|-----------|-------|-----------------|--------|
| Monitor detection | Per-session COM events + 200ms reconciliation | `g_micRequested` | monitor |
| Streaming gate | discard when `!g_micRequested` | `g_micStreaming` | bridge -> tray |
| Detection latency | Immediate event; <=200ms missed-event repair | `g_micOnTick` | monitor -> bridge |
| Deactivation grace | 400ms after the final session becomes inactive | `g_micRequested` | monitor |
| Demand Mode toggle | Tray context menu, persisted to registry | `g_demandMode` | tray -> monitor |
| Idle ring buffer reset | 5s (50 x 100ms) | -- | bridge |
| Socket idle disconnect | 5s (500 blocks) Always Hot OFF | `g_alwaysHot` | bridge |
| Socket stall disconnect | 2.0s initial-audio (20 x 100ms) / 5.0s mid-stream (50 x 100ms) | -- | bridge |

## Thread Model

```
main thread:         Message pump + SetTimer(stats, 5s)
monitor thread:      Owns the MTA COM apartment; one-time enumeration + event-driven discovery + 200ms tracked-session GetState reconciliation
ADB worker:          Start and verify the source, maintain the forward, and retry recovery independently of capture
bridge thread:       On-demand socket connection (disconnect after 5s idle) -> g_micRequested gate -> ring buffer push/discard
render thread:       Event-driven ring buffer pop -> int16->float -> DspPipeline -> WASAPI write
DPDFNet worker:      tagged SPSC input queue -> epoch-aware reset -> sherpa-onnx Run() -> validated tagged output FIFO -> fixed 480-sample blocks; failed worker blocks until stop; no DLL/model I/O on render
```

The watchdog cannot cancel a native `Run()` call that never returns. Such a call remains a known shutdown limitation; the current implementation never detaches the worker before releasing its denoiser/DLL resources. A future process-isolated adapter is required for hard cancellation.

## Latency Budget

| Component | Latency |
|-----------|---------|
| Android ADC + HAL | ~10ms |
| AudioRecord read (480fr) | ~10ms |
| ADB + Socket | ~2ms |
| Ring Buffer | ~10ms (1-2 blocks) |
| RNNoise + EQ + Comp + Limiter | ~50us (measured) |
| DPDFNet worker inference | ~1.7ms EMA in the reference smoke test; reset warm-up is bounded and stalled output downgrades to RNNoise |
| WASAPI Buffer | ~11ms (VB-CABLE 22ms half-buffer) |
| VB-CABLE | ~3ms |
| **Total** | **~40ms** (measured) |

## WASAPI Event-driven

```
CreateEventEx -> SetEventHandle -> Pre-fill silence -> Start
  |
WaitForSingleObject(hEvent, 2000) -> GetCurrentPadding -> Calculate available frames
  |
Inner while: pop ring buffer -> int16->float -> DspPipeline.process() -> Gain -> ReleaseBuffer
  |
Stop
```

## Android App Communication

DSP parameters (NR/EQ/Presence/BassCut/Comp) are processed on the Windows side only, no communication with Android.

The Windows ADB worker passes NS/AEC/AGC flags to `RecordService`. Only callers with Android's `DUMP` permission can invoke the exported service. The worker verifies the stream listener through `/proc/net/unix` or the service's diagnostic dump. It falls back to `MainActivity` if headless startup fails. Older sources that lack a supported readiness probe are reported as unverified until PCM arrives.

`RecordService` uses `START_STICKY` and restores the effect flags from `SharedPreferences`. `RecordThread` owns the listener, accepted socket, recorder and effects. It stops capture on disconnect and keeps the stopped recorder for the next connection. It releases all resources before handing a restart back to the service.

## Optional DPDFNet Runtime

The default build (`build.bat`) embeds RNNoise only. The source-controlled DPDFNet payload is kept under `third_party/dpdfnet/` (large model/DLL files use Git LFS):

```
third_party/dpdfnet/
├─ include/sherpa-onnx/c-api/c-api.h
├─ model/dpdfnet2_48khz_hr.onnx
├─ runtime/sherpa-onnx-c-api.dll
├─ runtime/onnxruntime.dll
├─ runtime/onnxruntime_providers_shared.dll
└─ metadata.json
```

After cloning, run `git lfs pull`. `build.bat --dpdfnet` verifies the vendored files, stages them under `build/cmake/x64-release/_deps/dpdfnet`, and installs the DLLs under the executable directory plus the model under `models/`. CMake compiles the adapter against that pinned C API header, but the executable still resolves every DLL symbol dynamically and has no sherpa-onnx import-library dependency. The runtime manifest includes every installed file, so deleting `build/` only removes generated output. If any optional file or required C API symbol is missing at runtime, the process still starts with RNNoise.

## Runtime Parameters

| Parameter | Value | Location |
|-----------|-------|----------|
| FRAMES_PER_BLOCK / BLOCK_SIZE | 480 / 960B | `wasapi_output.h:14-16` |
| SAMPLE_RATE | 48000 Hz | `wasapi_output.h:12` |
| RING_BUFFER_BLOCKS | 128 | `wasapi_output.h:17` |
| WASAPI buffer | ~22ms (shared mode lower limit) | `wasapi_output.cpp:73` |
| Ring buffer watermarks | 3 -> 2 | `main.cpp` |
| Android AudioRecord | 1x minBufSize | `RecordService.java` |
| Total latency | ~40ms (measured) | |

### On-demand Activation

| Mechanism | Trigger | Latency | Overhead |
|-----------|---------|---------|----------|
| Per-session `OnStateChanged` | COM callback | Immediate | Event-driven |
| Session reconciliation | tracked-session `GetState()` | <=200ms missed-state-event repair | 5 passes/sec |
| Final-session deactivation | no active sessions | 400ms grace | Timer check in reconciliation |
| renderStallScore | render event 3x timeout | ~6s | Existing render guard |
| Monitor initialization failure | COM/device/session-manager failure | Immediate fail-open | Continuous audio until restart |

| Threshold | Value |
|-----------|-------|
| Socket stall disconnect | 2.0s initial-audio (20x100ms) / 5.0s mid-stream (50x100ms) |
| Socket idle disconnect | 5s (500 blocks, AlwaysHot OFF) |
| Ring buffer reset | Every 50 blocks (0.5s) |
| Bridge reconnect | ~0.3-0.8ms QPC |

## DSP Atomic Variables

Configuration has 20 fields persisted in `config.ini`. `syncDspAtomsFromConfig()`
(`main.cpp`) is called on startup and on reconnect.

| Atomic Variable | Purpose | Thread |
|-----------------|---------|--------|
| `g_gain` | Gain multiplier | bridge -> render |
| `g_nrEnabled` / `g_eqEnabled` / `g_compressorEnabled` | DSP toggles | bridge -> render |
| `g_nrStrength` | NR denoising strength (0.3-0.95) | bridge -> render |
| `g_denoiseBackend` | Requested backend (`rnnoise`/`dpdfnet`) | settings -> render |
| `g_denoiseEffectiveBackend` | Effective backend after availability/fallback | render -> settings |
| `g_dpdfnetAvailable` | DPDFNet runtime/model/session availability | render -> settings |
| `g_dpdfnetDegraded` | Ready DPDFNet worker was stalled and is temporarily on RNNoise | render -> settings |
| `g_denoiseResetEpoch` | Stream/backend reset notification | bridge/settings -> render |
| `g_eqPresence` / `g_eqBassCut` | EQ parameters | bridge -> render |
| `g_micRequested` | Whether an app is capturing | monitor -> bridge |
| `g_micStreaming` | Whether streaming | bridge -> tray |
| `g_micOnTick` | Detection latency timestamp | monitor -> bridge |
| `g_demandMode` | Demand Mode toggle | tray -> monitor/bridge |
| `g_alwaysHot` | Always Hot toggle | tray -> bridge |

## Monitor Three-layer Detection

1. **Per-session COM events** (`IAudioSessionNotification` + one `IAudioSessionEvents` observer per capture session): targets the CABLE Output capture endpoint (`EnumAudioEndpoints(eCapture)` name match, fallback to default if not found). Existing sessions are enumerated once at initialization; `OnSessionCreated` retains and queues later sessions for the monitor thread. State callbacks publish atomic state and wake the monitor thread.
2. **200 ms reconciliation** (`mic_usage_monitor.cpp`): calls `GetState()` only on already tracked sessions to repair missed/reordered state callbacks; it never repeatedly creates session enumerators. The final inactive transition uses a 400 ms grace period. Signal amplitude is never used as session activity.
3. **Render event timeout & endpoint self-healing** (`wasapi_output.cpp`): 3 consecutive `WaitForSingleObject` timeouts -> `renderStallScore=3`; the bridge uses the `effectiveActive = demandOff || (micRequested && !renderStalled)` gate, while `renderThread()` tears down and reinitializes the WASAPI endpoint on either `FAILED(hr)` or `renderStallScore >= 3` (draining the ring buffer via consumer-safe `discard()`). Monitor initialization failure is fail-open so it cannot permanently mute the source.

## Runtime Logging & Troubleshooting

- Always-on rolling log: `%LOCALAPPDATA%\VoxMic\voxmic.log` (2 MB, `.1` backup), recording startup device/format selection, `MicUsageMonitor` transitions, ADB health-check failures (`pinned`/`fallback`/`online`/`forward`/`liveness`), Wi-Fi fallback & USB switch-back, tray notifications, socket disconnects (`eof`/`wsa`/`timeout`), WASAPI recovery, and `[Stats]` with `level(inPeak / inZero / outPeak)`.
- Full symptom-to-log triage, USB/driver checks, and companion `scrcpy` launcher scripts (`C:\Users\kawae\OneDrive\Desktop\scrcpy-win64-v3.3.4`): see [`TROUBLESHOOTING.md`](TROUBLESHOOTING.md).
