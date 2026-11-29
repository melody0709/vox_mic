# Plan: Android Persistence, Headless Service Recovery, and Magisk Persistent Module (Solution A + B)

- **Date**: 2026-11-25
- **Target Version**: `0.7.2` (Android `versionCode = 17`)
- **Target Device (for Solution B deployment)**: Xiaomi Redmi K30 Pro (`lmi`, serial `42f159a4`, Android 11 / SDK 30, MIUI V125, Magisk 30.6, FBE encrypted)
- **Status**: Planned -> Self-Review -> Implementation

---

## 1. Problem Statement & Root Cause

When playing games or running memory-heavy apps on the K30 Pro (`42f159a4`), `com.voxmic.source` (`v0.5.3`, `versionCode=4`) is killed by Android LMKD (`LOW_MEMORY` at `importance=125`, `oom_score_adj=200`) and MIUI cleaners (`MiuiMemoryService(cch-empty)`, `LockScreenClean` at `importance=400`).

Once killed, recovery fails or stalls for four reasons:
1. **Android `RecordService` is `START_NOT_STICKY` (`android:exported="false"`)**:
   - The system never restarts `RecordService` after a kill.
   - Launching `RecordService` headlessly via `am start-foreground-service` is blocked because `exported="false"`.
   - `onStartCommand()` assumes `intent != null` and reads `ns_enabled`/`aec_enabled`/`agc_enabled` only from `Intent` extras without `SharedPreferences` persistence.
2. **Android `RecordThread` & `AudioRecord` lack resilience**:
   - `RecordService.onStartCommand()` calls `stopSelf()` immediately if `createRecorder()` fails once.
   - `RecordThread.run()` never recreates `AudioRecord` if `startRecording()` throws `IllegalStateException` or `read()` returns `< 0` (e.g., transient mic contention or `audioserver` restart).
   - `LocalServerSocket` bind failure exits `RecordThread` immediately without retry, leaving a zombie foreground service with no listening socket.
   - `RecordService.onDestroy()` / `RecordThread` never calls `recorder.release()`.
3. **Windows host idle health check ignores dead Android process**:
   - In `DemandMode=1, AlwaysHot=0`, `main.cpp` (`BRIDGE_IDLE_SLEEP`) checks `adb.isDeviceOnline()` and `adb.verifyForward()` every 15s, but `adb forward` stays registered in the PC ADB server even after the Android app process is dead.
   - When the user activates the mic, `SocketClient::connect()` succeeds to local port 27183 and immediately receives EOF (`received == 0`), requiring 3 consecutive quick-disconnect cycles before `recoverAdb()` runs.
   - `ADBControl::startApp()` always launches `MainActivity` via `am start`, causing UI popup / focus steal / MIUI `OP_BACKGROUND_START_ACTIVITY` / `OP_SHOW_WHEN_LOCKED` friction.
4. **User-space APK `oom_score_adj` is too high under memory pressure**:
   - Even as a Foreground Service (`oom_score_adj=200`, `importance=125`), K30 Pro LMKD kills `com.voxmic.source` when games push RAM near capacity.
   - Moving the APK to `/system/priv-app/VoxMicSource/VoxMicSource.apk` with `android:persistent="true"` via Magisk locks `oom_score_adj = -800` (`PERSISTENT_PROC_ADJ`, `PERS`), immune to LMKD and MIUI background killing.

---

## 2. Solution A: Android APK + Windows Host Optimization

### 2.1 Android App (`android_app/`)

1. **`AndroidManifest.xml`**:
   - Add `android:persistent="true"` on `<application>`.
     - On rooted/Magisk `/system/priv-app/` installs: grants `FLAG_PERSISTENT` (`oom_score_adj = -800`).
     - On non-rooted `/data/app/` installs: Android `PackageParser` ignores `android:persistent` when `FLAG_SYSTEM` is absent (safe, zero regression).
   - Do **not** set `android:directBootAware="true"`: on FBE devices (`ro.crypto.type=file`), `SharedPreferences` uses Credential Encrypted (CE) storage; waiting for user unlock prevents `IllegalStateException` before unlock.
   - Set `android:exported="true"` on `RecordService` (so `adb shell am start-foreground-service -n com.voxmic.source/.RecordService ...` can launch it headlessly without opening `MainActivity`).

