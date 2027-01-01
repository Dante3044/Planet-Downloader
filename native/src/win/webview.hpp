#pragma once
#include <windows.h>

#include <WebView2.h>

#include <functional>
#include <string>

// Minimal WebView2 host without WRL/ATL.
namespace pdwin {
class WebView {
public:
    // Calls onMessage for every postMessage from the UI. onReady(false) if creation failed.
    bool create(HWND parent, const std::wstring& userDataDir, const std::wstring& html,
                std::function<void(const std::string&)> onMessage, std::function<void(bool)> onReady);
    void post(const std::string& json);
    void resize();
    void setVisible(bool visible);
    void focus();
    void close();

private:
    void attach(ICoreWebView2Controller* controller);
    HWND parent_ = nullptr;
    ICoreWebView2Controller* controller_ = nullptr;
    ICoreWebView2* view_ = nullptr;
    std::wstring html_;
    std::function<void(const std::string&)> onMessage_;
    std::function<void(bool)> onReady_;
};

std::wstring widen(const std::string& s);
std::string narrow(const wchar_t* s);
}  // namespace pdwin
