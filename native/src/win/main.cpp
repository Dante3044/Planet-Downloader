#include <windows.h>

#include <curl/curl.h>
#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <cctype>
#include <deque>
#include <memory>
#include <mutex>

#include "pd/controller.hpp"
#include "platform.hpp"
#include "webview.hpp"

using nlohmann::json;
using namespace pdwin;

namespace {
constexpr UINT WM_APP_OUT = WM_APP + 1, WM_APP_IN = WM_APP + 2, WM_APP_TRAY = WM_APP + 3, WM_APP_SHOW = WM_APP + 4;
constexpr UINT_PTR TIMER_TICK = 1;
constexpr int HOTKEY_ADD = 1, HOTKEY_TOGGLE = 2;
enum MenuId { MENU_OPEN = 100, MENU_ADD, MENU_QUEUE, MENU_EXIT };
const wchar_t* kClass = L"PlanetDownloaderWindow";

bool parseHotkey(const std::string& text, UINT& mods, UINT& key) {
    mods = key = 0;
    std::string token;
    for (const char c : pd::toLower(text) + "+") {
        if (c != '+') {
            if (c != ' ') token += c;
            continue;
        }
        if (token == "ctrl") mods |= MOD_CONTROL;
        else if (token == "alt") mods |= MOD_ALT;
        else if (token == "shift") mods |= MOD_SHIFT;
        else if (token == "win") mods |= MOD_WIN;
        else if (token.size() == 1 && std::isalnum(static_cast<unsigned char>(token[0])))
            key = static_cast<UINT>(std::toupper(static_cast<unsigned char>(token[0])));
        else if (token.size() >= 2 && token[0] == 'f' && std::atoi(token.c_str() + 1) >= 1 && std::atoi(token.c_str() + 1) <= 24)
            key = VK_F1 + std::atoi(token.c_str() + 1) - 1;
        else return false;
        token.clear();
    }
    return key && mods;
}

DWORD windowsBuild() {
    using Fn = LONG(WINAPI*)(OSVERSIONINFOW*);
    auto fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
    OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof(v);
    return fn && fn(&v) == 0 ? v.dwBuildNumber : 0;
}

struct App : Platform {
    std::unique_ptr<pd::Controller> controller;
    WebView web;
    std::mutex queueMutex;
    std::deque<std::string> outgoing, incoming;
    std::string backdrop = "opaque", lastClipboard;
    std::string pendingUi;  // command to deliver once the UI has bootstrapped
    json settings = json::object();
    HICON icon = nullptr;
    UINT taskbarCreated = 0;
    bool webReady = false, uiBooted = false, trayHinted = false, suggestionShown = false;

    // ---- pd::Host (window-owned parts)
    std::vector<std::string> applySettings(const json& s) override {
        settings = s;
        std::vector<std::string> warnings;
        const json& g = s["general"];
        if (!setAutostart(g["launchAtStartup"].get<bool>())) warnings.push_back("No se pudo cambiar el inicio con Windows");

        UnregisterHotKey(hwnd, HOTKEY_ADD);
        UnregisterHotKey(hwnd, HOTKEY_TOGGLE);
        if (g["hotkeysEnabled"].get<bool>()) {
            for (const auto& [id, name] : {std::pair<int, const char*>{HOTKEY_ADD, "hotkeyAddUrl"}, {HOTKEY_TOGGLE, "hotkeyToggle"}}) {
                const std::string text = g[name].get<std::string>();
                UINT mods = 0, key = 0;
                if (!parseHotkey(text, mods, key)) warnings.push_back("Atajo no válido: " + text);
                else if (!RegisterHotKey(hwnd, id, mods | MOD_NOREPEAT, key)) warnings.push_back("Atajo en uso por otra aplicación: " + text);
            }
        }
        RemoveClipboardFormatListener(hwnd);
        if (g["clipboardSuggest"].get<bool>() && !AddClipboardFormatListener(hwnd))
            warnings.push_back("No se pudo vigilar el portapapeles");
        applyTranslucency();
        return warnings;
    }
    std::string backdropMode() override { return backdrop; }
    void notify(const std::string& title, const std::string& text) override { balloon(title, text); }

