#include "toast_popup.h"

#include <algorithm>

namespace {

constexpr const char* kToastClassName = "VoxMicBottomRightToast";
constexpr UINT_PTR kDismissTimerId = 1;
constexpr unsigned int kDefaultInfoDurationMs = 6000;
constexpr unsigned int kDefaultWarningDurationMs = 8000;
constexpr int kToastWidthDip = 232;
constexpr int kToastMinHeightDip = 48;
constexpr int kEdgeMarginDip = 20;
constexpr int kAccentBarDip = 10;
constexpr int kPadLeftDip = 11;
constexpr int kPadRightDip = 10;
constexpr int kPadTopDip = 7;
constexpr int kPadBottomDip = 7;
constexpr int kTitleGapDip = 2;

// Dark HUD palette tuned for peripheral status recognition on dark desktops.
constexpr COLORREF kDarkSurface = RGB(0x1C, 0x1E, 0x22);
constexpr COLORREF kDarkBorder = RGB(0x2F, 0x33, 0x3B);
constexpr COLORREF kDarkTitleText = RGB(0xF3, 0xF4, 0xF6);
constexpr COLORREF kDarkBodyText = RGB(0x9C, 0xA3, 0xAF);
constexpr COLORREF kAccentBlue = RGB(0x38, 0xBD, 0xF8);
constexpr COLORREF kAccentGreen = RGB(0x10, 0xB9, 0x81);
constexpr COLORREF kAccentRed = RGB(0xEF, 0x44, 0x44);

using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);

void applyWin11RoundedCorners(HWND hwnd) {
    HMODULE dwm = LoadLibraryA("dwmapi.dll");
    if (!dwm) return;
    auto fn = reinterpret_cast<DwmSetWindowAttributeFn>(
        GetProcAddress(dwm, "DwmSetWindowAttribute"));
    if (fn) {
        constexpr DWORD kDwmwaWindowCornerPreference = 33;
        constexpr DWORD kDwmwcpRound = 2;
        const DWORD pref = kDwmwcpRound;
        fn(hwnd, kDwmwaWindowCornerPreference, &pref, sizeof(pref));
    }
    FreeLibrary(dwm);
}

UINT queryPrimaryMonitorDpi(HWND hwnd) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    HMODULE user32 = GetModuleHandleA("user32.dll");
    if (user32 && hwnd) {
        auto fn = reinterpret_cast<GetDpiForWindowFn>(
            GetProcAddress(user32, "GetDpiForWindow"));
        if (fn) {
            const UINT dpi = fn(hwnd);
            if (dpi >= 96) return dpi;
        }
    }
    HDC screen = GetDC(nullptr);
    UINT dpi = 96;
    if (screen) {
        dpi = static_cast<UINT>(GetDeviceCaps(screen, LOGPIXELSX));
        ReleaseDC(nullptr, screen);
    }
    return dpi >= 96 ? dpi : 96;
}

HFONT createUiFont(UINT dpi, int pointSize, int weight) {
    const int height = -MulDiv(pointSize, static_cast<int>(dpi), 72);
    return CreateFontA(
        height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");
}

} // namespace

ToastPopup::~ToastPopup() {
    destroy();
}

int ToastPopup::scaleDpi(int dip) const {
    return MulDiv(dip, static_cast<int>(m_dpi), 96);
}

COLORREF ToastPopup::accentColor() const {
    switch (m_tone) {
    case ToastTone::Success: return kAccentGreen;
    case ToastTone::Warning: return kAccentRed;
    case ToastTone::Info:
    default:
        return kAccentBlue;
    }
}

bool ToastPopup::ensureWindow(HINSTANCE hInstance) {
    if (m_hwnd && IsWindow(m_hwnd)) return true;

    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
    wc.lpfnWndProc = &ToastPopup::wndProc;
    wc.hInstance = hInstance ? hInstance : GetModuleHandleA(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_HAND);
    wc.lpszClassName = kToastClassName;
    RegisterClassExA(&wc);

    m_hwnd = CreateWindowExA(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        kToastClassName,
        "",
        WS_POPUP,
        0, 0, 1, 1,
        nullptr,
        nullptr,
        wc.hInstance,
        this);
    if (!m_hwnd) return false;

    SetLayeredWindowAttributes(m_hwnd, 0, 246, LWA_ALPHA);
    applyWin11RoundedCorners(m_hwnd);
    return true;
}

void ToastPopup::show(HINSTANCE hInstance, const char* title, const char* message,
                      ToastTone tone, unsigned int durationMs) {
    if (!message || !message[0]) return;
    if (!ensureWindow(hInstance)) return;

    m_title = (title && title[0]) ? title : "VoxMic";
    m_message = message;
    m_tone = tone;

    repositionAndPaint();

    const unsigned int timeoutMs = durationMs > 0
        ? durationMs
        : (tone == ToastTone::Warning ? kDefaultWarningDurationMs : kDefaultInfoDurationMs);
    SetTimer(m_hwnd, kDismissTimerId, timeoutMs, nullptr);
}

void ToastPopup::hide() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    KillTimer(m_hwnd, kDismissTimerId);
    ShowWindow(m_hwnd, SW_HIDE);
}

