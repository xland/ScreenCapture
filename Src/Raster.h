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
    std::vector<uint8_t> px;  // BGRA8, top-down, stride = w*4

    bool empty() const noexcept { return w <= 0 || h <= 0 || px.empty(); }

    // 从屏幕按给定虚拟桌面物理矩形抓取（含负坐标的多屏并集）。
    static Raster CaptureScreen(const dui::Rect& boundsPx);

    // 从 (src, srcRect) 裁剪出子图。
    static Raster Crop(const Raster& src, int x, int y, int w, int h);

    // 复制底图：把 src 的像素灌进 *this（尺寸取 src）。
    void Assign(const Raster& src);

    // 取像素（越界返回透明黑）。坐标为客户区物理像素（相对本图左上角）。
    uint32_t GetPixel(int x, int y) const noexcept;  // 0xAABBGGRR 语义同 dui::Color
    std::tuple<int, int, int> GetRGB(int x, int y) const noexcept;

    // 导出文件 / 剪贴板。
    bool Save(const wchar_t* path, ImageFormat fmt) const;
    bool CopyToClipboard() const;
};

}  // namespace sc
