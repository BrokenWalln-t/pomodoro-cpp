#pragma once
#include <string>
#include <vector>

// Lyricify-style multi-source lyrics engine
// Priority: Netease → QQ Music → Kugou → lrclib (fallback)

struct LyricsResult {
    std::string lrc;
    std::string tlyric;
    std::string source;
    std::string coverUrl; // album cover art URL from search (if available)
};

LyricsResult FetchLyricsMultiSource(const std::string& artist, const std::string& title);

// Cover art: returns the online URL (HTTPS from Netease/QQ), empty if not found
std::string FetchCoverUrl(const std::string& artist, const std::string& title);

std::string FetchLyricsNetease(const std::string& artist, const std::string& title);
std::string FetchLyricsQQMusic(const std::string& artist, const std::string& title);
std::string FetchLyricsKugou(const std::string& artist, const std::string& title);
std::string FetchLyricsLrclib(const std::string& artist, const std::string& title);
