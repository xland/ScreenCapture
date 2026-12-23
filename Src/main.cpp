// ScreenCapture — 全屏截图 / 图像标记 / 屏幕取色 / 钉图。
#include "pch.h"
#include "MainWindow.h"
#include "PinnedWindow.h"

#include <cwctype>
#include <objbase.h>
#include <shellapi.h>

#pragma comment(lib, "shell32.lib")

namespace {
dui::App* g_app = nullptr;
std::vector<std::unique_ptr<PinnedWindow>> g_pins;
std::unique_ptr<MainWindow> g_main;

std::wstring ToLower(std::wstring s) {
    for (wchar_t& ch : s) ch = static_cast<wchar_t>(::towlower(ch));
    return s;
}

std::wstring Trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && ::iswspace(s[a])) ++a;
    while (b > a && ::iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

// 解析 --path 参数（支持 --path:"X"、--path="X"、--path X；引号已由
// CommandLineToArgvW 去掉，这里再兜底去掉残留的包裹引号）。
std::wstring ParseSavePath() {
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
    if (argv == nullptr) return {};
    std::wstring result;
    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        std::wstring val;
        bool matched = false;
        if (arg.rfind(L"--path:", 0) == 0) { val = arg.substr(7); matched = true; }
        else if (arg.rfind(L"--path=", 0) == 0) { val = arg.substr(7); matched = true; }
        else if (arg == L"--path" && i + 1 < argc) { val = argv[++i]; matched = true; }
        if (!matched) continue;
        if (val.size() >= 2 && val.front() == L'"' && val.back() == L'"') {
            val = val.substr(1, val.size() - 2);
        }
        result = val;
    }
    ::LocalFree(argv);
    return result;
}

// 解析 --cap 参数（格式见 Raster.h），支持 --cap:X、--cap=X、--cap X。
//   area,x,y,w,h[,clipboard]
//   fullscreen[,clipboard]
//   custom[,clipboard]
sc::CaptureOptions ParseCaptureOptions() {
    sc::CaptureOptions opt;
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
    if (argv == nullptr) return opt;
    auto toInt = [](const std::wstring& s, int fallback) -> int {
        wchar_t* end = nullptr;
        const long v = ::wcstol(s.c_str(), &end, 10);
        return (end != s.c_str() && *end == L'\0') ? static_cast<int>(v) : fallback;
    };
    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        std::wstring val;
        bool matched = false;
        if (arg.rfind(L"--cap:", 0) == 0) { val = arg.substr(6); matched = true; }
        else if (arg.rfind(L"--cap=", 0) == 0) { val = arg.substr(6); matched = true; }
        else if (arg == L"--cap" && i + 1 < argc) { val = argv[++i]; matched = true; }
        if (!matched) continue;
        if (val.size() >= 2 && val.front() == L'"' && val.back() == L'"') {
            val = val.substr(1, val.size() - 2);
        }
        // 按逗号切分
        std::vector<std::wstring> tok;
        size_t start = 0;
        while (true) {
            const size_t p = val.find(L',', start);
            tok.push_back(Trim(val.substr(start, p == std::wstring::npos ? std::wstring::npos : p - start)));
            if (p == std::wstring::npos) break;
            start = p + 1;
        }
        if (tok.empty()) continue;
        const std::wstring mode = ToLower(tok[0]);
        sc::CaptureOptions parsed;
        size_t next = 1;
        if (mode == L"area" && tok.size() >= 5) {
            parsed.mode = sc::CapMode::Area;
            parsed.x = toInt(tok[1], 0);
            parsed.y = toInt(tok[2], 0);
            parsed.w = toInt(tok[3], 0);
            parsed.h = toInt(tok[4], 0);
            next = 5;
        } else if (mode == L"fullscreen") {
            parsed.mode = sc::CapMode::Fullscreen;
        } else if (mode == L"custom") {
            parsed.mode = sc::CapMode::Custom;
        } else {
            continue;   // 无法识别的 --cap 写法：忽略
        }
        for (size_t k = next; k < tok.size(); ++k) {
            if (ToLower(tok[k]) == L"clipboard") parsed.clipboard = true;
        }
        opt = parsed;
    }
    ::LocalFree(argv);
    return opt;
}

