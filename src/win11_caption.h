#pragma once

// Windows 11 SDK, C++17. One Caption per resizable top-level HWND.
// The host supplies its artwork and content. Windows owns all three buttons.
#include <windows.h>
#include <dwmapi.h>
#ifdef _MSC_VER
#pragma comment(lib, "dwmapi.lib")
#endif

namespace win11 {
class Caption {
    int applied = -1;

    static int px(HWND h, int dip) {
        return MulDiv(dip, GetDpiForWindow(h), 96);
    }

    static bool enabled(HWND h) {
        return (GetWindowLongPtrW(h, GWL_STYLE) & WS_CAPTION) == WS_CAPTION;
    }

    // The invisible sizing frame above the work area clips maximized windows.
    // Compensate in the layout only. Never move the origin of the DWM surface.
    static int top(HWND h) {
        if (!IsZoomed(h)) return 1; // physical border pixel
        const UINT dpi = GetDpiForWindow(h);
        return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) +
               GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
    }

    static bool buttonBounds(HWND h, RECT& buttons) {
        RECT outer{};
        if (FAILED(DwmGetWindowAttribute(h, DWMWA_CAPTION_BUTTON_BOUNDS,
                                         &buttons, sizeof buttons)) ||
            IsRectEmpty(&buttons) || !GetWindowRect(h, &outer)) return false;
        OffsetRect(&buttons, outer.left, outer.top);
        return true;
    }

    static bool hitTest(HWND h, WPARAM w, LPARAM l, LRESULT& result) {
        const bool handled = DwmDefWindowProc(h, WM_NCHITTEST, w, l, &result) != FALSE;
        if (handled && (result == HTMINBUTTON || result == HTMAXBUTTON || result == HTCLOSE))
            return true;

        const POINT screen{static_cast<short>(LOWORD(l)), static_cast<short>(HIWORD(l))};
        POINT p = screen;
        ScreenToClient(h, &p);
        RECT client{};
        GetClientRect(h, &client);
        if (p.y < 0 || p.y >= inset(h) || p.x < 0 || p.x >= client.right)
            return false; // keep default side and bottom resize handling
        if (!IsZoomed(h) && p.y == 0) {
            result = HTTOP; // keep the physical sizing border out of the fallback
            return true;
        }

        // DWM may classify an inactive caption as one drag surface. Try the
        // real button rectangles before accepting HTCAPTION. Never send clicks.
        TITLEBARINFOEX bar{};
        bar.cbSize = sizeof bar;
        SendMessageW(h, WM_GETTITLEBARINFOEX, 0, reinterpret_cast<LPARAM>(&bar));
        constexpr int indices[] = {2, 3, 5};
        constexpr int hits[] = {HTMINBUTTON, HTMAXBUTTON, HTCLOSE};
        constexpr DWORD unavailable = STATE_SYSTEM_INVISIBLE | STATE_SYSTEM_UNAVAILABLE;
        for (int i = 0; i < 3; ++i) {
            if (PtInRect(&bar.rgrect[indices[i]], screen) &&
                !(bar.rgstate[indices[i]] & unavailable)) {
                result = hits[i];
                return true;
            }
        }
        RECT buttons{};
        if (buttonBounds(h, buttons) && PtInRect(&buttons, screen)) {
            const int slot = (screen.x - buttons.left) * 3 / (buttons.right - buttons.left);
            if (!(bar.rgstate[indices[slot]] & unavailable)) {
                result = hits[slot];
                return true;
            }
        }
        if (!IsZoomed(h) && p.y < px(h, 4)) {
            result = HTTOP;
        } else if (p.x < px(h, 24)) {
            result = HTSYSMENU;
        } else {
            result = HTCAPTION;
        }
        return true;
    }

public:
    // The content host starts here, in client pixels. Zero in fullscreen.
    static int inset(HWND h) {
        return enabled(h) ? top(h) + px(h, 44) : 0;
    }

    // Position an optional noninteractive logo inside this rectangle.
    static RECT artwork(HWND h) {
        RECT r{};
        if (!enabled(h)) return r;
        GetClientRect(h, &r);
        r.top = top(h);
        r.bottom = inset(h);
        LONG right = r.right - px(h, 3 * 46);
        RECT buttons{};
        if (buttonBounds(h, buttons)) {
            POINT first{buttons.left, buttons.top};
            ScreenToClient(h, &first);
            if (first.x > 0 && first.x < r.right) right = first.x;
        }
        r.right = right > 0 ? right : 0;
        return r;
    }

    static void palette(HWND h, bool dark, COLORREF background, COLORREF foreground) {
        HIGHCONTRASTW hc{};
        hc.cbSize = sizeof hc;
        if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) &&
            (hc.dwFlags & HCF_HIGHCONTRASTON)) {
            background = GetSysColor(COLOR_WINDOW);
            foreground = GetSysColor(COLOR_WINDOWTEXT);
        }
        const BOOL immersive = dark;
        DwmSetWindowAttribute(h, DWMWA_USE_IMMERSIVE_DARK_MODE, &immersive, sizeof immersive);
        DwmSetWindowAttribute(h, DWMWA_CAPTION_COLOR, &background, sizeof background);
        DwmSetWindowAttribute(h, DWMWA_TEXT_COLOR, &foreground, sizeof foreground);
    }

    // After any background fill, before artwork. Clear RGB as well as alpha.
    static void clearGlass(HWND h, HDC dc) {
        RECT r{};
        const int height = inset(h);
        if (height && GetClientRect(h, &r)) PatBlt(dc, 0, 0, r.right, height, BLACKNESS);
    }

    void sync(HWND h) {
        if (IsIconic(h)) return;
        const int height = inset(h);
        if (height == applied) return;
        MARGINS margins{};
        margins.cyTopHeight = height;
        if (SUCCEEDED(DwmExtendFrameIntoClientArea(h, &margins))) applied = height;
    }

    // Call before application hit testing. For false, continue normal processing
    // including DefWindowProcW, which handles native button presses and commands.
    bool handle(HWND h, UINT msg, WPARAM w, LPARAM l, LRESULT& result) {
        switch (msg) {
        case WM_NCCALCSIZE:
            if (enabled(h)) {
                RECT& client = w ? reinterpret_cast<NCCALCSIZE_PARAMS*>(l)->rgrc[0]
                                 : *reinterpret_cast<RECT*>(l);
                const LONG originalTop = client.top;
                DefWindowProcW(h, msg, w, l);
                client.top = originalTop; // no +1, including when maximized
                result = 0;
                return true;
            }
            break;
        case WM_DWMCOMPOSITIONCHANGED:
            applied = -1;
            [[fallthrough]];
        case WM_SIZE:
        case WM_DPICHANGED:
            sync(h);
            break;
        case WM_NCHITTEST:
            return enabled(h) && hitTest(h, w, l, result);
        case WM_NCMOUSEMOVE:
        case WM_NCMOUSELEAVE:
            return enabled(h) && DwmDefWindowProc(h, msg, w, l, &result);
        }
        return false;
    }
};
} // namespace win11
