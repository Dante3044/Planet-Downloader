#include "pd/store.hpp"

#include <algorithm>
#include <stdexcept>

namespace pd {
using nlohmann::json;

namespace {
json readOne(const fs::path& file) {
    FILE* f = openFile(file, "rb");
    if (!f) return nullptr;
    std::string text;
    char buf[8192];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    std::fclose(f);
    json j = json::parse(text, nullptr, false);
    return j.is_discarded() ? json(nullptr) : j;
}
fs::path withSuffix(fs::path p, const char* suffix) { return p += suffix; }

void clamp(json& section, const char* key, long long lo, long long hi) {
    section[key] = std::max(lo, std::min(hi, section[key].get<long long>()));
}
void oneOf(json& section, const char* key, std::initializer_list<const char*> allowed) {
    for (const char* a : allowed)
        if (section[key] == a) return;
    section[key] = *allowed.begin();
}

void mergeInto(json& dst, const json& src) {
    if (!src.is_object()) return;
    for (auto& [key, value] : dst.items()) {
        if (!src.contains(key)) continue;
        const json& in = src[key];
        if (value.is_object()) mergeInto(value, in);
        else if (value.is_number() && in.is_number()) value = in.get<long long>();
        else if (value.type() == in.type()) value = in;
    }
}
}  // namespace

void saveJson(const fs::path& file, const json& value) {
    fs::create_directories(file.parent_path());
    const fs::path tmp = withSuffix(file, ".tmp");
    const std::string text = value.dump(2, ' ', false, json::error_handler_t::replace);
    FILE* f = openFile(tmp, "wb");
    if (!f) throw std::runtime_error("No se puede guardar " + fromPath(file));
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    if (std::fclose(f) != 0 || !ok) throw std::runtime_error("Error al escribir " + fromPath(file));
    std::error_code ec;
    if (!readOne(file).is_null()) fs::copy_file(file, withSuffix(file, ".bak"), fs::copy_options::overwrite_existing, ec);
    fs::rename(tmp, file);
}

json loadJson(const fs::path& file) {
    json j = readOne(file);
    return j.is_null() ? readOne(withSuffix(file, ".bak")) : j;
}

json defaultSettings(const std::string& downloads, const std::string& temp) {
    return {
        {"general", {{"launchAtStartup", false}, {"startMinimized", true}, {"minimizeToTray", true},
                     {"closeToTray", true}, {"clipboardSuggest", false}, {"notifyOnComplete", true},
                     {"hotkeysEnabled", true}, {"hotkeyAddUrl", "Ctrl+Alt+U"}, {"hotkeyToggle", "Ctrl+Alt+P"}}},
        {"appearance", {{"translucency", true}, {"opacity", 88}, {"backdrop", "acrylic"}, {"speedUnit", "mbps"}}},
        {"fileTypes", {{"compressed", "zip rar 7z gz xz bz2 tar iso"},
                       {"documents", "pdf doc docx xls xlsx ppt pptx txt epub csv"},
                       {"music", "mp3 wav flac aac ogg m4a opus"},
                       {"programs", "exe msi msix apk dmg deb appx"},
                       {"video", "mp4 mkv webm avi mov wmv flv m4v"},
                       {"mediaHosts", "youtube.com youtu.be instagram.com facebook.com fb.watch tiktok.com "
                                      "x.com twitter.com vimeo.com soundcloud.com twitch.tv dailymotion.com"}}},
        {"save", {{"baseDir", downloads}, {"tempDir", temp}, {"conflict", "rename"},
                  {"folders", {{"general", ""}, {"compressed", "Compressed"}, {"documents", "Documents"},
                               {"music", "Music"}, {"programs", "Programs"}, {"video", "Video"}}}}},
        {"connection", {{"maxConnections", 16}, {"minSegmentKB", 1024}, {"maxConcurrent", 3},
                        {"speedLimitKBs", 0}, {"retries", 3}, {"retryDelaySec", 3}, {"connectTimeoutSec", 20},
                        {"userAgent", "PlanetDownloader/1.0"}, {"ytDlpPath", ""}, {"ffmpegPath", ""}}},
        {"proxy", {{"mode", "direct"}, {"host", ""}, {"port", 1080}, {"username", ""}, {"password", ""},
                   {"bypass", "localhost,127.0.0.1"}, {"testUrl", "https://www.example.com/"}}},
        {"network", {{"dialupEnabled", false}, {"dialupEntry", ""}, {"dialupHangup", true},
                     {"requiredAdapter", ""}, {"sites", json::array()}}}};
}

json mergeSettings(const json& base, const json& patch) {
    json s = base;
    mergeInto(s, patch);
    clamp(s["appearance"], "opacity", 60, 100);
    oneOf(s["appearance"], "backdrop", {"acrylic", "mica"});
    oneOf(s["appearance"], "speedUnit", {"mbps", "mbs"});
    oneOf(s["save"], "conflict", {"rename", "overwrite"});
    oneOf(s["proxy"], "mode", {"direct", "system", "http", "socks4", "socks4a", "socks5", "socks5h"});
    clamp(s["proxy"], "port", 1, 65535);
    auto& c = s["connection"];
    clamp(c, "maxConnections", 1, 32);
    clamp(c, "minSegmentKB", 64, 102400);
    clamp(c, "maxConcurrent", 1, 10);
    clamp(c, "speedLimitKBs", 0, 10000000);
    clamp(c, "retries", 0, 20);
    clamp(c, "retryDelaySec", 0, 120);
    clamp(c, "connectTimeoutSec", 5, 120);
    json sites = json::array();
    for (const auto& site : s["network"]["sites"]) {
        if (!site.is_object()) continue;
        json clean = {{"host", ""}, {"username", ""}, {"password", ""}, {"cookiesFile", ""}};
        mergeInto(clean, site);
        clean["host"] = toLower(trim(clean["host"].get<std::string>()));
        if (!clean["host"].get<std::string>().empty()) sites.push_back(clean);
    }
    s["network"]["sites"] = sites;
    return s;
}

bool ProfileStore::registered() const {
    const json p = loadJson(file_);
    return p.is_object() && p.value("registered", false);
}

json ProfileStore::registerUser(const std::string& username) {
    if (registered()) throw std::runtime_error("already_registered");
    const std::string name = trim(username);
    if (name.size() < 2 || name.size() > 64) throw std::runtime_error("El nombre debe tener entre 2 y 64 caracteres");
    const json p = {{"registered", true}, {"username", name}, {"localId", randomId()}, {"createdAt", nowMs()}};
    saveJson(file_, p);
    saveJson(file_, p);  // second write seeds the .bak copy
    return p;
}
}  // namespace pd