// 未指定 --path 时弹保存对话框（与主窗口保存同款：预填时间戳文件名）。
bool SaveRasterWithDialog(const sc::Raster& img) {
    // Common Item Dialog 需要 STA 单元与父窗口。
    const HRESULT comHr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    struct ComGuard {
        HRESULT hr;
        ~ComGuard() { if (hr == S_OK) ::CoUninitialize(); }
    } guard{comHr};
    if (FAILED(comHr) && comHr != RPC_E_CHANGED_MODE) return false;
    HWND owner = ::CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1,
                                   nullptr, nullptr, nullptr, nullptr);
    if (owner == nullptr) return false;
    static const dui::FileTypeFilter kFilters[] = {
        { L"PNG 图片", L"*.png" }, { L"JPEG 图片", L"*.jpg" }, { L"BMP 图片", L"*.bmp" },
    };
    const std::wstring defaultName = sc::TimestampFileName();
    auto r = dui::SaveFile(owner, dui::SaveFileOptions{
        .title = L"保存图片", .initialPath = defaultName.c_str(), .filters = kFilters,
        .filterIndex = 0, .defaultExtension = L"png",
    });
    ::DestroyWindow(owner);
    if (!r.IsOk()) return false;
    const dui::String& path = r.Value();
    auto fmt = sc::ImageFormat::Png;
    if (path.size() >= 4) {
        const dui::String ext = path.substr(path.size() - 4);
        if (ext == L".jpg" || ext == L".jpeg") fmt = sc::ImageFormat::Jpeg;
        else if (ext == L".bmp") fmt = sc::ImageFormat::Bmp;
    }
    return img.Save(path.c_str(), fmt);
}

// 保存图像：--path 优先直接写入；未指定则弹保存对话框。
bool SaveRaster(const sc::Raster& img) {
    if (sc::HasSavePath()) {
        sc::ImageFormat fmt = sc::ImageFormat::Png;
        const std::wstring path = sc::ResolveSavePath(fmt);
        return !path.empty() && img.Save(path.c_str(), fmt);
    }
    return SaveRasterWithDialog(img);
}

