#include "pd/media.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <set>

#include "pd/process.hpp"

namespace pd {
using nlohmann::json;

namespace {
std::string resolveOne(const fs::path& appDir, const std::string& override_, const std::string& name) {
    if (!override_.empty()) return override_;
#ifdef _WIN32
    const std::string exe = name + ".exe";
#else
    const std::string exe = name;
#endif
    std::error_code ec;
    const fs::path bundled = appDir / "tools" / exe;
    return fs::exists(bundled, ec) ? fromPath(bundled) : exe;
}

std::string encodeUserinfo(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') out += static_cast<char>(c);
        else out += {'%', hex[c >> 4], hex[c & 15]};
    }
    return out;
}

void addNetworkArgs(std::vector<std::string>& a, const Tools& t, const NetConfig& n) {
    std::string proxy;
    if (n.proxyMode != "direct") {
        const std::string scheme = n.proxyMode == "socks5" ? "socks5" : n.proxyMode;
        proxy = scheme + "://";
        if (!n.proxyUser.empty()) proxy += encodeUserinfo(n.proxyUser) + ":" + encodeUserinfo(n.proxyPassword) + "@";
        proxy += n.proxyHost + ":" + std::to_string(n.proxyPort);
    }
    a.insert(a.end(), {"--proxy", proxy, "--socket-timeout", std::to_string(n.connectTimeoutSec)});
    if (!n.cookiesFile.empty()) a.insert(a.end(), {"--cookies", n.cookiesFile});
    if (!n.siteUser.empty()) a.insert(a.end(), {"--username", n.siteUser, "--password", n.sitePassword});
    std::error_code ec;
    if (fs::exists(toPath(t.deno), ec)) a.insert(a.end(), {"--js-runtimes", "deno:" + t.deno});
}

long long number(const std::string& s) {
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    return end == s.c_str() ? -1 : static_cast<long long>(v);
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out(1);
    for (char c : s) {
        if (c == sep) out.emplace_back();
        else out.back() += c;
    }
    return out;
}
}  // namespace

Tools resolveTools(const fs::path& appDir, const std::string& y, const std::string& f) {
    return {resolveOne(appDir, y, "yt-dlp"), resolveOne(appDir, f, "ffmpeg"), resolveOne(appDir, "", "deno")};
}

json toolStatus(const Tools& t, const std::atomic<bool>* cancel) {
    auto check = [cancel](const std::string& exe, const char* flag) {
        std::string first;
        const auto r = runProcess({exe, flag}, [&](const std::string& l, bool) {
            if (first.empty()) first = l;
        }, cancel, 20);
        return json{{"found", r.launched && r.exitCode == 0}, {"path", exe}, {"version", first.substr(0, 80)}};
    };
    return {{"ytDlp", check(t.ytDlp, "--version")}, {"ffmpeg", check(t.ffmpeg, "-version")},
            {"deno", check(t.deno, "--version")}};
}

json parseMediaInfo(const json& j) {
    auto str = [&](const char* k) { return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string(); };
    std::set<int, std::greater<int>> heights;
    bool hasVideo = false, hasAudio = false, hasFormats = j.contains("formats") && j["formats"].is_array();
    if (hasFormats) {
        for (const auto& f : j["formats"]) {
            const std::string v = f.contains("vcodec") && f["vcodec"].is_string() ? f["vcodec"].get<std::string>() : "";
            const std::string a = f.contains("acodec") && f["acodec"].is_string() ? f["acodec"].get<std::string>() : "";
            if (a != "none") hasAudio = true;
            if (v != "none") hasVideo = true;  // includes "unknown codec"
            if (v != "none" && f.contains("height") && f["height"].is_number()) {
                const int h = f["height"].get<int>();
                if (h >= 144 && h <= 2160) heights.insert(h);
                else if (h > 2160) heights.insert(2160);
            }
        }
    }
    json audio = json::array();
    if (!hasFormats || hasAudio) audio = {"mp3", "wav", "flac"};
    return {{"kind", "media"},
            {"hasVideo", hasVideo || !hasFormats},
            {"title", str("title").empty() ? "video" : str("title")},
            {"uploader", str("uploader")},
            {"duration", j.contains("duration") && j["duration"].is_number() ? j["duration"].get<double>() : 0.0},
            {"thumbnail", str("thumbnail")},
            {"videoHeights", std::vector<int>(heights.begin(), heights.end())},
            {"audioFormats", audio}};
}

