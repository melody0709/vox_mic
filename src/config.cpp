#include "config.h"
#include "runtime_paths.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define INI_SECTION "VoxMic"

static std::string getIniPath() {
    std::wstring wide = runtime_paths::ConfigPath();
    if (wide.empty()) {
        char exePath[MAX_PATH];
        GetModuleFileNameA(NULL, exePath, MAX_PATH);
        std::string path(exePath);
        size_t pos = path.find_last_of("\\/");
        if (pos != std::string::npos) path = path.substr(0, pos + 1);
        path += "config.ini";
        return path;
    }
    int len = WideCharToMultiByte(CP_ACP, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string narrow(len > 0 ? len : 1, '\0');
    if (len > 0) WideCharToMultiByte(CP_ACP, 0, wide.c_str(), -1, &narrow[0], len, nullptr, nullptr);
    if (!narrow.empty() && narrow.back() == '\0') narrow.pop_back();
    return narrow;
}

static std::string readIniString(const char* path, const char* key, const char* def) {
    char buf[256];
    GetPrivateProfileStringA(INI_SECTION, key, def, buf, sizeof(buf), path);
    return buf;
}

static bool hasIniKey(const char* path, const char* key) {
    char value[32] = {};
    constexpr const char* kMissing = "__VOXMIC_MISSING__";
    GetPrivateProfileStringA(
        INI_SECTION, key, kMissing, value,
        static_cast<DWORD>(sizeof(value)), path);
    return std::strcmp(value, kMissing) != 0;
}

static int readIniInt(const char* path, const char* key, int def) {
    return (int)GetPrivateProfileIntA(INI_SECTION, key, def, path);
}

static float readIniFloat(const char* path, const char* key, float def) {
    char buf[64];
    char defStr[64];
    snprintf(defStr, sizeof(defStr), "%.2f", def);
    GetPrivateProfileStringA(INI_SECTION, key, defStr, buf, sizeof(buf), path);
    return (float)atof(buf);
}

static bool writeIniString(const char* path, const char* key, const char* val) {
    return WritePrivateProfileStringA(INI_SECTION, key, val, path) != FALSE;
}

static bool writeIniInt(const char* path, const char* key, int val) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%d", val);
    return WritePrivateProfileStringA(INI_SECTION, key, buf, path) != FALSE;
}

static bool writeIniFloat(const char* path, const char* key, float val) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%.2f", val);
    return WritePrivateProfileStringA(INI_SECTION, key, buf, path) != FALSE;
}

static std::string normalizeDenoiseBackend(const std::string& value) {
    if (_stricmp(value.c_str(), "dpdfnet") == 0) return "dpdfnet";
    return "rnnoise";
}

