#include "pch.h"
#include "Toolbar.h"

namespace {
struct ToolDef { sc::Tool tool; wchar_t glyph; };
// 顺序沿用原项目（rect/ellipse/arrow/number/line/text/mosaic/eraser）。
constexpr ToolDef kTools[] = {
    { sc::Tool::Rect,    L'\uE8E8' },   // 矩形
    { sc::Tool::Ellipse, L'\uE6BC' },   // 圆形
    { sc::Tool::Arrow,   L'\uE603' },   // 箭头
    { sc::Tool::Number,  L'\uE776' },   // 标号
    { sc::Tool::Line,    L'\uE601' },   // 线条（原项目 ToolMain 同款字形 \uE601）
    { sc::Tool::Text,    L'\uE6EC' },   // 文本
    { sc::Tool::Mosaic,  L'\uE82E' },   // 马赛克
    { sc::Tool::Eraser,  L'\uE6BE' },   // 橡皮擦
};
constexpr wchar_t kGlyphUndo = L'\uED85', kGlyphRedo = L'\uED8A';
constexpr float kBtn = 32.f, kSep = 1.f, kIcon = 13.f;  // 原项目图标字号 13
constexpr dui::Color kWhite = 0xFFFFFFFF, kBorder = 0xFFA8A8A8;
constexpr dui::Color kToolbarBorder = 0xFF1677FF;   // 两个工具条的 1px 蓝框

constexpr dui::Color kHover = 0xFFF2F2F2, kSelected = 0xFFE6F4FF;
// 子工具条调色盘（红/橙/绿/青/蓝/紫/粉/黑）：不含白色（白底上看不见色块）。
constexpr dui::Color kPalette[] = {
    0xFFCF1322, 0xFFD48806, 0xFF389E0D, 0xFF13C2C2, 0xFF0958D9,
    0xFF722ED1, 0xFFEB2F96, 0xFF000000,
};
constexpr dui::Color kTransparent = 0x00000000, kInk = 0xFF333333;

// ToolSlider 导轨宽 / 圆形滑块直径（DIP）：滑块中心沿 [d/2, 导轨宽-d/2] 移动。
constexpr float kTrackW = 80.f, kThumbD = 8.f;
// 滑块悬停提示：盒尺寸 / 底部小三角箭头（宽 × 高，底边贴盒底向下指）/
// 盒底边探入子工具条顶边的深度（DIP，正数=向下压低）。
constexpr float kTipW = 34.f, kTipH = 18.f, kArrowW = 8.f, kArrowH = 4.f, kTipDrop = 9.f;
// 80% 不透明（alpha = 204/255 = 0.8）的黑色底。
constexpr dui::Color kTipBg = 0xCC000000;

// 提示底部的小三角箭头：自绘实心三角。不用旋转方块 —— 方块上半截落在半透明
// 提示盒内会与盒底双重混合，叠出一块发黑的菱形。
// 用多边形填充（与选区箭头/标号同一原语，渲染路径已验证）；不用 FillTriangle
// （实测其 SDF 三角形分支未裁出三角，整个 quad 被填满，显示为小方块）。
class TipArrow final : public dui::Panel {
protected:
    void OnPaint(dui::graphics::Painter& p, const dui::StyleContext&, float scale) override {
        const dui::Rect b = Bounds();
        const dui::Vec2 tri[3] = {
            { b.x, b.y },
            { b.Right(), b.y },
            { b.x + b.w * 0.5f, b.Bottom() },
        };
        p.FillPolygon(tri, 3, kTipBg, scale);
    }
};

// DUI 的状态变体定义在 Style 上（Style::When），元素只持有状态位。
// 选中/常态切换要重建整份样式，否则 hover 变体会停留在旧颜色。
dui::Style MainBtnStyle(dui::Color bg, dui::Color hover, bool shown = true) {
    dui::Style s;
    s.Display(shown ? dui::Display::Flex : dui::Display::None)
     .FlexShrink(0.f)
     .Padding(dui::Thickness(0.f, (kBtn - kIcon) * 0.5f))
     .Background(bg)
     .JustifyContent(dui::Justify::Center).AlignItems(dui::Align::Center)
     .When(dui::State::Hover, dui::Style().Background(hover));
    return s;
}

dui::Style SubIconBtnStyle(dui::Color bg, dui::Color hover) {
    dui::Style s;
    s.FlexShrink(0.f)
     .Padding(dui::Thickness(0.f, (kBtn - kIcon) * 0.5f))
     .Background(bg)
     .JustifyContent(dui::Justify::Center).AlignItems(dui::Align::Center)
     .When(dui::State::Hover, dui::Style().Background(hover));
    return s;
}

dui::Style SubColorBtnStyle(dui::Color bg, dui::Color hover) {
    dui::Style s;
    s.Position(dui::Position::Relative)
     .FlexShrink(0.f)
     .Width(28.f)
     .Padding(dui::Thickness(0.f))
     .Background(bg)
     .JustifyContent(dui::Justify::Center).AlignItems(dui::Align::Center)
     .When(dui::State::Hover, dui::Style().Background(hover));
    return s;
}

const wchar_t* IconFamily() {
    static const wchar_t* family = dui::LoadFontFamilyFromResource(L"IDR_FONT");
    return family != nullptr ? family : L"icon";
}

struct SliderCfg {
    float min, max, def;
    bool colors;
    wchar_t toggle;
};
SliderCfg Cfg(sc::Tool t) {
    switch (t) {
    case sc::Tool::Rect:    return { 1.f, 26.f,  2.f, true,  L'\uE602' };
    case sc::Tool::Ellipse: return { 1.f, 26.f,  2.f, true,  L'\uE600' };
    case sc::Tool::Arrow:   return { 1.f, 16.f,  3.f, true,  L'\uE604' };
    case sc::Tool::Number:  return { 6.f, 86.f, 16.f, true,  L'\uE605' };
    case sc::Tool::Curve:   return { 1.f, 26.f,  2.f, true,  L'\uE601' };
    case sc::Tool::Line:    return { 1.f, 60.f, 12.f, true,  L'\uE607' };
    case sc::Tool::Mosaic:  return { 18.f, 68.f, 28.f, false, L'\uE602' };
    case sc::Tool::Eraser:  return { 18.f, 68.f, 28.f, false, L'\uE602' };
    case sc::Tool::Text:    return { 10.f, 60.f, 20.f, true,  L'\uE634' };
    default:                return { 1.f, 20.f,  2.f, false, L'\uE602' };
    }
}

int ToolIndex(sc::Tool t) {
    const int i = static_cast<int>(t);
    return (i >= 0 && i < 16) ? i : 0;
}
}