bool inspectMedia(const Tools& t, const std::string& url, const NetConfig& net, json& out, std::string& error, const std::atomic<bool>* cancel) {
    std::vector<std::string> a{t.ytDlp, "--ignore-config", "-J", "--no-playlist", "--no-warnings", "--encoding", "utf-8"};
    addNetworkArgs(a, t, net);
    a.insert(a.end(), {"--", url});
    std::string stdoutText, lastError;
    const auto r = runProcess(a, [&](const std::string& l, bool isErr) {
        if (isErr) lastError = l;
        else stdoutText += l;
    }, cancel, 90);
    if (!r.launched) {
        error = "No se encontró yt-dlp. Colóquelo en la carpeta tools o indique su ruta en Opciones > Conexión.";
        return false;
    }
    if (r.timedOut || r.exitCode != 0) {
        error = r.timedOut ? "yt-dlp tardó demasiado" : (lastError.empty() ? "yt-dlp no pudo analizar la URL" : lastError);
        return false;
    }
    const json parsed = json::parse(stdoutText, nullptr, false);
    if (!parsed.is_object()) {
        error = "Respuesta no válida de yt-dlp";
        return false;
    }
    out = parseMediaInfo(parsed);
    return true;
}

std::vector<std::string> mediaArguments(const Tools& t, const MediaRequest& q, const NetConfig& net,
                                        long long rateLimit) {
    std::vector<std::string> a{t.ytDlp, "--ignore-config", "--no-playlist", "--newline", "--continue", "--no-mtime",
                               "--encoding", "utf-8", "--progress", "--no-simulate",
                               "--progress-template",
                               "download:PD|%(progress.downloaded_bytes)s|%(progress.total_bytes)s|"
                               "%(progress.total_bytes_estimate)s|%(progress.speed)s|%(progress.eta)s",
                               "--progress-template", "postprocess:PDPP|%(progress.status)s",
                               "--print", "after_move:PDFILE|%(filepath)s",
                               "-P", fromPath(q.workDir), "-o", "%(title).150B [%(id)s].%(ext)s"};
    std::error_code ec;
    if (fs::exists(toPath(t.ffmpeg), ec)) a.insert(a.end(), {"--ffmpeg-location", t.ffmpeg});
    if (rateLimit > 0) a.insert(a.end(), {"--limit-rate", std::to_string(rateLimit)});
    if (q.mode == "audio") {
        const std::string fmt = q.audioFormat == "wav" || q.audioFormat == "flac" ? q.audioFormat : "mp3";
        a.insert(a.end(), {"-f", "ba/b", "-x", "--audio-format", fmt, "--audio-quality", "0"});
    } else {
        const std::string h = std::to_string(std::max(144, std::min(2160, q.height)));
        const std::string c = q.container == "mkv" ? "mkv" : "mp4";
        a.insert(a.end(), {"-f", "bv*[height<=" + h + "]+ba/b[height<=" + h + "]/b",
                           "--merge-output-format", c, "--remux-video", c});
    }
    addNetworkArgs(a, t, net);
    a.insert(a.end(), {"--", q.url});  // "--" blocks option injection through the URL
    return a;
}

bool downloadMedia(const Tools& t, const MediaRequest& q, const NetConfig& net, long long rateLimit,
                   MediaProgress& p, const std::atomic<bool>& cancel, fs::path& output, std::string& error) {
    fs::create_directories(q.workDir);
    long long finishedStreams = 0, lastDone = 0;
    std::string lastError;
    const auto r = runProcess(mediaArguments(t, q, net, rateLimit), [&](const std::string& line, bool isErr) {
        if (line.rfind("PDFILE|", 0) == 0) {
            output = toPath(line.substr(7));
        } else if (line.rfind("PDPP|", 0) == 0) {
            p.processing = true;
            p.speed = 0;
        } else if (line.rfind("PD|", 0) == 0) {
            const auto f = split(line, '|');
            if (f.size() < 6) return;
            const long long done = number(f[1]);
            const long long total = number(f[2]) > 0 ? number(f[2]) : number(f[3]);
            if (done < lastDone) finishedStreams += lastDone;  // video stream done, audio stream starts
            lastDone = std::max<long long>(0, done);
            p.processing = false;
            p.done = finishedStreams + lastDone;
            p.total = total > 0 ? finishedStreams + total : -1;
            p.speed = std::max<long long>(0, number(f[4]));
            p.eta = number(f[5]);
        } else if (isErr && line.find("ERROR") != std::string::npos) {
            lastError = line;
        }
    }, &cancel);
    if (r.cancelled) {
        error = "cancelled";
        return false;
    }
    if (!r.launched) {
        error = "No se encontró yt-dlp";
        return false;
    }
    std::error_code ec;
    if (r.exitCode != 0 || output.empty() || !fs::exists(output, ec)) {
        error = lastError.empty() ? "yt-dlp terminó con error " + std::to_string(r.exitCode) : lastError;
        return false;
    }
    return true;
}
}  // namespace pd
