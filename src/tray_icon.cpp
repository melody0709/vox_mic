#include "tray_icon.h"
#include "resource.h"
#include "runtime_log.h"
#include "version.h"
#include <cstdio>

#pragma comment(lib, "shell32.lib")

TrayIcon::TrayIcon() {}

TrayIcon::~TrayIcon() {
    destroy();
}

bool TrayIcon::addIcon() {
    m_isCreated = Shell_NotifyIconA(NIM_ADD, &m_nid) != FALSE;
    return m_isCreated;
}

bool TrayIcon::create(HINSTANCE hInstance, HWND hWnd) {
    m_hInstance = hInstance;
    m_hWnd = hWnd;
    m_alertTracker = adb_helpers::TrayAlertTracker(GetTickCount64());
    m_taskbarCreatedMessage = RegisterWindowMessageA("TaskbarCreated");

    m_nid.cbSize = sizeof(NOTIFYICONDATAA);
    m_nid.hWnd = hWnd;
    m_nid.uID = ID_TRAYICON;
    m_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    m_nid.uCallbackMessage = WM_TRAYICON;
    m_nid.hIcon = LoadIcon(hInstance, MAKEINTRESOURCE(IDI_ICON_IDLE));
    strcpy_s(m_nid.szTip, "VoxMic - Idle");

    m_hMenu = CreatePopupMenu();
    AppendMenuA(m_hMenu, MF_STRING, ID_MENU_DEMAND_MODE, "Demand Mode");
    AppendMenuA(m_hMenu, MF_STRING, ID_MENU_ALWAYS_HOT, "Always Hot");
    AppendMenuA(m_hMenu, MF_STRING, ID_MENU_SETTINGS, "Settings");
    AppendMenuA(m_hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m_hMenu, MF_GRAYED, 0, APP_VERSION);
    AppendMenuA(m_hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m_hMenu, MF_STRING, ID_MENU_EXIT, "Exit");

    return addIcon();
}

void TrayIcon::destroy() {
    m_toast.destroy();
    if (m_isCreated) {
        Shell_NotifyIconA(NIM_DELETE, &m_nid);
        m_isCreated = false;
    }
    if (m_hMenu) {
        DestroyMenu(m_hMenu);
        m_hMenu = nullptr;
    }
    std::lock_guard<std::mutex> lock(m_syncMtx);
    m_hWnd = nullptr;
}

bool TrayIcon::handleWindowMessage(UINT message) {
    if (m_taskbarCreatedMessage == 0 || message != m_taskbarCreatedMessage) {
        return false;
    }

    // Explorer owns notification-area icons. When it restarts, its copy of
    // the icon disappears even though this process still considers it added.
    // Re-add the existing NOTIFYICONDATA so the current visual state and
    // tooltip are restored without rebuilding the tray menu.
    m_isCreated = false;
    addIcon();
    return true;
}

void TrayIcon::updateIcon(bool isStreaming, bool isConnected) {
    const char* tip = isStreaming ? "VoxMic - Streaming"
                    : (isConnected ? "VoxMic - Connected" : "VoxMic - Idle");
    updateStatus(isStreaming, isConnected, tip);
}

void TrayIcon::updateStatus(bool isStreaming, bool isConnected, const char* tooltipText) {
    if (!m_isCreated) return;

    if (isStreaming) {
        m_nid.hIcon = LoadIcon(GetModuleHandle(NULL), MAKEINTRESOURCE(IDI_ICON_STREAMING));
    } else if (isConnected) {
        m_nid.hIcon = LoadIcon(GetModuleHandle(NULL), MAKEINTRESOURCE(IDI_ICON_CONNECTED));
    } else {
        m_nid.hIcon = LoadIcon(GetModuleHandle(NULL), MAKEINTRESOURCE(IDI_ICON_IDLE));
    }
    snprintf(m_nid.szTip, sizeof(m_nid.szTip), "%s",
        (tooltipText && tooltipText[0]) ? tooltipText : "VoxMic");

    m_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    Shell_NotifyIconA(NIM_MODIFY, &m_nid);
}