int ToolValuePx(int logical, float scale) {
    const float s = scale > 0.f ? scale : 1.f;
    return std::max(1, static_cast<int>(std::lround(logical * s)));
}

dui::Style TextEditorStyle(dui::Vec2 anchor, float fsDip, dui::Color color) {
    // Padding 上下 3 / 左右 6（原项目 borderPadding 语义）：编辑框比文字外扩一圈，
    // 文字从 anchor+padding 起画 —— StartTextInput 的锚点已按 padding 回退，
    // 编辑态与提交态（DrawTextRun 画在形状原点）文字位置一致。
    // NoWrap + LineHeight(1.f) 保证编辑态排版与提交态 DrawTextRun 完全一致。
    // ZIndex(4)：canvas 不是定位元素，选区底图 mark_ / 形状层 shapeLayer（Z1）、
    // 遮罩 overlay（Z2）、形状把手 shapeOverlay（Z3）与编辑器同在 root 的锚点组
    // 按 zIndex 升序绘制 —— 绘制元素在遮罩下面，编辑器要压在形状之上。
    return dui::Style()
        .Position(dui::Position::Absolute).Left(anchor.x).Top(anchor.y).ZIndex(4)
        .FontSize(fsDip).Color(color).CaretColor(color)
        .LineHeight(1.f).NoWrap(true)
        .Padding(dui::Thickness(3.f, 6.f))   // 上下 3 / 左右 6
        .MinWidth(6.f).MinHeight(6.f)   // 起始小框随输入生长（覆盖 DUI 默认 200×80 下限）
        .BorderWidth(1.f).BorderColor(color)   // 编辑态红边框，与文字同色
        .Background(0x00000000);   // 原项目编辑框透明，文字直接叠在截图上
}