2. **`RecordService.java`**:
   - Persist `ns_enabled`, `aec_enabled`, `agc_enabled` in `SharedPreferences` (`"voxmic_prefs"`).
     - When `intent != null` with extras, update and commit/apply preferences.
     - When `intent == null` (`START_STICKY` system restart) or extras omitted, load last saved preferences.
   - Null-safe `onStartCommand(Intent intent, int flags, int startId)`:
     - Check `intent != null && ACTION_STOP.equals(intent.getAction())` -> stop foreground, `stopSelf()`, return `START_NOT_STICKY`.
     - If `ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED`:
       - Note: `onCreate()` must call `startForeground()` safely; if `RECORD_AUDIO` is missing on API 30+, avoid `FOREGROUND_SERVICE_TYPE_MICROPHONE` throwing `SecurityException` in `onCreate()` by checking permission first (use `FOREGROUND_SERVICE_TYPE_NONE` / legacy `startForeground` fallback if missing, then in `onStartCommand()` launch `MainActivity` with `FLAG_ACTIVITY_NEW_TASK` to prompt user once and `stopSelf()`).
     - If `recorderThread != null && recorderThread.isAlive()`:
       - If hardware DSP flags (`ns`/`aec`/`agc`) did not change, return `START_STICKY` without disrupting active socket/stream.
       - If flags changed via explicit `ACTION_RECORD` intent, restart `recorderThread` cleanly so new effects apply.
     - Do **not** abort `onStartCommand()` if initial `createRecorder()` returns `null`; let `RecordThread` lazily create/recreate `AudioRecord` with retry on client connect so transient mic contention does not kill the service.
     - Return `START_STICKY`.
   - Fix `PendingIntent` flags on `minSdkVersion 14`: guard `PendingIntent.FLAG_IMMUTABLE` with `Build.VERSION.SDK_INT >= Build.VERSION_CODES.M`.
   - Ensure `createRecorder()` synchronizes/releases any prior `AudioEffects` cleanly and logs failures clearly.

3. **`RecordThread.java`**:
   - Bind `LocalServerSocket(SOCKET_NAME)` with bounded retry on `IOException` (e.g., up to 10 attempts x 300ms) in case of rapid service restart socket teardown race.
   - Lazy/resilient `AudioRecord` lifecycle:
     - Keep `AudioRecord` held only as needed or create via `service.createRecorder()` if null/uninitialized before `startRecording()`.
     - Wrap `startRecording()` and `recorder.read()` in error handling:
       - If `startRecording()` throws `IllegalStateException` / `SecurityException`, or `getRecordingState() != RECORDSTATE_RECORDING`, release the broken `AudioRecord` + audio effects and retry `createRecorder()` with backoff (e.g. 200ms, 400ms, 800ms) while client socket is open and thread is not interrupted.
       - If `recorder.read()` returns `< 0` (`ERROR_INVALID_OPERATION`, `ERROR_DEAD_OBJECT`, etc.), log the error code, stop/release the broken `AudioRecord` + effects, and break cleanly (or recreate) so the next read/connection gets a fresh `AudioRecord`.
     - Always call `releaseRecorder()` (`stop()` + `release()` + `service.releaseAudioEffects()`) on thread exit (`finally`) so native audio resources never leak.
   - Preserve `BLOCK_SIZE = 960` (matches C++ `wasapi_output.h`).

4. **Version Bump**:
   - `android_app/app/build.gradle`: `versionCode 17`, `versionName '0.7.2'`.
   - `src/version.h`: `#define APP_VERSION "0.7.2"`.

### 2.2 Windows Host (`src/`)

