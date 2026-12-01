#include "opengesher/platform.h"
#include <cmath>
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <objbase.h>
#include <psapi.h>

namespace og {

// Reclaims temporary startup/idle RAM pages for weak PCs (keeps Working Set tiny!)
static void trim_process_working_set() {
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

Win32AppWindow::Win32AppWindow() : renderer_(std::make_unique<D2DRenderer>()) {}
Win32AppWindow::~Win32AppWindow() {
    if (hwnd_) {
        DestroyWindow(static_cast<HWND>(hwnd_));
        hwnd_ = nullptr;
    }
}

bool Win32AppWindow::create(const std::string& title, int width, int height) {
    SetProcessDPIAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    HDC sdc = GetDC(nullptr);
    float sys_dpi = sdc ? static_cast<float>(GetDeviceCaps(sdc, LOGPIXELSX)) : 96.0f;
    if (sdc) ReleaseDC(nullptr, sdc);
    dpi_scale_ = std::max(1.0f, sys_dpi / 96.0f);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = reinterpret_cast<WNDPROC>(&Win32AppWindow::wnd_proc);
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"ShvungUpWindowClass";
    RegisterClassExW(&wc);

    int phys_w = static_cast<int>(std::lround(width * dpi_scale_));
    int phys_h = static_cast<int>(std::lround(height * dpi_scale_));
    RECT rc{0, 0, phys_w, phys_h};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);

    std::wstring wtitle = utf8_to_wide(title);
    HWND h = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        L"ShvungUpWindowClass",
        wtitle.c_str(),
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (!h) return false;

    hwnd_ = h;
    renderer_->initialize(hwnd_);
    ShowWindow(h, SW_SHOW);
    UpdateWindow(h);
    return true;
}

void Win32AppWindow::set_title(const std::string& title) {
    if (hwnd_) {
        SetWindowTextW(static_cast<HWND>(hwnd_), utf8_to_wide(title).c_str());
    }
}

int Win32AppWindow::run_loop(AndroidRuntime& runtime) {
    runtime_ = &runtime;
    runtime.attach_host_hwnd(hwnd_);
    runtime.set_invalidate_callback([this, &runtime]() {
        if (hwnd_) {
            HWND h = static_cast<HWND>(hwnd_);
            InvalidateRect(h, nullptr, FALSE);
            // Only arm the timer when a Toast is active -> 0.0% idle CPU!
            if (!runtime.active_toast().empty()) {
                SetTimer(h, 1, 300, nullptr);
            }
        }
    });

    RECT rc{};
    GetClientRect(static_cast<HWND>(hwnd_), &rc);
    runtime.on_resize(static_cast<float>(rc.right - rc.left) / dpi_scale_,
                      static_cast<float>(rc.bottom - rc.top) / dpi_scale_);

    // Trim startup memory immediately so idle footprint stays minimal on weak PCs
    trim_process_working_set();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    KillTimer(static_cast<HWND>(hwnd_), 1);
    return static_cast<int>(msg.wParam);
}

intptr_t __stdcall Win32AppWindow::wnd_proc(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp) {
    HWND h = static_cast<HWND>(hwnd);
    Win32AppWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<Win32AppWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = h;
    } else {
        self = reinterpret_cast<Win32AppWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    }
    if (self) return self->handle_message(msg, wp, lp);
    return DefWindowProcW(h, msg, wp, lp);
}

intptr_t Win32AppWindow::handle_message(uint32_t msg, uintptr_t wp, intptr_t lp) {
    HWND h = static_cast<HWND>(hwnd_);
    switch (msg) {
        case WM_SIZE: {
            if (wp == SIZE_MINIMIZED) {
                trim_process_working_set();
                return 0;
            }
            uint32_t w = LOWORD(lp);
            uint32_t ht = HIWORD(lp);
            if (renderer_) renderer_->resize(w, ht);
            if (runtime_) runtime_->on_resize(static_cast<float>(w) / dpi_scale_,
                                              static_cast<float>(ht) / dpi_scale_);
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(h, &ps);
            if (renderer_ && runtime_) renderer_->render(*runtime_);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            SetFocus(h);
            if (runtime_) runtime_->on_pointer_down(static_cast<float>(GET_X_LPARAM(lp)) / dpi_scale_,
                                                    static_cast<float>(GET_Y_LPARAM(lp)) / dpi_scale_);
            return 0;
        }
        case WM_LBUTTONUP: {
            if (runtime_) runtime_->on_pointer_up(static_cast<float>(GET_X_LPARAM(lp)) / dpi_scale_,
                                                  static_cast<float>(GET_Y_LPARAM(lp)) / dpi_scale_);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (runtime_) {
                float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA;
                runtime_->on_scroll(delta);
            }
            return 0;
        }
        case WM_CHAR: {
            if (runtime_) runtime_->on_char_input(static_cast<uint32_t>(wp));
            return 0;
        }
        case WM_KEYDOWN: {
            if (wp == VK_F12 && runtime_) {
                // F12 quick Logcat export from ANY running APK window!
                std::string path = HardwareBridge::get_app_data_dir("_logs") + "\\logcat_latest.log";
                if (ShellIntegration::export_diagnostic_logs(path)) {
                    runtime_->show_toast("Exported Logcat -> " + path, 3200);
                }
                return 0;
            }
            if (runtime_) runtime_->on_key_down(static_cast<uint32_t>(wp));
            return 0;
        }
        case WM_DROPFILES: {
            HDROP hDrop = reinterpret_cast<HDROP>(wp);
            wchar_t path[MAX_PATH]{};
            if (DragQueryFileW(hDrop, 0, path, MAX_PATH)) {
                std::string apk = wide_to_utf8(path);
                if (on_drop_apk_) on_drop_apk_(apk);
            }
            DragFinish(hDrop);
            return 0;
        }
        case WM_TIMER: {
            if (!runtime_ || runtime_->active_toast().empty()) {
                KillTimer(h, 1); // Stop ticking immediately -> 0% idle CPU!
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_DESTROY: {
            PostQuitMessage(0);
            return 0;
        }
        default:
            return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace og
