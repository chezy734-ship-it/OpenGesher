#include "opengesher/framework.h"
#include <windows.h>
#include <unknwn.h>

namespace og {

// ============================================================================
// Minimal ABI-compatible Microsoft Edge WebView2 COM Interfaces (Zero SDK deps!)
// ============================================================================
struct ICoreWebView2;
struct ICoreWebView2Controller;
struct ICoreWebView2Environment;

struct ICoreWebView2CreateCoreWebView2ControllerCompletedHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT errorCode, ICoreWebView2Controller* createdController) = 0;
};

struct ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT errorCode, ICoreWebView2Environment* createdEnvironment) = 0;
};

struct ICoreWebView2Environment : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateCoreWebView2Controller(
        HWND parentWindow,
        ICoreWebView2CreateCoreWebView2ControllerCompletedHandler* handler) = 0;
};

struct ICoreWebView2Controller : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_IsVisible(BOOL* isVisible) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsVisible(BOOL isVisible) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Bounds(RECT* bounds) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Bounds(RECT bounds) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ZoomFactor(double* zoomFactor) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ZoomFactor(double zoomFactor) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ZoomFactorChanged(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ZoomFactorChanged(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBoundsAndZoomFactor(RECT, double) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveFocus(int) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_MoveFocusRequested(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_MoveFocusRequested(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_GotFocus(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_GotFocus(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_LostFocus(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_LostFocus(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_AcceleratorKeyPressed(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_AcceleratorKeyPressed(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ParentWindow(HWND*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ParentWindow(HWND) = 0;
    virtual HRESULT STDMETHODCALLTYPE NotifyParentWindowPositionChanged() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CoreWebView2(ICoreWebView2** coreWebView2) = 0;
};

struct ICoreWebView2 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_Settings(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Source(LPWSTR*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Navigate(LPCWSTR uri) = 0;
    virtual HRESULT STDMETHODCALLTYPE NavigateToString(LPCWSTR htmlContent) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NavigationStarting(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NavigationStarting(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ContentLoading(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ContentLoading(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_SourceChanged(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_SourceChanged(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_HistoryChanged(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_HistoryChanged(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NavigationCompleted(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NavigationCompleted(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FrameNavigationStarting(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameNavigationStarting(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FrameNavigationCompleted(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameNavigationCompleted(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ScriptDialogOpening(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ScriptDialogOpening(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PermissionRequested(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PermissionRequested(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ProcessFailed(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ProcessFailed(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE AddScriptToExecuteOnDocumentCreated(LPCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveScriptToExecuteOnDocumentCreated(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExecuteScript(LPCWSTR javaScript, void* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE CapturePreview(int, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Reload() = 0;
    virtual HRESULT STDMETHODCALLTYPE PostWebMessageAsJson(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE PostWebMessageAsString(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_WebMessageReceived(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_WebMessageReceived(int64_t) = 0;
    virtual HRESULT STDMETHODCALLTYPE CallDevToolsProtocolMethod(LPCWSTR, LPCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_BrowserProcessId(UINT32*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CanGoBack(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CanGoForward(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GoBack() = 0;
    virtual HRESULT STDMETHODCALLTYPE GoForward() = 0;
};

using CreateWebView2EnvFn = HRESULT(STDAPICALLTYPE*)(
    PCWSTR browserExecutableFolder,
    PCWSTR userDataFolder,
    void* environmentOptions,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* handler);

struct WebView2ComState {
    HMODULE loader_mod = nullptr;
    ICoreWebView2Controller* controller = nullptr;
    ICoreWebView2* webview = nullptr;
    RECT pending_bounds{0, 0, 400, 600};
    bool pending_visible = false;
    std::string pending_url;
    std::string pending_html;
};

class ControllerCompletedHandler final : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
public:
    explicit ControllerCompletedHandler(WebView2ComState* st) : st_(st) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override { *ppv = this; AddRef(); return S_OK; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Controller* ctrl) override {
        if (SUCCEEDED(hr) && ctrl && st_) {
            st_->controller = ctrl;
            ctrl->AddRef();
            ctrl->get_CoreWebView2(&st_->webview);
            ctrl->put_Bounds(st_->pending_bounds);
            ctrl->put_IsVisible(st_->pending_visible ? TRUE : FALSE);
            if (st_->webview) {
                if (!st_->pending_url.empty()) st_->webview->Navigate(utf8_to_wide(st_->pending_url).c_str());
                else if (!st_->pending_html.empty()) st_->webview->NavigateToString(utf8_to_wide(st_->pending_html).c_str());
            }
            OG_LOGI("WebView2Host", "Real Edge WebView2 COM Controller attached!");
        }
        return S_OK;
    }
private:
    std::atomic<ULONG> ref_{1};
    WebView2ComState* st_;
};

class EnvCompletedHandler final : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
public:
    EnvCompletedHandler(HWND parent, WebView2ComState* st) : parent_(parent), st_(st) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override { *ppv = this; AddRef(); return S_OK; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Environment* env) override {
        if (SUCCEEDED(hr) && env && parent_) {
            auto* cb = new ControllerCompletedHandler(st_);
            env->CreateCoreWebView2Controller(parent_, cb);
            cb->Release();
        }
        return S_OK;
    }
private:
    std::atomic<ULONG> ref_{1};
    HWND parent_;
    WebView2ComState* st_;
};

static bool detect_webview2_runtime() {
    HKEY hKey = nullptr;
    const wchar_t* paths[] = {
        L"SOFTWARE\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}",
        L"SOFTWARE\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"
    };
    for (auto p : paths) {
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, p, 0, KEY_READ, &hKey) == ERROR_SUCCESS ||
            RegOpenKeyExW(HKEY_CURRENT_USER, p, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            return true;
        }
    }
    return false;
}

WebView2Host::WebView2Host() {
    available_ = detect_webview2_runtime();
    child_hwnd_ = new WebView2ComState();
}

WebView2Host::~WebView2Host() {
    auto* st = static_cast<WebView2ComState*>(child_hwnd_);
    if (st) {
        if (st->webview) st->webview->Release();
        if (st->controller) { st->controller->Close(); st->controller->Release(); }
        if (st->loader_mod) FreeLibrary(st->loader_mod);
        delete st;
        child_hwnd_ = nullptr;
    }
}

bool WebView2Host::initialize(void* parent_hwnd) {
    parent_hwnd_ = parent_hwnd;
    available_ = detect_webview2_runtime();
    auto* st = static_cast<WebView2ComState*>(child_hwnd_);
    if (!available_ || !parent_hwnd || !st) return false;

    // Dynamically load WebView2Loader.dll if shipped alongside opengesher.exe
    st->loader_mod = LoadLibraryW(L"WebView2Loader.dll");
    if (st->loader_mod) {
        auto fn = reinterpret_cast<CreateWebView2EnvFn>(
            GetProcAddress(st->loader_mod, "CreateCoreWebView2EnvironmentWithOptions"));
        if (fn) {
            std::wstring udf = utf8_to_wide(HardwareBridge::get_app_data_dir("webview2_cache"));
            auto* cb = new EnvCompletedHandler(static_cast<HWND>(parent_hwnd), st);
            fn(nullptr, udf.c_str(), nullptr, cb);
            cb->Release();
            OG_LOGI("WebView2Host", "WebView2 COM environment creation started via WebView2Loader.dll");
            return true;
        }
    }
    OG_LOGI("WebView2Host", "Microsoft Edge WebView2 Runtime detected (drop WebView2Loader.dll beside exe for live Chromium child HWND)");
    return true;
}

void WebView2Host::set_bounds(int x, int y, int w, int h) {
    auto* st = static_cast<WebView2ComState*>(child_hwnd_);
    if (!st) return;
    st->pending_bounds = RECT{x, y, x + w, y + h};
    if (st->controller) st->controller->put_Bounds(st->pending_bounds);
}

void WebView2Host::navigate(const std::string& url) {
    current_url_ = url;
    auto* st = static_cast<WebView2ComState*>(child_hwnd_);
    if (st) {
        st->pending_url = url;
        if (st->webview) st->webview->Navigate(utf8_to_wide(url).c_str());
    }
    OG_LOGI("WebView2Host", "Navigate -> " + url);
}

void WebView2Host::load_html(const std::string& html) {
    current_html_ = html;
    auto* st = static_cast<WebView2ComState*>(child_hwnd_);
    if (st) {
        st->pending_html = html;
        if (st->webview) st->webview->NavigateToString(utf8_to_wide(html).c_str());
    }
    OG_LOGI("WebView2Host", "LoadHTML (" + std::to_string(html.size()) + " bytes)");
}

void WebView2Host::set_visible(bool visible) {
    auto* st = static_cast<WebView2ComState*>(child_hwnd_);
    if (!st) return;
    st->pending_visible = visible;
    if (st->controller) st->controller->put_IsVisible(visible ? TRUE : FALSE);
}

} // namespace og
