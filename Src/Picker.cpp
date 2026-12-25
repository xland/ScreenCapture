#include "pch.h"
#include "Picker.h"

namespace {
constexpr dui::Color kBg = 0xC0000000;      // 黑 75%，整块取景框统一底色（含文本区）
constexpr dui::Color kBorder = 0xFF1677FF;  // 蓝框（与选区蓝一致）
constexpr dui::Color kWhite = 0xFFFFFFFF;
}

Picker::Picker() {
    // 放大镜像素缓冲一次性分配，后续 Update 只改写内容不重新分配。
    lensRaster_.w = kSrcW * kZoom;
    lensRaster_.h = kSrcH * kZoom;
    lensRaster_.px->resize(static_cast<size_t>(lensRaster_.w) * lensRaster_.h * 4);
    // 原项目整块取景框先填 0.56 黑底再画放大图；这里统一用 kBg（75% 黑）—— 主窗口是
    // 透明窗口，用显式 Canvas 画半透明层，避免只靠 Background 被合成成不透明。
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
        // 整块取景框（含文本区）统一铺 kBg 75% 黑：放大图是不透明像素盖在上面，
        // 文本区透出的是底图（不是原项目的 56% —— 本项目用 kBg）。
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
    const int lw = kSrcW * kZoom, lh = kSrcH * kZoom;
    const size_t rowBytes = static_cast<size_t>(lw) * 4;
    const int x0 = px - kSrcW / 2, y0 = py - kSrcH / 2;
    uint8_t* dst = lensRaster_.px->data();
    const uint8_t* src = base.px->data();

    // 放大：每个源行只处理一次 —— 横向把每个源像素重复 kZoom 次，再把整行复制
    // kZoom 遍。原实现按目标像素逐点循环（250×150 = 37500 次，每源像素读 5 遍）。
    for (int sy = 0; sy < kSrcH; ++sy) {
        const int srcY = y0 + sy;
        const bool rowValid = srcY >= 0 && srcY < base.h;
        uint8_t* rowDst = dst + static_cast<size_t>(sy * kZoom) * rowBytes;
        for (int sx = 0; sx < kSrcW; ++sx) {
            const int srcX = x0 + sx;
            const bool valid = rowValid && srcX >= 0 && srcX < base.w;
            uint8_t b = 0, g = 0, r = 0, a = 0;
            if (valid) {
                const uint8_t* p = src + (static_cast<size_t>(srcY) * base.w + srcX) * 4;
                b = p[0]; g = p[1]; r = p[2]; a = 255;
            }
            uint8_t* d = rowDst + static_cast<size_t>(sx * kZoom) * 4;
            for (int k = 0; k < kZoom; ++k) {
                d[k * 4 + 0] = b;
                d[k * 4 + 1] = g;
                d[k * 4 + 2] = r;
                d[k * 4 + 3] = a;
            }
        }
        for (int k = 1; k < kZoom; ++k)
            std::memcpy(rowDst + static_cast<size_t>(k) * rowBytes, rowDst, rowBytes);
    }

    // 十字着色：只对横向带与纵向带的像素混合（原实现每个像素都判两段条件，
    // 90% 的像素在做无用分支）。中心留 2*half 空隙，不额外着色中心像素块。
    const int cx = lw / 2, cy = lh / 2;
    const int half = std::min(static_cast<int>(std::ceil(kCrossHalf * scale)),
                              std::min(cx, cy));
    const auto tint = [](uint8_t* p) {
        constexpr int a = 128;   // 0.5 alpha
        const int rr = (p[2] * (255 - a) + 26 * a) / 255;
        const int gg = (p[1] * (255 - a) + 128 * a) / 255;
        const int bb = (p[0] * (255 - a) + 255 * a) / 255;
        p[0] = static_cast<uint8_t>(bb);
        p[1] = static_cast<uint8_t>(gg);
        p[2] = static_cast<uint8_t>(rr);
        p[3] = 255;
    };
    // 横向段：y ∈ [cy-half, cy+half)，x 在中心列两侧。
    for (int y = cy - half; y < cy + half; ++y) {
        uint8_t* row = dst + static_cast<size_t>(y) * rowBytes;
        for (int x = 0; x < cx - half; ++x) tint(row + x * 4);
        for (int x = cx + half; x < lw; ++x) tint(row + x * 4);
    }
    // 纵向段：x ∈ [cx-half, cx+half)，y 在中心行两侧。
    for (int y = 0; y < lh; ++y) {
        if (y >= cy - half && y < cy + half) continue;
        uint8_t* row = dst + static_cast<size_t>(y) * rowBytes;
        for (int x = cx - half; x < cx + half; ++x) tint(row + x * 4);
    }

    if (lens_) {
        // 同尺寸时 SetPixelsShared 只换像素指针并置 dirty，不再 Clear（避免每帧
        // 新建/销毁一张 GPU 纹理）。
        lens_->Set(lensRaster_);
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
    // 四行文本：内容没变就跳过 SetText（鼠标在同一像素内抖动 / 方向键微调时
    // HEX/RGB/CMYK 三行完全不变）。
    wchar_t buf[96];
    const auto setLine = [this](int i, const wchar_t* s) {
        if (lastTexts_[i] == s) return;
        lastTexts_[i] = s;
        texts_[i]->SetText(s);
    };
    swprintf_s(buf, L"HEX (Ctrl+H) : #%02X%02X%02X", r, g, b);   setLine(0, buf);
    swprintf_s(buf, L"RGB (Ctrl+R) : %d,%d,%d", r, g, b);        setLine(1, buf);
    swprintf_s(buf, L"CMYK (Ctrl+K) : %d,%d,%d,%d", c, m, y,
               static_cast<int>(std::lround(k * 100)));          setLine(2, buf);
    POINT cur{};
    ::GetCursorPos(&cur);
    swprintf_s(buf, L"POS (Ctrl+P) : X:%ld Y:%ld", cur.x, cur.y); setLine(3, buf);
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
