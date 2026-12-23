// Raster — BGRA8 内存位图：抓屏、裁剪、导出。
// 阶段 2 之后本文件**只剩位图容器与编解码**：形状绘制全部走 GPU
// （编辑期画到窗口、导出期画到离屏 RT 再读回），不再有 CPU 光栅化副本。
// 统一的像素缓冲（顶向下、行紧促 width*4）贯穿截图/标记/保存/复制/钉图，
// 保证"看到的就是存下来的"。
#pragma once

#include "pch.h"

namespace sc {

enum class ImageFormat { Png, Jpeg, Bmp };

struct Raster {
    int w = 0;
    int h = 0;
    // BGRA8, top-down, stride = w*4。共享持有：整屏底图（33MB 级）不再因
    // 拷贝/交给 dui::Image 纹理而多存一份，Raster 与纹理共用同一份缓冲。
    std::shared_ptr<std::vector<uint8_t>> px = std::make_shared<std::vector<uint8_t>>();

    uint8_t* data() noexcept { return px ? px->data() : nullptr; }
    const uint8_t* data() const noexcept { return px ? px->data() : nullptr; }
    size_t bytes() const noexcept { return px ? px->size() : 0; }
    std::vector<uint8_t>& Pixels() noexcept { return *px; }
    const std::vector<uint8_t>& Pixels() const noexcept { return *px; }

    bool empty() const noexcept { return w <= 0 || h <= 0 || !px || px->empty(); }

    // 从屏幕按给定虚拟桌面物理矩形抓取（含负坐标的多屏并集）。
    static Raster CaptureScreen(const dui::Rect& boundsPx);

    // 从 (src, srcRect) 裁剪出子图。
    static Raster Crop(const Raster& src, int x, int y, int w, int h);

    // 复制底图：把 src 灌进 *this（尺寸取 src）。像素缓冲共享（浅拷贝），
    // 不再复制整块位图。
    void Assign(const Raster& src);

    // 取像素（越界返回透明黑）。坐标为客户区物理像素（相对本图左上角）。
    uint32_t GetPixel(int x, int y) const noexcept;  // 0xAABBGGRR 语义同 dui::Color
    std::tuple<int, int, int> GetRGB(int x, int y) const noexcept;

    // 导出文件 / 剪贴板。
    bool Save(const wchar_t* path, ImageFormat fmt) const;
    bool CopyToClipboard() const;
};

// 默认文件名：YYMMDDHHmmSS毫秒.png（如 261223143005123.png，保存对话框预填用）。
std::wstring TimestampFileName();

// --path 命令行选项：指定保存图像的目标路径（目录或含文件名的完整路径）。
// 设置后保存不再弹对话框，直接写入：
//   目录       → 自动生成 TimestampFileName() 作为文件名；
//   含文件名的路径 → 按该文件名保存（已存在则覆盖）。
void SetSavePath(const std::wstring& path);
bool HasSavePath();
// 按 --path 解析出本次保存的实际路径与格式，并按需创建缺失目录；
// 未设置 --path 时返回空串（fmt 保持 Png）。
std::wstring ResolveSavePath(ImageFormat& fmt);

// --cap 命令行选项：截取模式与参数。
//   area,x,y,w,h[,clipboard] — 截取虚拟桌面上的 (x,y,w,h) 区域（屏幕物理像素）
//   fullscreen[,clipboard]   — 截取整个屏幕（虚拟桌面）
//   custom[,clipboard]       — 用户拖拽框选后保存
// clipboard 缺省 = 保存到文件（目录/文件名由 --path 指定；未指定时弹保存对话框）。
enum class CapMode { None, Area, Fullscreen, Custom };
struct CaptureOptions {
    CapMode mode = CapMode::None;
    int x = 0, y = 0, w = 0, h = 0;   // area 模式：区域（屏幕物理像素）
    bool clipboard = false;           // true = 保存到剪贴板，false = 保存到文件
};
void SetCaptureOptions(const CaptureOptions& opt);
const CaptureOptions& GetCaptureOptions();

// 路径规范化：'/' → '\'，折叠重复分隔符（保留 UNC 前缀 "\\"）。
std::wstring NormalizePath(const std::wstring& in);

// 进程退出码：
//   0 未定义 / 1 点击关闭按钮 / 2 鼠标右键 / 3 ESC / 4 复制RGB / 5 复制HEX /
//   6 复制CMYK / 7 复制鼠标位置 / 8 保存到文件 / 9 保存到剪贴板
enum ExitCode : int {
    kExitUndefined = 0,
    kExitCloseButton = 1,
    kExitRightClick = 2,
    kExitEscape = 3,
    kExitCopyRgb = 4,
    kExitCopyHex = 5,
    kExitCopyCmyk = 6,
    kExitCopyMousePos = 7,
    kExitSaveFile = 8,
    kExitCopyClipboard = 9,
};
void SetExitCode(int code);
int ExitCode();

}  // namespace sc
