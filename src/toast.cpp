// In-game popup: a small topmost, click-through, non-focus-stealing window
// drawn with plain Win32/GDI. Shows over games in Borderless/Windowed mode.
#include "toast.h"

#include <windows.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

std::wstring Widen(const std::string& s);  // main.cpp

namespace {

struct Item {
    std::wstring title, body;
    ToastKind kind;
};

std::mutex qMu;
std::condition_variable qCv;
std::deque<Item> queue;
std::once_flag started;

const wchar_t* kClass = L"cynexcToast";
std::wstring curTitle, curBody;
ToastKind curKind = ToastInfo;
double scale = 1.0;

COLORREF bgr(unsigned hex) { return RGB((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF); }
int px(int v) { return int(v * scale); }

unsigned accentOf(ToastKind k) {
    switch (k) {
        case ToastOK: return 0xA3E635;
        case ToastFail: return 0xEF4444;
        case ToastWait: return 0xF59E0B;
        default: return 0x22D3EE;
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            int w = px(440), h = px(86);
            unsigned accent = accentOf(curKind);

            HBRUSH bg = CreateSolidBrush(bgr(0x0B0F14));
            RECT r{0, 0, w, h};
            FillRect(hdc, &r, bg);
            DeleteObject(bg);

            HBRUSH ab = CreateSolidBrush(bgr(accent));
            RECT bar{0, 0, px(6), h};
            FillRect(hdc, &bar, ab);
            DeleteObject(ab);

            SetBkMode(hdc, TRANSPARENT);
            auto font = [](int size, int weight) {
                return CreateFontW(-px(size), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                                   CLEARTYPE_QUALITY, 0, L"Segoe UI");
            };
            HFONT ft = font(21, 600), fb = font(16, 400), fs = font(11, 600);

            HGDIOBJ old = SelectObject(hdc, ft);
            SetTextColor(hdc, bgr(0xF4F6F8));
            RECT rt{px(22), px(14), w - px(80), px(42)};
            DrawTextW(hdc, curTitle.c_str(), -1, &rt, DT_SINGLELINE | DT_END_ELLIPSIS);

            SelectObject(hdc, fb);
            SetTextColor(hdc, bgr(0xB8BEC6));
            RECT rb{px(22), px(44), w - px(16), h - px(8)};
            DrawTextW(hdc, curBody.c_str(), -1, &rb, DT_SINGLELINE | DT_END_ELLIPSIS);

            SelectObject(hdc, fs);
            SetTextColor(hdc, bgr(accent));
            RECT rs{w - px(80), px(16), w - px(16), px(36)};
            DrawTextW(hdc, L"cynexc", -1, &rs, DT_SINGLELINE | DT_RIGHT);

            SelectObject(hdc, old);
            DeleteObject(ft);
            DeleteObject(fb);
            DeleteObject(fs);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_TIMER:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, m, wp, lp);
}

void ToastLoop() {
    if (HDC dc = GetDC(nullptr)) {
        int d = GetDeviceCaps(dc, LOGPIXELSX);
        if (d > 0) scale = d / 96.0;
        ReleaseDC(nullptr, dc);
    }
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);

    for (;;) {
        Item it;
        {
            std::unique_lock<std::mutex> lk(qMu);
            qCv.wait(lk, [] { return !queue.empty(); });
            it = std::move(queue.front());
            queue.pop_front();
        }
        curTitle = it.title;
        curBody = it.body;
        curKind = it.kind;

        int sw = GetSystemMetrics(SM_CXSCREEN);
        int w = px(440), h = px(86);
        int x = (sw - w) / 2, y = px(36);
        DWORD ex = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT;
        HWND hwnd = CreateWindowExW(ex, kClass, L"", WS_POPUP, x, y, w, h, nullptr, nullptr, inst, nullptr);
        if (!hwnd) continue;
        SetLayeredWindowAttributes(hwnd, 0, 240, LWA_ALPHA);
        HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, px(18), px(18));
        SetWindowRgn(hwnd, rgn, TRUE);  // the window now owns rgn
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        SetTimer(hwnd, 1, 4500, nullptr);

        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

}  // namespace

void Toast(const std::string& title, const std::string& body, ToastKind kind, const std::string& speech) {
    if (!speech.empty()) PlayAlert(kind, speech);  // independent of the popup setting
    std::call_once(started, [] { std::thread(ToastLoop).detach(); });
    if (!PopupsEnabled()) return;
    {
        std::lock_guard<std::mutex> lk(qMu);
        if (queue.size() >= 8) return;  // drop when backed up, like the Go version
        queue.push_back({Widen(title), Widen(body), kind});
    }
    qCv.notify_one();
}
