#include "adb_control.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <sstream>

std::string runCommandNoWindow(const std::string& cmdLine, unsigned long timeoutMs,
                               std::stop_token stop) {
    if (stop.stop_requested()) return "[CANCELLED]";
    HANDLE hRead, hWrite;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return "";

    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si = { sizeof(si) };
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;

    PROCESS_INFORMATION pi = {};
    char* cmd = _strdup(cmdLine.c_str());

    BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, TRUE,
                             CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    free(cmd);
    CloseHandle(hWrite);

    if (!ok) {
        CloseHandle(hRead);
        return "";
    }

    std::string result;
    char buf[512];
    DWORD bytesRead;
    DWORD startTick = GetTickCount();
    bool timedOut = false;

    while (true) {
        DWORD available = 0;
        while (!stop.stop_requested() && (timeoutMs == 0 || GetTickCount() - startTick < timeoutMs) &&
               PeekNamedPipe(hRead, NULL, 0, NULL, &available, NULL) && available > 0) {
            DWORD toRead = available < sizeof(buf) - 1 ? available : (DWORD)sizeof(buf) - 1;
            if (!ReadFile(hRead, buf, toRead, &bytesRead, NULL) || bytesRead == 0) break;
            buf[bytesRead] = '\0';
            result += buf;
            available = 0;
        }

        DWORD wait = WaitForSingleObject(pi.hProcess, 20);
        if (wait == WAIT_OBJECT_0) {
            while (PeekNamedPipe(hRead, NULL, 0, NULL, &available, NULL) && available > 0) {
                DWORD toRead = available < sizeof(buf) - 1 ? available : (DWORD)sizeof(buf) - 1;
                if (!ReadFile(hRead, buf, toRead, &bytesRead, NULL) || bytesRead == 0) break;
                buf[bytesRead] = '\0';
                result += buf;
                available = 0;
            }
            break;
        }

        if (stop.stop_requested() || (timeoutMs > 0 && GetTickCount() - startTick >= timeoutMs)) {
            timedOut = true;
            TerminateProcess(pi.hProcess, 1);
            if (WaitForSingleObject(pi.hProcess, 100) != WAIT_OBJECT_0) {
                fprintf(stderr, "[ADB] Terminated command did not exit before deadline\n");
            }
            break;
        }
    }

    CloseHandle(hRead);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (stop.stop_requested()) {
        result += "\n[CANCELLED]\n";
    } else if (timedOut) {
        result += "\n[TIMEOUT]\n";
    }
    return result;
}

bool ADBControl::isADBExists() const {
    std::string result = runCommandNoWindow("adb version", 1000, m_stop);
    return result.find("Android Debug Bridge") != std::string::npos;
}

std::vector<std::string> ADBControl::getDevices() const {
    std::vector<std::string> devices;
    std::string result = runCommandNoWindow("adb devices", 1000, m_stop);
    std::istringstream stream(result);
    std::string line;
    bool first = true;
    while (std::getline(stream, line)) {
        if (first) { first = false; continue; }
        if (line.empty()) continue;
        size_t tabPos = line.find('\t');
        if (tabPos != std::string::npos) {
            std::string serial = line.substr(0, tabPos);
            std::string status = line.substr(tabPos + 1);
            if (status.find("device") != std::string::npos) {
                devices.push_back(serial);
            }
        }
    }
    return devices;
}

bool ADBControl::isDeviceOnline(const std::string& preferredSerial) const {
    auto devices = getDevices();
    if (devices.empty()) return false;

    std::string target = preferredSerial;
    if (target.empty()) target = m_serial;
    if (target.empty()) return true;

    for (const auto& d : devices) {
        if (d == target) return true;
    }
    return false;
}

const std::string& ADBControl::selectedSerial() const {
    return m_serial;
}

std::string ADBControl::commandPrefix() const {
    if (m_serial.empty()) return "adb";
    return "adb -s " + m_serial;
}

bool ADBControl::startApp(const std::string& component, bool ns, bool aec, bool agc,
                          bool headless, unsigned long timeoutMs) const {
    const std::string extras =
        std::string(" --ez ns_enabled ") + (ns ? "true" : "false") +
        " --ez aec_enabled " + (aec ? "true" : "false") +
        " --ez agc_enabled " + (agc ? "true" : "false");
    const auto command = commandPrefix() + (headless
        ? " shell am start-foreground-service -n " + adb_helpers::deriveVoxMicServiceComponent(component)
            + " -a com.voxmic.source.RECORD"
        : " shell am start -n " + component);
    const auto result = runCommandNoWindow(command + extras, timeoutMs, m_stop);
    if (!adb_helpers::isServiceStartFailureOutput(result)) return true;
    printf("[ADB] Android %s start failed: %s\n", headless ? "service" : "Activity", result.c_str());
    fflush(stdout);
    return false;
}

adb_helpers::SourceLiveness ADBControl::checkAudioSourceLiveness(
    const std::string& component, const std::string& socketName, unsigned long timeoutMs) const {
    const auto pkg = adb_helpers::extractPackageName(component);
    if (!adb_helpers::isSafeShellToken(socketName) || !adb_helpers::isSafeShellToken(pkg)) {
        return adb_helpers::SourceLiveness::Unknown;
    }

    std::string socketPattern;
    for (char c : socketName) {
        if (c == '.') socketPattern += "[.]";
        else socketPattern += c;
    }
    // /proc/net/unix also lists connected sockets; require a stream listener.
    auto cmd = commandPrefix() +
        " shell \"if head -n 1 /proc/net/unix >/dev/null 2>&1; then "
        "grep -qE ' 00010000 +0001 +01 +[0-9]+ +@" + socketPattern +
        "$' /proc/net/unix; case $? in 0) echo ALIVE;; 1) echo DEAD;; esac; "
        "else ";
    if (pkg == "com.voxmic.source" && socketName == "voxmicsource") {
        cmd += "dumpsys activity service com.voxmic.source/.RecordService; ";
    }
    cmd += "echo UNSUPPORTED; fi\"";
    return adb_helpers::parseSourceAliveOutput(runCommandNoWindow(cmd, timeoutMs, m_stop));
}

