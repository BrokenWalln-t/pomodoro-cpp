#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <functional>
#include <thread>
#include <atomic>
#include <cstdint>

struct NowPlayingInfo {
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring sourceApp;
    std::vector<uint8_t> thumbnail;
    bool isPlaying = false;
    double positionSec = 0.0;  // current playback position in seconds
    double durationSec = 0.0;  // total duration in seconds
    std::string lyrics;        // LRC format lyrics
};

class SmtcReader {
public:
    SmtcReader();
    ~SmtcReader();

    void Start(std::function<void(const NowPlayingInfo&)> callback);
    void Stop();

private:
    void PollLoop();
    NowPlayingInfo ReadCurrentMedia();

    std::thread m_thread;
    std::atomic<bool> m_running{false};
    std::function<void(const NowPlayingInfo&)> m_callback;
};
