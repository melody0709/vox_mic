#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <functional>
#include <mutex>
#include <string>
#include "adb_control_helpers.h"
#include "toast_popup.h"

#define WM_TRAYICON (WM_USER + 1)
#define WM_APP_TRAY_SYNC (WM_APP + 10)
#define ID_TRAYICON 1

#define ID_MENU_DEMAND_MODE  1005
#define ID_MENU_ALWAYS_HOT   1006
#define ID_MENU_SETTINGS     1003
#define ID_MENU_EXIT         1004

class TrayIcon {
public:
    TrayIcon();
    ~TrayIcon();

    bool create(HINSTANCE hInstance, HWND hWnd);
    void destroy();
    bool handleWindowMessage(UINT message);
    void updateIcon(bool isStreaming, bool isConnected);
    void updateStatus(bool isStreaming, bool isConnected, const char* tooltipText);
    void publishBridgeState(bool isStreaming, bool isConnected);
    void publishTransportState(adb_helpers::TransportState transport,
                               const std::string& preferredSerial,
                               const std::string& activeSerial);
    void requestUiSync();
    void syncUi(bool micRequested);
    void showMenu(HWND hWnd);
    void showTooltip(const char* text);
    void showNotification(const char* title, const char* text, ToastTone tone);
    void setDemandMode(bool on);
    void setAlwaysHot(bool on);

    std::function<void()> onExit;

private:
    NOTIFYICONDATAA m_nid{};
    HINSTANCE m_hInstance{nullptr};
    HWND m_hWnd{nullptr};
    HMENU m_hMenu{nullptr};
    UINT m_taskbarCreatedMessage{0};
    bool m_isCreated{false};
    ToastPopup m_toast;

    std::mutex m_syncMtx;
    bool m_pendingStreaming{false};
    bool m_pendingConnected{false};
    adb_helpers::TransportState m_pendingTransport{adb_helpers::TransportState::Starting};
    std::string m_pendingPreferredSerial;
    std::string m_pendingActiveSerial;

    bool m_appliedStreaming{false};
    bool m_appliedConnected{false};
    std::string m_appliedTip;
    adb_helpers::TrayAlertTracker m_alertTracker;

    bool addIcon();
};
