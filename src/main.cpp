#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#define WM_POMO_ERROR (WM_USER + 100)
#define WM_POMO_READY (WM_USER + 101)
#define WM_POMO_EXEC_SCRIPT (WM_USER + 102)

#include <windows.h>
#include <windowsx.h>
#include <CommCtrl.h>
#include <shellapi.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#include <string>
#include "../resources/resource.h"
#include "webview_host.h"

static WebViewHost g_webview;
static HICON g_hIcon = nullptr;
static HBRUSH g_bgBrush = nullptr;
static bool g_webviewReady = false;
bool g_coverUpdate = false;
int g_coverState = 0; // 0=idle, 1=ok, 2=fail
static std::wstring g_errorMsg;
static constexpr const wchar_t* WINDOW_CLASS = L"PomodoroMainWindow";

static void PaintError(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    FillRect(dc, &rc, g_bgBrush);

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(250, 250, 246));

    if (g_errorMsg.empty()) {
        std::wstring msg = L"正在加载番茄钟...\n\n";
        msg += L"如长时间显示此页面，请检查：\n";
        msg += L"1. 是否安装了 Microsoft Edge WebView2 运行时\n";
        msg += L"   下载: https://go.microsoft.com/fwlink/p/?LinkId=2124703\n";
        msg += L"2. 防火墙是否阻止了本地连接\n";
        DrawTextW(dc, msg.c_str(), -1, &rc, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
    } else {
        std::wstring msg = L"启动失败:\n\n" + g_errorMsg;
        DrawTextW(dc, msg.c_str(), -1, &rc, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
    }
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_bgBrush = CreateSolidBrush(RGB(26, 26, 26));
        g_hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_ICON1));
        if (g_hIcon) {
            SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)g_hIcon);
            SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)g_hIcon);
        }

        if (!g_webview.Init(hwnd)) {
            if (g_errorMsg.empty()) g_errorMsg = L"WebView2 初始化失败";
            InvalidateRect(hwnd, nullptr, TRUE);
        }
        return 0;
    }

    case WM_PAINT:
        if (!g_webviewReady) PaintError(hwnd);
        else ValidateRect(hwnd, nullptr);
        return 0;

    case WM_SIZE:
        g_webview.Resize();
        return 0;

    case WM_ERASEBKGND:
        if (!g_webviewReady) {
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect((HDC)wp, &rc, g_bgBrush);
            return 1;
        }
        return DefWindowProc(hwnd, msg, wp, lp);

    case WM_NCCALCSIZE:
        if (!(GetWindowLongW(hwnd, GWL_STYLE) & WS_OVERLAPPEDWINDOW))
            return 0; // no non-client area when fullscreen
        break;

    case WM_KEYDOWN:
        if (wp == VK_F10) {
            static WINDOWPLACEMENT savedPlacement = {};
            static LONG savedStyle = 0;
            DWORD style = GetWindowLongW(hwnd, GWL_STYLE);
            if (style & WS_OVERLAPPEDWINDOW) {
                savedStyle = style;
                GetWindowPlacement(hwnd, &savedPlacement);
                // Remove all window chrome
                SetWindowLongW(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN);
                int sw = GetSystemMetrics(SM_CXSCREEN);
                int sh = GetSystemMetrics(SM_CYSCREEN);
                SetWindowPos(hwnd, HWND_TOP, 0, 0, sw, sh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
                // Remove DWM frame extension
                MARGINS m = {-1, -1, -1, -1};
                DwmExtendFrameIntoClientArea(hwnd, &m);
                g_webview.Resize();
            } else {
                SetWindowLongW(hwnd, GWL_STYLE, savedStyle | WS_VISIBLE);
                MARGINS m = {0, 0, 0, 0};
                DwmExtendFrameIntoClientArea(hwnd, &m);
                SetWindowPlacement(hwnd, &savedPlacement);
                SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
                g_webview.Resize();
            }
        }
        if (wp == VK_F11 && g_webview.webview) {
            g_webview.webview->OpenDevToolsWindow();
        }
        if (wp == VK_F5 && !g_webviewReady) {
            // Retry on F5
            g_errorMsg.clear();
            if (!g_webview.Init(hwnd)) {
                g_errorMsg = L"WebView2 初始化失败。\n请安装 Microsoft Edge WebView2 运行时。";
            }
            InvalidateRect(hwnd, nullptr, TRUE);
        }
        return 0;

    case WM_POMO_READY:
        g_webviewReady = true;
        SetTimer(hwnd, 998, 1000, nullptr); // 1s polling for cover update
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;

    case WM_TIMER:
        if (wp == 998) {
            if (g_coverUpdate && g_coverState == 1 && g_webview.webview) {
                g_coverUpdate = false;
                g_webview.webview->ExecuteScript(
                    L"var i=document.getElementById('playerCoverImg');"
                    L"var st=document.getElementById('coverStatus');"
                    L"var url=st?st.getAttribute('data-coverurl'):'';"
                    L"if(i&&url){i.src='';i.style.display='none';"
                    L"setTimeout(function(){i.src=url;i.style.display='block';st.textContent='封面加载完成';st.style.color='#27ae60';},50);}",
                    nullptr);
            }
            if (g_coverUpdate && g_coverState == 2 && g_webview.webview) {
                g_coverUpdate = false;
                g_webview.webview->ExecuteScript(
                    L"var st=document.getElementById('coverStatus');if(st){st.textContent='封面下载失败';st.style.color='#c0392b';st.style.display='block';}",
                    nullptr);
            }
        }
        return 0;

    case WM_POMO_ERROR: {
        wchar_t* msg = (wchar_t*)lp;
        if (msg) {
            g_errorMsg = msg;
            LocalFree(msg);
        }
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    }

    case WM_POMO_EXEC_SCRIPT: {
        wchar_t* script = (wchar_t*)wp;
        if (script && g_webview.webview) {
            g_webview.webview->ExecuteScript(script, nullptr);
            LocalFree(script);
        }
        return 0;
    }

    case WM_CLOSE:
        g_webview.Close();
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (g_bgBrush) { DeleteObject(g_bgBrush); g_bgBrush = nullptr; }
        if (g_hIcon) { DestroyIcon(g_hIcon); g_hIcon = nullptr; }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = WINDOW_CLASS;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_ICON1));
    RegisterClassExW(&wc);

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);

    HWND hwnd = CreateWindowExW(
        0, WINDOW_CLASS, L"\u756A\u8304\u949F + \u5F85\u529E",
        WS_OVERLAPPEDWINDOW,
        (sw - 1200) / 2, (sh - 800) / 2, 1200, 800,
        nullptr, nullptr, hInstance, nullptr);

    if (!hwnd) return 1;

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}
