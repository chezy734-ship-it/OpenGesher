#include "opengesher/native_bridge.h"
#include <windows.h>
#include <GL/gl.h>

namespace og {

// Dynamic ANGLE EGL/GLESv2 function pointers (used automatically if libEGL.dll & libGLESv2.dll exist)
namespace {
    using EGLDisplay = void*;
    using EGLSurface = void*;
    using EGLContext = void*;
    using EGLConfig  = void*;
    using EglGetDisplayFn = EGLDisplay(__stdcall*)(HDC);
    using EglInitializeFn = unsigned int(__stdcall*)(EGLDisplay, int*, int*);
    using EglChooseConfigFn = unsigned int(__stdcall*)(EGLDisplay, const int*, EGLConfig*, int, int*);
    using EglCreateWindowSurfaceFn = EGLSurface(__stdcall*)(EGLDisplay, EGLConfig, HWND, const int*);
    using EglCreateContextFn = EGLContext(__stdcall*)(EGLDisplay, EGLConfig, EGLContext, const int*);
    using EglMakeCurrentFn = unsigned int(__stdcall*)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
    using EglSwapBuffersFn = unsigned int(__stdcall*)(EGLDisplay, EGLSurface);
    using EglTerminateFn = unsigned int(__stdcall*)(EGLDisplay);
    using GlViewportFn = void(__stdcall*)(int, int, int, int);
    using GlClearColorFn = void(__stdcall*)(float, float, float, float);
    using GlClearFn = void(__stdcall*)(unsigned int);
    using GlGetStringFn = const unsigned char*(__stdcall*)(unsigned int);

