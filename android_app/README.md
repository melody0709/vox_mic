# VoxMic Source — Android App

[简体中文](../doc/zh-CN/android_app/README.md) | **English**

A high-quality version modified from [gdzx/audiosource](https://github.com/gdzx/audiosource).

## Changes

| Item | Original | VoxMic |
|------|----------|--------|
| Package name | `fr.dzx.audiosource` | `com.voxmic.source` |
| App name | Audio Source | VoxMic Source |
| Socket name | `audiosource` | `voxmicsource` |
| AudioSource | `DEFAULT` | `DEFAULT` + optional `NS`/`AEC`/`AGC` |
| NoiseSuppressor | None | Enabled (configurable via intent/prefs) |
| AcousticEchoCanceler | None | Enabled (configurable via intent/prefs) |
| AutomaticGainControl | None | Enabled (configurable via intent/prefs) |
| Sample rate | 44100 Hz | 48000 Hz (44100 Hz fallback) |
| Block size | ~661 bytes | 960 bytes (480 frames, aligned with Windows `BLOCK_SIZE`) |
| Service lifecycle | `START_NOT_STICKY`, Activity launch only | `START_STICKY` + `SharedPreferences`, headless `RecordService` guarded by `android.permission.DUMP`, listener and recorder retries, `android:persistent="true"` |

Windows falls back to the app's permission screen if headless startup cannot establish a listener. Grant microphone access there on a fresh install. A disconnected client stops audio capture, and the service keeps the stopped recorder ready for the next connection.

## Build

Requires Android SDK (API 34) and Gradle.

### Option 1: Android Studio

1. Open the `android_app/` directory in Android Studio
2. Build → Build APK
3. Install on phone

### Option 2: Command Line

```bash
cd android_app
./gradlew assembleDebug
# APK output: app/build/outputs/apk/debug/VoxMic_Source-v0.7.5.apk
```

### Option 3: Generate Gradle Wrapper

```bash
cd android_app
gradle wrapper --gradle-version 8.2
```

## Icons

`ic_launcher` and `ic_launcher_round` need to be placed in `app/src/main/res/mipmap-*/`.
You can copy them from the original audiosource project, or generate them using Android Studio's Image Asset tool.

## Coexistence with Original

This app has a completely different package name and app name, and can coexist with the original `gdzx/audiosource` on the same device.
The Windows side can switch between apps in the Settings dialog for A/B audio quality comparison.