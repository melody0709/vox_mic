#include "adb_control.h"
#include "runtime_log.h"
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
                voxlog::log("[ADB] Terminated command did not exit before deadline: %s", cmdLine.c_str());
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

bool ADBControl::isUsingFallback() const {
    return m_usingFallback;
}

const std::string& ADBControl::lastKnownWifiEndpoint() const {
    return m_lastKnownWifiEndpoint;
}

void ADBControl::refreshLearnedWifiEndpoint() {
    if (m_usingFallback || m_serial.empty() || adb_helpers::isNetworkAdbSerial(m_serial)) {
        return;
    }
    const uint64_t now = GetTickCount64();
    const uint64_t cooldownMs = m_lastKnownWifiEndpoint.empty() ? 30000 : 60000;
    if (m_lastWifiLearnAt != 0 && now - m_lastWifiLearnAt < cooldownMs) {
        return;
    }
    m_lastWifiLearnAt = now;
    const std::string cmd = commandPrefix() +
        " shell \"echo PORT=$(getprop service.adb.tcp.port); ip -f inet addr show wlan0\"";
    const std::string endpoint =
        adb_helpers::parseWifiEndpointFromShell(runCommandNoWindow(cmd, 800, m_stop));
    if (!endpoint.empty() && endpoint != m_lastKnownWifiEndpoint) {
        m_lastKnownWifiEndpoint = endpoint;
        voxlog::log("[ADB] Learned fallback Wi-Fi endpoint for %s: %s",
            m_serial.c_str(), m_lastKnownWifiEndpoint.c_str());
    }
}

std::string ADBControl::queryDeviceSerialNo(const std::string& transportSerial) {
    const uint64_t now = GetTickCount64();
    auto it = m_serialnoCache.find(transportSerial);
    if (it != m_serialnoCache.end() && now < it->second.expiresAt) {
        return it->second.serialNo;
    }
    const std::string cmd = "adb -s " + transportSerial + " shell getprop ro.serialno";
    const std::string serialNo =
        adb_helpers::parseTrimmedFirstLine(runCommandNoWindow(cmd, 800, m_stop));
    const uint64_t ttlMs = serialNo.empty() ? 10000 : 30000;
    if (m_serialnoCache.size() >= 16) {
        std::erase_if(m_serialnoCache, [now](const auto& kv) { return now >= kv.second.expiresAt; });
    }
    m_serialnoCache[transportSerial] = SerialCacheEntry{serialNo, now + ttlMs};
    return serialNo;
}