bool ADBControl::createForward(int port, const std::string& remoteSocket) {
    if (verifyForward(port, remoteSocket)) return true;
    const auto cmd = commandPrefix() + " forward tcp:" + std::to_string(port) + " " + remoteSocket;
    const auto result = runCommandNoWindow(cmd, 1000, m_stop);
    if (adb_helpers::hasAdbErrorOutput(result)) {
        printf("[ADB] Forward failed: %s\n", result.c_str());
        fflush(stdout);
        return false;
    }
    return verifyForward(port, remoteSocket);
}

bool ADBControl::verifyForward(int port, const std::string& remoteSocket) const {
    const auto result = runCommandNoWindow("adb forward --list", 1000, m_stop);
    if (adb_helpers::hasAdbErrorOutput(result)) return false;

    std::istringstream entries(result);
    const auto tcp = "tcp:" + std::to_string(port);
    std::string line;
    while (std::getline(entries, line)) {
        std::istringstream entry(line);
        std::string serial, local, remote;
        if (entry >> serial >> local >> remote &&
            serial == m_serial && local == tcp && remote == remoteSocket) return true;
    }
    return false;
}

bool ADBControl::init(const std::string& preferredSerial) {
    if (!isADBExists()) {
        printf("ERROR: adb not found. Install Android Platform Tools and make sure adb is in PATH.\n");
        return false;
    }

    auto devices = getDevices();
    if (devices.empty()) {
        printf("ERROR: No Android device is online. Enable USB debugging and check that adb devices shows device.\n");
        return false;
    }

    if (!preferredSerial.empty()) {
        for (const auto& d : devices) {
            if (d == preferredSerial) {
                m_serial = preferredSerial;
                printf("Device selected: %s\n", m_serial.c_str());
                return true;
            }
        }
        printf("WARNING: Preferred device %s not found, falling back to auto-detect\n",
            preferredSerial.c_str());
    }

    if (devices.size() > 1) {
        printf("WARNING: Multiple devices detected, using first: %s\n", devices[0].c_str());
        printf("Select a specific device via Settings or --serial\n");
    }

    m_serial = devices[0];
    printf("Android device online: %s\n", m_serial.c_str());
    return true;
}

std::expected<ADBControl::Listener, AppError> ADBControl::setupAudioSource(const std::string& androidComponent,
    const std::string& androidSocket, int port, bool ns, bool aec, bool agc) {
    using adb_helpers::SourceLiveness;
    const auto startupDeadline = GetTickCount64() + 7000;
    auto startAndWait = [&](bool headless) {
        const auto start = GetTickCount64();
        const auto deadline = std::min(startupDeadline, start + 3500);
        if (start >= deadline || !startApp(androidComponent, ns, aec, agc, headless,
                static_cast<unsigned long>(std::min<uint64_t>(1500, deadline - start)))) {
            return SourceLiveness::Unknown;
        }
        auto state = SourceLiveness::Unknown;
        while (!m_stop.stop_requested()) {
            const auto now = GetTickCount64();
            if (now >= deadline) break;
            state = checkAudioSourceLiveness(androidComponent, androidSocket,
                static_cast<unsigned long>(std::min<uint64_t>(500, deadline - now)));
            if (state == SourceLiveness::Alive || state == SourceLiveness::Unsupported) break;
            const auto checkedAt = GetTickCount64();
            if (checkedAt >= deadline) break;
            Sleep(static_cast<DWORD>(std::min<uint64_t>(100, deadline - checkedAt)));
        }
        return state;
    };

    auto state = SourceLiveness::Unknown;
    if (!adb_helpers::deriveVoxMicServiceComponent(androidComponent).empty()) {
        state = startAndWait(true);
        if (state != SourceLiveness::Alive) {
            printf("[ADB] Headless listener unavailable, using Activity: %s\n", androidComponent.c_str());
        }
    }
    if (state != SourceLiveness::Alive && !m_stop.stop_requested()) state = startAndWait(false);
    if (m_stop.stop_requested() ||
        (state != SourceLiveness::Alive && state != SourceLiveness::Unsupported)) {
        return std::unexpected(AppError::make(AppErrorCode::unavailable,
            "Android audio source not ready: " + androidSocket));
    }
    if (!createForward(port, "localabstract:" + androidSocket)) {
        return std::unexpected(AppError::make(AppErrorCode::io,
            "ADB forward not verified on tcp:" + std::to_string(port)));
    }
    printf("[ADB] Forward configured on tcp:%d, Android listener %s\n", port,
           state == SourceLiveness::Alive ? "ready" : "unverified");
    fflush(stdout);
    return state == SourceLiveness::Alive ? Listener::Ready : Listener::Unverified;
}

void ADBControl::cleanup(int port) {
    if (!m_serial.empty()) {
        runCommandNoWindow(commandPrefix() + " forward --remove tcp:" + std::to_string(port), 500);
    }
}