// 解析 --pin 参数：
//   clipboard[,x,y]            — 钉住剪贴板图像
//   file,"path"[,x,y]          — 钉住指定图像文件
//   area,x,y,w,h[,wx,wy]       — 钉住桌面区域（创建后直接钉住）
// x,y / wx,wy 为钉图窗口左上角坐标（屏幕物理像素，可选，默认 100,100）。
enum class PinMode { None, Clipboard, File, Area };
struct PinOptions {
    PinMode mode = PinMode::None;
    std::wstring file;
    int x = 0, y = 0, w = 0, h = 0;    // area：截取区域（虚拟桌面物理像素）
    int winX = 100, winY = 100;        // 钉图窗口坐标（可选，默认 100,100）
};
PinOptions ParsePinOptions() {
    PinOptions opt;
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
    if (argv == nullptr) return opt;
    auto toInt = [](const std::wstring& s, int fallback) -> int {
        wchar_t* end = nullptr;
        const long v = ::wcstol(s.c_str(), &end, 10);
        return (end != s.c_str() && *end == L'\0') ? static_cast<int>(v) : fallback;
    };
    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        std::wstring val;
        bool matched = false;
        if (arg.rfind(L"--pin:", 0) == 0) { val = arg.substr(6); matched = true; }
        else if (arg.rfind(L"--pin=", 0) == 0) { val = arg.substr(6); matched = true; }
        else if (arg == L"--pin" && i + 1 < argc) { val = argv[++i]; matched = true; }
        if (!matched) continue;
        if (val.size() >= 2 && val.front() == L'"' && val.back() == L'"') {
            val = val.substr(1, val.size() - 2);
        }
        std::vector<std::wstring> tok;
        size_t start = 0;
        while (true) {
            const size_t p = val.find(L',', start);
            tok.push_back(Trim(val.substr(start, p == std::wstring::npos ? std::wstring::npos : p - start)));
            if (p == std::wstring::npos) break;
            start = p + 1;
        }
        if (tok.empty()) continue;
        const std::wstring mode = ToLower(tok[0]);
        PinOptions parsed;
        if (mode == L"clipboard") {
            parsed.mode = PinMode::Clipboard;
            if (tok.size() >= 3) {
                parsed.winX = toInt(tok[1], 100);
                parsed.winY = toInt(tok[2], 100);
            }
        } else if (mode == L"file" && tok.size() >= 2) {
            parsed.mode = PinMode::File;
            std::wstring p = tok[1];
            if (p.size() >= 2 && p.front() == L'"' && p.back() == L'"') {
                p = p.substr(1, p.size() - 2);
            }
            parsed.file = sc::NormalizePath(p);
            if (tok.size() >= 4) {
                parsed.winX = toInt(tok[2], 100);
                parsed.winY = toInt(tok[3], 100);
            }
        } else if (mode == L"area" && tok.size() >= 5) {
            parsed.mode = PinMode::Area;
            parsed.x = toInt(tok[1], 0);
            parsed.y = toInt(tok[2], 0);
            parsed.w = toInt(tok[3], 0);
            parsed.h = toInt(tok[4], 0);
            if (tok.size() >= 7) {
                parsed.winX = toInt(tok[5], 100);
                parsed.winY = toInt(tok[6], 100);
            }
        } else {
            continue;   // 无法识别的 --pin 写法：忽略
        }
        opt = parsed;
    }
    ::LocalFree(argv);
    return opt;
}

// --pin：不创建主窗口，直接根据参数构造钉图文档并添加钉图窗口。
bool SpawnPinFromOptions(const PinOptions& opt);

// --cap:area / --cap:fullscreen：不创建窗口，直接截取并保存/复制后退出。
int RunHeadlessCapture(const sc::CaptureOptions& cap) {
    const dui::Rect vb = dui::Screen::VirtualBounds();
    sc::Raster shot = sc::Raster::CaptureScreen(vb);
    if (shot.empty()) return 1;
    sc::Raster img;
    if (cap.mode == sc::CapMode::Area) {
        if (cap.w <= 0 || cap.h <= 0) return 1;
        const int cx = cap.x - static_cast<int>(std::lround(vb.x));
        const int cy = cap.y - static_cast<int>(std::lround(vb.y));
        img = sc::Raster::Crop(shot, cx, cy, cap.w, cap.h);
    } else {
        img = shot;   // 整个虚拟桌面（含多屏）
    }
    if (img.empty()) return 1;
    if (cap.clipboard) {
        if (!img.CopyToClipboard()) return 1;
        sc::SetExitCode(sc::kExitCopyClipboard);
        return sc::kExitCopyClipboard;
    }
    if (!SaveRaster(img)) return 1;
    sc::SetExitCode(sc::kExitSaveFile);
    return sc::kExitSaveFile;
}

void SpawnPin(EditorDoc&& doc, dui::Rect selScreenPx) {
    if (!g_app) return;
    // 就地钉图：钉窗底图矩形 = 选区在屏幕上的物理像素矩形（钉窗自己按显示器
    // DPI 把蓝色边框加在选区外侧），窗口出现在框选区域原位置。
    auto pin = std::make_unique<PinnedWindow>(selScreenPx, std::move(doc));
    PinnedWindow* raw = pin.get();
    pin->onCloseRequest = [raw] {
        std::erase_if(g_pins, [raw](const std::unique_ptr<PinnedWindow>& p) { return p.get() == raw; });
        if (g_pins.empty() && (!g_main || !g_main->IsVisible())) g_app->Quit(sc::ExitCode());
    };
    g_pins.push_back(std::move(pin));
    g_app->AddWindow(*raw);
}