dui::Style NumberEditorStyle(dui::Vec2 anchor, float fsDip, dui::Color color) {
    // 定位口径同 TextEditorStyle（ZIndex(4) 压过选区底图，见上注释）。
    return dui::Style()
        .Position(dui::Position::Absolute).Left(anchor.x).Top(anchor.y).ZIndex(4)
        .FontSize(fsDip).Color(color).CaretColor(color)
        .LineHeight(1.f)
        .BorderWidth(1.f).BorderColor(color)   // 编辑态红边框，与文字同色
        .Background(0x00000000);
}

bool SliderRangeFor(sc::Tool tool, float& lo, float& hi) {
    if (tool == sc::Tool::None) return false;
    const SliderCfg c = Cfg(tool);
    lo = c.min;
    hi = c.max;
    return true;
}

// ---------------------------------------------------------------- ToolSlider

ToolSlider::ToolSlider() {
    SetStyle(dui::Style()
        .Position(dui::Position::Relative)
        .Width(kTrackW).Height(29.5f).FlexShrink(0.f)
        // 滑块（含导轨）左右各留 3 DIP 间隙，不贴紧子工具条两侧。
        .Margin(dui::Thickness(3.f, 0.f, 3.f, 0.f))
        .Background(kTransparent));
    AddChild<dui::Panel>(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f).Top(13.75f)
        .Width(kTrackW).Height(2.f).Background(0xFF888888));
    fill_ = AddChild<dui::Panel>(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f).Top(13.75f)
        .Width(0.f).Height(2.f).Background(0xFF888888));
    thumb_ = AddChild<dui::Panel>(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f)
        .Top((29.5f - kThumbD) * 0.5f)
        .Width(kThumbD).Height(kThumbD).Background(0xFF888888)
        .CornerRadius(kThumbD * 0.5f));
    OnPointerEnter(this, &ToolSlider::OnEnter);
    OnPointerLeave(this, &ToolSlider::OnLeave);
    OnPointerDown(this, &ToolSlider::OnDown);
    OnPointerMove(this, &ToolSlider::OnMove);
    OnPointerUp(this, &ToolSlider::OnUp);
    OnWheel(this, &ToolSlider::OnWheelEvent);
}

void ToolSlider::Configure(float min, float max, float value) {
    min_ = min;
    max_ = max;
    value_ = std::clamp(value, min_, max_);
    Apply();
}

void ToolSlider::SetValue(float value) {
    value_ = std::clamp(value, min_, max_);
    Apply();
}

float ToolSlider::ValueAt(float localX) const {
    // 滑块中心跟随指针：可拖区间 [kThumbD/2, kTrackW-kThumbD/2] 映射到 t∈[0,1]，
    // 这样在滑块上按下不跳变，点导轨任意位置/拖到两端都能准确定位。
    const float t = std::clamp((localX - kThumbD * 0.5f) / (kTrackW - kThumbD), 0.f, 1.f);
    return static_cast<float>(std::lround(min_ + (max_ - min_) * t));
}

void ToolSlider::NotifyTip(float clientX, float value, bool show) {
    if (!onTip) return;
    const float localX = std::clamp(clientX - Bounds().x, 0.f, kTrackW);
    onTip(localX, value, show);
}

void ToolSlider::Apply() {
    const float t = (max_ > min_) ? (value_ - min_) / (max_ - min_) : 0.f;
    fill_->Set(dui::Prop::Width, kTrackW * t);
    thumb_->Set(dui::Prop::Left, t * (kTrackW - kThumbD));
}

