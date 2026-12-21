// ScreenCapture — 全屏截图 / 图像标记 / 屏幕取色 / 钉图。
#include "pch.h"
#include "MainWindow.h"
#include "PinnedWindow.h"

namespace {
dui::App* g_app = nullptr;
std::vector<std::unique_ptr<PinnedWindow>> g_pins;
std::unique_ptr<MainWindow> g_main;

void SpawnPin(EditorDoc&& doc, dui::Rect selScreenPx) {
    if (!g_app) return;
    // 就地钉图：钉窗底图矩形 = 选区在屏幕上的物理像素矩形（钉窗自己按显示器
    // DPI 把蓝色边框加在选区外侧），窗口出现在框选区域原位置。
    auto pin = std::make_unique<PinnedWindow>(selScreenPx, std::move(doc));
    PinnedWindow* raw = pin.get();
    pin->onCloseRequest = [raw] {
        std::erase_if(g_pins, [raw](const std::unique_ptr<PinnedWindow>& p) { return p.get() == raw; });
        // 主窗已关、且这是最后一个钉窗 → 退出。
        if (g_pins.empty() && (!g_main || !g_main->IsVisible())) g_app->Quit(0);
    };
    g_pins.push_back(std::move(pin));
    g_app->AddWindow(*raw);
}
}

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    dui::App app;
    g_app = &app;

    g_main = std::make_unique<MainWindow>();

    g_main->onPin = [](EditorDoc&& d, dui::Rect selScreenPx) {
        SpawnPin(std::move(d), selScreenPx);
    };
    g_main->onExit = [] {
        // 截图阶段结束：没有钉窗就结束进程，有钉窗则让钉窗继续。
        if (g_pins.empty()) g_app->Quit(0);
    };

    app.AddWindow(*g_main);

    int code = app.Run();
    g_pins.clear();
    g_main.reset();
    return code;
}
