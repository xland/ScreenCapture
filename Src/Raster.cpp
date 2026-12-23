#include "pch.h"
#include "Raster.h"

#include <cwctype>

namespace sc {

Raster Raster::CaptureScreen(const dui::Rect& boundsPx) {
    Raster r;
    const int x = static_cast<int>(std::lround(boundsPx.x));
    const int y = static_cast<int>(std::lround(boundsPx.y));
    r.w = static_cast<int>(std::lround(boundsPx.w));
    r.h = static_cast<int>(std::lround(boundsPx.h));
    if (r.w <= 0 || r.h <= 0) return r;
    r.px->resize(static_cast<size_t>(r.w) * r.h * 4);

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
        std::memcpy(r.px->data(), bits, r.px->size());
        // GDI 抓屏得到的 32bpp DIB alpha 字节为 0；DUI 图像着色器按纹理 alpha
        // 合成（t.a * color.a），不补 255 会被当作全透明 → 整屏只剩黑底。
        for (size_t i = 3; i < r.px->size(); i += 4) (*r.px)[i] = 255;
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
    out.px->resize(static_cast<size_t>(w) * h * 4);
    for (int row = 0; row < h; ++row) {
        const uint8_t* s = src.px->data() + (static_cast<size_t>(y + row) * src.w + x) * 4;
        uint8_t* d = out.px->data() + static_cast<size_t>(row) * w * 4;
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
    const uint8_t* p = px->data() + (static_cast<size_t>(y) * w + x) * 4;
    return (uint32_t(p[2]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[0]);
}

std::tuple<int, int, int> Raster::GetRGB(int x, int y) const noexcept {
    if (x < 0 || y < 0 || x >= w || y >= h) return {0, 0, 0};
    const uint8_t* p = px->data() + (static_cast<size_t>(y) * w + x) * 4;
    return {p[2], p[1], p[0]};
}

bool Raster::Save(const wchar_t* path, ImageFormat fmt) const {
    if (empty() || path == nullptr || !*path) return false;
    dui::graphics::DecodedImage img;
    img.width = static_cast<uint32_t>(w);
    img.height = static_cast<uint32_t>(h);
    img.pixels = *px;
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
    img.pixels = *px;
    return dui::Clipboard::WriteImage(img);
}

namespace {
// --path 传入的路径（已规范化）。
std::wstring g_savePath;
// --cap 传入的截取选项。
CaptureOptions g_captureOptions;
// 退出原因对应的退出码（0 = 未定义）。
int g_exitCode = kExitUndefined;

bool IsSeparator(wchar_t ch) { return ch == L'\\' || ch == L'/'; }
}  // namespace

// 规范化路径：'/' → '\'，折叠重复分隔符（保留 UNC 前缀 "\\"）。
std::wstring NormalizePath(const std::wstring& in) {
    std::wstring out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        wchar_t ch = in[i];
        if (ch == L'/') ch = L'\\';
        if (ch == L'\\' && !out.empty() && out.back() == L'\\') {
            const bool leadingUnc = (out.size() == 1 && i == 1);
            if (!leadingUnc) continue;
        }
        out.push_back(ch);
    }
    return out;
}

namespace {

// 逐级创建目录（已存在或无法创建时忽略，最终由保存结果体现）。
void CreateDirectoryTree(const std::wstring& dir) {
    if (dir.empty()) return;
    for (size_t i = 0; i <= dir.size(); ++i) {
        if (i != dir.size() && !IsSeparator(dir[i])) continue;
        std::wstring prefix = dir.substr(0, i);
        if (prefix.empty()) continue;
        if (prefix.back() == L':') continue;                        // 盘符 "D:" 不是目录
        if (prefix.size() == 1 && IsSeparator(prefix[0])) continue; // 根 "\"
        ::CreateDirectoryW(prefix.c_str(), nullptr);
    }
}

// 目录（不存在则创建）：最后一段无扩展名时按目录处理。
bool EnsureDirectory(const std::wstring& dir, std::wstring& out) {
    if (dir.empty()) return false;
    CreateDirectoryTree(dir);
    out = dir;
    if (!IsSeparator(out.back())) out.push_back(L'\\');
    return true;
}
}  // namespace

std::wstring TimestampFileName() {
    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    wchar_t buf[32]{};
    swprintf_s(buf, L"%02u%02u%02u%02u%02u%02u%03u.png",
               st.wYear % 100, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
               st.wMilliseconds);
    return buf;
}

void SetSavePath(const std::wstring& path) {
    g_savePath = NormalizePath(path);
}

bool HasSavePath() {
    return !g_savePath.empty();
}

std::wstring ResolveSavePath(ImageFormat& fmt) {
    fmt = ImageFormat::Png;
    if (g_savePath.empty()) return {};
    const std::wstring& base = g_savePath;
    const DWORD attr = ::GetFileAttributesW(base.c_str());
    const bool exists = attr != INVALID_FILE_ATTRIBUTES;
    bool isDir = exists && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (!isDir && IsSeparator(base.back())) isDir = true;
    if (!isDir && !exists) {
        // 最后一段没有扩展名 → 视为目录
        const size_t sep = base.find_last_of(L"\\/");
        const std::wstring name = sep == std::wstring::npos ? base : base.substr(sep + 1);
        if (name.find(L'.') == std::wstring::npos) isDir = true;
    }
    if (isDir) {
        std::wstring dir;
        if (!EnsureDirectory(base, dir)) return {};
        return dir + TimestampFileName();
    }
    // 文件路径：扩展名决定编码格式（未知扩展名按 PNG）；父目录缺失则创建
    const size_t sep = base.find_last_of(L"\\/");
    if (sep != std::wstring::npos && sep > 0) {
        std::wstring parent;
        EnsureDirectory(base.substr(0, sep), parent);
    }
    const size_t dot = base.find_last_of(L'.');
    if (dot != std::wstring::npos && (sep == std::wstring::npos || dot > sep)) {
        std::wstring ext = base.substr(dot);
        for (wchar_t& ch : ext) ch = static_cast<wchar_t>(::towlower(ch));
        if (ext == L".jpg" || ext == L".jpeg") fmt = ImageFormat::Jpeg;
        else if (ext == L".bmp") fmt = ImageFormat::Bmp;
    }
    return base;
}

void SetCaptureOptions(const CaptureOptions& opt) {
    g_captureOptions = opt;
}

const CaptureOptions& GetCaptureOptions() {
    return g_captureOptions;
}

void SetExitCode(int code) {
    g_exitCode = code;
}

int ExitCode() {
    return g_exitCode;
}

}  // namespace sc