void ToolSlider::DragTo(float clientX) {
    // PointerEvent::pos 是窗口客户区 DIP 坐标（与 Bounds() 同空间），**不是**滑块自身
    // 的局部坐标；先减去滑块左边界才是 0..kTrackW 的本地 x。之前直接拿 e.pos.x / 80
    // 算比例，子工具条在窗口里的位置往往已超过 80，结果永远被 clamp 成 1（最大值）。
    const float localX = clientX - Bounds().x;
    const float v = ValueAt(localX);
    if (v == value_) return;
    value_ = v;
    Apply();
    if (onValueChanged) onValueChanged(value_);
}

void ToolSlider::OnEnter(dui::PointerEvent& e) {
    NotifyTip(e.pos.x, ValueAt(e.pos.x - Bounds().x), true);
}

void ToolSlider::OnLeave(dui::PointerEvent& e) {
    if (dragging_) return;   // 拖动中（捕获）指针可能已移出窗口，提示继续显示
    NotifyTip(e.pos.x, value_, false);
}

void ToolSlider::OnDown(dui::PointerEvent& e) {
    if (e.button != dui::PointerButton::Left) return;
    // 元素级指针捕获：按住拖动时移出滑块范围（甚至移出子工具条）仍能收到 Move/Up，
    // 框架在捕获期间把 Move/Up 直达本元素并换算到同一客户区坐标系。
    SetCapture();
    dragging_ = true;
    DragTo(e.pos.x);
    NotifyTip(e.pos.x, value_, true);
    e.handled = true;
}

void ToolSlider::OnMove(dui::PointerEvent& e) {
    if (!dragging_) {
        // 悬停：提示鼠标所在位置对应的值（点导轨即会跳到的值）。
        NotifyTip(e.pos.x, ValueAt(e.pos.x - Bounds().x), true);
        return;
    }
    DragTo(e.pos.x);
    NotifyTip(e.pos.x, value_, true);
    e.handled = true;
}

void ToolSlider::OnUp(dui::PointerEvent& e) {
    if (!dragging_) return;
    dragging_ = false;
    if (HasCapture()) ReleaseCapture();
    const dui::Rect b = Bounds();
    const bool inside = e.pos.x >= b.x && e.pos.x <= b.Right() &&
                        e.pos.y >= b.y && e.pos.y <= b.Bottom();
    NotifyTip(e.pos.x, value_, inside);
    e.handled = true;
}

void ToolSlider::OnWheelEvent(dui::WheelEvent& e) {
    if (e.horizontal || e.delta == 0.f) return;
    // 指针停在滑块区域（命中滑块或其轨道/圆点子项冒泡上来）时滚轮调值：
    // 每格 1 个逻辑步长（值域本就是整数逻辑像素），向上增大、向下减小，夹在值域内。
    // 即使已到边界也消费掉，避免滚轮继续冒泡给其他处理者。
    e.handled = true;
    const float v = std::clamp(value_ + (e.delta > 0.f ? 1.f : -1.f), min_, max_);
    if (v == value_) return;
    value_ = v;
    Apply();
    // 滚轮事件不带指针坐标：提示锚在滑块中心。
    const float t = (max_ > min_) ? (value_ - min_) / (max_ - min_) : 0.f;
    const float thumbCenterX = Bounds().x + t * (kTrackW - kThumbD) + kThumbD * 0.5f;
    NotifyTip(thumbCenterX, value_, true);
    if (onValueChanged) onValueChanged(value_);
}

// -------------------------------------------------------------- MainToolbar

dui::Vec2 MainToolbar::MeasuredSize(float scale) {
    dui::StyleContext ctx;
    // 边框宽按整物理像素量化（DUI 的 QuantizeBorderWidth）→ 测量必须带真实缩放，
    // 否则量出的宽度与布局排出来的差半像素，工具条右边就对不齐选区右边。
    ctx.scale = scale;
    return dui::MeasureElement(this, dui::Vec2{}, ctx, false);
}