void ToastPopup::destroy() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kDismissTimerId);
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
}

void ToastPopup::repositionAndPaint() {
    if (!m_hwnd) return;
    m_dpi = queryPrimaryMonitorDpi(m_hwnd);

    const int width = scaleDpi(kToastWidthDip);
    const int accentW = scaleDpi(kAccentBarDip);
    const int padL = scaleDpi(kPadLeftDip);
    const int padR = scaleDpi(kPadRightDip);
    const int padT = scaleDpi(kPadTopDip);
    const int padB = scaleDpi(kPadBottomDip);
    const int gap = scaleDpi(kTitleGapDip);
    const int textW = std::max(80, width - accentW - padL - padR);

    int titleH = scaleDpi(17);
    int bodyH = scaleDpi(15);
    if (HDC hdc = GetDC(m_hwnd)) {
        HFONT titleFont = createUiFont(m_dpi, 10, FW_SEMIBOLD);
        HFONT bodyFont = createUiFont(m_dpi, 9, FW_NORMAL);
        HGDIOBJ oldFont = SelectObject(hdc, titleFont);
        RECT rcTitle{0, 0, textW, 0};
        DrawTextA(hdc, m_title.c_str(), -1, &rcTitle,
            DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
        titleH = rcTitle.bottom - rcTitle.top;

        SelectObject(hdc, bodyFont);
        RECT rcBody{0, 0, textW, 0};
        DrawTextA(hdc, m_message.c_str(), -1, &rcBody,
            DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        bodyH = rcBody.bottom - rcBody.top;

        SelectObject(hdc, oldFont);
        DeleteObject(titleFont);
        DeleteObject(bodyFont);
        ReleaseDC(m_hwnd, hdc);
    }

    const int height = std::max(scaleDpi(kToastMinHeightDip), padT + titleH + gap + bodyH + padB);
    RECT workArea{};
    if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, &workArea, 0)) {
        workArea.left = 0;
        workArea.top = 0;
        workArea.right = GetSystemMetrics(SM_CXSCREEN);
        workArea.bottom = GetSystemMetrics(SM_CYSCREEN);
    }

    const int margin = scaleDpi(kEdgeMarginDip);
    const int x = std::max<int>(workArea.left + margin, workArea.right - width - margin);
    const int y = std::max<int>(workArea.top + margin, workArea.bottom - height - margin);

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, width, height,
        SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(m_hwnd, nullptr, TRUE);
    UpdateWindow(m_hwnd);
}

void ToastPopup::paint(HDC hdc) {
    RECT rc{};
    GetClientRect(m_hwnd, &rc);

    HBRUSH bgBrush = CreateSolidBrush(kDarkSurface);
    FillRect(hdc, &rc, bgBrush);
    DeleteObject(bgBrush);

    // Subtle 1px dark border around card
    HBRUSH borderBrush = CreateSolidBrush(kDarkBorder);
    FrameRect(hdc, &rc, borderBrush);
    DeleteObject(borderBrush);

    // Wide semantic color stripe along the left edge
    const int accentW = scaleDpi(kAccentBarDip);
    RECT accentRc{rc.left, rc.top, rc.left + accentW, rc.bottom};
    HBRUSH accentBrush = CreateSolidBrush(accentColor());
    FillRect(hdc, &accentRc, accentBrush);
    DeleteObject(accentBrush);

    const int padL = scaleDpi(kPadLeftDip);
    const int padR = scaleDpi(kPadRightDip);
    const int padT = scaleDpi(kPadTopDip);
    const int padB = scaleDpi(kPadBottomDip);
    const int gap = scaleDpi(kTitleGapDip);

    SetBkMode(hdc, TRANSPARENT);
    HFONT titleFont = createUiFont(m_dpi, 10, FW_SEMIBOLD);
    HFONT bodyFont = createUiFont(m_dpi, 9, FW_NORMAL);

    HGDIOBJ oldFont = SelectObject(hdc, titleFont);
    SetTextColor(hdc, kDarkTitleText);
    RECT titleRc{rc.left + accentW + padL, rc.top + padT, rc.right - padR, rc.bottom - padB};
    const int titleH = DrawTextA(hdc, m_title.c_str(), -1, &titleRc,
        DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    SelectObject(hdc, bodyFont);
    SetTextColor(hdc, kDarkBodyText);
    RECT bodyRc{rc.left + accentW + padL, rc.top + padT + titleH + gap,
                rc.right - padR, rc.bottom - padB};
    DrawTextA(hdc, m_message.c_str(), -1, &bodyRc,
        DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);

    SelectObject(hdc, oldFont);
    DeleteObject(titleFont);
    DeleteObject(bodyFont);
}

LRESULT CALLBACK ToastPopup::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ToastPopup* self = reinterpret_cast<ToastPopup*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTA*>(lParam);
        self = static_cast<ToastPopup*>(cs->lpCreateParams);
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        if (self) self->hide();
        return 0;
    case WM_TIMER:
        if (wParam == kDismissTimerId && self) self->hide();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        if (self && hdc) self->paint(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    default:
        return DefWindowProcA(hwnd, msg, wParam, lParam);
    }
}
