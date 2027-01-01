#include "webview.hpp"

namespace pdwin {
std::wstring widen(const std::string& s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}
std::string narrow(const wchar_t* s) {
    if (!s || !*s) return "";
    const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    std::string out(n - 1, 0);
    WideCharToMultiByte(CP_UTF8, 0, s, -1, &out[0], n, nullptr, nullptr);
    return out;
}

namespace {
// Interface IDs as declared by MIDL_INTERFACE in WebView2.h.
const GUID kEnvHandler = {0x4e8a3389, 0xc9d8, 0x4bd2, {0xb6, 0xb5, 0x12, 0x4f, 0xee, 0x6c, 0xc1, 0x4d}};
const GUID kControllerHandler = {0x6c4819f3, 0xc9b7, 0x4260, {0x81, 0x27, 0xc9, 0xf5, 0xbd, 0xe7, 0xf6, 0x8c}};
const GUID kMessageHandler = {0x57213f19, 0x00e6, 0x49fa, {0x8e, 0x07, 0x89, 0x8e, 0xa0, 0x1e, 0xcb, 0xd2}};
const GUID kNavigationHandler = {0x9adbe429, 0xf36d, 0x432b, {0x9d, 0xdc, 0xf8, 0x88, 0x1f, 0xbd, 0x76, 0xe3}};
const GUID kNewWindowHandler = {0xd4c185fe, 0xc81c, 0x4989, {0x97, 0xaf, 0x2d, 0x3f, 0xa7, 0xab, 0x56, 0x51}};
const GUID kController2 = {0xc979903e, 0xd4ca, 0x4228, {0x92, 0xeb, 0x47, 0xee, 0x3f, 0xa9, 0x6e, 0xab}};
const GUID kSettings3 = {0xfdb5ab74, 0xaf33, 0x4854, {0x84, 0xf0, 0x0a, 0x63, 0x1d, 0xeb, 0x5e, 0xba}};

template <class Interface, class A, class B>
class Handler final : public Interface {
public:
    Handler(const GUID& iid, std::function<HRESULT(A, B)> fn) : iid_(iid), fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (IsEqualGUID(riid, iid_) || IsEqualGUID(riid, IID_IUnknown)) {
            *out = static_cast<Interface*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = InterlockedDecrement(&refs_);
        if (!n) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE Invoke(A a, B b) override { return fn_(a, b); }

private:
    GUID iid_;
    std::function<HRESULT(A, B)> fn_;
    LONG refs_ = 1;
};

using EnvDone = Handler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment*>;
using ControllerDone = Handler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller*>;
using MessageIn = Handler<ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*>;
using Navigating = Handler<ICoreWebView2NavigationStartingEventHandler, ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs*>;
using NewWindow = Handler<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs*>;

using CreateEnvironmentFn = HRESULT(STDAPICALLTYPE*)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
                                                     ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
}  // namespace

bool WebView::create(HWND parent, const std::wstring& userData, const std::wstring& html,
                     std::function<void(const std::string&)> onMessage, std::function<void(bool)> onReady) {
    parent_ = parent;
    html_ = html;
    onMessage_ = std::move(onMessage);
    onReady_ = std::move(onReady);

    // Load the loader from the application directory only (no DLL planting).
    HMODULE loader = LoadLibraryExW(L"WebView2Loader.dll", nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
    if (!loader) return false;
    auto createEnv = reinterpret_cast<CreateEnvironmentFn>(
        reinterpret_cast<void*>(GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions")));
    if (!createEnv) return false;

    auto* done = new EnvDone(kEnvHandler, [this](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
        if (FAILED(hr) || !env) {
            onReady_(false);
            return S_OK;
        }
        auto* next = new ControllerDone(kControllerHandler, [this](HRESULT r, ICoreWebView2Controller* c) -> HRESULT {
            if (FAILED(r) || !c) onReady_(false);
            else attach(c);
            return S_OK;
        });
        env->CreateCoreWebView2Controller(parent_, next);
        next->Release();
        return S_OK;
    });
    const HRESULT hr = createEnv(nullptr, userData.c_str(), nullptr, done);
    done->Release();
    return SUCCEEDED(hr);
}

void WebView::attach(ICoreWebView2Controller* controller) {
    controller_ = controller;
    controller_->AddRef();
    controller_->get_CoreWebView2(&view_);

    ICoreWebView2Controller2* c2 = nullptr;
    if (SUCCEEDED(controller_->QueryInterface(kController2, reinterpret_cast<void**>(&c2))) && c2) {
        c2->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{0, 0, 0, 0});  // lets the DWM backdrop show
        c2->Release();
    }
    ICoreWebView2Settings* settings = nullptr;
    if (SUCCEEDED(view_->get_Settings(&settings)) && settings) {
        settings->put_AreDevToolsEnabled(FALSE);
        settings->put_AreDefaultContextMenusEnabled(FALSE);
        settings->put_IsStatusBarEnabled(FALSE);
        settings->put_IsZoomControlEnabled(FALSE);
        ICoreWebView2Settings3* s3 = nullptr;
        if (SUCCEEDED(settings->QueryInterface(kSettings3, reinterpret_cast<void**>(&s3))) && s3) {
            s3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
            s3->Release();
        }
        settings->Release();
    }

    EventRegistrationToken token{};
    auto* message = new MessageIn(kMessageHandler, [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* a) -> HRESULT {
        LPWSTR text = nullptr;
        if (SUCCEEDED(a->TryGetWebMessageAsString(&text)) && text) {
            onMessage_(narrow(text));
            CoTaskMemFree(text);
        }
        return S_OK;
    });
    view_->add_WebMessageReceived(message, &token);
    message->Release();

    // The embedded UI is the only document allowed; anything else is cancelled.
    auto* nav = new Navigating(kNavigationHandler, [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* a) -> HRESULT {
        LPWSTR uri = nullptr;
        if (SUCCEEDED(a->get_Uri(&uri)) && uri) {
            const std::wstring u = uri;
            if (u.rfind(L"data:text/html", 0) != 0 && u != L"about:blank") a->put_Cancel(TRUE);
            CoTaskMemFree(uri);
        }
        return S_OK;
    });
    view_->add_NavigationStarting(nav, &token);
    nav->Release();
    auto* popup = new NewWindow(kNewWindowHandler, [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* a) -> HRESULT {
        a->put_Handled(TRUE);
        return S_OK;
    });
    view_->add_NewWindowRequested(popup, &token);
    popup->Release();

    resize();
    view_->NavigateToString(html_.c_str());
    onReady_(true);
}

void WebView::post(const std::string& json) {
    if (view_) view_->PostWebMessageAsString(widen(json).c_str());
}
void WebView::resize() {
    if (!controller_) return;
    RECT r;
    GetClientRect(parent_, &r);
    controller_->put_Bounds(r);
}
void WebView::setVisible(bool v) {
    if (controller_) controller_->put_IsVisible(v ? TRUE : FALSE);
}
void WebView::focus() {
    if (controller_) controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}
void WebView::close() {
    if (controller_) controller_->Close();
    if (view_) view_->Release();
    if (controller_) controller_->Release();
    view_ = nullptr;
    controller_ = nullptr;
}
}  // namespace pdwin