MainToolbar::MainToolbar() {
    for (const auto& def : kTools) toolOrder_.push_back(def.tool);
    ApplyRootStyle();
    for (const auto& def : kTools) {
        auto* b = AddIconBtn(def.glyph);
        b->OnClick([this, tool = def.tool](dui::PointerEvent&) {
            SetTool(current_ == tool ? sc::Tool::None : tool);
            if (onTool) onTool(current_);
        });
    }
    AddSeparator();
    auto* undo = AddIconBtn(kGlyphUndo);
    undo->OnClick([this](dui::PointerEvent&) { if (onUndo) onUndo(); });
    auto* redo = AddIconBtn(kGlyphRedo);
    redo->OnClick([this](dui::PointerEvent&) { if (onRedo) onRedo(); });
    AddSeparator();
    pinBtn_ = AddIconBtn(dui::IconName::Pinned);
    pinBtn_->OnClick([this](dui::PointerEvent&) { if (onPin) onPin(); });
    auto* save = AddIconBtn(dui::IconName::Save);
    save->OnClick([this](dui::PointerEvent&) { if (onSave) onSave(); });
    auto* copy = AddIconBtn(dui::IconName::Accept);
    copy->OnClick([this](dui::PointerEvent&) { if (onCopy) onCopy(); });
    SetTool(sc::Tool::None);
    SetShown(false);
}

void MainToolbar::ApplyRootStyle() {
    SetStyle(dui::Style()
        .Position(dui::Position::Absolute).ZIndex(3)
        .Left(0.f).Top(0.f)
        .FlexDirection(dui::FlexDirection::Row)
        // 交叉轴 Stretch（默认）：按钮不写 Height，自动撑满内容盒（= 边框内侧），
        // hover/选中背景永远够不到边框带。总高显式 34（按钮视觉 30 + 边框 2），
        // MeasuredSize / 布局定位靠它，不随子项自然高塌陷。
        .Height(kBtn + 2.f)
        .Background(kWhite)
        // 1px 蓝框交给 DUI 画：边框带像素对齐（整物理像素），不会像手画描边那样
        // 在 1.25x/1.5x 缩放下摊成两行半透明、在白底上露出虚边。
        // 边框紧跟背景、画在子元素之前（Frame::Collect，见 Doc/CustomCtrl.md §2.3）；
        // 按钮高度走 flex Stretch（见 ApplyRootStyle），不溢出内容盒，压不到边框。
        .BorderWidth(1.f).BorderColor(kToolbarBorder));
}

dui::Panel* MainToolbar::AddIconBtn(wchar_t glyph) {
    auto* b = AddChild<dui::Panel>(MainBtnStyle(kTransparent, kHover));
    auto* icon = b->AddChild<dui::Icon>(dui::Style()
        .Width(kIcon).Height(kIcon).FontSize(kIcon).Color(kInk));
    icon->SetGlyph(glyph, IconFamily());
    btns_.push_back(b);
    icons_.push_back(icon);
    return b;
}

dui::Panel* MainToolbar::AddIconBtn(dui::IconName name) {
    auto* b = AddChild<dui::Panel>(MainBtnStyle(kTransparent, kHover));
    auto* icon = b->AddChild<dui::Icon>(dui::Style()
        .Width(kIcon).Height(kIcon).FontSize(kIcon).Color(kInk));
    // 使用 DUI 内置图标（Segoe MDL2 Assets 系统字体，不依赖 Res\iconfont.ttf）。
    icon->SetIcon(name);
    btns_.push_back(b);
    icons_.push_back(icon);
    return b;
}

dui::Panel* MainToolbar::AddSeparator() {
    auto* s = AddChild<dui::Panel>(dui::Style()
        .Width(kSep).Height(18.f).FlexShrink(0.f)
        .AlignSelf(dui::Align::Center)   // 容器是 Stretch：分隔条显式高 + 单项居中
        .Background(0xFFDDDDDD));
    btns_.push_back(s);
    icons_.push_back(nullptr);
    return s;
}

void MainToolbar::SetTool(sc::Tool tool) {
    current_ = tool;
    RefreshHighlight();
}

