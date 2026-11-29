#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace adb_helpers {

enum class SourceLiveness {
    Alive,
    Dead,
    Unknown
};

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

inline bool hasAdbErrorOutput(std::string_view result) {
    const std::string lower = toLowerAscii(result);
    return lower.find("error") != std::string::npos ||
           lower.find("offline") != std::string::npos ||
           lower.find("unauthorized") != std::string::npos ||
           lower.find("no devices") != std::string::npos ||
           lower.find("more than one device") != std::string::npos ||
           lower.find("not found") != std::string::npos ||
           lower.find("[timeout]") != std::string::npos;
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
    if (output.find("ALIVE") != std::string_view::npos) {
        return SourceLiveness::Alive;
    }
    if (output.find("DEAD") != std::string_view::npos) {
        return SourceLiveness::Dead;
    }
    return SourceLiveness::Unknown;
}

} // namespace adb_helpers
