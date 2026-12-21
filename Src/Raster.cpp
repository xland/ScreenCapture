#include "pch.h"
#include "Raster.h"

namespace sc {

Raster Raster::CaptureScreen(const dui::Rect& boundsPx) {
    Raster r;
    const int x = static_cast<int>(std::lround(boundsPx.x));
    const int y = static_cast<int>(std::lround(boundsPx.y));
    r.w = static_cast<int>(std::lround(boundsPx.w));
    r.h = static_cast<int>(std::lround(boundsPx.h));
    if (r.w <= 0 || r.h <= 0) return r;
    r.px.resize(static_cast<size_t>(r.w) * r.h * 4);

    HDC screen = ::GetDC(nullptr);
    HDC mem = ::CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = r.w;
    bi.bmiHeader.biHeight = -r.h;  // 顶向下
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hbm = ::CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (hbm && bits) {
        HGDIOBJ old = ::SelectObject(mem, hbm);
        ::BitBlt(mem, 0, 0, r.w, r.h, screen, x, y, SRCCOPY | CAPTUREBLT);
        std::memcpy(r.px.data(), bits, r.px.size());
        // GDI 抓屏得到的 32bpp DIB alpha 字节为 0；DUI 图像着色器按纹理 alpha
        // 合成（t.a * color.a），不补 255 会被当作全透明 → 整屏只剩黑底。
        for (size_t i = 3; i < r.px.size(); i += 4) r.px[i] = 255;
        ::SelectObject(mem, old);
    }
    if (hbm) ::DeleteObject(hbm);
    ::DeleteDC(mem);
    ::ReleaseDC(nullptr, screen);
    return r;
}

Raster Raster::Crop(const Raster& src, int x, int y, int w, int h) {
    Raster out;
    if (src.empty()) return out;
    x = std::clamp(x, 0, src.w);
    y = std::clamp(y, 0, src.h);
    w = std::clamp(w, 0, src.w - x);
    h = std::clamp(h, 0, src.h - y);
    if (w <= 0 || h <= 0) return out;
    out.w = w;
    out.h = h;
    out.px.resize(static_cast<size_t>(w) * h * 4);
    for (int row = 0; row < h; ++row) {
        const uint8_t* s = src.px.data() + (static_cast<size_t>(y + row) * src.w + x) * 4;
        uint8_t* d = out.px.data() + static_cast<size_t>(row) * w * 4;
        std::memcpy(d, s, static_cast<size_t>(w) * 4);
    }
    return out;
}

void Raster::Assign(const Raster& src) {
    w = src.w;
    h = src.h;
    px = src.px;
}

uint32_t Raster::GetPixel(int x, int y) const noexcept {
    if (x < 0 || y < 0 || x >= w || y >= h) return 0;
    const uint8_t* p = px.data() + (static_cast<size_t>(y) * w + x) * 4;
    return (uint32_t(p[2]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[0]);
}

std::tuple<int, int, int> Raster::GetRGB(int x, int y) const noexcept {
    if (x < 0 || y < 0 || x >= w || y >= h) return {0, 0, 0};
    const uint8_t* p = px.data() + (static_cast<size_t>(y) * w + x) * 4;
    return {p[2], p[1], p[0]};
}

bool Raster::Save(const wchar_t* path, ImageFormat fmt) const {
    if (empty() || path == nullptr || !*path) return false;
    dui::graphics::DecodedImage img;
    img.width = static_cast<uint32_t>(w);
    img.height = static_cast<uint32_t>(h);
    img.pixels = px;
    auto ef = dui::graphics::ImageEncodeFormat::Png;
    if (fmt == ImageFormat::Jpeg) ef = dui::graphics::ImageEncodeFormat::Jpeg;
    else if (fmt == ImageFormat::Bmp) ef = dui::graphics::ImageEncodeFormat::Bmp;
    dui::graphics::ImageEncodeOptions opts;
    opts.jpegQuality = 0.92f;  // 沿用原导出质量
    return dui::graphics::SaveImageFile(path, img, ef, opts);
}

bool Raster::CopyToClipboard() const {
    if (empty()) return false;
    dui::Clipboard::Image img;
    img.width = static_cast<uint32_t>(w);
    img.height = static_cast<uint32_t>(h);
    img.pixels = px;
    return dui::Clipboard::WriteImage(img);
}

}  // namespace sc
