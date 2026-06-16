#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <WinSock2.h>
#include <ws2tcpip.h>
#include <wrl/client.h>
#include <WebView2.h>
#include <string>
#include <functional>
#include <vector>
#include <thread>
#include <atomic>
#include "smtc_reader.h"

using Microsoft::WRL::ComPtr;

struct WebViewHost {
    HWND hwnd = nullptr;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webview;

    std::function<void()> onReady;

    bool Init(HWND parentHwnd);
    void Resize();
    void Close();
    void PostJsonToJS(const wchar_t* json);

    // JS Bridge callback: called when JS sends a message via chrome.webview.postMessage()
    std::function<void(const std::wstring&)> onJsMessage;

private:
    // HTTP server
    std::wstring wwwFolder;
    std::thread httpThread;
    std::atomic<bool> httpRunning{false};
    SOCKET httpSocket = INVALID_SOCKET;
    int httpPort = 0;
    SmtcReader smtcReader;

    void StartHttpServer(const std::wstring& folder, int port);
    void StopHttpServer();
    void HttpServerLoop(const std::wstring& folder);
};