std::string ADBControl::findSameDeviceNetworkTransport(
    const std::vector<std::string>& devices, const std::string& preferredSerial) {
    const auto candidates =
        adb_helpers::collectNetworkFallbackCandidates(devices, preferredSerial);
    for (const auto& candidate : candidates) {
        if (m_stop.stop_requested()) return {};
        if (queryDeviceSerialNo(candidate) == preferredSerial) {
            return candidate;
        }
    }
    return {};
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
    voxlog::log("[ADB] Android %s start failed: %s", headless ? "service" : "Activity", result.c_str());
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

bool ADBControl::refreshForward(int port, const std::string& remoteSocket) {
    return createForward(port, remoteSocket, true);
}

bool ADBControl::createForward(int port, const std::string& remoteSocket, bool forceRefresh) {
    if (!forceRefresh && verifyForward(port, remoteSocket)) return true;
    if (forceRefresh) {
        const auto existing = runCommandNoWindow("adb forward --list", 1000, m_stop);
        const auto owners = adb_helpers::findForwardsOnPort(existing, port, remoteSocket);
        bool removedCurrent = false;
        for (const auto& owner : owners) {
            runCommandNoWindow("adb -s " + owner + " forward --remove tcp:" + std::to_string(port),
                500, m_stop);
            if (owner == m_serial) removedCurrent = true;
        }
        if (!removedCurrent) {
            runCommandNoWindow(commandPrefix() + " forward --remove tcp:" + std::to_string(port),
                500, m_stop);
        }
    }
    const auto cmd = commandPrefix() + " forward tcp:" + std::to_string(port) + " " + remoteSocket;
    const auto result = runCommandNoWindow(cmd, 1000, m_stop);
    if (adb_helpers::hasAdbErrorOutput(result)) {
        voxlog::log("[ADB] Forward failed: %s", result.c_str());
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
        voxlog::log("[ADB] ERROR: adb not found in PATH");
        return false;
    }

    auto devices = getDevices();
    const std::string selected = adb_helpers::selectTargetDevice(devices, preferredSerial);
    if (!selected.empty()) {
        m_lastWaitSummary.clear();
        if (preferredSerial.empty() && devices.size() > 1) {
            voxlog::log("[ADB] Multiple devices detected, auto-selected first: %s", selected.c_str());
        } else if (m_serial != selected || m_usingFallback) {
            voxlog::log("[ADB] Device selected: %s", selected.c_str());
        }
        m_serial = selected;
        m_usingFallback = false;
        return true;
    }

    if (!preferredSerial.empty() && !adb_helpers::isNetworkAdbSerial(preferredSerial)) {
        std::string fallback = findSameDeviceNetworkTransport(devices, preferredSerial);
        if (fallback.empty() && !m_lastKnownWifiEndpoint.empty() && !m_stop.stop_requested()) {
            const bool alreadyListed =
                std::find(devices.begin(), devices.end(), m_lastKnownWifiEndpoint) != devices.end();
            const uint64_t now = GetTickCount64();
            if (!alreadyListed && now >= m_nextWifiConnectAttemptAt) {
                m_nextWifiConnectAttemptAt = now + 15000;
                voxlog::log("[ADB] Preferred USB device %s offline; attempting adb connect %s",
                    preferredSerial.c_str(), m_lastKnownWifiEndpoint.c_str());
                runCommandNoWindow("adb connect " + m_lastKnownWifiEndpoint, 1500, m_stop);
                m_serialnoCache.erase(m_lastKnownWifiEndpoint);
                devices = getDevices();
                if (!adb_helpers::selectTargetDevice(devices, preferredSerial).empty()) {
                    m_lastWaitSummary.clear();
                    m_serial = preferredSerial;
                    m_usingFallback = false;
                    voxlog::log("[ADB] Device selected: %s", m_serial.c_str());
                    return true;
                }
                fallback = findSameDeviceNetworkTransport(devices, preferredSerial);
            }
        }
        if (!fallback.empty()) {
            m_lastWaitSummary.clear();
            if (m_serial != fallback || !m_usingFallback) {
                voxlog::log("[ADB] Preferred USB device %s offline; falling back to same-device Wi-Fi transport %s",
                    preferredSerial.c_str(), fallback.c_str());
            }
            m_serial = fallback;
            m_usingFallback = true;
            return true;
        }
    }

    m_serial.clear();
    m_usingFallback = false;
    if (devices.empty()) {
        m_lastWaitSummary.clear();
        return false;
    }

    std::string attached;
    for (size_t i = 0; i < devices.size(); ++i) {
        if (i > 0) attached += ',';
        attached += devices[i];
    }
    if (attached != m_lastWaitSummary) {
        m_lastWaitSummary = attached;
        voxlog::log("[ADB] Preferred device %s not online (attached=[%s]); waiting",
            preferredSerial.c_str(), attached.c_str());
    }
    return false;
}

std::expected<ADBControl::Listener, AppError> ADBControl::setupAudioSource(const std::string& androidComponent,
    const std::string& androidSocket, int port, bool ns, bool aec, bool agc,
    bool forceRefreshForward) {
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
            voxlog::log("[ADB] Headless listener unavailable, using Activity: %s", androidComponent.c_str());
        }
    }
    if (state != SourceLiveness::Alive && !m_stop.stop_requested()) state = startAndWait(false);
    if (m_stop.stop_requested() ||
        (state != SourceLiveness::Alive && state != SourceLiveness::Unsupported)) {
        return std::unexpected(AppError::make(AppErrorCode::unavailable,
            "Android audio source not ready: " + androidSocket));
    }
    if (!createForward(port, "localabstract:" + androidSocket, forceRefreshForward)) {
        return std::unexpected(AppError::make(AppErrorCode::io,
            "ADB forward not verified on tcp:" + std::to_string(port)));
    }
    refreshLearnedWifiEndpoint();
    voxlog::log("[ADB] Forward configured on tcp:%d (serial=%s fallback=%d refresh=%d), Android listener %s",
        port, m_serial.c_str(), m_usingFallback ? 1 : 0, forceRefreshForward ? 1 : 0,
        state == SourceLiveness::Alive ? "ready" : "unverified");
    return state == SourceLiveness::Alive ? Listener::Ready : Listener::Unverified;
}

void ADBControl::cleanup(int port) {
    if (!m_serial.empty()) {
        runCommandNoWindow(commandPrefix() + " forward --remove tcp:" + std::to_string(port), 500);
    }
}
