#include "pch.h"
#include "Overlay.h"

namespace {
constexpr dui::Color kMaskBg = 0x75000000;     // 标签背景：黑 46%（Style 直用，不再乘 alpha）
constexpr dui::Color kMaskPaint = 0xFF000000;  // 遮罩：不透明黑 + opacity 0.46f
constexpr dui::Color kBlue = 0xFF1677FF;
constexpr float kMaskOpacity = 0.46f;
constexpr float kLabelFont = 10.f;           // DIP，原项目 10*dpi 物理像素
constexpr float kLabelPad = 3.f;             // DIP，原项目 3*dpi 物理像素
constexpr float kLabelH = 20.f;              // 标签盒高（字号 + 上下留白）

// 信息框盒：绝对定位面板，flex 两轴居中盒内文本。
// 垂直居中用框架的 flex 路径（Layout.cpp 交叉轴居中自带墨迹补偿），不手调 padding ——
// 行盒是 DWrite 自然行高（基线在 ascent 处），行盒居中 ≠ 视觉居中，手算必偏。
dui::Style LabelBoxStyle(float x, float y, float w, bool shown) {
    return dui::Style()
        .Position(dui::Position::Absolute).Left(x).Top(y)
        .Width(w).Height(kLabelH).FlexShrink(0.f).ZIndex(1)
        .JustifyContent(dui::Justify::Center).AlignItems(dui::Align::Center)
        .Background(kMaskBg).CornerRadius(3.f)
        .Visible(shown);
}

dui::Style LabelTextStyle() {
    return dui::Style()
        .FlexShrink(0.f)
        .FontSize(kLabelFont).Color(0xFFFFFFFF).LineHeight(1.f);
}
}

std::array<dui::Vec2, 8> HandlePoints(const dui::Rect& r) {
    const float lx = r.x, rx = r.Right(), ty = r.y, by = r.Bottom();
    const float mx = r.x + r.w / 2.f, my = r.y + r.h / 2.f;
    return {
        dui::Vec2{lx, my}, dui::Vec2{mx, ty}, dui::Vec2{rx, my}, dui::Vec2{mx, by},
        dui::Vec2{lx, ty}, dui::Vec2{rx, ty}, dui::Vec2{rx, by}, dui::Vec2{lx, by},
    };
}

dui::Cursor HandleCursor(int handle) {
    switch (handle) {
    case 0: case 2: return dui::Cursor::SizeWE;
    case 1: case 3: return dui::Cursor::SizeNS;
    case 4: case 6: return dui::Cursor::SizeNWSE;
    case 5: case 7: return dui::Cursor::SizeNESW;
    default: return dui::Cursor::Arrow;
    }
}

dui::Rect ResizeRectByHandle(const dui::Rect& from, int handle, float dx, float dy,
                             float minSize) {
    dui::Rect r = from;
    switch (handle) {
    case 0: r.x += dx; r.w -= dx; break;
    case 1: r.y += dy; r.h -= dy; break;
    case 2: r.w += dx; break;
    case 3: r.h += dy; break;
    case 4: r.x += dx; r.y += dy; r.w -= dx; r.h -= dy; break;
    case 5: r.w += dx; r.y += dy; r.h -= dy; break;
    case 6: r.w += dx; r.h += dy; break;
    case 7: r.x += dx; r.w -= dx; r.h += dy; break;
    default: break;
    }
    r.w = std::max(minSize, r.w);
    r.h = std::max(minSize, r.h);
    return r;
}

Overlay::Overlay() {
    label_ = AddChild<dui::Panel>(LabelBoxStyle(0.f, 0.f, 1.f, false));
    labelText_ = label_->AddChild<dui::Text>(LabelTextStyle());
    labelText_->SetText(L"");
}

