#pragma once
#include <windows.h>

#include <mutex>

#include "pd/host.hpp"
#include "pd/util.hpp"

namespace pdwin {
// Win32 implementation of pd::Host, except applySettings which the window owns.
class Platform : public pd::Host {
public:
    HWND hwnd = nullptr;

    std::string protect(const std::string& plain) override;
    std::string unprotect(const std::string& stored) override;
    std::string pickFolder(const std::string& current) override;
    std::string pickFile() override;
    bool openPath(const std::string& path) override;
    bool revealPath(const std::string& path) override;
    pd::ProxyEndpoint systemProxy(const std::string& url) override;
    std::vector<std::string> dialupEntries() override;
    std::string dial(const std::string& entry) override;
    void hangup() override;
    nlohmann::json tunnelAdapters() override;

    static bool setAutostart(bool enabled);

private:
    std::mutex rasMutex_;
    void* connection_ = nullptr;  // HRASCONN
};

pd::fs::path exePath();
pd::fs::path dataDirectory();  // %AppData%\PlanetDownloader, or .\data in portable mode
std::string downloadsDirectory();
}  // namespace pdwin
