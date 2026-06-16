#include "webview_host.h"
#include "logger.h"
#include "lyrics_fetcher.h"
#include <wrl/event.h>
#include <Shlwapi.h>
#include <WinSock2.h>
#include <ws2tcpip.h>
#include <winhttp.h>
#include <string>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#pragma comment(lib, "Ws2_32.lib")
#pragma comment(lib, "winhttp.lib")

// Base64 encoding
// flag set by bg thread, checked by main.cpp WM_TIMER for cover update
extern bool g_coverUpdate;
extern int g_coverState;
static const char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static std::string Base64Encode(const uint8_t* data, size_t len) {
    std::string out;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)(i < len ? data[i] : 0) << 16;
        if (i + 1 < len) v |= (uint32_t)data[i+1] << 8;
        if (i + 2 < len) v |= data[i+2];
        out += kBase64[(v >> 18) & 0x3F];
        out += kBase64[(v >> 12) & 0x3F];
        out += (i + 1 < len) ? kBase64[(v >> 6) & 0x3F] : '=';
        out += (i + 2 < len) ? kBase64[v & 0x3F] : '=';
    }
    return out;
}

using Microsoft::WRL::Callback;
namespace fs = std::filesystem;

static const wchar_t* GetMime(const std::wstring& path) {
    auto dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return L"application/octet-stream";
    auto ext = path.substr(dot + 1);
    if (ext == L"html" || ext == L"htm") return L"text/html; charset=utf-8";
    if (ext == L"css")  return L"text/css; charset=utf-8";
    if (ext == L"js")   return L"application/javascript; charset=utf-8";
    if (ext == L"mp3")  return L"audio/mpeg";
    if (ext == L"mp4")  return L"video/mp4";
    if (ext == L"webm") return L"video/webm";
    if (ext == L"ogg")  return L"audio/ogg";
    if (ext == L"png")  return L"image/png";
    if (ext == L"jpg" || ext == L"jpeg") return L"image/jpeg";
    if (ext == L"gif")  return L"image/gif";
    if (ext == L"ico")  return L"image/x-icon";
    if (ext == L"svg")  return L"image/svg+xml";
    if (ext == L"json") return L"application/json; charset=utf-8";
    return L"application/octet-stream";
}

static std::string UrlDecode(const std::string& src) {
    std::string ret;
    for (size_t i = 0; i < src.size(); i++) {
        if (src[i] == '%' && i + 2 < src.size()) {
            int v;
            if (sscanf_s(src.substr(i + 1, 2).c_str(), "%x", &v) == 1) { ret += (char)v; i += 2; }
            else ret += src[i];
        } else if (src[i] == '+') { ret += ' '; }
        else { ret += src[i]; }
    }
    return ret;
}

static std::vector<BYTE> ReadFileBytes(const std::wstring& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {};
    auto size = f.tellg();
    f.seekg(0, std::ios::beg);
    std::vector<BYTE> data((size_t)size);
    f.read((char*)data.data(), size);
    return data;
}