1. **`src/adb_control.h` & `src/adb_control.cpp`**:
   - Add pure/testable helpers (or standalone unit-tested helper methods):
     - `deriveServiceComponent(const std::string& component)`: for `com.voxmic.source/...`, maps to `com.voxmic.source/.RecordService`; returns empty for non-VoxMic components (`fr.dzx.audiosource/.MainActivity`) so third-party apps stay untouched.
     - `extractPackageName(const std::string& component)`: extracts package before `/`.
     - `isServiceStartFailure(const std::string& output)`: checks `hasAdbError(output)` plus `"exception"`, `"unable to start"`, `"permission denial"`, `"does not exist"`, `"not exported"`.
   - Update `ADBControl::startApp(component, ns, aec, agc)`:
     - If `deriveServiceComponent(component)` is non-empty:
       1. First run `adb [-s serial] shell am start-foreground-service -n com.voxmic.source/.RecordService -a com.voxmic.source.RECORD --ez ns_enabled ... --ez aec_enabled ... --ez agc_enabled ...`.
       2. If `!isServiceStartFailure(result)`, return `true` (100% headless, zero UI popup).
       3. Otherwise log fallback and run `adb [-s serial] shell am start -n <component> ...` (backward compatible with older APKs `<= v0.7.1` where `RecordService` had `exported="false"`).
     - For `fr.dzx.audiosource/.MainActivity` or other components, run `am start -n <component> ...` directly.
   - Add `ADBControl::isAudioSourceAlive(const std::string& component, const std::string& remoteSocketName) const`:
     - Uses one fast `adb shell` check:
       - If `/proc/net/unix` is readable (`head -n 1 /proc/net/unix >/dev/null 2>&1`), check `grep -q '@<remoteSocketName>' /proc/net/unix` (directly verifies `RecordThread`'s `LocalServerSocket` is bound and listening, even when a persistent process is alive!).
       - Fallback (e.g. Android 12+ where SELinux restricts `/proc/net/unix` from `shell`): `pidof <pkg> >/dev/null 2>&1`.
     - Note: if `adb` itself fails/times out, return `false` only if device is offline/dead; avoid false positives on transient ADB glitch by verifying `isDeviceOnline()` first.
   - Optimize `ADBControl::setupAudioSource()`:
     - Instead of unconditional `Sleep(1500)`, poll `isAudioSourceAlive` briefly (e.g. up to 1500ms in 250ms steps, or 300ms minimum after `startApp` when already listening) so headless recovery of an already-persistent process completes in ~250-400ms instead of 1500ms.

2. **`src/main.cpp`** (respect `scripts/check_architecture.ps1` baseline: `main.cpp <= 664` lines, `MaxExternTotal = 0`, `MaxBareThreads = 3`):
   - In `BRIDGE_IDLE_SLEEP` (15s `IDLE_HEALTH_CHECK_MS`):
     - After `isDeviceOnline(serial)` and `verifyForward(port, remoteSocket)`, also check `!adb.isAudioSourceAlive(androidComponent, androidSocket)`.
     - If dead, log `[Bridge] idle health check found Android source dead` and call `recoverAdb("idle android source dead")`.
   - In active quick-disconnect recovery:
     - Track `blocksInSession` (`g_sourceBlocksReceived` delta during this connection).
     - If connection drops immediately with `blocksInSession == 0` and `!adb.isAudioSourceAlive(androidComponent, androidSocket)`, trigger `recoverAdb("android source dead on connect")` on the first/second failure instead of waiting 3 full cycles.
   - Keep `src/main.cpp` line count `<= 664` (keep helper logic inside `adb_control.cpp`).

---

## 3. Solution B: Magisk Persistent Module (`packaging/magisk/` + `scripts/package_magisk.ps1`)

### 3.1 Module Layout (`voxmic_source_persistent`)
```
packaging/magisk/voxmic_source_persistent/
├── module.prop
├── customize.sh
├── service.sh
├── uninstall.sh
└── system/
    ├── priv-app/
    │   └── VoxMicSource/
    │       └── VoxMicSource.apk          # Release-signed APK from android_app
    └── etc/
        ├── permissions/
        │   └── privapp-permissions-com.voxmic.source.xml
        └── sysconfig/
            └── voxmic-sysconfig.xml
```

### 3.2 Key Technical Details & Android 11 / MIUI V125 Checks
1. **`privapp-permissions-com.voxmic.source.xml`**:
   - K30 Pro has `ro.control_privapp_permissions=enforce`.
   - Currently `com.voxmic.source` requests `FOREGROUND_SERVICE`, `FOREGROUND_SERVICE_MICROPHONE`, `POST_NOTIFICATIONS`, `RECORD_AUDIO`, `MODIFY_AUDIO_SETTINGS` (no `signature|privileged` permissions, so it will not trigger `PrivappPermissions` bootloop).
   - Provide `<privapp-permissions package="com.voxmic.source"/>` cleanly in `/system/etc/permissions/privapp-permissions-com.voxmic.source.xml` as standard priv-app declaration.
2. **`voxmic-sysconfig.xml`**:
   - Place `<allow-in-power-save package="com.voxmic.source"/>` in `/system/etc/sysconfig/voxmic-sysconfig.xml` so Doze / DeviceIdle whitelisting is baked into system config.
3. **Signature & `/data/app` Conflict Prevention**:
   - The K30 Pro currently has `v0.5.3` (`versionCode=4`, **debug-signed** `signatures:[311f1b80]`) in `/data/app/`.
   - The Magisk module bundles **release-signed** `VoxMic_Source-v0.7.2.apk` (`versionCode=17`, signed with `android_app/voxmic.keystore`).
   - Before/during deployment on K30 Pro:
     - `pm uninstall com.voxmic.source` MUST remove the old debug-signed `/data/app/` package; otherwise a signature mismatch with `/system/priv-app/` will cause PackageManager to reject or shadow the system APK on boot.
     - `customize.sh` (during Magisk flash) checks if an incompatible `/data/app` install exists and warns/cleans up safely if signature differs or instructs cleanly.
4. **`service.sh` (Boot-time Runtime Permission & MIUI AppOps)**:
   - Wait until `sys.boot_completed = 1` (bounded timeout loop so boot never hangs).
   - Verify `pm path com.voxmic.source` exists, then run:
     - `pm grant com.voxmic.source android.permission.RECORD_AUDIO`
     - `appops set com.voxmic.source RECORD_AUDIO allow`
     - `appops set com.voxmic.source RUN_IN_BACKGROUND allow`
     - `appops set com.voxmic.source RUN_ANY_IN_BACKGROUND allow`
     - `appops set com.voxmic.source 10008 allow` (MIUI `OP_AUTO_START`)
     - `appops set com.voxmic.source 10020 allow` (MIUI `OP_SHOW_WHEN_LOCKED`)
     - `appops set com.voxmic.source 10021 allow` (MIUI `OP_BACKGROUND_START_ACTIVITY`)
     - `dumpsys deviceidle whitelist +com.voxmic.source`
   - Note: `service.sh` MUST use LF (`\n`) line endings and `0755` permissions!
5. **Packaging Script (`scripts/package_magisk.ps1`)**:
   - Builds/takes the release APK (`android_app/app/build/outputs/apk/release/VoxMic_Source-v<version>.apk`), copies files into staging, ensures LF line endings on `.sh` and `module.prop`, zips to `build/packages/voxmic-source-magisk-v<version>.zip` (valid build-layout dir `build/packages/`).
   - Deploy to K30 Pro (`-s 42f159a4`):
     1. Stop running `voxmic.exe`, build Windows `voxmic.exe` (`build.bat`), run all unit tests + architecture checks.
     2. Build Android release APK (`gradlew.bat assembleRelease`), verify `VoxMic_Source-v0.7.2.apk`.
     3. Temporarily test Solution A live on `42f159a4`: uninstall debug `v0.5.3`, install release `v0.7.2`, grant `RECORD_AUDIO` + AppOps, test headless `am start-foreground-service`, test `START_STICKY` after `am kill`, test `voxmic.exe` streaming + idle recovery.
     4. Package `build/packages/voxmic-source-magisk-v0.7.2.zip`, push to `/data/local/tmp/`, run `su -c "magisk --install-module /data/local/tmp/voxmic-source-magisk-v0.7.2.zip"`.
     5. Note on reboot: `42f159a4` has FBE encryption with a lockscreen credential, so keep `v0.7.2` release APK (identical signature!) or cleanly document/handle reboot activation so `voxmic.exe` keeps working immediately and `PERS` (`oom_score_adj = -800`) activates upon next reboot + unlock.

---

## 4. Plan Self-Review Findings & Adjustments

1. **Line Budget Guardrail (`scripts/check_architecture.ps1`)**:
   - `src/main.cpp` is currently at **664 / 664** lines! Adding lines to `main.cpp` without extracting/condensing will fail `build.bat` at `check_architecture.ps1`.
   - **Fix**: Keep new ADB logic (`deriveServiceComponent`, `isServiceStartFailure`, `isAudioSourceAlive`, socket readiness polling) inside `src/adb_control.cpp`, and replace verbose multi-line blocks or trim unnecessary blank lines in `src/main.cpp` so `src/main.cpp` stays `<= 664` lines.
2. **Existing Tests & New Unit Tests**:
   - Add a pure unit test `tests/adb_control_helpers_test.cpp` (registered in `CMakeLists.txt` + `ctest`) covering `deriveServiceComponent`, `extractPackageName`, and `isServiceStartFailure` (including backward compatibility for `fr.dzx.audiosource`, old APK `SecurityException`, and headless `.RecordService` outputs).
3. **Android 11 `FOREGROUND_SERVICE_TYPE_MICROPHONE` while-in-use restriction**:
   - When `RecordService` is started headlessly by `adb shell am start-foreground-service` (UID 2000) or runs inside a `FLAG_PERSISTENT` process (`PERS`), Android 11 allows while-in-use mic access (`allowWhileInUsePermissionInFgs=true`).
   - If a non-rooted device lacks `RECORD_AUDIO` permission when `RecordService` starts, `startForeground(..., FOREGROUND_SERVICE_TYPE_MICROPHONE)` on Android 11/14 throws `SecurityException`. Guard `startForeground()` in `RecordService.onCreate()` with a `RECORD_AUDIO` check + `try/catch (SecurityException)` fallback so the app never crashes, and launch `MainActivity` once to request permission.
4. **Notification Stop vs `START_STICKY`**:
   - When the user explicitly taps the "Stop" action (`ACTION_STOP`), `RecordService` must stop cleanly (`stopForeground(true); stopSelf(); return START_NOT_STICKY;`) so it does not immediately respawn against the user's wishes.
5. **CRLF vs LF in Magisk Shell Scripts**:
   - Creating `.sh` files on Windows defaults to CRLF, which breaks Android `/system/bin/sh` (`not found` / syntax errors). `package_magisk.ps1` MUST normalize all `.sh`, `.prop`, and `.xml` files in the zip to LF (`\n`) without UTF-8 BOM.
6. **APK `compileSdk=34` + `minSdk=14` compatibility**:
   - `PendingIntent.FLAG_IMMUTABLE` requires API 23; guard with `Build.VERSION.SDK_INT >= Build.VERSION_CODES.M`.
   - `ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE` requires API 30 (`R`), already guarded.
7. **Windows `RuntimeManifest` & `validate_build_layout.ps1`**:
   - Ensure `build/packages/voxmic-source-magisk-v0.7.2.zip` does not violate `validate_build_layout.ps1` (`build/packages/` is an allowed directory, and `validate_build_layout.ps1` only checks `build/run/` against `runtime-manifest.json`).
