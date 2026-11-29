#pragma once

#include <string>
#include <stop_token>
#include <vector>
#include "adb_control_helpers.h"
#include "app_error.h"

std::string runCommandNoWindow(const std::string& cmdLine, unsigned long timeoutMs = 5000,
                               std::stop_token stop = {});

class ADBControl {
public:
    enum class Listener { Unverified, Ready };

    explicit ADBControl(std::stop_token stop = {}) : m_stop(stop) {}
    bool init(const std::string& preferredSerial = "");
    std::expected<Listener, AppError> setupAudioSource(const std::string& androidComponent,
        const std::string& androidSocket, int port, bool ns, bool aec, bool agc);
    void cleanup(int port = 27183);

    bool isADBExists() const;
    std::vector<std::string> getDevices() const;
    bool isDeviceOnline(const std::string& preferredSerial = "") const;
    const std::string& selectedSerial() const;
    adb_helpers::SourceLiveness checkAudioSourceLiveness(const std::string& component,
                                                         const std::string& socketName,
                                                         unsigned long timeoutMs = 500) const;
    bool verifyForward(int port, const std::string& remoteSocket) const;

private:
    bool startApp(const std::string& component, bool ns, bool aec, bool agc,
                  bool headless, unsigned long timeoutMs) const;
    bool createForward(int port, const std::string& remoteSocket);
    std::string commandPrefix() const;
    std::stop_token m_stop;
    std::string m_serial;
};