void MainToolbar::RefreshHighlight() {
    for (size_t i = 0; i < toolOrder_.size() && i < btns_.size(); ++i) {
        const bool selected = (toolOrder_[i] == current_);
        // 选中按钮悬浮时保持淡蓝，和原项目 ToolMain 的选中/hover 同色一致。
        btns_[i]->SetStyle(MainBtnStyle(selected ? kSelected : kTransparent,
                                        selected ? kSelected : kHover));
    }
}

void MainToolbar::SetShown(bool on) { Set(dui::Prop::Visible, on); }

void MainToolbar::SetPinVisible(bool on) {
    if (!pinBtn_) return;
    pinBtn_->SetStyle(MainBtnStyle(kTransparent, kHover, on));
}

void MainToolbar::SetPlace(float leftDip, float topDip) {
    Set(dui::Prop::Left, leftDip);
    Set(dui::Prop::Top, topDip);
}

float MainToolbar::ToolCenterOffsetDip(sc::Tool tool, float scale) {
    for (size_t i = 0; i < toolOrder_.size(); ++i) {
        if (toolOrder_[i] != tool) continue;
        auto* b = btns_[i];
        auto box = b->Bounds();
        if (box.w <= 0.f) {   // 首帧尚未排布：用 DUI 自身布局补齐子项坐标
            dui::RunLayout(this, MeasuredSize(scale), scale);
            box = b->Bounds();
        }
        // Bounds 是相对根原点的绝对坐标；减去主工具条自身的左边界 → 相对偏移。
        // 首帧兜底那次布局以自身为根，按钮坐标变成相对自身，两者相减口径一致。
        return box.x + box.w * 0.5f - Bounds().x;
    }
    return 0.f;
}

// --------------------------------------------------------------- SubToolbar

SubToolbar::SubToolbar() {
    InitStyles();
    ApplyRootStyle();
}

void SubToolbar::InitStyles() {
    // 颜色默认值 = 原项目 selectColorIndex{0} = 调色盘第 0 位红 0xCF1322（所有工具
    // 统一；原项目按工具持久化 colorIndex，这里先给同款默认）。宽值取各工具滑块默认。
    styles_[static_cast<int>(sc::Tool::Rect)]    = { 0xFFCF1322,  2, false };
    styles_[static_cast<int>(sc::Tool::Ellipse)] = { 0xFFCF1322,  2, false };
    styles_[static_cast<int>(sc::Tool::Arrow)]   = { 0xFFCF1322,  3, true  };
    styles_[static_cast<int>(sc::Tool::Number)]  = { 0xFFCF1322, 16, true  };
    styles_[static_cast<int>(sc::Tool::Curve)]   = { 0xFFCF1322,  2, false };
    styles_[static_cast<int>(sc::Tool::Line)]    = { 0xFFCF1322, 12, false };
    styles_[static_cast<int>(sc::Tool::Mosaic)]  = { 0xFFCF1322, 28, false };
    styles_[static_cast<int>(sc::Tool::Eraser)]  = { 0xFFCF1322, 28, false };
    styles_[static_cast<int>(sc::Tool::Text)]    = { 0xFFCF1322, 20, false };
}

dui::Vec2 SubToolbar::MeasuredSize(float scale) {
    dui::StyleContext ctx;
    ctx.scale = scale;
    return dui::MeasureElement(this, dui::Vec2{}, ctx, false);
}

void SubToolbar::SyncSliderValue(sc::Tool tool, int logicalValue) {
    const int i = ToolIndex(tool);
    if (i <= 0) return;
    styles_[i].width = logicalValue;
    if (tool_ == tool && slider_ != nullptr) slider_->SetValue(float(logicalValue));
}

