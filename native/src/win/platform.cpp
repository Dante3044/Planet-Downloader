#include <winsock2.h>
#include <windows.h>

#include "platform.hpp"

#include <iphlpapi.h>
#include <knownfolders.h>
#include <ras.h>
#include <raserror.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wincrypt.h>
#include <winhttp.h>

#include <stdexcept>
#include "webview.hpp"

namespace pdwin {
namespace {
std::string pick(HWND owner, bool folder, const std::string& current) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return "";
    DWORD options = 0;
    dlg->GetOptions(&options);
    dlg->SetOptions(options | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : 0));
    IShellItem* start = nullptr;
    if (!current.empty() && SUCCEEDED(SHCreateItemFromParsingName(widen(current).c_str(), nullptr, IID_PPV_ARGS(&start)))) {
        dlg->SetFolder(start);
        start->Release();
    }
    std::string result;
    IShellItem* item = nullptr;
    if (SUCCEEDED(dlg->Show(owner)) && SUCCEEDED(dlg->GetResult(&item))) {
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            result = narrow(path);
            CoTaskMemFree(path);
        }
        item->Release();
    }
    dlg->Release();
    return result;
}

pd::ProxyEndpoint parseProxyList(const std::wstring& list, const std::string& scheme) {
    pd::ProxyEndpoint e;
    std::string all = narrow(list.c_str()), chosen, socks, plain;
    for (auto& c : all)
        if (c == ';') c = ' ';
    size_t pos = 0;
    while (pos < all.size()) {
        size_t end = all.find(' ', pos);
        if (end == std::string::npos) end = all.size();
        const std::string item = all.substr(pos, end - pos);
        pos = end + 1;
        const auto eq = item.find('=');
        if (eq == std::string::npos) plain = item;
        else if (pd::toLower(item.substr(0, eq)) == scheme) chosen = item.substr(eq + 1);
        else if (pd::toLower(item.substr(0, eq)) == "socks") socks = item.substr(eq + 1);
    }
    std::string target = !chosen.empty() ? chosen : plain;
    e.mode = "http";
    if (target.empty() && !socks.empty()) {
        target = socks;
        e.mode = "socks5h";
    }
    const auto sep = target.find("://");
    if (sep != std::string::npos) target = target.substr(sep + 3);
    const auto colon = target.rfind(':');
    if (target.empty()) return {};
    e.host = target.substr(0, colon);
    e.port = colon == std::string::npos ? 80 : std::atoi(target.c_str() + colon + 1);
    return e;
}
}  // namespace

pd::fs::path exePath() {
    std::wstring buf(32768, 0);
    buf.resize(GetModuleFileNameW(nullptr, &buf[0], static_cast<DWORD>(buf.size())));
    return pd::fs::path(buf);
}

pd::fs::path dataDirectory() {
    const pd::fs::path dir = exePath().parent_path();
    std::error_code ec;
    if (pd::fs::exists(dir / L"portable.flag", ec)) return dir / L"data";
    PWSTR p = nullptr;
    pd::fs::path base = dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) base = p;
    CoTaskMemFree(p);
    return base / L"PlanetDownloader";
}

std::string downloadsDirectory() {
    PWSTR p = nullptr;
    pd::fs::path base = dataDirectory();
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &p))) base = p;
    CoTaskMemFree(p);
    return pd::fromPath(base / L"Planet Downloader");
}