void TrayIcon::requestUiSync() {
    HWND target = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_syncMtx);
        target = m_hWnd;
    }
    if (target) {
        PostMessageA(target, WM_APP_TRAY_SYNC, 0, 0);
    }
}

void TrayIcon::publishBridgeState(bool isStreaming, bool isConnected) {
    HWND target = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_syncMtx);
        m_pendingStreaming = isStreaming;
        m_pendingConnected = isConnected;
        target = m_hWnd;
    }
    if (target) {
        PostMessageA(target, WM_APP_TRAY_SYNC, 0, 0);
    }
}

void TrayIcon::publishTransportState(adb_helpers::TransportState transport,
                                     const std::string& preferredSerial,
                                     const std::string& activeSerial) {
    HWND target = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_syncMtx);
        m_pendingTransport = transport;
        m_pendingPreferredSerial = preferredSerial;
        m_pendingActiveSerial = activeSerial;
        target = m_hWnd;
    }
    if (target) {
        PostMessageA(target, WM_APP_TRAY_SYNC, 0, 0);
    }
}

void TrayIcon::syncUi(bool micRequested) {
    if (!m_isCreated) return;
    bool isStreaming = false, isConnected = false;
    adb_helpers::TransportState transport = adb_helpers::TransportState::Starting;
    std::string preferred, active;
    {
        std::lock_guard<std::mutex> lock(m_syncMtx);
        isStreaming = m_pendingStreaming;
        isConnected = m_pendingConnected;
        transport = m_pendingTransport;
        preferred = m_pendingPreferredSerial;
        active = m_pendingActiveSerial;
    }
    const std::string tip = adb_helpers::formatTrayTooltip(
        transport, isStreaming, isConnected, preferred, active);
    if (isStreaming != m_appliedStreaming || isConnected != m_appliedConnected ||
        tip != m_appliedTip) {
        m_appliedStreaming = isStreaming;
        m_appliedConnected = isConnected;
        m_appliedTip = tip;
        updateStatus(isStreaming, isConnected, tip.c_str());
    }
    const auto decision = m_alertTracker.evaluate(
        GetTickCount64(), transport, micRequested, preferred, active);
    if (decision.kind != adb_helpers::AlertKind::None) {
        ToastTone tone = ToastTone::Info;
        const char* title = "VoxMic - Wi-Fi Fallback";
        if (decision.kind == adb_helpers::AlertKind::Warning) {
            tone = ToastTone::Warning;
            title = "VoxMic - Disconnected";
        } else if (decision.kind == adb_helpers::AlertKind::Success) {
            tone = ToastTone::Success;
            title = "VoxMic - USB Connected";
        }
        showNotification(title, decision.message.c_str(), tone);
        voxlog::log("[Tray] Notification (tone=%d): %s",
            static_cast<int>(tone), decision.message.c_str());
    }
}

void TrayIcon::showMenu(HWND hWnd) {
    if (!m_isCreated) return;

    POINT pt;
    GetCursorPos(&pt);

    SetForegroundWindow(hWnd);
    TrackPopupMenu(m_hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hWnd, NULL);
    PostMessage(hWnd, WM_NULL, 0, 0);
}

void TrayIcon::setDemandMode(bool on) {
    if (!m_isCreated || !m_hMenu) return;
    CheckMenuItem(m_hMenu, ID_MENU_DEMAND_MODE,
        on ? MF_CHECKED : MF_UNCHECKED);
}

void TrayIcon::setAlwaysHot(bool on) {
    if (!m_isCreated || !m_hMenu) return;
    CheckMenuItem(m_hMenu, ID_MENU_ALWAYS_HOT,
        on ? MF_CHECKED : MF_UNCHECKED);
}

void TrayIcon::showTooltip(const char* text) {
    showNotification("VoxMic", text, ToastTone::Info);
}

void TrayIcon::showNotification(const char* title, const char* text, ToastTone tone) {
    if (!m_isCreated || !text || !text[0]) return;
    m_toast.show(m_hInstance, title, text, tone);
}