void SubToolbar::ApplyRootStyle() {
    SetStyle(dui::Style()
        .Position(dui::Position::Absolute).ZIndex(4)
        .Left(0.f).Top(0.f)
        .FlexDirection(dui::FlexDirection::Row)
        // 交叉轴 Stretch（默认）：按钮不写 Height 自动撑满内容盒（= padding+边框
        // 内侧），hover 背景够不到边框带。总高显式 33.5（按钮视觉 29.5 + padding
        // 2 + 边框 2），MeasuredSize / SetAnchor 的定位靠它。
        .Height(kBtn - 2.5f + 4.f)
        .Padding(1.f)
        .Background(kBg)
        // 与主工具条一致：1px 蓝框交给 DUI 画（像素对齐，避免白虚边）。
        .BorderWidth(1.f).BorderColor(kToolbarBorder)
        .Visible(false));
}

void SubToolbar::SetTool(sc::Tool tool) {
    tool_ = tool;
    if (tool_ == sc::Tool::None) {
        Set(dui::Prop::Visible, false);
        return;
    }
    Rebuild();
    Set(dui::Prop::Visible, true);
}

// 滑块悬停提示：绝对定位标签，挂在根节点上（画在内容之后，不被兄弟节点遮住），
// 固定在子工具条正上方，x 跟随指针位置。用 DUI 元素而非系统 Tooltip 窗口：
// 与工具栏同一种渲染与 DPI 缩放，无 HWND 与延迟。
void SubToolbar::UpdateTip(float sliderLocalX, float value, bool show) {
    if (tip_ == nullptr || tipText_ == nullptr || slider_ == nullptr) return;
    if (!show) {
        tip_->Set(dui::Prop::Visible, false);
        return;
    }
    const dui::Rect rb = Bounds();            // 根 border box（客户区绝对 DIP）
    const dui::Rect sb = slider_->Bounds();
    // 绝对定位相对根 padding box：根 border 1 + padding 1 → 内容起点偏移 2。
    const float cx = (sb.x - rb.x - 2.f) + sliderLocalX;
    const float maxLeft = std::max(1.f, rb.w - 2.f - kTipW - 1.f);
    tip_->Set(dui::Prop::Left, std::clamp(cx - kTipW * 0.5f, 1.f, maxLeft));
    tip_->Set(dui::Prop::Top, kTipDrop - 2.f - kTipH);   // 底边探入子工具条顶边 kTipDrop DIP
    wchar_t tb[16]; swprintf_s(tb, L"%d", static_cast<int>(std::lround(value)));
    const dui::String text = tb;
    if (tipShownValue_ != text) {
        tipShownValue_ = text;
        tipText_->SetText(text);
    }
    tip_->Set(dui::Prop::Visible, true);
}

void SubToolbar::SetAnchor(float leftDip, float topDip) {
    Set(dui::Prop::Left, leftDip);
    Set(dui::Prop::Top, topDip);
    InvalidatePaint();
}

ToolStyle SubToolbar::Style() const { return styles_[ToolIndex(tool_)]; }

