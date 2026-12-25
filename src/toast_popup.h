#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>

enum class ToastTone {
    Info,
    Success,
    Warning,
};

// Lightweight, focus-safe, DPI-aware floating notification card anchored to the
// bottom-right corner of the primary monitor work area. Must be created,
// shown, and destroyed on the UI thread only.
class ToastPopup {
public:
    ToastPopup() = default;
    ~ToastPopup();

    ToastPopup(const ToastPopup&) = delete;
    ToastPopup& operator=(const ToastPopup&) = delete;

    void show(HINSTANCE hInstance, const char* title, const char* message,
              ToastTone tone, unsigned int durationMs = 0);
    void hide();
    void destroy();
    HWND hwnd() const { return m_hwnd; }

private:
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    bool ensureWindow(HINSTANCE hInstance);
    void repositionAndPaint();
    void paint(HDC hdc);
    COLORREF accentColor() const;
    int scaleDpi(int dip) const;

    HWND m_hwnd{nullptr};
    UINT m_dpi{96};
    std::string m_title;
    std::string m_message;
    ToastTone m_tone{ToastTone::Info};
};
