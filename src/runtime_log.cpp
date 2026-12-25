#include "runtime_log.h"
#include "runtime_paths.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>

namespace voxlog {

namespace {

constexpr ULONGLONG kMaxLogBytes = 2ULL * 1024ULL * 1024ULL;

struct LogState {
    std::mutex mutex;
    std::wstring path;
    FILE* file{nullptr};
    std::atomic<bool> shuttingDown{false};
};

// Intentionally immortal so a detached worker finishing during CRT teardown
// can never touch a destroyed mutex or path string.
LogState& state() {
    static auto* s = new LogState();
    return *s;
}

void openLogFileLocked(LogState& s) {
    if (s.file || s.path.empty()) return;
    s.file = _wfsopen(s.path.c_str(), L"a", _SH_DENYNO);
}

void rotateIfNeededLocked(LogState& s) {
    if (s.path.empty()) return;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(s.path.c_str(), GetFileExInfoStandard, &data)) {
        return;
    }
    const ULONGLONG size =
        (static_cast<ULONGLONG>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    if (size < kMaxLogBytes) return;

    if (s.file) {
        std::fclose(s.file);
        s.file = nullptr;
    }
    const std::wstring backup = s.path + L".1";
    MoveFileExW(s.path.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING);
}

} // namespace

void init() {
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.shuttingDown.store(false, std::memory_order_release);
    s.path = runtime_paths::LogPath();
    rotateIfNeededLocked(s);
    openLogFileLocked(s);
}

void shutdown() {
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.shuttingDown.store(true, std::memory_order_release);
    if (s.file) {
        std::fflush(s.file);
        std::fclose(s.file);
        s.file = nullptr;
    }
}

void log(const char* fmt, ...) {
    if (!fmt) return;
    auto& s = state();
    if (s.shuttingDown.load(std::memory_order_acquire)) return;

    char msgBuf[1024];
    va_list args;
    va_start(args, fmt);
    const int n = std::vsnprintf(msgBuf, sizeof(msgBuf), fmt, args);
    va_end(args);
    if (n < 0) return;

    size_t len = (n < static_cast<int>(sizeof(msgBuf)))
        ? static_cast<size_t>(n)
        : sizeof(msgBuf) - 1;
    while (len > 0 && (msgBuf[len - 1] == '\n' || msgBuf[len - 1] == '\r')) {
        msgBuf[--len] = '\0';
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);

    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.shuttingDown.load(std::memory_order_relaxed)) return;

    if (GetConsoleWindow()) {
        std::printf("[%02u:%02u:%02u.%03u] %s\n",
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msgBuf);
        std::fflush(stdout);
    }

    if (!s.path.empty()) {
        rotateIfNeededLocked(s);
        openLogFileLocked(s);
        if (s.file) {
            std::fprintf(s.file, "[%04u-%02u-%02u %02u:%02u:%02u.%03u] %s\n",
                st.wYear, st.wMonth, st.wDay,
                st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msgBuf);
            std::fflush(s.file);
        }
    }
}

} // namespace voxlog
