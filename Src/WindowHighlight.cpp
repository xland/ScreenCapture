#include "pch.h"
#include "WindowHighlight.h"

#include <dwmapi.h>

#pragma comment(lib, "dwmapi.lib")

namespace sc {
namespace {

struct EnumCtx {
    DWORD excludePid;
    std::vector<dui::Rect>* out;
    dui::Rect virtualScreen;
};

BOOL CALLBACK EnumProc(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<EnumCtx*>(lp);
    if (ctx->excludePid != 0) {
        // 必须排除本进程的覆盖窗口自身，否则会命中全屏的自己（整屏高亮/选区）。
        DWORD pid = 0;
        ::GetWindowThreadProcessId(hwnd, &pid);
        if (pid == ctx->excludePid) return TRUE;
    }
    if (!::IsWindowVisible(hwnd) || ::IsIconic(hwnd)) return TRUE;
    DWORD cloaked = 0;
    if (SUCCEEDED(::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
        cloaked != 0)
        return TRUE;
    RECT rc{};
    if (FAILED(::DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc))))
        return TRUE;
    const float l = std::max(static_cast<float>(rc.left), ctx->virtualScreen.x);
    const float t = std::max(static_cast<float>(rc.top), ctx->virtualScreen.y);
    const float r = std::min(static_cast<float>(rc.right), ctx->virtualScreen.Right());
    const float b = std::min(static_cast<float>(rc.bottom), ctx->virtualScreen.Bottom());
    if (r - l <= 6.f || b - t <= 6.f) return TRUE;
    ctx->out->push_back(dui::Rect{ l, t, r - l, b - t });
    return TRUE;
}

}   // namespace

std::vector<dui::Rect> EnumVisibleWindowRects(DWORD excludePid) {
    std::vector<dui::Rect> out;
    EnumCtx ctx{ excludePid, &out, dui::Screen::VirtualBounds() };
    ::EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&ctx));
    return out;
}

bool WindowRectAt(const std::vector<dui::Rect>& rects, float xPx, float yPx, dui::Rect& out) {
    for (const auto& rc : rects) {
        if (xPx > rc.x && yPx > rc.y && xPx < rc.Right() && yPx < rc.Bottom()) {
            out = rc;
            return true;
        }
    }
    return false;
}

}   // namespace sc
