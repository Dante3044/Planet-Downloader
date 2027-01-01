#pragma once
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

// All std::string values in the core are UTF-8. Convert to paths only via toPath().
namespace pd {
namespace fs = std::filesystem;

fs::path toPath(const std::string& utf8);
std::string fromPath(const fs::path& p);
FILE* openFile(const fs::path& p, const char* mode);
bool seekTo(FILE* f, long long offset);

std::string toLower(std::string s);
std::string trim(const std::string& s);
std::vector<std::string> splitWords(const std::string& s);  // space, comma, semicolon

struct Url {
    std::string scheme, host, path;
};
bool parseUrl(const std::string& url, Url& out);  // http, https, ftp, ftps only
bool hostMatches(const std::string& host, const std::string& domain);

std::string sanitizeFilename(const std::string& name);
std::string extensionOf(const std::string& filename);  // lower case, no dot
std::string percentDecode(const std::string& s);
std::string base64(const std::string& bytes);
std::string randomId();
long long nowMs();

// Returns a free destination ("name (2).ext") unless overwrite is requested.
fs::path resolveConflict(const fs::path& wanted, bool overwrite);
// Rename, falling back to copy+delete across volumes. Returns the final path.
fs::path moveFile(const fs::path& from, const fs::path& to, bool overwrite);
}  // namespace pd