bool SpawnPinFromOptions(const PinOptions& opt) {
    if (!g_app || opt.mode == PinMode::None) return false;
    sc::Raster img;
    if (opt.mode == PinMode::Clipboard) {
        dui::Clipboard::Image ci;
        if (!dui::Clipboard::ReadImage(ci) || ci.width == 0 || ci.height == 0) return false;
        img.w = static_cast<int>(ci.width);
        img.h = static_cast<int>(ci.height);
        img.px->assign(ci.pixels.begin(), ci.pixels.end());
    } else if (opt.mode == PinMode::File) {
        dui::graphics::DecodedImage di;
        if (opt.file.empty() || !dui::graphics::DecodeImageFile(opt.file.c_str(), di) ||
            di.width == 0 || di.height == 0)
            return false;
        img.w = static_cast<int>(di.width);
        img.h = static_cast<int>(di.height);
        img.px->assign(di.pixels.begin(), di.pixels.end());
    } else {
        if (opt.w <= 0 || opt.h <= 0) return false;
        const dui::Rect vb = dui::Screen::VirtualBounds();
        sc::Raster shot = sc::Raster::CaptureScreen(vb);
        if (shot.empty()) return false;
        const int cx = opt.x - static_cast<int>(std::lround(vb.x));
        const int cy = opt.y - static_cast<int>(std::lround(vb.y));
        img = sc::Raster::Crop(shot, cx, cy, opt.w, opt.h);
    }
    if (img.empty()) return false;
    EditorDoc doc;
    doc.SetBase(std::move(img));
    // 钉图图像矩形 = (winX, winY, w, h)（屏幕物理像素）；蓝边/工具栏由 PinnedWindow 排布。
    const dui::Rect rect{ static_cast<float>(opt.winX), static_cast<float>(opt.winY),
                          static_cast<float>(doc.base.w), static_cast<float>(doc.base.h) };
    SpawnPin(std::move(doc), rect);
    return true;
}
}

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    // --path: 指定保存路径（目录或含文件名的完整路径；设置后保存直接写入不弹框）。
    if (const std::wstring path = ParseSavePath(); !path.empty()) sc::SetSavePath(path);
    const sc::CaptureOptions cap = ParseCaptureOptions();

    // --cap:area / --cap:fullscreen：无窗口直接截取、保存/复制后退出。
    if (cap.mode == sc::CapMode::Area || cap.mode == sc::CapMode::Fullscreen) {
        return RunHeadlessCapture(cap);
    }
    // --cap:custom：正常进入交互框选；框选完成后由 MainWindow::FinishSelection
    // 按 clipboard / --path 自动保存并退出。
    sc::SetCaptureOptions(cap);

    // --pin：仅钉图（不显示全屏框选遮罩），窗口关闭即退出。
    const PinOptions pinOpt = ParsePinOptions();
    if (pinOpt.mode != PinMode::None) {
        dui::App app;
        app.SetQuitOnLastWindowClosed(false);
        g_app = &app;
        if (!SpawnPinFromOptions(pinOpt)) return 1;
        const int code = app.Run();
        g_pins.clear();
        return code;
    }

    dui::App app;
    // 退出统一由 onExit / onCloseRequest 走 App::Quit(退出码)，禁止 DUI 在最后一个
    // 窗口销毁时直接 PostQuitMessage(0) 覆盖退出码。
    app.SetQuitOnLastWindowClosed(false);
    g_app = &app;

    g_main = std::make_unique<MainWindow>();

    g_main->onPin = [](EditorDoc&& d, dui::Rect selScreenPx) {
        SpawnPin(std::move(d), selScreenPx);
    };
    g_main->onExit = [] {
        // 截图阶段结束：没有钉窗就结束进程（带退出原因），有钉窗则让钉窗继续。
        if (g_pins.empty()) g_app->Quit(sc::ExitCode());
    };

    app.AddWindow(*g_main);

    int code = app.Run();
    g_pins.clear();
    g_main.reset();
    return code;
}