// -------- HTTP Server --------
void WebViewHost::HttpServerLoop(const std::wstring& folder) {
    while (httpRunning) {
        SOCKET client = accept(httpSocket, nullptr, nullptr);
        if (client == INVALID_SOCKET) continue;
        char buf[4096] = {};
        recv(client, buf, sizeof(buf) - 1, 0);
        std::string req(buf);
        size_t sp1 = req.find(' '), sp2 = req.find(' ', sp1 + 1);
        if (sp1 == std::string::npos || sp2 == std::string::npos) { closesocket(client); continue; }
        std::string method = req.substr(0, sp1);
        if (method != "GET") {
            std::string resp = "HTTP/1.1 405 OK\r\n\r\n";
            send(client, resp.c_str(), (int)resp.size(), 0);
            closesocket(client); continue;
        }
        std::string rawPath = req.substr(sp1 + 1, sp2 - sp1 - 1);
        std::string path = UrlDecode(rawPath);
        if (path == "/") path = "/index.html";
        std::string filePath;
        for (char c : path) filePath += (c == '/') ? '\\' : c;
        int wlen = MultiByteToWideChar(CP_UTF8, 0, filePath.c_str(), -1, nullptr, 0);
        std::wstring wpath = folder + L"\\";
        if (wlen > 1) {
            std::wstring wrel(wlen, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, filePath.c_str(), -1, &wrel[0], wlen);
            wpath += wrel.c_str();
        }
        auto data = ReadFileBytes(wpath);
        if (data.empty()) {
            std::string resp = "HTTP/1.1 404 OK\r\nAccess-Control-Allow-Origin: *\r\n\r\n";
            send(client, resp.c_str(), (int)resp.size(), 0);
        } else {
            auto mime = GetMime(wpath);
            char mimeBuf[256] = {};
            WideCharToMultiByte(CP_UTF8, 0, mime, -1, mimeBuf, sizeof(mimeBuf), nullptr, nullptr);
            char head[512];
            int hlen = sprintf_s(head, sizeof(head),
                "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %zu\r\nAccess-Control-Allow-Origin: *\r\nCache-Control: no-cache\r\n\r\n",
                mimeBuf, data.size());
            send(client, head, hlen, 0);
            send(client, (const char*)data.data(), (int)data.size(), 0);
        }
        closesocket(client);
    }
}

void WebViewHost::StartHttpServer(const std::wstring& folder, int port) {
    WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);
    httpSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (httpSocket == INVALID_SOCKET) return;
    int opt = 1;
    setsockopt(httpSocket, SOL_SOCKET, SO_REUSEADDR, (const char*)&opt, sizeof(opt));
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((u_short)port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (bind(httpSocket, (sockaddr*)&addr, sizeof(addr)) != 0) {
        addr.sin_port = 0; bind(httpSocket, (sockaddr*)&addr, sizeof(addr));
    }
    int addrLen = sizeof(addr);
    getsockname(httpSocket, (sockaddr*)&addr, &addrLen);
    httpPort = ntohs(addr.sin_port);
    listen(httpSocket, 5);
    httpRunning = true;
    httpThread = std::thread(&WebViewHost::HttpServerLoop, this, folder);
}

void WebViewHost::StopHttpServer() {
    httpRunning = false;
    closesocket(httpSocket); httpSocket = INVALID_SOCKET;
    if (httpThread.joinable()) httpThread.join();
    WSACleanup();
}

// -------- Init --------
#define WM_POMO_ERROR (WM_USER + 100)
#define WM_POMO_READY (WM_USER + 101)
#define WM_POMO_EXEC_SCRIPT (WM_USER + 102)

static void EscapeJsString(const std::wstring& src, wchar_t* dst, size_t dstSize) {
    size_t j = 0;
    for (size_t i = 0; i < src.size() && j < dstSize - 2; i++) {
        wchar_t c = src[i];
        if (c == L'\'') { dst[j++] = L'\\'; dst[j++] = L'\''; }
        else if (c == L'\\') { dst[j++] = L'\\'; dst[j++] = L'\\'; }
        else if (c == L'\n') { dst[j++] = L'\\'; dst[j++] = L'n'; }
        else if (c == L'\r') { dst[j++] = L'\\'; dst[j++] = L'r'; }
        else { dst[j++] = c; }
    }
    dst[j] = L'\0';
}

// (lyrics fetching moved to lyrics_fetcher.cpp - FetchLyricsMultiSource)