std::string Platform::protect(const std::string& plain) {
    DATA_BLOB in{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))}, out{};
    if (!CryptProtectData(&in, L"PlanetDownloader", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        throw std::runtime_error("DPAPI no pudo cifrar la contraseña");
    const std::string s = "dpapi:" + pd::base64(std::string(reinterpret_cast<char*>(out.pbData), out.cbData));
    LocalFree(out.pbData);
    return s;
}

std::string Platform::unprotect(const std::string& stored) {
    if (stored.rfind("dpapi:", 0) != 0) return "";
    DWORD len = 0;
    const char* text = stored.c_str() + 6;
    if (!CryptStringToBinaryA(text, 0, CRYPT_STRING_BASE64, nullptr, &len, nullptr, nullptr)) return "";
    std::string bytes(len, 0);
    CryptStringToBinaryA(text, 0, CRYPT_STRING_BASE64, reinterpret_cast<BYTE*>(&bytes[0]), &len, nullptr, nullptr);
    DATA_BLOB in{len, reinterpret_cast<BYTE*>(&bytes[0])}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return "";
    const std::string plain(reinterpret_cast<char*>(out.pbData), out.cbData);
    LocalFree(out.pbData);
    return plain;
}

std::string Platform::pickFolder(const std::string& current) { return pick(hwnd, true, current); }
std::string Platform::pickFile() { return pick(hwnd, false, ""); }

bool Platform::openPath(const std::string& path) {
    const auto r = ShellExecuteW(hwnd, L"open", pd::toPath(path).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(r) > 32;
}

bool Platform::revealPath(const std::string& path) {
    PIDLIST_ABSOLUTE id = ILCreateFromPathW(pd::toPath(path).make_preferred().c_str());
    if (!id) return false;
    const HRESULT hr = SHOpenFolderAndSelectItems(id, 0, nullptr, 0);
    ILFree(id);
    return SUCCEEDED(hr);
}

pd::ProxyEndpoint Platform::systemProxy(const std::string& url) {
    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG cfg{};
    pd::ProxyEndpoint result;
    if (!WinHttpGetIEProxyConfigForCurrentUser(&cfg)) return result;
    pd::Url u;
    pd::parseUrl(url, u);
    if (cfg.lpszAutoConfigUrl || cfg.fAutoDetect) {
        HINTERNET session = WinHttpOpen(L"PlanetDownloader", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
        WINHTTP_AUTOPROXY_OPTIONS opt{};
        if (cfg.lpszAutoConfigUrl) {
            opt.dwFlags = WINHTTP_AUTOPROXY_CONFIG_URL;
            opt.lpszAutoConfigUrl = cfg.lpszAutoConfigUrl;
        } else {
            opt.dwFlags = WINHTTP_AUTOPROXY_AUTO_DETECT;
            opt.dwAutoDetectFlags = WINHTTP_AUTO_DETECT_TYPE_DHCP | WINHTTP_AUTO_DETECT_TYPE_DNS_A;
        }
        opt.fAutoLogonIfChallenged = TRUE;
        WINHTTP_PROXY_INFO info{};
        if (session && WinHttpGetProxyForUrl(session, pd::toPath(url).c_str(), &opt, &info)) {
            if (info.lpszProxy) result = parseProxyList(info.lpszProxy, u.scheme);
            if (info.lpszProxy) GlobalFree(info.lpszProxy);
            if (info.lpszProxyBypass) GlobalFree(info.lpszProxyBypass);
        }
        if (session) WinHttpCloseHandle(session);
    }
    if (result.mode == "direct" && cfg.lpszProxy) result = parseProxyList(cfg.lpszProxy, u.scheme);
    if (cfg.lpszProxy) GlobalFree(cfg.lpszProxy);
    if (cfg.lpszProxyBypass) GlobalFree(cfg.lpszProxyBypass);
    if (cfg.lpszAutoConfigUrl) GlobalFree(cfg.lpszAutoConfigUrl);
    return result;
}

std::vector<std::string> Platform::dialupEntries() {
    std::vector<std::string> names;
    DWORD bytes = sizeof(RASENTRYNAMEW), count = 0;
    std::vector<RASENTRYNAMEW> entries(1);
    entries[0].dwSize = sizeof(RASENTRYNAMEW);
    DWORD rc = RasEnumEntriesW(nullptr, nullptr, entries.data(), &bytes, &count);
    if (rc == ERROR_BUFFER_TOO_SMALL) {
        entries.resize(bytes / sizeof(RASENTRYNAMEW) + 1);
        entries[0].dwSize = sizeof(RASENTRYNAMEW);
        rc = RasEnumEntriesW(nullptr, nullptr, entries.data(), &bytes, &count);
    }
    if (rc == ERROR_SUCCESS)
        for (DWORD i = 0; i < count; ++i) names.push_back(narrow(entries[i].szEntryName));
    return names;
}

std::string Platform::dial(const std::string& entry) {
    std::lock_guard<std::mutex> lock(rasMutex_);
    if (connection_) return "";
    RASDIALPARAMSW params{};
    params.dwSize = sizeof(params);
    const std::wstring name = widen(entry);
    if (name.empty() || name.size() > RAS_MaxEntryName) return "Seleccione una conexión de acceso telefónico";
    wcscpy(params.szEntryName, name.c_str());
    BOOL hasPassword = FALSE;
    DWORD rc = RasGetEntryDialParamsW(nullptr, &params, &hasPassword);  // credentials saved in Windows
    HRASCONN conn = nullptr;
    if (rc == ERROR_SUCCESS) rc = RasDialW(nullptr, nullptr, &params, 0, nullptr, &conn);
    SecureZeroMemory(params.szPassword, sizeof(params.szPassword));
    if (rc != ERROR_SUCCESS) {
        if (conn) RasHangUpW(conn);
        wchar_t text[512] = {};
        if (RasGetErrorStringW(rc, text, 512) != ERROR_SUCCESS) return "Error RAS " + std::to_string(rc);
        return narrow(text);
    }
    connection_ = conn;
    return "";
}

void Platform::hangup() {
    std::lock_guard<std::mutex> lock(rasMutex_);
    if (connection_) RasHangUpW(static_cast<HRASCONN>(connection_));
    connection_ = nullptr;
}

nlohmann::json Platform::tunnelAdapters() {
    nlohmann::json out = nlohmann::json::array();
    ULONG size = 32 * 1024;
    std::vector<char> buf;
    ULONG rc = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 3 && rc == ERROR_BUFFER_OVERFLOW; ++i) {
        buf.resize(size);
        rc = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                  nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
    }
    if (rc != NO_ERROR) return out;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
        const std::string desc = pd::toLower(narrow(a->Description));
        bool tunnel = a->IfType == 23 /*PPP*/ || a->IfType == 131 /*TUNNEL*/ || a->IfType == 53 /*virtual: Wintun*/;
        for (const char* word : {"vpn", "wireguard", "wintun", "tap-", "tailscale"})
            tunnel = tunnel || desc.find(word) != std::string::npos;
        if (tunnel) out.push_back({{"name", narrow(a->FriendlyName)}, {"up", a->OperStatus == IfOperStatusUp}});
    }
    return out;
}

bool Platform::setAutostart(bool enabled) {
    const wchar_t* key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    HKEY h{};
    if (RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &h, nullptr) != ERROR_SUCCESS)
        return false;
    LONG rc;
    if (enabled) {
        const std::wstring cmd = L"\"" + exePath().wstring() + L"\" --autostart";
        rc = RegSetValueExW(h, L"PlanetDownloader", 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()),
                            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        rc = RegDeleteValueW(h, L"PlanetDownloader");
        if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS;
    }
    RegCloseKey(h);
    return rc == ERROR_SUCCESS;
}
}  // namespace pdwin
