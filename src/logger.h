#pragma once
#include <string>
#include <fstream>
#include <mutex>
#include <chrono>
#include <ctime>

class Logger {
public:
    static Logger& Instance() { static Logger l; return l; }
    void Init(const std::wstring& path) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_file.open(path, std::ios::out | std::ios::app);
    }
    void Log(const wchar_t* tag, const wchar_t* msg) {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto now = std::chrono::system_clock::now();
        auto t = std::chrono::system_clock::to_time_t(now);
        char timeBuf[32];
        struct tm tm_info;
        localtime_s(&tm_info, &t);
        strftime(timeBuf, sizeof(timeBuf), "%H:%M:%S", &tm_info);

        if (m_file.is_open()) {
            m_file << "[" << timeBuf << "] [" << ToNarrow(tag) << "] " << ToNarrow(msg) << std::endl;
            m_file.flush();
        }
    }
    void Log(const wchar_t* tag, const std::wstring& msg) { Log(tag, msg.c_str()); }

private:
    Logger() {}
    std::string ToNarrow(const wchar_t* w) {
        if (!w) return "(null)";
        int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        std::string s(len, '\0');
        WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], len, nullptr, nullptr);
        if (!s.empty() && s.back() == '\0') s.pop_back();
        return s;
    }
    std::ofstream m_file;
    std::mutex m_mutex;
};

#define LOG(tag, msg) Logger::Instance().Log(L ## tag, L ## msg)
#define LOGW(tag, msg) Logger::Instance().Log(L ## tag, msg)
