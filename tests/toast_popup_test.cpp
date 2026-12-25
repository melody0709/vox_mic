#include "toast_popup.h"

#include <cstdio>
#include <cstring>

namespace {

int failures = 0;

void expect(bool cond, const char* msg) {
    if (cond) return;
    std::fprintf(stderr, "FAILED: %s\n", msg);
    ++failures;
}

void pumpMessagesFor(DWORD ms) {
    const ULONGLONG deadline = GetTickCount64() + ms;
    while (GetTickCount64() < deadline) {
        MSG msg{};
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        Sleep(15);
    }
}

} // namespace

int main(int argc, char* argv[]) {
    bool previewMode = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--preview") == 0) previewMode = true;
    }

    const HWND fgBefore = GetForegroundWindow();
    ToastPopup toast;
    const unsigned int durationMs = previewMode ? 3500 : 120;
    toast.show(GetModuleHandleA(nullptr),
        "VoxMic - Wi-Fi Fallback",
        "10.10.10.231:8888 (USB off)",
        ToastTone::Info, durationMs);
    pumpMessagesFor(30);

    const HWND hwnd = toast.hwnd();
    expect(hwnd != nullptr && IsWindow(hwnd), "toast window created");
    expect(IsWindowVisible(hwnd) != FALSE, "toast window visible");
    expect(GetForegroundWindow() == fgBefore, "toast must not steal foreground focus");

    RECT rc{};
    RECT wa{};
    GetWindowRect(hwnd, &rc);
    if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0)) {
        wa = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    const int centerX = (wa.left + wa.right) / 2;
    const int centerY = (wa.top + wa.bottom) / 2;
    expect(rc.left > centerX && rc.top > centerY,
           "toast must sit strictly in the bottom-right quadrant");
    expect(rc.right <= wa.right && rc.bottom <= wa.bottom,
           "toast must stay inside primary monitor work area");

    // Verify all 3 tones share identical uniform width & height.
    const int infoW = rc.right - rc.left;
    const int infoH = rc.bottom - rc.top;
    toast.show(GetModuleHandleA(nullptr),
        "VoxMic - Disconnected",
        "42f159a4 - USB & Wi-Fi off",
        ToastTone::Warning, durationMs);
    pumpMessagesFor(30);
    RECT rcWarn{};
    GetWindowRect(hwnd, &rcWarn);
    expect((rcWarn.right - rcWarn.left) == infoW && (rcWarn.bottom - rcWarn.top) == infoH,
           "warning toast must have identical uniform width and height");

    toast.show(GetModuleHandleA(nullptr),
        "VoxMic - USB Connected",
        "42f159a4 - Switched back",
        ToastTone::Success, durationMs);
    pumpMessagesFor(30);
    RECT rcOk{};
    GetWindowRect(hwnd, &rcOk);
    expect((rcOk.right - rcOk.left) == infoW && (rcOk.bottom - rcOk.top) == infoH,
           "success toast must have identical uniform width and height");

    if (previewMode) {
        std::printf("Toast rect: (%ld,%ld)-(%ld,%ld) workArea=(%ld,%ld)-(%ld,%ld)\n",
            rc.left, rc.top, rc.right, rc.bottom, wa.left, wa.top, wa.right, wa.bottom);
        pumpMessagesFor(durationMs + 200);
    } else {
        pumpMessagesFor(durationMs + 150);
    }
    expect(!IsWindowVisible(hwnd), "toast auto-dismissed after duration");

    toast.destroy();
    if (failures != 0) {
        std::fprintf(stderr, "toast_popup_test failed: %d checks\n", failures);
        return 1;
    }
    std::puts("toast_popup_test passed");
    return 0;
}
