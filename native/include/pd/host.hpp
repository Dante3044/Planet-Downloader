#pragma once
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// Everything OS-specific the controller needs. Implemented by the Win32 shell and by the test double.
namespace pd {
struct ProxyEndpoint {
    std::string mode = "direct", host;
    int port = 0;
};

struct Host {
    virtual ~Host() = default;
    // Applies window/tray/startup/hotkey/clipboard settings; returns user-facing warnings.
    virtual std::vector<std::string> applySettings(const nlohmann::json& settings) = 0;
    virtual std::string backdropMode() = 0;                     // backdrop|layered|opaque
    virtual std::string protect(const std::string& plain) = 0;  // secrets at rest (DPAPI)
    virtual std::string unprotect(const std::string& stored) = 0;
    virtual std::string pickFolder(const std::string& current) = 0;
    virtual std::string pickFile() = 0;
    virtual bool openPath(const std::string& path) = 0;
    virtual bool revealPath(const std::string& path) = 0;
    virtual ProxyEndpoint systemProxy(const std::string& url) = 0;
    virtual std::vector<std::string> dialupEntries() = 0;
    virtual std::string dial(const std::string& entry) = 0;  // "" on success
    virtual void hangup() = 0;
    virtual nlohmann::json tunnelAdapters() = 0;  // [{name, up}]
    virtual void notify(const std::string& title, const std::string& text) = 0;
};
}  // namespace pd
