#include "pd/util.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <random>

namespace pd {

fs::path toPath(const std::string& utf8) { return fs::u8path(utf8); }
std::string fromPath(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

FILE* openFile(const fs::path& p, const char* mode) {
#ifdef _WIN32
    std::wstring wmode(mode, mode + std::char_traits<char>::length(mode));
    return _wfopen(p.c_str(), wmode.c_str());
#else
    return std::fopen(p.c_str(), mode);
#endif
}

bool seekTo(FILE* f, long long offset) {
#ifdef _WIN32
    return _fseeki64(f, offset, SEEK_SET) == 0;
#else
    return fseeko(f, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

std::string toLower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    const auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::vector<std::string> splitWords(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == ' ' || c == ',' || c == ';' || c == '\n') {
            if (!cur.empty()) out.push_back(toLower(cur));
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(toLower(cur));
    return out;
}

bool parseUrl(const std::string& url, Url& out) {
    for (unsigned char c : url)
        if (c <= 0x20 || c == 0x7f) return false;
    const auto sep = url.find("://");
    if (sep == std::string::npos) return false;
    out.scheme = toLower(url.substr(0, sep));
    if (out.scheme != "http" && out.scheme != "https" && out.scheme != "ftp" && out.scheme != "ftps")
        return false;
    const auto start = sep + 3;
    const auto end = url.find_first_of("/?#", start);
    std::string authority = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
    const auto at = authority.rfind('@');
    if (at != std::string::npos) authority = authority.substr(at + 1);
    if (!authority.empty() && authority[0] == '[') {
        out.host = authority.substr(1, authority.find(']') - 1);
    } else {
        out.host = authority.substr(0, authority.find(':'));
    }
    out.host = toLower(out.host);
    out.path = end == std::string::npos ? "/" : url.substr(end);
    out.path = out.path.substr(0, out.path.find_first_of("?#"));
    return !out.host.empty();
}

bool hostMatches(const std::string& host, const std::string& domain) {
    if (host == domain) return true;
    return host.size() > domain.size() &&
           host.compare(host.size() - domain.size(), domain.size(), domain) == 0 &&
           host[host.size() - domain.size() - 1] == '.';
}

std::string sanitizeFilename(const std::string& name) {
    std::string s;
    for (unsigned char c : name) {
        if (c < 0x20 || std::string("<>:\"/\\|?*").find(static_cast<char>(c)) != std::string::npos)
            s += '_';
        else
            s += static_cast<char>(c);
    }
    s = trim(s);
    while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
    while (!s.empty() && s.front() == '.') s.erase(s.begin());
    if (s.size() > 180) {
        const std::string ext = s.substr(s.rfind('.') == std::string::npos ? s.size() : s.rfind('.'));
        size_t keep = 180 - std::min<size_t>(ext.size(), 20);
        while (keep > 0 && (static_cast<unsigned char>(s[keep]) & 0xC0) == 0x80) --keep;  // UTF-8 boundary
        s = s.substr(0, keep) + (ext.size() <= 20 ? ext : "");
    }
    if (s.empty()) return "download";
    const std::string stem = toLower(s.substr(0, s.find('.')));
    const bool device = stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
                        (stem.size() == 4 && (stem.rfind("com", 0) == 0 || stem.rfind("lpt", 0) == 0) &&
                         std::isdigit(static_cast<unsigned char>(stem[3])));
    return device ? "_" + s : s;
}

std::string extensionOf(const std::string& filename) {
    const auto dot = filename.rfind('.');
    return dot == std::string::npos ? "" : toLower(filename.substr(dot + 1));
}

std::string percentDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

std::string base64(const std::string& in) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    uint32_t val = 0;
    int bits = -6;
    for (unsigned char c : in) {
        val = (val << 8) | c;
        bits += 8;
        while (bits >= 0) {
            out += t[(val >> bits) & 0x3F];
            bits -= 6;
        }
    }
    if (bits > -6) out += t[((val << 8) >> (bits + 8)) & 0x3F];
    while (out.size() % 4) out += '=';
    return out;
}

std::string randomId() {
    static const char* hex = "0123456789abcdef";
    std::random_device rd;
    std::string s;
    for (int i = 0; i < 24; ++i) s += hex[rd() % 16];
    return s;
}

long long nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

fs::path resolveConflict(const fs::path& wanted, bool overwrite) {
    if (overwrite || !fs::exists(wanted)) return wanted;
    const std::string stem = fromPath(wanted.stem()), ext = fromPath(wanted.extension());
    for (int i = 2;; ++i) {
        fs::path candidate = wanted.parent_path() / toPath(stem + " (" + std::to_string(i) + ")" + ext);
        if (!fs::exists(candidate)) return candidate;
    }
}

fs::path moveFile(const fs::path& from, const fs::path& to, bool overwrite) {
    static std::mutex naming;  // two jobs finishing together must not pick the same free name
    std::lock_guard<std::mutex> lock(naming);
    fs::create_directories(to.parent_path());
    const fs::path dest = resolveConflict(to, overwrite);
    std::error_code ec;
    fs::rename(from, dest, ec);
    if (ec) {
        fs::copy_file(from, dest, fs::copy_options::overwrite_existing);  // throws on failure
        fs::remove(from, ec);
    }
    return dest;
}
}  // namespace pd
