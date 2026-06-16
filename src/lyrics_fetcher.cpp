#include "lyrics_fetcher.h"
#include <windows.h>
#include <winhttp.h>
#include "logger.h"
#include <vector>
#include <algorithm>
#include <fstream>
#include <sstream>

#pragma comment(lib, "winhttp.lib")

static void logStr(const char* tag, const std::string& msg) {
    std::wstring wt(tag, tag + strlen(tag));
    std::wstring wm(msg.begin(), msg.end());
    Logger::Instance().Log(wt.c_str(), wm.c_str());
}

static std::string urlEncode(const std::string& s) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += c;
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 0xF]; }
    }
    return out;
}

// WinHTTP GET with headers + timeout
static std::string winHttpGet(const std::wstring& host, const std::wstring& path,
    const std::wstring& extraHeaders = L"", DWORD timeoutMs = 8000) {
    HINTERNET hS = WinHttpOpen(L"PomodoFetch/2.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hS) return "";
    bool secure = (host.find(L"http://") != 0);
    std::wstring cHost = secure ? host : host.substr(7);
    HINTERNET hC = WinHttpConnect(hS, cHost.c_str(),
        secure ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT, 0);
    if (!hC) { WinHttpCloseHandle(hS); return ""; }
    HINTERNET hR = WinHttpOpenRequest(hC, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        secure ? WINHTTP_FLAG_SECURE : 0);
    if (!hR) { WinHttpCloseHandle(hC); WinHttpCloseHandle(hS); return ""; }
    if (!extraHeaders.empty())
        WinHttpAddRequestHeaders(hR, extraHeaders.c_str(), (DWORD)extraHeaders.size(), WINHTTP_ADDREQ_FLAG_ADD);
    WinHttpSetTimeouts(hS, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    if (!WinHttpSendRequest(hR, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
        { WinHttpCloseHandle(hR); WinHttpCloseHandle(hC); WinHttpCloseHandle(hS); return ""; }
    if (!WinHttpReceiveResponse(hR, nullptr))
        { WinHttpCloseHandle(hR); WinHttpCloseHandle(hC); WinHttpCloseHandle(hS); return ""; }
    std::string body; DWORD sz, rd; char bf[4096];
    while (WinHttpQueryDataAvailable(hR, &sz) && sz > 0) {
        sz = min(sz, (DWORD)sizeof(bf));
        if (WinHttpReadData(hR, bf, sz, &rd) && rd > 0) body.append(bf, rd);
    }
    WinHttpCloseHandle(hR); WinHttpCloseHandle(hC); WinHttpCloseHandle(hS);
    return body;
}

static void parseUrl(const std::string& url, std::wstring& host, std::wstring& path) {
    bool s = (url.find("https://") == 0);
    std::string rest = url.substr(s ? 8 : 7);
    size_t sl = rest.find('/');
    std::string h = (sl != std::string::npos) ? rest.substr(0, sl) : rest;
    std::string p = (sl != std::string::npos) ? rest.substr(sl) : "/";
    host = s ? std::wstring(h.begin(), h.end()) : (L"http://" + std::wstring(h.begin(), h.end()));
    path = std::wstring(p.begin(), p.end());
}

static std::string jsonStr(const std::string& j, const std::string& key) {
    std::string s = "\"" + key + "\"";
    size_t p = j.find(s); if (p == std::string::npos) return "";
    p += s.size(); while (p < j.size() && (j[p] == ':' || j[p] == ' ' || j[p] == '\t')) p++;
    if (p >= j.size() || j[p] != '"') return "";
    p++;
    std::string v;
    while (p < j.size() && j[p] != '"') {
        if (j[p] == '\\' && p + 1 < j.size()) {
            char n = j[p + 1];
            if (n == 'n') v += '\n'; else if (n == 't') v += '\t';
            else if (n == '\\') v += '\\'; else if (n == '"') v += '"';
            else v += n;
            p += 2;
        } else { v += j[p]; p++; }
    }
    return v;
}

// Extracts nested JSON value like "lrc":{"lyric":"..."} → returns "..." (unescaped)
static std::string extractNestedLrc(const std::string& body, const char* outerKey) {
    std::string search = std::string("\"") + outerKey + "\":{";
    size_t lp = body.find(search);
    if (lp == std::string::npos) return "";
    size_t lyrPos = body.find("\"lyric\":\"", lp);
    if (lyrPos == std::string::npos) return "";
    size_t closeBrace = body.find("}", lp);
    if (closeBrace == std::string::npos || lyrPos > closeBrace) return "";
    lyrPos += 9;
    std::string val;
    while (lyrPos < body.size() && lyrPos < closeBrace) {
        if (body[lyrPos] == '\\' && lyrPos + 1 < body.size()) {
            char n = body[lyrPos + 1];
            if (n == 'n') val += '\n'; else if (n == 't') val += '\t';
            else if (n == '\\') val += '\\'; else if (n == '"') val += '"';
            else val += n;
            lyrPos += 2;
        } else if (body[lyrPos] == '"') break;
        else { val += body[lyrPos]; lyrPos++; }
    }
    return val;
}

// MusicCacheParser-style Netease headers: UA + Referer + X-Real-IP
#define NE_UA L"User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36\r\n"
#define NE_HDRS NE_UA L"Referer: https://music.163.com\r\nX-Real-IP: 59.111.181.60\r\nAccept: */*\r\n"

// ====== PROVIDER 1: Netease Cloud Music ======
std::string FetchLyricsNetease(const std::string& artist, const std::string& title) {
    std::string q = title + " " + artist;
    std::string enc = urlEncode(q);
    std::wstring sh, sp;

    parseUrl("https://music.163.com/api/cloudsearch/pc?s=" + enc + "&type=1&limit=5", sh, sp);
    std::string body = winHttpGet(sh, sp, NE_HDRS);
    if (body.empty()) { logStr("LYRICS", "Netease search: empty"); return ""; }

    size_t songsPos = body.find("\"songs\"");
    if (songsPos == std::string::npos) { logStr("LYRICS", "Netease: no songs key"); return ""; }
    size_t arrBracket = body.find("[", songsPos);
    if (arrBracket == std::string::npos || arrBracket > songsPos + 30) { logStr("LYRICS", "Netease: bad format"); return ""; }
    size_t firstObj = body.find("{", arrBracket);
    if (firstObj == std::string::npos || firstObj > arrBracket + 10) { logStr("LYRICS", "Netease: empty array"); return ""; }
    size_t idStart = body.find("\"id\":", firstObj);
    if (idStart == std::string::npos || idStart > firstObj + 300) { logStr("LYRICS", "Netease: no ID"); return ""; }
    idStart += 5;
    long long songId = 0;
    while (idStart < body.size() && body[idStart] >= '0' && body[idStart] <= '9')
        { songId = songId * 10 + (body[idStart] - '0'); idStart++; }
    if (songId == 0) { logStr("LYRICS", "Netease: bad ID"); return ""; }

    char sid[32]; sprintf_s(sid, "%lld", songId);
    logStr("LYRICS", std::string("Netease ID=") + sid + " " + q);

    // MusicCacheParser lyric params: os=pc&lv=-1&kv=-1&tv=-1
    parseUrl("https://music.163.com/api/song/lyric?os=pc&id=" + std::string(sid) + "&lv=-1&kv=-1&tv=-1", sh, sp);
    body = winHttpGet(sh, sp, NE_HDRS);
    if (body.empty()) { logStr("LYRICS", "Netease lyric fetch failed"); return ""; }

    std::string lrc = extractNestedLrc(body, "lrc");
    std::string tlyric = extractNestedLrc(body, "tlyric");
    // Also try flat jsonStr (old format)
    if (lrc.empty()) lrc = jsonStr(body, "lrc");
    if (tlyric.empty()) tlyric = jsonStr(body, "tlyric");

    if (!lrc.empty() && lrc.find("[0") != std::string::npos) {
        if (!tlyric.empty() && tlyric.find("[0") != std::string::npos)
            lrc += "\n\n---Translation---\n" + tlyric;
        logStr("LYRICS", std::string("Netease OK: ") + std::to_string(lrc.size()) + "B");
        return lrc;
    }
    logStr("LYRICS", "Netease: no lyrics");
    return "";
}

// ====== PROVIDER 2: QQ Music ======
std::string FetchLyricsQQMusic(const std::string& artist, const std::string& title) {
    std::string q = title + " " + artist;
    std::string enc = urlEncode(q);
    std::wstring sh, sp;
    parseUrl("https://c.y.qq.com/splcloud/fcgi-bin/smartbox_new.fcg?key=" + enc + "&format=json", sh, sp);
    std::string body = winHttpGet(sh, sp);
    if (body.empty()) { logStr("LYRICS", "QQ search failed"); return ""; }

    std::string mid;
    size_t mp = body.find("\"mid\":\"");
    if (mp != std::string::npos) { mp += 7;
        size_t me = body.find("\"", mp);
        if (me != std::string::npos) mid = body.substr(mp, me - mp); }
    if (mid.empty()) { logStr("LYRICS", "QQ: no result"); return ""; }
    logStr("LYRICS", "QQ mid=" + mid);

    parseUrl("https://c.y.qq.com/lyric/fcgi-bin/fcg_query_lyric_new.fcg?songmid=" + mid + "&format=json&nobase64=1", sh, sp);
    body = winHttpGet(sh, sp, L"Referer: https://y.qq.com\r\n");
    if (body.empty()) { logStr("LYRICS", "QQ lyric fetch failed"); return ""; }

    std::string lyric = jsonStr(body, "lyric");
    if (!lyric.empty() && lyric.find("[0") != std::string::npos) {
        for (auto& pr : {std::pair<const char*, const char*>{"&apos;","'"},{"&quot;","\""},{"&amp;","&"},{"&#39;","'"}}) {
            size_t p; while ((p = lyric.find(pr.first)) != std::string::npos) lyric.replace(p, strlen(pr.first), pr.second);
        }
        logStr("LYRICS", std::string("QQ OK: ") + std::to_string(lyric.size()) + "B");
        return lyric;
    }
    logStr("LYRICS", "QQ: no lyrics");
    return "";
}

// ====== PROVIDER 3: Kugou ======
std::string FetchLyricsKugou(const std::string& artist, const std::string& title) {
    std::string q = title + " " + artist;
    std::string enc = urlEncode(q);
    std::wstring sh, sp;
    parseUrl("http://mobilecdn.kugou.com/api/v3/search/song?keyword=" + enc + "&format=json&page=1&pagesize=5", sh, sp);
    std::string body = winHttpGet(sh, sp);
    if (body.empty()) { logStr("LYRICS", "KG search failed"); return ""; }

    std::string hash;
    size_t hp = body.find("\"hash\":\"");
    if (hp != std::string::npos) { hp += 8;
        size_t he = body.find("\"", hp);
        if (he != std::string::npos) hash = body.substr(hp, he - hp); }
    if (hash.empty()) { logStr("LYRICS", "KG: no result"); return ""; }
    logStr("LYRICS", "KG hash=" + hash);

    parseUrl("http://lyrics.kugou.com/search?ver=1&man=yes&client=pc&hash=" + hash + "&format=json", sh, sp);
    body = winHttpGet(sh, sp);
    if (body.empty()) { logStr("LYRICS", "KG lyric search failed"); return ""; }
    std::string lrcId = jsonStr(body, "id");
    std::string ak = jsonStr(body, "accesskey");
    if (lrcId.empty()) { logStr("LYRICS", "KG: no lyric meta"); return ""; }

    parseUrl("http://lyrics.kugou.com/download?ver=1&client=pc&id=" + lrcId + "&accesskey=" + ak + "&fmt=lrc&charset=utf8&format=json", sh, sp);
    body = winHttpGet(sh, sp);
    if (body.empty()) { logStr("LYRICS", "KG download failed"); return ""; }
    std::string content = jsonStr(body, "content");
    if (!content.empty() && content.find("[0") != std::string::npos) {
        logStr("LYRICS", std::string("KG OK: ") + std::to_string(content.size()) + "B");
        return content;
    }
    logStr("LYRICS", "KG: no content");
    return "";
}

// ====== PROVIDER 4: lrclib ======
std::string FetchLyricsLrclib(const std::string& artist, const std::string& title) {
    std::wstring sh, sp;
    parseUrl("https://lrclib.net/api/get?artist=" + urlEncode(artist) + "&track=" + urlEncode(title), sh, sp);
    std::string body = winHttpGet(sh, sp);
    if (body.empty()) { logStr("LYRICS", "lrclib fetch failed"); return ""; }
    if (body.find("TrackNotFound") != std::string::npos) { logStr("LYRICS", "lrclib: not found"); return ""; }
    std::string synced = jsonStr(body, "syncedLyrics");
    std::string plain = jsonStr(body, "plainLyrics");
    if (!synced.empty() && synced.find("[0") != std::string::npos) return synced;
    if (!plain.empty()) {
        std::string lrc; int i = 0;
        std::istringstream iss(plain); std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty()) {
                char ts[16]; sprintf_s(ts, "[%02d:%02d.00]", i/60, i%60);
                lrc += ts; lrc += line; lrc += "\n"; i += 5;
            }
        }
        return lrc;
    }
    logStr("LYRICS", "lrclib: no lyrics");
    return "";
}

// ====== COVER URL: Just return the online HTTPS URL ======
std::string FetchCoverUrl(const std::string& artist, const std::string& title) {
    std::string q = title + " " + artist;
    std::string enc = urlEncode(q);
    std::string coverUrl;
    std::wstring sh, sp;

    // Step 1: Search via cloudsearch to get song ID
    parseUrl("https://music.163.com/api/cloudsearch/pc?s=" + enc + "&type=1&limit=1", sh, sp);
    std::string body = winHttpGet(sh, sp, NE_HDRS);
    if (!body.empty()) {
        size_t songsPos = body.find("\"songs\"");
        if (songsPos != std::string::npos) {
            size_t arrBracket = body.find("[", songsPos);
            size_t firstObj = arrBracket != std::string::npos ? body.find("{", arrBracket) : std::string::npos;
            size_t idStart = firstObj != std::string::npos ? body.find("\"id\":", firstObj) : std::string::npos;
            if (idStart != std::string::npos && idStart < firstObj + 300) {
                idStart += 5; long long songId = 0;
                while (idStart < body.size() && body[idStart] >= '0' && body[idStart] <= '9')
                    { songId = songId * 10 + (body[idStart] - '0'); idStart++; }
                // Step 2: song/detail API → Album.PicUrl
                char sid[32]; sprintf_s(sid, "%lld", songId);
                parseUrl("https://music.163.com/api/song/detail/?ids=%5B" + std::string(sid) + "%5D", sh, sp);
                std::string detailBody = winHttpGet(sh, sp, NE_HDRS);
                if (!detailBody.empty()) {
                    size_t sp2 = detailBody.find("\"songs\"");
                     if (sp2 != std::string::npos) {
                         // Find the album object FIRST, then picUrl within it
                         size_t ap = detailBody.find("\"al\":{", sp2);
                         if (ap == std::string::npos || ap > sp2 + 5000)
                            ap = detailBody.find("\"album\":{", sp2);
                         if (ap != std::string::npos && ap < sp2 + 5000) {
                             size_t pp = detailBody.find("\"picUrl\":\"", ap);
                             // picUrl might not be in album — fallback to blurPicUrl
                             if (pp == std::string::npos || pp > ap + 2000)
                                pp = detailBody.find("\"blurPicUrl\":\"", ap);
                             if (pp != std::string::npos && pp < ap + 2000) {
                                 pp = detailBody.find(":\"", pp) + 2;
                                 size_t pe = detailBody.find("\"", pp);
                                 if (pe != std::string::npos) {
                                     coverUrl = detailBody.substr(pp, pe - pp);
                                     size_t p;
                                     while ((p = coverUrl.find("\\/")) != std::string::npos) coverUrl.replace(p, 2, "/");
                                     // Strip ?param= from URL for full resolution
                                     size_t qp = coverUrl.find("?param=");
                                     if (qp != std::string::npos) coverUrl = coverUrl.substr(0, qp);
                                 }
                             }
                         }
                }
        }
    }
    }

    // Fallback: cloudsearch picUrl from album object
     if (coverUrl.empty() && !body.empty()) {
         size_t sp = body.find("\"songs\"");
         if (sp != std::string::npos) {
             // Find album/sub-object first
             size_t al = body.find("\"al\":{", sp);
             if (al == std::string::npos || al > sp + 2000) al = body.find("\"album\":{", sp);
             if (al != std::string::npos && al < sp + 2000) {
                 size_t pp = body.find("\"picUrl\":\"", al);
                 if (pp != std::string::npos && pp < al + 1000) { pp += 10;
                     size_t pe = body.find("\"", pp);
                     if (pe != std::string::npos) { coverUrl = body.substr(pp, pe - pp);
                         size_t p; while ((p = coverUrl.find("\\/")) != std::string::npos) coverUrl.replace(p, 2, "/");
                         size_t qp = coverUrl.find("?param=");
                         if (qp != std::string::npos) coverUrl = coverUrl.substr(0, qp); }
                 }
             }
        }
    }
    }

    // QQ fallback
    if (coverUrl.empty()) {
        parseUrl("https://c.y.qq.com/splcloud/fcgi-bin/smartbox_new.fcg?key=" + enc + "&format=json", sh, sp);
        body = winHttpGet(sh, sp);
        if (!body.empty()) {
            std::string amid; size_t ap = body.find("\"albummid\":\"");
            if (ap != std::string::npos) { ap += 13; size_t ae = body.find("\"", ap); if (ae != std::string::npos) amid = body.substr(ap, ae - ap); }
            if (amid.empty()) { size_t mp = body.find("\"mid\":\""); if (mp != std::string::npos) { mp += 7; size_t me = body.find("\"", mp); if (me != std::string::npos) amid = body.substr(mp, me - mp); } }
            if (!amid.empty()) coverUrl = "https://y.gtimg.cn/music/photo_new/T002R300x300M000" + amid + ".jpg";
        }
    }

    if (coverUrl.empty()) { logStr("LYRICS", "Cover URL: not found"); return ""; }
    logStr("LYRICS", std::string("Cover URL: ") + coverUrl);
    return coverUrl;
}

// ====== MAIN ======
LyricsResult FetchLyricsMultiSource(const std::string& artist, const std::string& title) {
    LyricsResult r;
    logStr("LYRICS", std::string("MultiSource: ") + artist + " - " + title);

    r.lrc = FetchLyricsNetease(artist, title);
    if (!r.lrc.empty()) { r.source = "netease"; return r; }

    r.lrc = FetchLyricsQQMusic(artist, title);
    if (!r.lrc.empty()) { r.source = "qqmusic"; return r; }

    r.lrc = FetchLyricsKugou(artist, title);
    if (!r.lrc.empty()) { r.source = "kugou"; return r; }

    r.lrc = FetchLyricsLrclib(artist, title);
    if (!r.lrc.empty()) { r.source = "lrclib"; return r; }

    r.source = "none";
    logStr("LYRICS", "MultiSource: all failed");
    return r;
}