    struct AngleState {
        HMODULE mod_egl = nullptr;
        HMODULE mod_gles = nullptr;
        EGLDisplay display = nullptr;
        EGLSurface surface = nullptr;
        EGLContext context = nullptr;
        EglSwapBuffersFn swap_buffers = nullptr;
        EglTerminateFn terminate = nullptr;
        GlViewportFn glViewport_fn = nullptr;
        GlClearColorFn glClearColor_fn = nullptr;
        GlClearFn glClear_fn = nullptr;
        GlGetStringFn glGetString_fn = nullptr;
    };
}

GlesBridge::GlesBridge() = default;
GlesBridge::~GlesBridge() { shutdown(); }

bool GlesBridge::initialize(void* hwnd) {
    hwnd_ = hwnd;
    if (!hwnd_) return false;
    HWND h = static_cast<HWND>(hwnd_);
    HDC dc = GetDC(h);
    if (!dc) return false;

    // 1. Try ANGLE (libEGL.dll + libGLESv2.dll -> hardware Direct3D 11 OpenGL ES 3.0!)
    HMODULE hEgl = LoadLibraryW(L"libEGL.dll");
    HMODULE hGles = LoadLibraryW(L"libGLESv2.dll");
    if (hEgl && hGles) {
        auto* ang = new AngleState{};
        ang->mod_egl = hEgl;
        ang->mod_gles = hGles;
        auto get_disp = reinterpret_cast<EglGetDisplayFn>(GetProcAddress(hEgl, "eglGetDisplay"));
        auto init_fn  = reinterpret_cast<EglInitializeFn>(GetProcAddress(hEgl, "eglInitialize"));
        auto choose   = reinterpret_cast<EglChooseConfigFn>(GetProcAddress(hEgl, "eglChooseConfig"));
        auto mk_surf  = reinterpret_cast<EglCreateWindowSurfaceFn>(GetProcAddress(hEgl, "eglCreateWindowSurface"));
        auto mk_ctx   = reinterpret_cast<EglCreateContextFn>(GetProcAddress(hEgl, "eglCreateContext"));
        auto mk_cur   = reinterpret_cast<EglMakeCurrentFn>(GetProcAddress(hEgl, "eglMakeCurrent"));
        ang->swap_buffers = reinterpret_cast<EglSwapBuffersFn>(GetProcAddress(hEgl, "eglSwapBuffers"));
        ang->terminate    = reinterpret_cast<EglTerminateFn>(GetProcAddress(hEgl, "eglTerminate"));
        ang->glViewport_fn   = reinterpret_cast<GlViewportFn>(GetProcAddress(hGles, "glViewport"));
        ang->glClearColor_fn = reinterpret_cast<GlClearColorFn>(GetProcAddress(hGles, "glClearColor"));
        ang->glClear_fn      = reinterpret_cast<GlClearFn>(GetProcAddress(hGles, "glClear"));
        ang->glGetString_fn  = reinterpret_cast<GlGetStringFn>(GetProcAddress(hGles, "glGetString"));

        if (get_disp && init_fn && choose && mk_surf && mk_ctx && mk_cur) {
            ang->display = get_disp(dc);
            int maj = 0, min = 0;
            if (ang->display && init_fn(ang->display, &maj, &min)) {
                const int cfg_attrs[] = {
                    0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, // RGBA8
                    0x3025, 24, 0x3040, 0x0004,                 // DEPTH24, ES2
                    0x3038 // EGL_NONE
                };
                EGLConfig cfg = nullptr;
                int num = 0;
                const int ctx_attrs[] = { 0x3098, 2, 0x3038 }; // EGL_CONTEXT_CLIENT_VERSION=2
                if (choose(ang->display, cfg_attrs, &cfg, 1, &num) && num > 0) {
                    ang->surface = mk_surf(ang->display, cfg, h, nullptr);
                    ang->context = mk_ctx(ang->display, cfg, nullptr, ctx_attrs);
                    if (ang->surface && ang->context && mk_cur(ang->display, ang->surface, ang->surface, ang->context)) {
                        hdc_ = dc;
                        hglrc_ = ang;
                        using_angle_ = true;
                        initialized_ = true;
                        const char* rend = ang->glGetString_fn ? reinterpret_cast<const char*>(ang->glGetString_fn(0x1F01)) : "ANGLE D3D11";
                        renderer_info_ = std::string("ANGLE EGL ") + std::to_string(maj) + "." + std::to_string(min) + " | " + (rend ? rend : "");
                        OG_LOGI("GlesBridge", "Initialized ANGLE OpenGL ES (" + renderer_info_ + ")");
                        return true;
                    }
                }
            }
        }
        FreeLibrary(hGles);
        FreeLibrary(hEgl);
        delete ang;
    } else {
        if (hEgl) FreeLibrary(hEgl);
        if (hGles) FreeLibrary(hGles);
    }

    // 2. Fallback: Native Windows WGL OpenGL context
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    pfd.iLayerType = PFD_MAIN_PLANE;

    int pf = ChoosePixelFormat(dc, &pfd);
    if (!pf || !SetPixelFormat(dc, pf, &pfd)) {
        ReleaseDC(h, dc);
        return false;
    }

    HGLRC rc = wglCreateContext(dc);
    if (!rc || !wglMakeCurrent(dc, rc)) {
        if (rc) wglDeleteContext(rc);
        ReleaseDC(h, dc);
        return false;
    }

    hdc_ = dc;
    hglrc_ = rc;
    using_angle_ = false;
    initialized_ = true;

    const char* vend = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
    const char* rend = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* ver  = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    renderer_info_ = std::string(vend ? vend : "Unknown") + " | " +
                     (rend ? rend : "OpenGL") + " | " + (ver ? ver : "");
    OG_LOGI("GlesBridge", "OpenGL ES bridge ready via WGL (" + renderer_info_ + ")");
    return true;
}

void GlesBridge::shutdown() {
    if (using_angle_ && hglrc_) {
        auto* ang = static_cast<AngleState*>(hglrc_);
        if (ang->terminate && ang->display) ang->terminate(ang->display);
        if (ang->mod_gles) FreeLibrary(ang->mod_gles);
        if (ang->mod_egl) FreeLibrary(ang->mod_egl);
        delete ang;
        hglrc_ = nullptr;
    } else if (hglrc_) {
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(static_cast<HGLRC>(hglrc_));
        hglrc_ = nullptr;
    }
    if (hdc_ && hwnd_) {
        ReleaseDC(static_cast<HWND>(hwnd_), static_cast<HDC>(hdc_));
        hdc_ = nullptr;
    }
    initialized_ = false;
    using_angle_ = false;
}

void GlesBridge::viewport(int x, int y, int w, int h) {
    if (!initialized_) return;
    if (using_angle_) {
        auto* ang = static_cast<AngleState*>(hglrc_);
        if (ang && ang->glViewport_fn) ang->glViewport_fn(x, y, w, h);
    } else {
        glViewport(x, y, w, h);
    }
}

void GlesBridge::clear_color(float r, float g, float b, float a) {
    if (!initialized_) return;
    if (using_angle_) {
        auto* ang = static_cast<AngleState*>(hglrc_);
        if (ang && ang->glClearColor_fn) ang->glClearColor_fn(r, g, b, a);
    } else {
        glClearColor(r, g, b, a);
    }
}

void GlesBridge::clear(uint32_t mask) {
    if (!initialized_) return;
    if (using_angle_) {
        auto* ang = static_cast<AngleState*>(hglrc_);
        if (ang && ang->glClear_fn) ang->glClear_fn(mask);
    } else {
        glClear(mask);
    }
}

void GlesBridge::swap_buffers() {
    if (!initialized_) return;
    if (using_angle_) {
        auto* ang = static_cast<AngleState*>(hglrc_);
        if (ang && ang->swap_buffers) ang->swap_buffers(ang->display, ang->surface);
    } else if (hdc_) {
        SwapBuffers(static_cast<HDC>(hdc_));
    }
}

} // namespace og
