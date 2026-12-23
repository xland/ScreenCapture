#include "pch.h"
#include "Picker.h"

namespace {
constexpr dui::Color kBg = 0xC0000000;      // 黑 75%，整块取景框统一底色（含文本区）
constexpr dui::Color kBorder = 0xFF1677FF;  // 蓝框（与选区蓝一致）
constexpr dui::Color kWhite = 0xFFFFFFFF;
}

Picker::Picker() {
    // 原项目整块取景框先填 0.56 黑底再画放大图；主窗口是透明窗口，用显式
    // Canvas 画半透明层，避免只靠 Background 被合成成不透明。
    bg_ = AddChild<dui::Canvas>(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f).Top(0.f).ZIndex(0));
    lens_ = AddChild<BitmapImage>(dui::Style().ZIndex(1));
    for (auto& t : texts_) {
        t = AddChild<dui::Text>(dui::Style()
            .FontSize(kFont).Color(kWhite).LineHeight(1.f).ZIndex(2));
        t->SetText(L"");
    }
    // 边框放最上层，放大图不会盖住上/左/右三段。
    border_ = AddChild<dui::Canvas>(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f).Top(0.f).ZIndex(3));
    Set(dui::Prop::Visible, false);
}

dui::Vec2 Picker::DipSize(float scale) {
    // 放大图恒为 250×150 物理像素；四行文本区高 84 物理像素（含行间距）。
    return { kLensPxW / scale, kLensPxH / scale + kTextExtra };
}

void Picker::Relayout(float scale) {
    if (laidScale_ == scale) return;   // 尺寸全是 scale 的除法，缩放没变就不用重排
    laidScale_ = scale;
    const auto sz = DipSize(scale);
    const float lensW = kLensPxW / scale, lensH = kLensPxH / scale;
    if (bg_) {
        bg_->Clear();
        bg_->SetStyle(dui::Style()
            .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
            .Width(sz.x).Height(sz.y).ZIndex(0));
        bg_->AddRect({ 0.f, 0.f, sz.x, sz.y }, kBg);
        // 原项目整块取景框用同一支 56% 黑画刷填充（WinCap.cpp:200），文本区
        // 并不是不透明黑 —— 放大图是不透明像素盖在上面，文本区透出的是底图。
    }
    if (border_) {
        border_->Clear();
        border_->SetStyle(dui::Style()
            .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
            .Width(sz.x).Height(sz.y).ZIndex(3));
        border_->AddRectOutline({ 0.5f, 0.5f, sz.x - 1.f, sz.y - 1.f }, kBorder, 1.f);
    }
    if (lens_) {
        lens_->SetStyle(dui::Style()
            .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
            .Width(lensW).Height(lensH).ZIndex(1));
    }
    for (int i = 0; i < 4; ++i) {
        // 原项目逐行画：y = pixImgH + padding*(i+1) + fontSize*i；行距放大到
        // fontSize + kGap，文本区间隙更松，下半部分整体高度相应加高。
        const float y = lensH + kPad + static_cast<float>(i) * (kFont + kGap);
        texts_[i]->SetStyle(dui::Style()
            .Position(dui::Position::Absolute).Left(kPad).Top(y)
            .Width(lensW - kPad * 2.f).Height(kFont * 1.2f)
            .FontSize(kFont).Color(kWhite).LineHeight(1.f).ZIndex(2));
    }
}