    // ---- translucency: DWM backdrop on Windows 11 22H2+, layered alpha elsewhere
    void applyTranslucency() {
        const json& a = settings["appearance"];
        const bool on = a["translucency"].get<bool>();
        const BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        const bool hasBackdrop = windowsBuild() >= 22621;
        const DWORD type = on && hasBackdrop ? (a["backdrop"] == "mica" ? 2 : 3) : 1;  // none = 1
        bool applied = false;
        if (hasBackdrop) {
            const MARGINS m = on ? MARGINS{-1, -1, -1, -1} : MARGINS{0, 0, 0, 0};
            DwmExtendFrameIntoClientArea(hwnd, &m);
            applied = SUCCEEDED(DwmSetWindowAttribute(hwnd, 38 /*DWMWA_SYSTEMBACKDROP_TYPE*/, &type, sizeof(type))) && on;
        }
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (on && !applied) {
            // Whole-window alpha: floor at 88 % so text stays crisp.
            const int percent = std::max(88, a["opacity"].get<int>());
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
            SetLayeredWindowAttributes(hwnd, 0, static_cast<BYTE>(255 * percent / 100), LWA_ALPHA);
            backdrop = "layered";
        } else {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
            backdrop = applied ? "backdrop" : "opaque";
        }
        InvalidateRect(hwnd, nullptr, TRUE);
    }

