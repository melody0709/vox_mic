# VoxMic Source — Android App

**简体中文** | [English](../../../android_app/README.md)

基于 [gdzx/audiosource](https://github.com/gdzx/audiosource) 修改的高音质版本。

## 改动

| 项 | 原始 | VoxMic |
|----|------|--------|
| 包名 | `fr.dzx.audiosource` | `com.voxmic.source` |
| 应用名 | Audio Source | VoxMic Source |
| Socket 名 | `audiosource` | `voxmicsource` |
| AudioSource | `DEFAULT` | `DEFAULT` + 可选 `NS`/`AEC`/`AGC` |
| NoiseSuppressor | 无 | 启用（支持参数与持久化配置） |
| AcousticEchoCanceler | 无 | 启用（支持参数与持久化配置） |
| AutomaticGainControl | 无 | 启用（支持参数与持久化配置） |
| 采样率 | 44100 Hz | 48000 Hz（不支持时回退 44100 Hz） |
| 块大小 | ~661 字节 | 960 字节（480 帧，与 Windows `BLOCK_SIZE` 对齐） |
| 服务保活 | `START_NOT_STICKY`，仅 Activity 启动 | `START_STICKY` + `SharedPreferences`，无界面 `RecordService` 由 `android.permission.DUMP` 保护，支持 socket 和录音器重试，`android:persistent="true"` |

无界面启动无法建立监听时，Windows 会回到应用的授权页面。首次安装请在此授予麦克风权限。客户端断开后停止采集，服务保留已停止的录音器供下次连接复用。

## 构建

需要 Android SDK (API 34) 和 Gradle。

### 方式 1: Android Studio

1. 用 Android Studio 打开 `android_app/` 目录
2. Build → Build APK
3. 安装到手机

### 方式 2: 命令行

```bash
cd android_app
./gradlew assembleDebug
# APK 输出: app/build/outputs/apk/debug/VoxMic_Source-v0.7.5.apk
```

### 方式 3: 生成 Gradle Wrapper

```bash
cd android_app
gradle wrapper --gradle-version 8.2
```

## 图标

`ic_launcher` 和 `ic_launcher_round` 需要放在 `app/src/main/res/mipmap-*/` 下。
可从原始 audiosource 项目复制，或使用 Android Studio 的 Image Asset 工具生成。

## 与原版共存

本 App 的包名和应用名完全不同，可与原版 `gdzx/audiosource` 同时安装在同一设备上。
Windows 端可通过 Settings 对话框中切换 App 来 A/B 对比音质。