void Picker::Update(const sc::Raster& base, int px, int py, float scale) {
    if (base.empty()) return;
    Relayout(scale);
    sc::Raster lens;
    lens.w = kSrcW * kZoom;
    lens.h = kSrcH * kZoom;
    lens.px->resize(static_cast<size_t>(lens.w) * lens.h * 4);
    const int x0 = px - kSrcW / 2, y0 = py - kSrcH / 2;
    const int half = static_cast<int>(std::ceil(kCrossHalf * scale));
    const int cx = lens.w / 2, cy = lens.h / 2;
    for (int y = 0; y < lens.h; ++y) {
        for (int x = 0; x < lens.w; ++x) {
            const int sx = x0 + x / kZoom, sy = y0 + y / kZoom;
            const bool valid = sx >= 0 && sy >= 0 && sx < base.w && sy < base.h;
            int rr = 0, gg = 0, bb = 0;
            if (valid) {
                // GetPixel 打包的是 0xRRGGBB，直接拆字节会把红蓝弄反；用 GetRGB 更明确。
                auto [pr, pg, pb] = base.GetRGB(sx, sy);
                rr = pr; gg = pg; bb = pb;
            }
            uint8_t* d = lens.px->data() + (static_cast<size_t>(y) * lens.w + x) * 4;
            d[0] = static_cast<uint8_t>(bb); d[1] = static_cast<uint8_t>(gg);
            d[2] = static_cast<uint8_t>(rr); d[3] = valid ? 255 : 0;

            // 原项目四段十字：中心留 2*half 空隙，不额外着色中心像素块。
            const bool hSeg = (y >= cy - half && y < cy + half) &&
                              (x < cx - half || x >= cx + half);
            const bool vSeg = (x >= cx - half && x < cx + half) &&
                              (y < cy - half || y >= cy + half);
            if (hSeg || vSeg) {
                constexpr int a = 128;   // 0.5 alpha
                rr = (rr * (255 - a) + 26 * a) / 255;
                gg = (gg * (255 - a) + 128 * a) / 255;
                bb = (bb * (255 - a) + 255 * a) / 255;
                d[0] = static_cast<uint8_t>(bb); d[1] = static_cast<uint8_t>(gg);
                d[2] = static_cast<uint8_t>(rr); d[3] = 255;
            }
        }
    }
    if (lens_) {
        // Image::SetPixels 同尺寸时只改共享 ImageTexture 的像素；这里 Clear+Set
        // 强制重新注册纹理并标脏，否则鼠标移动时取景内容可能停在首帧。
        lens_->Clear();
        lens_->Set(lens);
    }

    auto [r, g, b] = base.GetRGB(px, py);
    const double rr = r / 255.0, gg = g / 255.0, bb = b / 255.0;
    const double k = 1.0 - std::max({ rr, gg, bb });
    int c = 0, m = 0, y = 0;
    if (k < 1.0) {
        c = static_cast<int>(std::lround((1 - rr - k) / (1 - k) * 100));
        m = static_cast<int>(std::lround((1 - gg - k) / (1 - k) * 100));
        y = static_cast<int>(std::lround((1 - bb - k) / (1 - k) * 100));
    }
    wchar_t buf[96];
    swprintf_s(buf, L"HEX (Ctrl+H) : #%02X%02X%02X", r, g, b);   texts_[0]->SetText(buf);
    swprintf_s(buf, L"RGB (Ctrl+R) : %d,%d,%d", r, g, b);        texts_[1]->SetText(buf);
    swprintf_s(buf, L"CMYK (Ctrl+K) : %d,%d,%d,%d", c, m, y,
               static_cast<int>(std::lround(k * 100)));           texts_[2]->SetText(buf);
    POINT cur{};
    ::GetCursorPos(&cur);
    swprintf_s(buf, L"POS (Ctrl+P) : X:%ld Y:%ld", cur.x, cur.y);   texts_[3]->SetText(buf);
    InvalidatePaint();
}

void Picker::Follow(int cx, int cy, const dui::Rect& desktopPx, float scale) {
    Relayout(scale);
    const auto sz = DipSize(scale);
    const float w = sz.x * scale, h = sz.y * scale;   // 物理像素
    const float span = 10.f * scale, pad = 1.f * scale;
    float x = float(cx) + span + pad;
    if (x + w > desktopPx.Right()) x = float(cx) - span - w + pad;
    float y = float(cy) + span + pad;
    if (y + h > desktopPx.Bottom()) y = float(cy) - span - h + pad;
    // 屏幕物理像素 → 客户区 DIP（窗口原点与虚拟桌面原点对齐，见 MainWindow 坐标口径）。
    // 显隐走 Set（本地覆盖通道）：DUI 解析顺序是"本地覆盖 > Style"，构造时用
    // Set(Visible,false) 隐藏的话，SetStyle(.Visible(true)) 是压不过它的。
    SetStyle(dui::Style()
        .Position(dui::Position::Absolute).Left(x / scale).Top(y / scale)
        .Width(sz.x).Height(sz.y).ZIndex(4));
    Set(dui::Prop::Visible, true);
    shown_ = true;
    InvalidatePaint();
}