Config Config::load() {
    Config cfg;
    std::string path = getIniPath();
    const bool hasConfigFile = GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
    // Existing files written before DenoiseBackend was introduced used the old
    // EQ/Compressor/Debug defaults. Preserve those defaults for missing keys;
    // after the next save, all keys are materialized and this path is inert.
    const bool legacyDefaults = hasConfigFile && !hasIniKey(path.c_str(), "DenoiseBackend");

    cfg.serial = readIniString(path.c_str(), "Serial", "");
    cfg.host = readIniString(path.c_str(), "Host", "127.0.0.1");
    cfg.port = readIniInt(path.c_str(), "Port", 27183);
    cfg.androidComponent = readIniString(path.c_str(), "AndroidComponent", cfg.androidComponent.c_str());
    const bool voxMicSource = cfg.androidComponent.starts_with("com.voxmic.source/");
    cfg.androidSocket = readIniString(path.c_str(), "AndroidSocket",
        voxMicSource ? "voxmicsource" : "audiosource");
    if (voxMicSource && cfg.androidSocket == "audiosource") cfg.androidSocket = "voxmicsource";
    cfg.androidAppPreset = readIniInt(path.c_str(), "AndroidAppPreset", 1);
    cfg.gain = readIniFloat(path.c_str(), "Gain", 1.35f);
    if (cfg.gain < 0.25f) cfg.gain = 0.25f;
    if (cfg.gain > 4.0f) cfg.gain = 4.0f;
    cfg.nsEnabled = readIniInt(path.c_str(), "NsEnabled", 0) != 0;
    cfg.aecEnabled = readIniInt(path.c_str(), "AecEnabled", 1) != 0;
    cfg.agcEnabled = readIniInt(path.c_str(), "AgcEnabled", 0) != 0;
    cfg.eqEnabled = readIniInt(path.c_str(), "EqEnabled", legacyDefaults ? 1 : 0) != 0;
    cfg.eqPresence = readIniFloat(path.c_str(), "EqPresence", 3.0f);
    if (cfg.eqPresence < 0.0f) cfg.eqPresence = 0.0f;
    if (cfg.eqPresence > 8.0f) cfg.eqPresence = 8.0f;
    cfg.eqBassCut = readIniFloat(path.c_str(), "EqBassCut", -3.0f);
    if (cfg.eqBassCut < -6.0f) cfg.eqBassCut = -6.0f;
    if (cfg.eqBassCut > 0.0f) cfg.eqBassCut = 0.0f;
    cfg.compressorEnabled = readIniInt(
        path.c_str(), "CompressorEnabled", legacyDefaults ? 1 : 0) != 0;
    cfg.nrEnabled = readIniInt(path.c_str(), "NrEnabled", 1) != 0;
    cfg.nrStrength = readIniFloat(path.c_str(), "NrStrength", 0.6f);
    if (cfg.nrStrength < 0.3f) cfg.nrStrength = 0.3f;
    if (cfg.nrStrength > 0.95f) cfg.nrStrength = 0.95f;
    cfg.denoiseBackend = normalizeDenoiseBackend(readIniString(
        path.c_str(), "DenoiseBackend", legacyDefaults ? "rnnoise" : "dpdfnet"));
    cfg.debugConsole = readIniInt(
        path.c_str(), "DebugConsole", legacyDefaults ? 1 : 0) != 0;
    cfg.demandMode = readIniInt(path.c_str(), "DemandMode", 1) != 0;
    cfg.alwaysHot = readIniInt(path.c_str(), "AlwaysHot", 0) != 0;

    return cfg;
}

std::expected<void, AppError> Config::save() const {
    std::string path = getIniPath();

    // WritePrivateProfileStringA updates individual keys; this sequence is not
    // atomic. A failure can leave config.ini partially updated, so callers must
    // retain the previous configuration and attempt an explicit rollback.
    bool ok = true;
    ok = writeIniString(path.c_str(), "Serial", serial.c_str()) && ok;
    ok = writeIniString(path.c_str(), "Host", host.c_str()) && ok;
    ok = writeIniInt(path.c_str(), "Port", port) && ok;
    ok = writeIniString(path.c_str(), "AndroidSocket", androidSocket.c_str()) && ok;
    ok = writeIniString(path.c_str(), "AndroidComponent", androidComponent.c_str()) && ok;
    ok = writeIniInt(path.c_str(), "AndroidAppPreset", androidAppPreset) && ok;
    ok = writeIniFloat(path.c_str(), "Gain", gain) && ok;
    ok = writeIniInt(path.c_str(), "NsEnabled", nsEnabled ? 1 : 0) && ok;
    ok = writeIniInt(path.c_str(), "AecEnabled", aecEnabled ? 1 : 0) && ok;
    ok = writeIniInt(path.c_str(), "AgcEnabled", agcEnabled ? 1 : 0) && ok;
    ok = writeIniInt(path.c_str(), "EqEnabled", eqEnabled ? 1 : 0) && ok;
    ok = writeIniFloat(path.c_str(), "EqPresence", eqPresence) && ok;
    ok = writeIniFloat(path.c_str(), "EqBassCut", eqBassCut) && ok;
    ok = writeIniInt(path.c_str(), "CompressorEnabled", compressorEnabled ? 1 : 0) && ok;
    ok = writeIniInt(path.c_str(), "NrEnabled", nrEnabled ? 1 : 0) && ok;
    ok = writeIniFloat(path.c_str(), "NrStrength", nrStrength) && ok;
    ok = writeIniString(path.c_str(), "DenoiseBackend",
        normalizeDenoiseBackend(denoiseBackend).c_str()) && ok;
    ok = writeIniInt(path.c_str(), "DebugConsole", debugConsole ? 1 : 0) && ok;
    ok = writeIniInt(path.c_str(), "DemandMode", demandMode ? 1 : 0) && ok;
    ok = writeIniInt(path.c_str(), "AlwaysHot", alwaysHot ? 1 : 0) && ok;
    if (!ok) {
        return std::unexpected(AppError::make(AppErrorCode::io,
            "could not write every key to " + path));
    }
    return {};
}
