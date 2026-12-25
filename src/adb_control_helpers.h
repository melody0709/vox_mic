#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace adb_helpers {

enum class SourceLiveness {
    Alive,
    Dead,
    Unknown,
    Unsupported
};

enum class TransportState : int {
    Starting = 0,
    UsbReady = 1,
    WifiFallback = 2,
    Disconnected = 3
};

enum class AlertKind {
    None,
    Info,
    Success,
    Warning
};

struct TrayAlertDecision {
    AlertKind kind{AlertKind::None};
    std::string message;
};

inline constexpr uint64_t kStartupGraceMs = 20000;
inline constexpr uint64_t kDisconnectConfirmMs = 5000;
inline constexpr uint64_t kMicAttemptRemindCooldownMs = 30000;
inline constexpr uint64_t kMicAttemptMinUptimeMs = 3000;

inline std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

inline std::string extractPackageName(std::string_view component) {
    const size_t slash = component.find('/');
    if (slash == std::string_view::npos || slash == 0) {
        return {};
    }
    return std::string(component.substr(0, slash));
}

inline std::string deriveVoxMicServiceComponent(std::string_view component) {
    if (extractPackageName(component) == "com.voxmic.source") {
        return "com.voxmic.source/.RecordService";
    }
    return {};
}

inline bool isSafeShellToken(std::string_view token) {
    if (token.empty()) return false;
    for (unsigned char c : token) {
        const bool ok = std::isalnum(c) || c == '.' || c == '_' || c == '-' || c == ':';
        if (!ok) return false;
    }
    return true;
}

inline bool isNetworkAdbSerial(std::string_view serial) {
    return serial.find(':') != std::string_view::npos ||
           serial.find("._tcp") != std::string_view::npos;
}

inline bool hasAdbErrorOutput(std::string_view result) {
    const std::string lower = toLowerAscii(result);
    return lower.find("error") != std::string::npos ||
           lower.find("offline") != std::string::npos ||
           lower.find("unauthorized") != std::string::npos ||
           lower.find("no devices") != std::string::npos ||
           lower.find("more than one device") != std::string::npos ||
           lower.find("not found") != std::string::npos ||
           lower.find("[timeout]") != std::string::npos ||
           lower.find("[cancelled]") != std::string::npos;
}

inline bool isServiceStartFailureOutput(std::string_view result) {
    const bool hasNonWhitespace = std::any_of(result.begin(), result.end(), [](unsigned char c) {
        return !std::isspace(c);
    });
    if (!hasNonWhitespace) return true;
    if (hasAdbErrorOutput(result)) return true;
    const std::string lower = toLowerAscii(result);
    return lower.find("exception") != std::string::npos ||
           lower.find("unable to start") != std::string::npos ||
           lower.find("permission denial") != std::string::npos ||
           lower.find("does not exist") != std::string::npos ||
           lower.find("not exported") != std::string::npos ||
           lower.find("not allowed") != std::string::npos ||
           lower.find("unknown command") != std::string::npos ||
           lower.find("failed") != std::string::npos;
}

inline SourceLiveness parseSourceAliveOutput(std::string_view output) {
    if (hasAdbErrorOutput(output)) {
        return SourceLiveness::Unknown;
    }
    while (!output.empty()) {
        const auto end = output.find('\n');
        auto line = output.substr(0, end);
        const auto first = line.find_first_not_of(" \t\r");
        if (first != std::string_view::npos) {
            line = line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
            if (line == "ALIVE" || line == "VoxMic listener: ALIVE") return SourceLiveness::Alive;
            if (line == "DEAD" || line == "VoxMic listener: DEAD" ||
                line.starts_with("No services match:")) return SourceLiveness::Dead;
            if (line == "UNSUPPORTED") return SourceLiveness::Unsupported;
        }
        if (end == std::string_view::npos) break;
        output.remove_prefix(end + 1);
    }
    return SourceLiveness::Unknown;
}

inline std::string parseTrimmedFirstLine(std::string_view output) {
    if (hasAdbErrorOutput(output)) return {};
    while (!output.empty()) {
        const auto end = output.find('\n');
        auto line = output.substr(0, end);
        const auto first = line.find_first_not_of(" \t\r");
        if (first != std::string_view::npos) {
            line = line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
            return isSafeShellToken(line) ? std::string(line) : std::string{};
        }
        if (end == std::string_view::npos) break;
        output.remove_prefix(end + 1);
    }
    return {};
}