    // ---- tray
    NOTIFYICONDATAW trayData() {
        NOTIFYICONDATAW n{};
        n.cbSize = sizeof(n);
        n.hWnd = hwnd;
        n.uID = 1;
        return n;
    }
    void addTray() {
        NOTIFYICONDATAW n = trayData();
        n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
        n.uCallbackMessage = WM_APP_TRAY;
        n.hIcon = icon;
        wcscpy(n.szTip, L"Planet Downloader");
        Shell_NotifyIconW(NIM_ADD, &n);
        n.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &n);
    }
    void balloon(const std::string& title, const std::string& text) {
        suggestionShown = false;
        NOTIFYICONDATAW n = trayData();
        n.uFlags = NIF_INFO;
        n.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON;
        n.hBalloonIcon = icon;
        wcsncpy(n.szInfoTitle, widen(title).c_str(), ARRAYSIZE(n.szInfoTitle) - 1);
        wcsncpy(n.szInfo, widen(text).c_str(), ARRAYSIZE(n.szInfo) - 1);
        Shell_NotifyIconW(NIM_MODIFY, &n);
    }
    void trayMenu(int x, int y) {
        const bool ready = controller && controller->registered();
        const bool running = ready && controller->queueRunning();
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, MENU_OPEN, L"Abrir");
        AppendMenuW(menu, MF_STRING | (ready ? 0 : MF_GRAYED), MENU_ADD, L"Agregar URL");
        AppendMenuW(menu, MF_STRING | (ready ? 0 : MF_GRAYED), MENU_QUEUE, running ? L"Detener cola" : L"Iniciar cola");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, MENU_EXIT, L"Salir");
        SetMenuDefaultItem(menu, MENU_OPEN, FALSE);
        SetForegroundWindow(hwnd);  // required so the menu closes on outside clicks
        TrackPopupMenu(menu, TPM_RIGHTBUTTON, x, y, 0, hwnd, nullptr);
        DestroyMenu(menu);
    }

    // ---- window / messaging
    void show() {
        ShowWindow(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(hwnd);
        web.setVisible(true);
        web.focus();
    }
    void hideToTray() {
        ShowWindow(hwnd, SW_HIDE);
        web.setVisible(false);
        if (!trayHinted) balloon("Planet Downloader", "Sigue activo en el área de notificación");
        trayHinted = true;
    }
    void send(const std::string& text) {  // any thread
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            outgoing.push_back(text);
        }
        PostMessageW(hwnd, WM_APP_OUT, 0, 0);
    }
    void uiCommand(const json& data) {
        show();
        const std::string msg = json{{"v", 1}, {"event", "ui.command"}, {"data", data}}.dump();
        if (uiBooted) web.post(msg);
        else pendingUi = msg;
    }
    void onClipboard() {
        if (!controller || !controller->registered()) return;
        if (IsClipboardFormatAvailable(RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing"))) return;
        if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(hwnd)) return;
        std::string text;
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            if (const auto* w = static_cast<const wchar_t*>(GlobalLock(h))) {
                if (wcsnlen(w, 4097) <= 4096) text = pd::trim(narrow(w));
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
        pd::Url u;
        if (text == lastClipboard || !pd::parseUrl(text, u)) return;
        bool interesting = false;
        for (const auto& h : pd::splitWords(settings["fileTypes"]["mediaHosts"].get<std::string>()))
            interesting = interesting || pd::hostMatches(u.host, h);
        const std::string ext = pd::extensionOf(u.path);
        for (const char* cat : {"compressed", "documents", "music", "programs", "video"})
            for (const auto& e : pd::splitWords(settings["fileTypes"][cat].get<std::string>())) interesting = interesting || e == ext;
        if (!interesting) return;
        lastClipboard = text;
        // Suggest only: nothing is downloaded and the window is not raised.
        web.post(json{{"v", 1}, {"event", "clipboard.suggestion"}, {"data", {{"url", text}}}}.dump());
        if (!IsWindowVisible(hwnd)) {
            balloon("Enlace copiado", "Haga clic para agregarlo a Planet Downloader");
            suggestionShown = true;
        }
    }
    void quit() {
        if (controller && controller->activeCount() > 0 &&
            MessageBoxW(hwnd, L"Hay descargas activas. Se pausarán y podrá reanudarlas después.\n¿Salir?",
                        L"Planet Downloader", MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
        DestroyWindow(hwnd);
    }

    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == taskbarCreated && taskbarCreated) {
            addTray();  // Explorer restarted
            return 0;
        }
        switch (msg) {
            case WM_SIZE: web.resize(); return 0;
            case WM_SETFOCUS: web.focus(); return 0;
            case WM_GETMINMAXINFO: {
                const UINT dpi = GetDpiForWindow(hwnd);
                reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {static_cast<LONG>(900 * dpi / 96), static_cast<LONG>(560 * dpi / 96)};
                return 0;
            }
            case WM_ERASEBKGND: {
                RECT r;
                GetClientRect(hwnd, &r);
                // Black is what DWM treats as see-through when the frame is extended.
                FillRect(reinterpret_cast<HDC>(wp), &r, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
                return 1;
            }
            case WM_DPICHANGED: {
                const RECT* r = reinterpret_cast<const RECT*>(lp);
                SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
                return 0;
            }
            case WM_TIMER:
                if (controller) controller->tick();
                return 0;
            case WM_APP_OUT: {
                std::deque<std::string> batch;
                {
                    std::lock_guard<std::mutex> lock(queueMutex);
                    batch.swap(outgoing);
                }
                for (const auto& m : batch) web.post(m);
                return 0;
            }
            case WM_APP_IN: {  // handled outside the WebView2 callback so modal dialogs are safe
                std::string next;
                {
                    std::lock_guard<std::mutex> lock(queueMutex);
                    if (incoming.empty()) return 0;
                    next = std::move(incoming.front());
                    incoming.pop_front();
                }
                if (controller) controller->handle(next);
                if (!uiBooted && next.find("\"app.bootstrap\"") != std::string::npos) {
                    uiBooted = true;
                    if (!pendingUi.empty()) send(pendingUi);
                }
                return 0;
            }
            case WM_APP_SHOW: show(); return 0;
            case WM_APP_TRAY: {
                const UINT ev = LOWORD(lp);
                if (ev == WM_CONTEXTMENU) trayMenu(static_cast<short>(LOWORD(wp)), static_cast<short>(HIWORD(wp)));
                else if (ev == NIN_SELECT || ev == NIN_KEYSELECT) show();
                else if (ev == NIN_BALLOONUSERCLICK) {
                    if (suggestionShown) uiCommand({{"command", "addUrl"}, {"url", lastClipboard}});
                    else show();
                }
                return 0;
            }
            case WM_COMMAND:
                if (LOWORD(wp) == MENU_OPEN) show();
                if (LOWORD(wp) == MENU_ADD) uiCommand({{"command", "addUrl"}});
                if (LOWORD(wp) == MENU_QUEUE && controller) {
                    if (controller->queueRunning()) controller->setQueueRunning(false);
                    else controller->handle(json{{"v", 1}, {"id", 0}, {"method", "queue.start"}}.dump());  // honours dial-up
                }
                if (LOWORD(wp) == MENU_EXIT) quit();
                return 0;
            case WM_HOTKEY:
                if (wp == HOTKEY_ADD) uiCommand({{"command", "addUrl"}});
                if (wp == HOTKEY_TOGGLE) {
                    if (IsWindowVisible(hwnd) && !IsIconic(hwnd) && GetForegroundWindow() == hwnd) hideToTray();
                    else show();
                }
                return 0;
            case WM_CLIPBOARDUPDATE: onClipboard(); return 0;
            case WM_SYSCOMMAND:
                if ((wp & 0xFFF0) == SC_MINIMIZE && settings["general"]["minimizeToTray"].get<bool>()) {
                    hideToTray();
                    return 0;
                }
                break;
            case WM_CLOSE:
                if (settings["general"]["closeToTray"].get<bool>()) hideToTray();
                else quit();
                return 0;
            case WM_ENDSESSION:
                if (wp && controller) controller->shutdown();
                return 0;
            case WM_DESTROY: {
                KillTimer(hwnd, TIMER_TICK);
                if (controller) controller->shutdown();
                controller.reset();
                web.close();
                NOTIFYICONDATAW n = trayData();
                Shell_NotifyIconW(NIM_DELETE, &n);
                PostQuitMessage(0);
                return 0;
            }
            default: break;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

LRESULT CALLBACK windowProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* app = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        app->hwnd = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    // Messages can arrive before settings are loaded.
    if (!app || app->settings.empty()) return DefWindowProcW(h, msg, wp, lp);
    return app->handle(msg, wp, lp);
}

std::wstring embeddedUi(HINSTANCE inst) {
    HRSRC res = FindResourceW(inst, MAKEINTRESOURCEW(201), RT_RCDATA);
    if (!res) return L"";
    HGLOBAL mem = LoadResource(inst, res);
    return widen(std::string(static_cast<const char*>(LockResource(mem)), SizeofResource(inst, res)));
}
}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int) {
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\PlanetDownloader.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND other = FindWindowW(kClass, nullptr)) {
            AllowSetForegroundWindow(ASFW_ANY);
            PostMessageW(other, WM_APP_SHOW, 0, 0);
        }
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    curl_global_init(CURL_GLOBAL_DEFAULT);
    {
        App app;
        app.icon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED));
        app.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = windowProc;
        wc.hInstance = inst;
        wc.hIcon = wc.hIconSm = app.icon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);
        const UINT dpi = GetDpiForSystem();
        CreateWindowExW(0, kClass, L"Planet Downloader", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                        1280 * dpi / 96, 720 * dpi / 96, nullptr, nullptr, inst, &app);

        try {
            const pd::fs::path data = dataDirectory();
            pd::fs::create_directories(data);
            app.controller = std::make_unique<pd::Controller>(app, data, exePath().parent_path(), downloadsDirectory(),
                                                              [&app](const std::string& m) { app.send(m); });
            app.settings = app.controller->settings();
            app.addTray();
            for (const auto& w : app.applySettings(app.controller->settings())) app.balloon("Planet Downloader", w);
            const bool background = std::wstring(cmdLine).find(L"--autostart") != std::wstring::npos &&
                                    app.settings["general"]["startMinimized"].get<bool>() && app.controller->registered();
            ShowWindow(app.hwnd, background ? SW_HIDE : SW_SHOW);
            SetTimer(app.hwnd, TIMER_TICK, 500, nullptr);

            const bool started = app.web.create(
                app.hwnd, (data / L"webview").wstring(), embeddedUi(inst),
                [&app](const std::string& m) {
                    {
                        std::lock_guard<std::mutex> lock(app.queueMutex);
                        app.incoming.push_back(m);
                    }
                    PostMessageW(app.hwnd, WM_APP_IN, 0, 0);
                },
                [&app, background](bool ok) {
                    if (ok) {
                        app.web.setVisible(!background);
                        return;
                    }
                    MessageBoxW(app.hwnd, L"No se pudo iniciar Microsoft Edge WebView2 Runtime.\nInstálelo desde https://go.microsoft.com/fwlink/p/?LinkId=2124703",
                                L"Planet Downloader", MB_ICONERROR);
                    DestroyWindow(app.hwnd);
                });
            if (!started) {
                MessageBoxW(app.hwnd, L"Falta WebView2Loader.dll o el runtime WebView2.", L"Planet Downloader", MB_ICONERROR);
                DestroyWindow(app.hwnd);
            }
            MSG msg;
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        } catch (const std::exception& e) {
            MessageBoxW(nullptr, widen(e.what()).c_str(), L"Planet Downloader", MB_ICONERROR);
        }
    }
    curl_global_cleanup();
    CoUninitialize();
    CloseHandle(single);
    return 0;
}
