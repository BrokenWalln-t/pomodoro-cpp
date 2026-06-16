#define _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS
#define NOMINMAX
#include "smtc_reader.h"
#include "logger.h"
#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#pragma comment(lib, "windowsapp")

using namespace winrt;
using namespace winrt::Windows::Media::Control;

SmtcReader::SmtcReader() {}
SmtcReader::~SmtcReader() { Stop(); }

void SmtcReader::Start(std::function<void(const NowPlayingInfo&)> callback) {
    m_callback = callback;
    m_running = true;
    LOG("SMTC", "Polling thread started (every 2s)");
    m_thread = std::thread(&SmtcReader::PollLoop, this);
}

void SmtcReader::Stop() {
    LOG("SMTC", "Stopping poll thread");
    m_running = false;
    if (m_thread.joinable()) m_thread.join();
}

NowPlayingInfo SmtcReader::ReadCurrentMedia() {
    NowPlayingInfo info;

    try {
        auto manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
        if (!manager) return info;

        auto sessions = manager.GetSessions();
        if (!sessions || sessions.Size() == 0) return info;

        for (uint32_t i = 0; i < sessions.Size(); i++) {
            try {
            auto session = sessions.GetAt(i);
            if (!session) continue;

            auto sourceAppId = session.SourceAppUserModelId();
            std::wstring appId(sourceAppId.c_str());

            auto playback = session.GetPlaybackInfo();
            bool isPlaying = playback &&
                (playback.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing ||
                 playback.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Changing);

            auto props = session.TryGetMediaPropertiesAsync().get();
            if (!props) continue;

            std::wstring title(props.Title().c_str());
            std::wstring artist(props.Artist().c_str());
            std::wstring album(props.AlbumTitle().c_str());

            LOGW("SMTC", L"S[" + std::to_wstring(i) + L"]: " + appId + L" | " + title + L" | " + artist);

            bool better = false;
            if (info.title.empty()) better = true;
            else if (isPlaying && !info.isPlaying) better = true;
            else if (!artist.empty() && info.artist.empty()) better = true;

            if (better && (!title.empty() || !artist.empty())) {
                info.title = title;
                info.artist = artist;
                info.album = album;
                info.isPlaying = isPlaying;

                // Get timeline (playback position)
                try {
                    auto timeline = session.GetTimelineProperties();
                    if (timeline) {
                        auto pos = timeline.Position();
                        auto dur = timeline.EndTime();
                        info.positionSec = (double)pos.count() / 10000000.0; // ticks→sec
                        info.durationSec = (double)dur.count() / 10000000.0;
                    }
                } catch (...) {}
                
                info.sourceApp = appId;
                if (appId.find(L"cloudmusic") != std::wstring::npos) info.sourceApp = L"\u7F51\u6613\u4E91\u97F3\u4E50";
                else if (appId.find(L"QQMusic") != std::wstring::npos) info.sourceApp = L"QQ\u97F3\u4E50";
            }
            } catch (...) { continue; } // skip problematic sessions
        }
    } catch (...) { return info; }

    return info;
}

void SmtcReader::PollLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    LOG("SMTC", "Poll loop started (MTA COM)");

    std::wstring lastTitle;
    while (m_running) {
        try {
            auto info = ReadCurrentMedia();
            if (!info.title.empty()) {
                // Always push to update progress, skip title/artist dedup
                if (m_callback) m_callback(info);
            }
        } catch (...) {
            LOG("SMTC", "Exception in poll iteration, continuing");
            Sleep(1000);
        }
        for (int i = 0; i < 10 && m_running; i++) Sleep(100);
    }

    CoUninitialize();
    LOG("SMTC", "Poll loop stopped");
}
