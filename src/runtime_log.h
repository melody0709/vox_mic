#pragma once

namespace voxlog {

// Opens the rolling runtime log under MutableDataDir()\voxmic.log.
// Safe to call once at startup; subsequent log() calls remain no-op for the
// file sink if initialization failed, while still writing to stdout.
void init();
void shutdown();

// Thread-safe timestamped diagnostic logging (file + stdout).
// Never call on the real-time WASAPI render hot path.
void log(const char* fmt, ...);

} // namespace voxlog
