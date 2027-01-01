#pragma once
#include <nlohmann/json.hpp>

#include "pd/engine.hpp"

// yt-dlp / ffmpeg wrapper. yt-dlp drives ffmpeg for muxing and audio conversion.
namespace pd {
struct Tools {
    std::string ytDlp, ffmpeg, deno;  // resolved executable paths or bare names
};
Tools resolveTools(const fs::path& appDir, const std::string& ytDlpOverride, const std::string& ffmpegOverride);
nlohmann::json toolStatus(const Tools& t, const std::atomic<bool>* cancel = nullptr);

bool inspectMedia(const Tools& t, const std::string& url, const NetConfig& net, nlohmann::json& out,
                  std::string& error, const std::atomic<bool>* cancel = nullptr);
nlohmann::json parseMediaInfo(const nlohmann::json& ytdlpJson);  // pure, unit tested

struct MediaRequest {
    std::string url, mode = "video", container = "mp4", audioFormat = "mp3";
    int height = 1080;
    fs::path workDir;
};
std::vector<std::string> mediaArguments(const Tools& t, const MediaRequest& r, const NetConfig& net,
                                        long long rateLimit);

struct MediaProgress {
    std::atomic<long long> done{0}, total{-1}, speed{0}, eta{-1};
    std::atomic<bool> processing{false};
};
bool downloadMedia(const Tools& t, const MediaRequest& r, const NetConfig& net, long long rateLimit,
                   MediaProgress& progress, const std::atomic<bool>& cancel, fs::path& output, std::string& error);
}  // namespace pd