void Overlay::UpdateLabel(float scale) {
    if (!label_) return;
    if (!showLabel || selDip.w <= 0.f || selDip.h <= 0.f) {
        if (!labelHidden_) {
            label_->SetStyle(LabelBoxStyle(0.f, 0.f, 1.f, false));
            labelHidden_ = true;
            labelGeomValid_ = false;
        }
        return;
    }
    const int x = static_cast<int>(std::lround(selDip.x * scale));
    const int y = static_cast<int>(std::lround(selDip.y * scale));
    const int r = static_cast<int>(std::lround(selDip.Right() * scale));
    const int b = static_cast<int>(std::lround(selDip.Bottom() * scale));
    const int w = r - x, h = b - y;
    wchar_t buf[128];
    swprintf_s(buf, L"X:%d Y:%d R:%d B:%d W:%d H:%d", x, y, r, b, w, h);
    if (labelTextCache_ != buf) {
        labelTextCache_ = buf;
        labelText_->SetText(buf);
    }

    // 宽度不再每帧测量：文本形如 "X:%d Y:%d ..."，宽度只取决于各数字的位数与符号。
    // 把每个数字换成等位数的 '9' 拼出"预算串"（等宽数字下与真实文本等宽、否则为
    // 上界），预算串与缩放没变就复用上次量得的宽度 —— 拖动时数字每帧都在变，但
    // 位数很少变，绝大多数事件不再触发 DWrite 排版。
    const float sc = scale > 0.f ? scale : 1.f;
    std::wstring budget;
    auto appendNum = [&budget](int v) {
        if (v < 0) { budget.push_back(L'-'); v = -v; }
        int digits = 1;
        for (int t = v; t >= 10; t /= 10) ++digits;
        budget.append(static_cast<size_t>(digits), L'9');
    };
    budget = L"X:"; appendNum(x);
    budget += L" Y:"; appendNum(y);
    budget += L" R:"; appendNum(r);
    budget += L" B:"; appendNum(b);
    budget += L" W:"; appendNum(w);
    budget += L" H:"; appendNum(h);
    if (!labelBudgetValid_ || labelBudgetScale_ != sc || budget != labelBudget_) {
        // 宽度用框架测量（MeasureTextRun 与排版走同一个 DWrite 引擎，LineHeight(1.f)
        // 同口径），不再按字符数估算。注意 MeasureTextRun 的字号参数是**物理像素**
        // （内部按 fontSizePx/scale 转回 DIP 排版），与 dui::Text 的 FontSize(DIP)
        // 对齐必须乘 scale —— 不乘的话缩放 ≠ 100% 时量出来的宽度偏小，
        // 信息框装不下文字就换行。
        labelTextWDip_ =
            dui::graphics::MeasureTextRun(budget.c_str(), kLabelFont * sc, sc).x / sc;
        labelBudget_ = std::move(budget);
        labelBudgetScale_ = sc;
        labelBudgetValid_ = true;
    }
    const float labelW = labelTextWDip_ + kLabelPad * 2.f;
    float lx = selDip.x;
    float ly = selDip.y - kLabelPad - kLabelH - kLabelPad;  // 紧贴选区上方
    if (ly < 0.f) {  // 顶出窗口上边时折回选区内部（原项目 makeLayout 同款）
        lx = selDip.x + kLabelPad;
        ly = selDip.y + kLabelPad;
    }
    if (labelHidden_ || !labelGeomValid_ || labelGeom_.x != lx || labelGeom_.y != ly ||
        labelGeomW_ != labelW) {
        label_->SetStyle(LabelBoxStyle(lx, ly, labelW, true));
        labelGeom_ = dui::Vec2{ lx, ly };
        labelGeomW_ = labelW;
        labelGeomValid_ = true;
        labelHidden_ = false;
    }
}

void Overlay::OnPaint(dui::graphics::Painter& p, const dui::StyleContext& ctx, float scale) {
    (void)ctx;
    if (selDip.w <= 0 || selDip.h <= 0) return;

    if (drawMask) {
        // 四块半透明黑遮罩：选区内部保持挖空（原项目 CutMask::paint 的四块 FillRectangle）。
        const dui::Rect b = Bounds();
        const float winR = b.Right(), winB = b.Bottom();
        auto maskRect = [&](dui::Rect r) {
            p.FillRoundedRect(r, 0.f, kMaskPaint, kMaskOpacity, scale);
        };
        maskRect({ b.x, b.y, b.w, std::max(0.f, selDip.y - b.y) });                     // 上
        maskRect({ b.x, selDip.Bottom(), b.w, std::max(0.f, winB - selDip.Bottom()) }); // 下
        maskRect({ b.x, selDip.y, std::max(0.f, selDip.x - b.x), selDip.h });           // 左
        maskRect({ selDip.Right(), selDip.y, std::max(0.f, winR - selDip.Right()), selDip.h }); // 右

        // 蓝框：原项目 strokeWidth = 2*dpi（物理），换算成 DIP 宽度即 2 DIP。
        p.StrokeRoundRect(selDip, 0.f, 2.f, kBlue, scale);
    }

    // 尺寸信息框不在 OnPaint 画：label_ 是绝对定位的 DUI Panel（背景/圆角走
    // 通用 DrawBackground），文本居中由其 flex 布局完成。以下只画形状的
    // 专属夹点方块（与信息框无关）。
    if (!showHandles || handles.empty()) return;
    // 形状专属夹点：箭头/直线 = 起终点、序号 = 圆心等（对齐目标项目）。
    for (const auto& pt : handles) {
        dui::Rect box{ pt.x - 3.f, pt.y - 3.f, 6.f, 6.f };
        p.StrokeRoundRect(box, 0.f, 1.f, 0xFF000000, scale);
    }
}

int Overlay::HitHandle(dui::Vec2 pt, float tol) const {
    // 不显示把手（如形状没有夹点 / 空闲未悬停）时不参与命中，避免拿上一次的
    // 旧夹点误判。
    if (!showHandles) return -1;
    for (size_t i = 0; i < handles.size(); ++i) {
        if (std::fabs(pt.x - handles[i].x) <= tol && std::fabs(pt.y - handles[i].y) <= tol)
            return static_cast<int>(i);
    }
    return -1;
}