void SubToolbar::Rebuild() {
    if (content_) RemoveChild(content_);
    content_ = nullptr;
    toggleBtn_ = nullptr;
    slider_ = nullptr;
    colorBtns_.clear();
    checkIcons_.clear();

    const auto cfg = Cfg(tool_);
    // content_ 不写 AlignItems：交叉轴 Stretch（默认），自身也随根撑满内容盒高，
    // 按钮再去掉显式 Height → 三层高度链一致（根 33.5 → 内容 29.5 → 按钮 29.5）。
    content_ = AddChild<dui::Panel>(dui::Style()
        .FlexDirection(dui::FlexDirection::Row));

    auto makeIconBtn = [&](wchar_t glyph) {
        auto* b = content_->AddChild<dui::Panel>(SubIconBtnStyle(kTransparent, kHover));
        auto* icon = b->AddChild<dui::Icon>(dui::Style()
            .Width(kIcon).Height(kIcon).FontSize(kIcon).Color(kInk));
        icon->SetGlyph(glyph, IconFamily());
        return b;
    };

    toggleBtn_ = makeIconBtn(cfg.toggle);
    toggleBtn_->OnClick([this](dui::PointerEvent&) {
        auto& st = styles_[ToolIndex(tool_)];
        st.toggle = !st.toggle;
        RefreshToggle();
        if (onChanged) onChanged();
    });
    RefreshToggle();

    ToolStyle& st = styles_[ToolIndex(tool_)];
    slider_ = content_->AddChild<ToolSlider>();
    slider_->Configure(cfg.min, cfg.max, float(st.width));
    slider_->onValueChanged = [this](float v) {
        styles_[ToolIndex(tool_)].width = static_cast<int>(std::lround(v));
        if (onChanged) onChanged();
    };
    // 滑块悬停提示（首次 Rebuild 时创建，之后常驻在根节点，隐藏重置）。
    if (tip_ == nullptr) {
        tip_ = AddChild<dui::Panel>(dui::Style()
            .Position(dui::Position::Absolute).ZIndex(10)
            .Left(0.f).Top(kTipDrop - 2.f - kTipH).Width(kTipW).Height(kTipH)
            .Background(kTipBg).CornerRadius(4.f).Visible(false));
        // 底部水平中心的小三角箭头：自绘实心三角，底边贴提示盒底边向下指。
        // 文字单独绝对定位并置更高 ZIndex，避免被箭头盖住。
        tip_->AddChild<TipArrow>(dui::Style()
            .Position(dui::Position::Absolute).ZIndex(1)
            .Left(kTipW * 0.5f - kArrowW * 0.5f).Top(kTipH)
            .Width(kArrowW).Height(kArrowH));
        tipText_ = tip_->AddChild<dui::Text>(L"", dui::Style()
            .Position(dui::Position::Absolute).ZIndex(2)
            .Left(0.f).Top((kTipH - 11.f) * 0.5f).Width(kTipW)
            .TextAlign(dui::TextAlign::Center)
            .FontSize(11.f).Color(0xFFFFFFFF).LineHeight(1.f));
    } else {
        tip_->Set(dui::Prop::Visible, false);
    }
    slider_->onTip = [this](float localX, float value, bool show) {
        UpdateTip(localX, value, show);
    };

    if (!cfg.colors) return;
    // 复选框图标略大于工具图标（14 DIP），色块更容易辨认。
    constexpr float kSwatch = 14.f;
    for (size_t i = 0; i < std::size(kPalette); ++i) {
        auto* b = content_->AddChild<dui::Panel>(SubColorBtnStyle(kTransparent, kHover));
        // 颜色按钮图标本身就是颜色色块：未选中 = 实心方块 CheckboxFill，
        // 选中 = 带镂空勾的实心方块 CheckboxFillChecked（DUI 内置图标）。
        auto* icon = b->AddChild<dui::Icon>(dui::Style()
            .Width(kSwatch).Height(kSwatch).Color(kPalette[i]));
        // dui::Icon 的渲染字号只认 SetFontSize（样式 FontSize 不生效）。
        icon->SetFontSize(kSwatch);
        icon->SetIcon(dui::IconName::CheckboxFill);
        colorBtns_.push_back(b);
        checkIcons_.push_back(icon);
        b->OnClick([this, i](dui::PointerEvent&) {
            styles_[ToolIndex(tool_)].color = kPalette[i];
            RefreshColors();
            if (onChanged) onChanged();
        });
    }
    // 建完按当前颜色刷新一次：默认选中的红色按钮立即显示 CheckboxFillChecked。
    RefreshColors();
}

void SubToolbar::RefreshToggle() {
    if (!toggleBtn_) return;
    const bool on = styles_[ToolIndex(tool_)].toggle;
    toggleBtn_->SetStyle(SubIconBtnStyle(on ? kSelected : kTransparent,
                                         on ? kSelected : kHover));
}

void SubToolbar::RefreshColors() {
    const auto color = styles_[ToolIndex(tool_)].color;
    for (size_t i = 0; i < checkIcons_.size(); ++i) {
        // 选中 = CheckboxFillChecked（带勾），未选中 = CheckboxFill（纯色块）。
        checkIcons_[i]->SetIcon(kPalette[i] == color ? dui::IconName::CheckboxFillChecked
                                                     : dui::IconName::CheckboxFill);
    }
}