inline bool isValidLanIpv4(std::string_view ip) {
    int parts = 0;
    int firstOctet = -1;
    size_t pos = 0;
    while (pos <= ip.size()) {
        const size_t dot = ip.find('.', pos);
        const auto seg = (dot == std::string_view::npos) ? ip.substr(pos) : ip.substr(pos, dot - pos);
        if (seg.empty() || seg.size() > 3) return false;
        int val = 0;
        for (unsigned char c : seg) {
            if (!std::isdigit(c)) return false;
            val = val * 10 + (c - '0');
        }
        if (val > 255) return false;
        if (parts == 0) firstOctet = val;
        ++parts;
        if (dot == std::string_view::npos) break;
        pos = dot + 1;
    }
    return parts == 4 && firstOctet != 0 && firstOctet != 127;
}

inline std::string parseWifiEndpointFromShell(std::string_view output) {
    if (hasAdbErrorOutput(output)) return {};
    int port = 0;
    std::string ipv4;
    while (!output.empty()) {
        const auto end = output.find('\n');
        auto line = output.substr(0, end);
        const auto first = line.find_first_not_of(" \t\r");
        if (first != std::string_view::npos) {
            line = line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
            if (line.starts_with("PORT=")) {
                auto pStr = line.substr(5);
                if (!pStr.empty() && pStr.size() <= 5 &&
                    std::all_of(pStr.begin(), pStr.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
                    int v = 0;
                    for (char c : pStr) v = v * 10 + (c - '0');
                    if (v >= 1 && v <= 65535) port = v;
                }
            } else if (line.starts_with("inet ") && ipv4.empty()) {
                auto rest = line.substr(5);
                const auto slashOrSpace = rest.find_first_of("/ \t");
                auto candidate = (slashOrSpace == std::string_view::npos) ? rest : rest.substr(0, slashOrSpace);
                if (isValidLanIpv4(candidate)) ipv4 = std::string(candidate);
            }
        }
        if (end == std::string_view::npos) break;
        output.remove_prefix(end + 1);
    }
    if (port <= 0 || ipv4.empty()) return {};
    return ipv4 + ":" + std::to_string(port);
}

inline std::vector<std::string> findForwardsOnPort(std::string_view forwardListOutput,
                                                   int port,
                                                   std::string_view remoteSocket) {
    std::vector<std::string> owners;
    if (hasAdbErrorOutput(forwardListOutput)) return owners;
    const std::string expectedLocal = "tcp:" + std::to_string(port);
    std::istringstream entries{std::string(forwardListOutput)};
    std::string line;
    while (std::getline(entries, line)) {
        std::istringstream entry(line);
        std::string serial, local, remote;
        if (entry >> serial >> local >> remote &&
            local == expectedLocal && remote == remoteSocket) {
            if (std::find(owners.begin(), owners.end(), serial) == owners.end()) {
                owners.push_back(serial);
            }
        }
    }
    return owners;
}

// Select the ADB device serial to target. When a preferred serial is pinned
// in config.ini, wait for that device rather than silently switching to a
// different phone or unverified transport.
inline std::string selectTargetDevice(const std::vector<std::string>& devices,
                                      std::string_view preferredSerial) {
    if (devices.empty()) return {};
    if (!preferredSerial.empty()) {
        for (const auto& device : devices) {
            if (device == preferredSerial) return device;
        }
        return {};
    }
    return devices[0];
}

// Collect online network ADB transports that may belong to the same physical
// phone when a pinned USB serial is offline. Never includes other USB serials.
inline std::vector<std::string> collectNetworkFallbackCandidates(
    const std::vector<std::string>& devices, std::string_view preferredSerial) {
    std::vector<std::string> candidates;
    if (preferredSerial.empty() || isNetworkAdbSerial(preferredSerial)) return candidates;
    for (const auto& device : devices) {
        if (isNetworkAdbSerial(device)) candidates.push_back(device);
    }
    return candidates;
}

class TrayAlertTracker {
public:
    explicit TrayAlertTracker(uint64_t startedAtMs = 0) : m_startedAtMs(startedAtMs) {}

    TrayAlertDecision evaluate(uint64_t nowMs, TransportState state, bool micRequested,
                               std::string_view preferredSerial, std::string_view activeSerial) {
        if (m_startedAtMs == 0) m_startedAtMs = nowMs;
        const std::string target = preferredSerial.empty() ? "auto" : std::string(preferredSerial);
        const std::string active = std::string(activeSerial);

        if (state == TransportState::Starting) {
            m_prevMicRequested = micRequested;
            return {};
        }

        if (state == TransportState::UsbReady) {
            TrayAlertDecision decision;
            if (m_disconnectAlerted) {
                decision = {AlertKind::Success, active + " - Reconnected"};
            } else if (m_lastStableState == TransportState::WifiFallback) {
                decision = {AlertKind::Success, active + " - Switched back"};
            }
            m_disconnectedSinceMs = 0;
            m_disconnectAlerted = false;
            m_lastStableState = TransportState::UsbReady;
            m_prevMicRequested = micRequested;
            return decision;
        }

        if (state == TransportState::WifiFallback) {
            TrayAlertDecision decision;
            if (m_disconnectAlerted) {
                decision = {AlertKind::Info, active + " (USB off)"};
            } else if (m_lastStableState != TransportState::WifiFallback) {
                decision = {AlertKind::Info, active + " (USB off)"};
            }
            m_disconnectedSinceMs = 0;
            m_disconnectAlerted = false;
            m_lastStableState = TransportState::WifiFallback;
            m_prevMicRequested = micRequested;
            return decision;
        }

        // TransportState::Disconnected
        if (m_disconnectedSinceMs == 0) m_disconnectedSinceMs = nowMs;
        const bool micJustActivated = micRequested && !m_prevMicRequested;
        m_prevMicRequested = micRequested;

        const std::string msg = target + " - USB & Wi-Fi off";
        if (!m_disconnectAlerted) {
            const bool pastStartupGrace = (nowMs - m_startedAtMs) >= kStartupGraceMs;
            const bool confirmedLost = (nowMs - m_disconnectedSinceMs) >= kDisconnectConfirmMs;
            const bool userTriedMic = micRequested && (nowMs - m_startedAtMs) >= kMicAttemptMinUptimeMs;
            if ((pastStartupGrace && confirmedLost) || userTriedMic) {
                m_disconnectAlerted = true;
                m_lastDisconnectAlertMs = nowMs;
                return {AlertKind::Warning, msg};
            }
            return {};
        }

        if ((micJustActivated || micRequested) &&
            (nowMs - m_lastDisconnectAlertMs) >= kMicAttemptRemindCooldownMs) {
            m_lastDisconnectAlertMs = nowMs;
            return {AlertKind::Warning, msg};
        }
        return {};
    }

private:
    uint64_t m_startedAtMs{0};
    TransportState m_lastStableState{TransportState::Starting};
    uint64_t m_disconnectedSinceMs{0};
    uint64_t m_lastDisconnectAlertMs{0};
    bool m_disconnectAlerted{false};
    bool m_prevMicRequested{false};
};

inline std::string formatTrayTooltip(TransportState transport, bool isStreaming, bool isConnected,
                                     std::string_view preferredSerial,
                                     std::string_view activeSerial) {
    const std::string target = preferredSerial.empty() ? "auto" : std::string(preferredSerial);
    if (transport == TransportState::Disconnected) {
        return "VoxMic - Disconnected (USB & Wi-Fi offline: " + target + ")";
    }
    if (transport == TransportState::Starting) {
        return "VoxMic - Starting...";
    }
    const char* activity = isStreaming ? "Streaming" : (isConnected ? "Connected" : "Idle");
    const char* link = (transport == TransportState::WifiFallback) ? "Wi-Fi" : "USB";
    const std::string id = activeSerial.empty() ? target : std::string(activeSerial);
    return std::string("VoxMic - ") + activity + " (" + link + ": " + id + ")";
}

// 100ms waitForData ticks: detect a dead forward quickly before the first PCM
// block arrives (2.0s), while tolerating brief scheduling hiccups mid-stream (5.0s).
inline constexpr int kInitialAudioStallTicks = 20;
inline constexpr int kActiveAudioStallTicks = 50;

inline bool isBridgeStalled(bool hasAudio, int staleTicks) noexcept {
    return staleTicks >= (hasAudio ? kActiveAudioStallTicks : kInitialAudioStallTicks);
}

} // namespace adb_helpers