bool WebViewHost::Init(HWND parentHwnd) {
    this->hwnd = parentHwnd;

    wchar_t exePath[MAX_PATH];
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    PathRemoveFileSpecW(exePath);

    // Init logger
    Logger::Instance().Init(std::wstring(exePath) + L"\\pomodoro.log");
    LOG("INIT", "App starting");
    LOGW("INIT", L"Exe dir: " + std::wstring(exePath));

    // Initialize COM - required by WebView2
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    // Use existing exePath from logger init
    fs::path wwwPath = fs::path(exePath) / L"www";
    if (!fs::exists(wwwPath)) wwwPath = fs::current_path() / L"www";
    wchar_t fullPath[MAX_PATH];
    if (!_wfullpath(fullPath, wwwPath.c_str(), MAX_PATH)) return false;
    auto folderPath = std::wstring(fullPath);

    wchar_t tempPath[MAX_PATH];
    GetTempPathW(MAX_PATH, tempPath);
    auto userDataFolder = std::wstring(tempPath) + L"pomodoro_webview2";

    StartHttpServer(folderPath, 19800);
    if (httpPort == 0) {
        PostMessageW(hwnd, WM_POMO_ERROR, 0, (LPARAM)L"HTTP 服务器启动失败");
        return false;
    }
    Sleep(300);

    wchar_t url[128];
    swprintf_s(url, 128, L"http://127.0.0.1:%d/index.html", httpPort);

    // Find WebView2 runtime
    std::wstring browserPath;
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}",
        0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        wchar_t pv[64] = {}; DWORD sz = sizeof(pv);
        if (RegQueryValueExW(hKey, L"pv", nullptr, nullptr, (BYTE*)pv, &sz) == ERROR_SUCCESS) {
            browserPath = L"C:\\Program Files (x86)\\Microsoft\\EdgeWebView\\Application\\" + std::wstring(pv);
        }
        RegCloseKey(hKey);
    }
    if (browserPath.empty()) {
        LPWSTR ver = nullptr;
        if (SUCCEEDED(GetAvailableCoreWebView2BrowserVersionString(nullptr, &ver)) && ver) {
            browserPath = L"C:\\Program Files (x86)\\Microsoft\\EdgeWebView\\Application\\" + std::wstring(ver);
            CoTaskMemFree(ver);
        }
    }

    auto self = this;
    auto hw = hwnd;
    auto u = std::wstring(url);
    auto uf = userDataFolder;
    auto bp = browserPath;

    auto envCallback = Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
        [self, hw, u, uf, bp](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
            if (FAILED(hr) || !env) {
                wchar_t buf[512];
                swprintf_s(buf, 512, L"WebView2 环境创建失败 (hr=0x%08X) 路径: %ls",
                    hr, bp.empty() ? L"(auto)" : bp.c_str());
                PostMessageW(hw, WM_POMO_ERROR, 0, (LPARAM)_wcsdup(buf));
                return hr;
            }
            env->CreateCoreWebView2Controller(self->hwnd,
                Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                    [self, hw, u](HRESULT hr2, ICoreWebView2Controller* ctrl) -> HRESULT {
                        if (FAILED(hr2) || !ctrl) {
                            wchar_t buf[256];
                            swprintf_s(buf, 256, L"WebView2 控制器失败 (hr=0x%08X)", hr2);
                            PostMessageW(hw, WM_POMO_ERROR, 0, (LPARAM)_wcsdup(buf));
                            return hr2;
                        }
                        self->controller = ctrl;
                        ctrl->get_CoreWebView2(&self->webview);
                        self->Resize();

                        // ==== JS Bridge Setup ====
                        self->webview->AddScriptToExecuteOnDocumentCreated(
                            L"window.native = {"
                            L"  _callbacks: {}, _cid: 0, _events: {},"
                            L"  call: function(method, args) {"
                            L"    var id = ++this._cid;"
                            L"    return new Promise(function(resolve, reject) {"
                            L"      window.native._callbacks[id] = {resolve: resolve, reject: reject};"
                            L"      chrome.webview.postMessage(JSON.stringify({id: id, method: method, args: args || {}}));"
                            L"    });"
                            L"  },"
                            L"  on: function(event, cb) {"
                            L"    console.log('[native] on registered:', event);"
                            L"    window.native._events[event] = cb;"
                            L"  }"
                            L"};"
                            L"console.log('[native] Bridge injected, chrome.webview exists:', typeof chrome.webview !== 'undefined');"
                            L"chrome.webview.addEventListener('message', function(e) {"
                            L"  console.log('[native] raw message received:', typeof e.data, e.data);"
                            L"  try {"
                            L"    var raw = e.data;"
                            L"    var msg = typeof raw === 'string' ? JSON.parse(raw) : raw;"
                            L"    console.log('[native] parsed msg:', JSON.stringify(msg));"
                            L"    if (msg._event) {"
                            L"      console.log('[native] dispatching event:', msg._event, 'handler exists:', !!window.native._events[msg._event]);"
                            L"      if (window.native._events[msg._event]) {"
                            L"        window.native._events[msg._event](msg.data);"
                            L"      } else {"
                            L"        console.log('[native] WARNING: no handler for event:', msg._event, 'registered events:', Object.keys(window.native._events));"
                            L"      }"
                            L"    } else if (msg.id !== undefined && window.native._callbacks[msg.id]) {"
                            L"      var cb = window.native._callbacks[msg.id];"
                            L"      delete window.native._callbacks[msg.id];"
                            L"      if (msg.error) cb.reject(msg.error); else cb.resolve(msg.result);"
                            L"    }"
                            L"  } catch(ex) { console.error('[native] Bridge error:', ex.message, ex.stack); }"
                            L"});",
                            nullptr
                        );

                        // Handle messages from JS → C++
                        self->webview->add_WebMessageReceived(
                            Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                [self](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                                    LPWSTR msg = nullptr;
                                    args->TryGetWebMessageAsString(&msg);
                                    if (msg) {
                                        std::wstring msgStr(msg);
                                        CoTaskMemFree(msg);

                                        // Log ALL incoming messages for diagnostics
                                        LOGW("BRIDGE", L"JS→C++: " + (msgStr.size() > 200 ? msgStr.substr(0, 200) + L"..." : msgStr));

                                        // Parse JSON to extract method
                                        // Simple lookup: if msg contains "getAppVersion", respond
                                        if (msgStr.find(L"\"getAppVersion\"") != std::wstring::npos) {
                                            // Find the id
                                            size_t idPos = msgStr.find(L"\"id\":");
                                            if (idPos != std::wstring::npos) {
                                                size_t idStart = msgStr.find_first_of(L"0123456789", idPos);
                                                size_t idEnd = msgStr.find_first_not_of(L"0123456789", idStart);
                                                std::wstring id = msgStr.substr(idStart, idEnd - idStart);
                                                wchar_t resp[256];
                                                swprintf_s(resp, 256, L"{\"id\":%ls,\"result\":\"1.0.0\"}", id.c_str());
                                                self->PostJsonToJS(resp);
                                            }
                                        }
                                        // Media key control: play/pause, next, prev
                                        if (msgStr.find(L"\"sendMediaKey\"") != std::wstring::npos) {
                                            if (msgStr.find(L"\"play\"") != std::wstring::npos || msgStr.find(L"\"pause\"") != std::wstring::npos) {
                                                keybd_event(VK_MEDIA_PLAY_PAUSE, 0, 0, 0);
                                                keybd_event(VK_MEDIA_PLAY_PAUSE, 0, KEYEVENTF_KEYUP, 0);
                                            } else if (msgStr.find(L"\"next\"") != std::wstring::npos) {
                                                keybd_event(VK_MEDIA_NEXT_TRACK, 0, 0, 0);
                                                keybd_event(VK_MEDIA_NEXT_TRACK, 0, KEYEVENTF_KEYUP, 0);
                                            } else if (msgStr.find(L"\"prev\"") != std::wstring::npos) {
                                                keybd_event(VK_MEDIA_PREV_TRACK, 0, 0, 0);
                                                keybd_event(VK_MEDIA_PREV_TRACK, 0, KEYEVENTF_KEYUP, 0);
                                            }
                                        }

                                        // Notify external callback
                                        if (self->onJsMessage) self->onJsMessage(msgStr);
                                    }
                                    return S_OK;
                                }).Get(),
                            nullptr
                        );

                        // ==== Navigation Complete Handler ====
                        self->webview->add_NavigationCompleted(
                            Callback<ICoreWebView2NavigationCompletedEventHandler>(
                                [self, hw](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                                    BOOL ok; args->get_IsSuccess(&ok);
                                    if (!ok) {
                                        COREWEBVIEW2_WEB_ERROR_STATUS st;
                                        args->get_WebErrorStatus(&st);
                                        wchar_t buf[256];
                                        swprintf_s(buf, 256, L"页面加载失败 (错误=%d)。按F5重试", (int)st);
                                        PostMessageW(hw, WM_POMO_ERROR, 0, (LPARAM)_wcsdup(buf));
                                    } else {
                                        PostMessageW(hw, WM_POMO_READY, 0, 0);
                                        // Start SMTC music monitor
                                        LOG("BRIDGE", "Page loaded, starting SMTC monitor");

                                        // Diagnostic: test if ExecuteScript works at all
                                        self->webview->ExecuteScript(
                                            L"document.getElementById('smtcStatus').textContent = 'ExecuteScript OK - ' + new Date().toLocaleTimeString()",
                                            Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                                                [self](HRESULT hr, LPCWSTR result) -> HRESULT {
                                                    wchar_t buf[256];
                                                    swprintf_s(buf, 256, L"DIAG: ExecuteScript hr=0x%08X result=%s", hr, result ? result : L"(null)");
                                                    LOGW("BRIDGE", buf);
                                                    return S_OK;
                                                }).Get()
                                        );

                                        // Check if __onNowPlaying exists
                                        self->webview->ExecuteScript(
                                            L"var fn = typeof window.__onNowPlaying; document.getElementById('smtcStatus').textContent += ' | __onNowPlaying=' + fn; fn",
                                            Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                                                [self](HRESULT hr, LPCWSTR result) -> HRESULT {
                                                    wchar_t buf[256];
                                                    swprintf_s(buf, 256, L"DIAG2: __onNowPlaying type check hr=0x%08X result=%s", hr, result ? result : L"(null)");
                                                    LOGW("BRIDGE", buf);
                                                    return S_OK;
                                                }).Get()
                                        );

                                        self->smtcReader.Start([self](const NowPlayingInfo& info) {
                                            wchar_t safeTitle[512], safeArtist[512], safeAlbum[512], safeSource[256];
                                            EscapeJsString(info.title, safeTitle, 512);
                                            EscapeJsString(info.artist, safeArtist, 512);
                                            EscapeJsString(info.album, safeAlbum, 512);
                                            EscapeJsString(info.sourceApp, safeSource, 256);

                                            // Fetch lyrics (lazy: first time for each song)
                                            static std::wstring lastSong;
                                            std::wstring key = info.title + L"|" + info.artist;
                                            if (key != lastSong) {
                                                lastSong = key;
                                                // Clear old lyrics first
                                                auto clearCopy = _wcsdup(L"(function(){window._lrcLines=[];var vp=document.getElementById('lrcViewport');if(vp)vp.style.display='none';var ob=document.getElementById('extLyricsBox');if(ob)ob.style.display='none';var ph=document.getElementById('lyricsPlaceholder');if(ph)ph.style.display='flex';})()");
                                                PostMessageW(self->hwnd, WM_POMO_EXEC_SCRIPT, (WPARAM)clearCopy, 0);

                                                std::thread([self, titleW = info.title, artistW = info.artist]() {
                                                    char tBuf[256], aBuf[256];
                                                    WideCharToMultiByte(CP_UTF8, 0, titleW.c_str(), -1, tBuf, 256, nullptr, nullptr);
                                                    WideCharToMultiByte(CP_UTF8, 0, artistW.c_str(), -1, aBuf, 256, nullptr, nullptr);

                                                    // Fetch lyrics
                                                    auto lrcResult = FetchLyricsMultiSource(aBuf, tBuf);
                                                    auto lrc = lrcResult.lrc;
                                                    auto src = lrcResult.source;

                                                    // Fetch cover URL from API (just the online HTTPS URL, no download)
                                                    std::string coverUrl = FetchCoverUrl(aBuf, tBuf);
                                                    if (!coverUrl.empty()) {
                                                        g_coverState = 1; g_coverUpdate = true;
                                                        // Store URL for the timer to use
                                                        // Inject cover URL into JS via a global variable
                                                        std::wstring wurl(coverUrl.begin(), coverUrl.end());
                                                        // Escape ' and \ for JS string
                                                        std::wstring escapedUrl;
                                                        for (auto c : wurl) {
                                                            if (c == L'\'') escapedUrl += L"\\'";
                                                            else if (c == L'\\') escapedUrl += L"\\\\";
                                                            else escapedUrl += c;
                                                        }
                                                        // Store URL in a hidden element attribute
                                                        std::wstring setUrlScript = L"(function(){"
                                                            L"var st=document.getElementById('coverStatus');if(st)st.setAttribute('data-coverurl','" + escapedUrl + L"');"
                                                            L"console.log('[COVER] URL stored');"
                                                            L"})()";
                                                        auto urlCopy = _wcsdup(setUrlScript.c_str());
                                                        PostMessageW(self->hwnd, WM_POMO_EXEC_SCRIPT, (WPARAM)urlCopy, 0);
                                                    } else {
                                                        g_coverState = 2; g_coverUpdate = true;
                                                    }

                                                    if (!lrc.empty()) {
                                                        // Convert UTF-8 LRC → wide, escape for JS single-quote string
                                                        int wlen = MultiByteToWideChar(CP_UTF8, 0, lrc.c_str(), (int)lrc.size(), nullptr, 0);
                                                        std::wstring wlrc(wlen, L'\0');
                                                        MultiByteToWideChar(CP_UTF8, 0, lrc.c_str(), (int)lrc.size(), &wlrc[0], wlen);
                                                        wlrc.erase(std::remove(wlrc.begin(), wlrc.end(), L'\0'), wlrc.end());

                                                        std::wstring escapedLrc;
                                                        for (auto c : wlrc) {
                                                            if (c == L'\'') escapedLrc += L"\\'";
                                                            else if (c == L'\\') escapedLrc += L"\\\\";
                                                            else if (c == L'\n') escapedLrc += L"\\n";
                                                            else if (c == L'\r') { /* skip */ }
                                                            else escapedLrc += c;
                                                        }

                                                        // Escape source name
                                                        std::wstring wsrc(src.begin(), src.end());
                                                        std::wstring escapedSrc;
                                                        for (auto c : wsrc) {
                                                            if (c == L'\'') escapedSrc += L"\\'";
                                                            else if (c == L'\\') escapedSrc += L"\\\\";
                                                            else escapedSrc += c;
                                                        }

                                                        // Build: window.__loadLyrics(lrcText, sourceName)
                                                        std::wstring lrcScript = L"(function(){if(window.__loadLyrics)window.__loadLyrics('"
                                                            + escapedLrc + L"','" + escapedSrc + L"');})()";
                                                        auto copy = _wcsdup(lrcScript.c_str());
                                                        PostMessageW(self->hwnd, WM_POMO_EXEC_SCRIPT, (WPARAM)copy, 0);
                                                    } else {
                                                        auto failCopy = _wcsdup(L"(function(){window._lrcLines=[];var vp=document.getElementById('lrcViewport');if(vp)vp.style.display='none';})()");
                                                        PostMessageW(self->hwnd, WM_POMO_EXEC_SCRIPT, (WPARAM)failCopy, 0);
                                                    }
                                                }).detach();
                                            }

                                            // Format position string
                                            wchar_t posStr[64];
                                            if (info.durationSec > 0) {
                                                int m = (int)info.positionSec / 60, s = (int)info.positionSec % 60;
                                                int dm = (int)info.durationSec / 60, ds = (int)info.durationSec % 60;
                                                swprintf_s(posStr, 64, L"%d:%02d / %d:%02d", m, s, dm, ds);
                                                LOGW("BRIDGE", L"Timeline: pos=" + std::to_wstring(info.positionSec) + L" dur=" + std::to_wstring(info.durationSec));
                                            } else { posStr[0] = L'-'; posStr[1] = L'\0'; LOG("BRIDGE", "No timeline data"); }

                                            // Save thumbnail to a file (HTTP server will serve it)
                                            std::wstring thumbnailUrl = L"";
                                            if (!info.thumbnail.empty()) {
                                                wchar_t thumbPath[MAX_PATH];
                                                GetModuleFileNameW(nullptr, thumbPath, MAX_PATH);
                                                PathRemoveFileSpecW(thumbPath);
                                                std::wstring savePath = std::wstring(thumbPath) + L"\\www\\thumb_latest.jpg";
                                                HANDLE hFile = CreateFileW(savePath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                                                if (hFile != INVALID_HANDLE_VALUE) {
                                                    DWORD written;
                                                    WriteFile(hFile, info.thumbnail.data(), (DWORD)info.thumbnail.size(), &written, nullptr);
                                                    CloseHandle(hFile);
                                                    wchar_t url[128];
                                                    swprintf_s(url, 128, L"http://127.0.0.1:%d/thumb_latest.jpg", self->httpPort);
                                                    thumbnailUrl = url;
                                                    LOGW("BRIDGE", L"Thumbnail saved: " + std::to_wstring(written) + L" bytes");
                                                }
                                            }

                                            // Escape thumbnail URL
                                            wchar_t safeThumb[256];
                                            EscapeJsString(thumbnailUrl, safeThumb, 256);

                                            // Direct DOM update
                                            wchar_t script[4096];
                                            swprintf_s(script, 4096,
                                                L"(function(){"
                                                L"var s=document.getElementById('smtcStatus');if(s)s.textContent='收到:'+'%s';"
                                                L"var t=document.getElementById('smtcTitle');if(t)t.textContent='%s';"
                                                L"var a=document.getElementById('smtcArtist');if(a)a.textContent='%s';"
                                                L"var src=document.getElementById('smtcSource');if(src)src.textContent='%s';"
                                                L"var p=document.getElementById('smtcPos');if(p)p.textContent='%s';"
                                                L"if(window.__onNowPlaying)__onNowPlaying({title:'%s',artist:'%s',album:'%s',source:'%s',playing:%s,pos:%.1f,dur:%.1f,thumb:'%s'});"
                                                L"})()",
                                                safeTitle, safeTitle, safeArtist, safeSource,
                                                posStr,
                                                safeTitle, safeArtist, safeAlbum, safeSource,
                                                info.isPlaying ? L"true" : L"false",
                                                info.positionSec, info.durationSec,
                                                safeThumb);
                                             LOGW("BRIDGE", L"ExecScript (dispatch): " + std::wstring(script).substr(0, 100));
                                            // Post to UI thread — NEVER call ExecuteScript from background thread
                                            wchar_t* copy = _wcsdup(script);
                                            PostMessageW(self->hwnd, WM_POMO_EXEC_SCRIPT, (WPARAM)copy, 0);
                                        });
                                    }
                                    return S_OK;
                                }).Get(), nullptr);
                        self->webview->Navigate(u.c_str());
                        {
                             Microsoft::WRL::ComPtr<ICoreWebView2_3> wv3;
                             self->webview->QueryInterface(IID_PPV_ARGS(&wv3));
                             if (wv3) {
                                 wchar_t ed[MAX_PATH]; GetModuleFileNameW(nullptr, ed, MAX_PATH); PathRemoveFileSpecW(ed);
                                 std::wstring www = std::wstring(ed) + L"\\www";
                                 wv3->SetVirtualHostNameToFolderMapping(L"cover.local", www.c_str(),
                                     COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
                             }
                         }
                        return S_OK;
                    }).Get());
            return S_OK;
        });

    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        bp.empty() ? nullptr : bp.c_str(), uf.c_str(), nullptr, envCallback.Get());
    return SUCCEEDED(hr);
}

void WebViewHost::Resize() {
    if (!controller) return;
    RECT rc; GetClientRect(hwnd, &rc);
    controller->put_Bounds(RECT{0, 0, rc.right - rc.left, rc.bottom - rc.top});
}

void WebViewHost::Close() {
    LOG("INIT", "App closing");
    smtcReader.Stop();
    StopHttpServer();
    if (controller) { controller->Close(); controller = nullptr; webview = nullptr; }
    CoUninitialize();
}

void WebViewHost::PostJsonToJS(const wchar_t* json) {
    if (webview) {
        LOGW("BRIDGE", L"PostJsonToJS called, webview OK: " + std::wstring(json).substr(0, 80));
        webview->PostWebMessageAsJson(json);
    } else {
        LOG("BRIDGE", "PostJsonToJS: webview is NULL!");
    }
}
