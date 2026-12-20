// ScreenCapture — 全屏截图 / 图像标记 / 屏幕取色 / 钉图。
#include "pch.h"
#include "MainWindow.h"
#include "PinnedWindow.h"
#include "CustomPrograms.h"

namespace {
dui::App* g_app = nullptr;
std::vector<std::unique_ptr<PinnedWindow>> g_pins;
std::unique_ptr<MainWindow> g_main;

// Image（底图 / 胶囊遮罩）、Mosaic、Poly（箭头）三套程序的 HLSL 与 emit 都在
// 主程序里；DUI 只负责编译缓存和发 DrawCall。建窗阶段预热，不拖慢首帧。
void EnableCustomPrograms(dui::Window& w) {
    dui::String err;
    if (!sc::EnableCustomPrograms(w, err)) {
        OutputDebugStringW((L"[ScreenCapture] custom programs failed: " + err + L"\n").c_str());
    }
}

void SpawnPin(EditorDoc&& doc) {
    if (!g_app) return;
    const auto vb = g_main ? g_main->VirtualBounds() : dui::Screen::VirtualBounds();
    const float cascade = 24.f * static_cast<float>(g_pins.size() % 8);
    // 尺寸取**底图**（未标记的原图）—— 钉窗显示的是底图 + 形状层，
    // 不再依赖合成图 work。
    dui::Rect bounds{ vb.x + 40.f + cascade, vb.y + 40.f + cascade,
                      float(doc.base.w) * 1.f, float(doc.base.h) * 1.f };
    auto pin = std::make_unique<PinnedWindow>(bounds, std::move(doc));
    PinnedWindow* raw = pin.get();
    pin->onCloseRequest = [raw] {
        std::erase_if(g_pins, [raw](const std::unique_ptr<PinnedWindow>& p) { return p.get() == raw; });
        // 主窗已关、且这是最后一个钉窗 → 退出。
        if (g_pins.empty() && (!g_main || !g_main->IsVisible())) g_app->Quit(0);
    };
    g_pins.push_back(std::move(pin));
    g_app->AddWindow(*raw);
    EnableCustomPrograms(*raw);
}
}

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    dui::App app;
    g_app = &app;

    g_main = std::make_unique<MainWindow>();

    g_main->onPin = [](EditorDoc&& d) { SpawnPin(std::move(d)); };
    g_main->onExit = [] {
        // 截图阶段结束：没有钉窗就结束进程，有钉窗则让钉窗继续。
        if (g_pins.empty()) g_app->Quit(0);
    };

    app.AddWindow(*g_main);
    EnableCustomPrograms(*g_main);

    int code = app.Run();
    g_pins.clear();
    g_main.reset();
    return code;
}
