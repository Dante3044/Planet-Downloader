#pragma once
#include <nlohmann/json.hpp>

#include "pd/util.hpp"

namespace pd {
// Atomic write (temp + rename); keeps the previous version as .bak.
void saveJson(const fs::path& file, const nlohmann::json& value);
nlohmann::json loadJson(const fs::path& file);  // falls back to .bak; null if neither parses

nlohmann::json defaultSettings(const std::string& downloadsDir, const std::string& tempDir);
// Copies only known keys with matching types, then clamps ranges.
nlohmann::json mergeSettings(const nlohmann::json& base, const nlohmann::json& patch);

// First-run registration guard: a profile can be created exactly once.
class ProfileStore {
public:
    explicit ProfileStore(fs::path file) : file_(std::move(file)) {}
    bool registered() const;
    nlohmann::json profile() const { return loadJson(file_); }
    nlohmann::json registerUser(const std::string& username);  // throws std::runtime_error

private:
    fs::path file_;
};
}  // namespace pd
