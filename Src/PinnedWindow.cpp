#include "pch.h"
#include "PinnedWindow.h"
#include "CustomPrograms.h"

namespace {
constexpr wchar_t kGlyphPin = L'\uE6A2';    // 原项目 ToolLong 的钉图字形
constexpr wchar_t kGlyphClose = L'\uE62D';  // 原项目 ToolMain 的关闭字形
constexpr float kIcon = 13.f;
constexpr dui::Color kBlue = 0xFF1677FF;

const wchar_t* IconFamily() {
    static const wchar_t* family = dui::LoadFontFamilyFromResource(L"IDR_FONT");
    return family != nullptr ? family : L"icon";
}

// 钉图右上角的置顶 / 关闭按钮：黑色半透明底（悬停加深）、白色图标、无边框、
// 彼此紧贴无间隙、直角紧贴钉图图像右上角。
dui::Style ChromeStyle(float left, float top, float w, float h) {
    return dui::Style()
        .Position(dui::Position::Absolute).Left(left).Top(top)
        .Width(w).Height(h).FlexShrink(0.f).ZIndex(5)
        .Background(0x73000000).CornerRadius(0.f).AppRegion(dui::AppRegion::NoDrag)
        .JustifyContent(dui::Justify::Center).AlignItems(dui::Align::Center)
        .When(dui::State::Hover, dui::Style().Background(0xB3000000));
}

dui::Cursor HandleCursor(int i) {
    switch (i) {
    case 0: case 2: return dui::Cursor::SizeWE;
    case 1: case 3: return dui::Cursor::SizeNS;
    case 4: case 6: return dui::Cursor::SizeNWSE;
    case 5: case 7: return dui::Cursor::SizeNESW;
    default: return dui::Cursor::Arrow;
    }
}
}

PinnedWindow::PinnedWindow(const dui::Rect& boundsPx, EditorDoc&& doc)
    : dui::Window(dui::WindowOptions{
          .title = L"钉图",
          .width = 640.f, .height = 480.f,
          .frameless = true,
          .transparent = true,   // 窗口 = 钉图 + 下方工具栏条：其余区域透明露出桌面
          .center = false,
          .resizable = false,
          .doubleClickMaximize = false,
          .topmost = true,
          .toolWindow = true,
          .excludeFromCapture = true,   // 下次抓屏时不把钉窗拍进去
          .corner = dui::WindowCorner::NoRound,   // 本工具所有窗口都不带圆角
      }),
      doc_(std::move(doc)), boundsPx_(boundsPx) {
}

void PinnedWindow::OnCreate() {
    // 首帧在 AddWindow 内 Show 之前渲染：自定义程序必须提前就绪（底图走 sc.image）。
    {
        dui::String err;
        if (!sc::EnableCustomPrograms(*this, err)) {
            OutputDebugStringW((L"[ScreenCapture] custom programs failed: " + err + L"\n").c_str());
        }
    }
    // 就位：boundsPx_ = 钉图在屏幕上的目标矩形（物理像素，即选区原位）。
    // 窗口比钉图略高：上方画钉图（蓝边加在目标矩形外侧，使图像内容恰好盖住原
    // 选区），下方画工具栏条；窗口尺寸由 RepositionChrome 按钉图矩形 + 工具栏
    // 实际尺寸算出（见 DesiredBounds），同一钉图位置下窗口只会向下变高。
    imagePx_ = boundsPx_;

    dui::Panel* root = Root();
    // 透明窗口：根不铺底色，只有钉图区域（蓝边底板 + 图像）与工具栏条有内容。
    root->SetStyle(dui::Style().AppRegion(dui::AppRegion::NoDrag));
    // 悬停显示滑块（对齐 MainWindow 的悬停编辑）：根走隧道阶段，窗口内任意指针
    // 移动都按客户区坐标重算悬停的已绘元素（不管命中链落在哪个子元素上）；
    // 指针整个离开窗口时清掉悬停（拖动中不处理，避免捕获期间误清）。
    root->OnPointerMove([this](dui::PointerEvent& e) { UpdateHover(e.pos); }, dui::Phase::Tunnel);
    root->OnPointerLeave([this](dui::PointerEvent&) {
        if (drawing_ || movingWindow_ || movingShape_ || resizingShape_) return;
        if (hoverShape_ >= 0) {
            hoverShape_ = -1;
            UpdateShapeOverlay();
        }
    });

    // 钉图蓝边底板（最先添加 → 同 ZIndex 下垫在图像下面），尺寸由 RepositionChrome 定。
    border_ = root->AddChild<dui::Panel>(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
        .Width(1.f).Height(1.f).ZIndex(0).Background(kBlue)
        .AppRegion(dui::AppRegion::NoDrag));

    image_ = root->AddChild<BitmapImage>(dui::Style()
        .Position(dui::Position::Absolute).Left(kBorder).Top(kBorder)
        .Width(1.f).Height(1.f).ZIndex(0).AppRegion(dui::AppRegion::NoDrag));
    image_->Set(doc_.base);       // 只显示原图；标记由形状层画
    // 形状层：与图像完全重合（ZIndex 1，在图像之上、把手层之下）。
    // 矩形只作定位基准，不裁剪：选区外也允许有标记。
    shapeLayer_ = root->AddChild<ShapeLayer>(dui::Style()
        .Position(dui::Position::Absolute).Left(kBorder).Top(kBorder)
        .Width(1.f).Height(1.f).ZIndex(1));
    shapeLayer_->SetDoc(&doc_);
    shapeLayer_->SetSourceTexture(image_->TextureId(), doc_.base.w, doc_.base.h, dui::Vec2{ 0.f, 0.f });
    // 标记变化 → 刷新马赛克下垫图 + 重绘形状层
    doc_.onChanged = [this] { RefreshShapes(); };
    image_->OnPointerDown(this, &PinnedWindow::OnImageDown);
    image_->OnPointerMove(this, &PinnedWindow::OnImageMove);
    image_->OnPointerUp(this, &PinnedWindow::OnImageUp);
    // 指针命中测试返回的是图像之上 ZIndex 更高的层（形状层 / 把手层，二者与
    // 图像完全重合），事件从命中层冒泡到 root，到不了兄弟节点 image_ —— 所以
    // 同一条处理链也要绑在这两层上，否则钉图区域收不到按下/拖动（既画不了
    // 标记，空白处也拖不动窗口）。
    shapeLayer_->OnPointerDown(this, &PinnedWindow::OnImageDown);
    shapeLayer_->OnPointerMove(this, &PinnedWindow::OnImageMove);
    shapeLayer_->OnPointerUp(this, &PinnedWindow::OnImageUp);
    image_->OnKeyDown([this](dui::KeyEvent& e) { OnKey(e); }, dui::Phase::Tunnel);
    image_->SetFocusable(true);
    dui::SetFocus(image_);

    shapeOverlay_ = root->AddChild<Overlay>(dui::Style()
        .Position(dui::Position::Absolute).Left(kBorder).Top(kBorder)
        .Width(1.f).Height(1.f).ZIndex(2).Visible(false));
    shapeOverlay_->drawMask = false;
    shapeOverlay_->showLabel = false;
    shapeOverlay_->showHandles = true;
    shapeOverlay_->OnPointerDown(this, &PinnedWindow::OnImageDown);
    shapeOverlay_->OnPointerMove(this, &PinnedWindow::OnImageMove);
    shapeOverlay_->OnPointerUp(this, &PinnedWindow::OnImageUp);

    // 工具栏条：不覆盖在钉图上，而是排在钉图下方、左对齐（位置与窗口高度由
    // RepositionChrome 统一计算）；子工具栏（工具选项）排在主工具栏下方。
    toolbar_ = root->AddChild<MainToolbar>();
    toolbar_->SetPinVisible(false);
    toolbar_->SetShown(true);
    subToolbar_ = root->AddChild<SubToolbar>();
    toolbar_->onTool = [this](sc::Tool t) { SetTool(t); };
    toolbar_->onSave = [this] { DoSave(); };
    toolbar_->onCopy = [this] { DoCopy(); };
    toolbar_->onUndo = [this] { if (doc_.Undo()) { ClearShapeSelection(); ApplyDoc(); } };
    toolbar_->onRedo = [this] { if (doc_.Redo()) { ClearShapeSelection(); ApplyDoc(); } };
    toolbar_->onPin = [this] {};

    // 文本/序号编辑器不常驻：StartTextInput 按需创建，CommitTextInput 收口销毁。

    // 右上角（钉图右上角）：置顶切换 + 关闭（图标随置顶状态变色）。
    pinBtn_ = root->AddChild<dui::Panel>(ChromeStyle(0.f, 0.f, 28.f, 24.f));
    pinIcon_ = pinBtn_->AddChild<dui::Icon>(dui::Style()
        .Width(kIcon).Height(kIcon).FontSize(kIcon).Color(0xFFFFFFFF));
    pinIcon_->SetGlyph(kGlyphPin, IconFamily());
    pinBtn_->OnClick([this](dui::PointerEvent&) {
        topmost_ = !topmost_;
        SetTopmost(topmost_);
        pinIcon_->Set(dui::Prop::Color, topmost_ ? 0xFFFFFFFF : 0x80FFFFFF);
    });

    closeBtn_ = root->AddChild<dui::Panel>(ChromeStyle(0.f, 0.f, 28.f, 24.f));
    auto* closeIcon = closeBtn_->AddChild<dui::Icon>(dui::Style()
        .Width(kIcon).Height(kIcon).FontSize(kIcon).Color(0xFFFFFFFF));
    closeIcon->SetGlyph(kGlyphClose, IconFamily());
    closeBtn_->OnClick([this](dui::PointerEvent&) { Close(); });

    RepositionChrome();
    RefreshShapes();   // 钉图可能已带马赛克形状（主窗口钉过来的文档）
}

// 底图在客户区里的实际显示矩形（DIP）：与 dui::Image 的 object-fit: contain
// 同一算法（见 ShapeRenderer.cpp::FitBaseImage），保证标记与底图严丝合缝。
dui::Rect PinnedWindow::ImageRectDip() const {
    const float s = Scale();
    // 蓝边按整物理像素取整（见 RepositionChrome），图像位置与此同口径。
    const float bDip = std::round(kBorder * s) / s;
    const dui::Rect content{ bDip, bDip,
                             std::max(1.f, imagePx_.w / s), std::max(1.f, imagePx_.h / s) };
    return sc::FitBaseImage(content, doc_.base.w, doc_.base.h, s).dstDip;
}

dui::Vec2 PinnedWindow::ClientToImage(dui::Vec2 pDip) const {
    if (doc_.base.empty()) return {};
    const dui::Rect r = ImageRectDip();
    if (r.w <= 0.f || r.h <= 0.f) return {};
    return { (pDip.x - r.x) / r.w * doc_.base.w,
             (pDip.y - r.y) / r.h * doc_.base.h };
}

dui::Rect PinnedWindow::ImageToClientRect(const dui::Rect& img) const {
    if (doc_.base.empty()) return {};
    const dui::Rect r = ImageRectDip();
    if (r.w <= 0.f || r.h <= 0.f) return {};
    return { r.x + img.x / doc_.base.w * r.w,
             r.y + img.y / doc_.base.h * r.h,
             img.w / doc_.base.w * r.w,
             img.h / doc_.base.h * r.h };
}

dui::Rect PinnedWindow::DesiredBounds(const dui::Vec2& msz, bool showSub,
                                      const dui::Vec2& ssz) const {
    const float s = Scale();
    // 蓝边厚度取整物理像素：kBorder DIP 在非整数 DPI（如 125% = 1.25px）下若保留
    // 小数，左右/上下两侧的取整结果会一边 1px 一边 2px（粗细不一）。量化到整像素
    // 后窗口原点与宽高都是整数，四边严格等厚（与工具栏 1 DIP 蓝框同口径）。
    const float bp = std::round(kBorder * s);
    const float barW = std::max(msz.x, showSub ? ssz.x : 0.f);
    const float groupH = msz.y + (showSub ? kBarInnerGap + ssz.y : 0.f);
    const float footerH = (kBarGap + groupH + kBarPad) * s;
    const float w = std::max(imagePx_.w + bp * 2.f, (barW + kBarPad) * s);
    const float h = imagePx_.h + bp * 2.f + footerH;
    return dui::Rect{ imagePx_.x - bp, imagePx_.y - bp, w, h };
}

void PinnedWindow::RepositionChrome() {
    if (repositioning_) return;
    repositioning_ = true;
    float s = Scale();
    const auto msz = toolbar_ ? toolbar_->MeasuredSize(s) : dui::Vec2{ 0.f, 0.f };
    const bool showSub = subToolbar_ && tool_ != sc::Tool::None;
    const auto ssz = showSub ? subToolbar_->MeasuredSize(s) : dui::Vec2{ 0.f, 0.f };

    // 1) 窗口尺寸：钉图（含蓝边）+ 下方工具栏条。子工具栏出现/消失时窗口向下
    //    加高/缩回，钉图左上角位置不动。
    const dui::Rect want = DesiredBounds(msz, showSub, ssz);
    const dui::Rect cur = BoundsPx();
    if (std::lround(want.x) != std::lround(cur.x) || std::lround(want.y) != std::lround(cur.y) ||
        std::lround(want.w) != std::lround(cur.w) || std::lround(want.h) != std::lround(cur.h)) {
        SetBoundsPx(want);   // 同步回调 OnStateChanged → RepositionChrome 被重入闸挡住
        const float s2 = Scale();
        if (s2 != s) {       // 窗口移到别的 DPI 显示器上了：用新缩放重算一遍
            repositioning_ = false;
            RepositionChrome();
            return;
        }
    }
    s = Scale();

    const dui::Vec2 cs = ClientSizeDip();
    // 蓝边物理像素厚度（整像素）与其 DIP 值：图像左上角 / 按钮 / 工具栏都以它定位。
    const float bp = std::round(kBorder * s);
    const float bDip = bp / s;
    const float iw = std::max(1.f, imagePx_.w / s);
    const float ih = std::max(1.f, imagePx_.h / s);

    // 2) 钉图：蓝边底板 + 图像（左上角在蓝边内缩 bDip 处）。
    if (border_) border_->SetStyle(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
        .Width(iw + bDip * 2.f).Height(ih + bDip * 2.f).ZIndex(0)
        .Background(kBlue).AppRegion(dui::AppRegion::NoDrag));
    if (image_) image_->SetStyle(dui::Style()
        .Position(dui::Position::Absolute).Left(bDip).Top(bDip)
        .Width(iw).Height(ih).ZIndex(0).AppRegion(dui::AppRegion::NoDrag));
    if (shapeLayer_) {
        // 形状层与底图的**实际显示矩形**重合，但不裁剪：选区外也可绘制。
        const dui::Rect dst = ImageRectDip();
        shapeLayer_->SetStyle(dui::Style()
            .Position(dui::Position::Absolute).Left(dst.x).Top(dst.y)
            .Width(dst.w).Height(dst.h).ZIndex(1));
        // 图像左上角（客户区物理像素）与显示缩放：钉窗里图像按窗口大小缩放显示，
        // 故 1 图像像素 = (显示宽物理像素) / 图像宽。
        const float per = (doc_.base.w > 0) ? (dst.w * s / float(doc_.base.w)) : 1.f;
        shapeLayer_->SetMapping(dui::Vec2{ dst.x * s, dst.y * s }, per);
    }
    if (shapeOverlay_) {
        const dui::Rect dst = ImageRectDip();
        shapeOverlay_->SetStyle(dui::Style()
            .Position(dui::Position::Absolute).Left(dst.x).Top(dst.y)
            .Width(dst.w).Height(dst.h).ZIndex(2));
        UpdateShapeOverlay();  // SetStyle 会重置 Visible
    }
    // 3) 右上角置顶/关闭按钮：贴在图像内侧的右上角（不压住蓝边，与图像上边/右边
    //    无间隙、彼此紧贴，浅半透明底、悬停加深）。
    const float btnTop = bDip;
    const float closeLeft = std::max(bDip, bDip + iw - 28.f);
    const float pinLeft = std::max(bDip, closeLeft - 28.f);
    if (closeBtn_) closeBtn_->SetStyle(ChromeStyle(closeLeft, btnTop, 28.f, 24.f));
    if (pinBtn_) pinBtn_->SetStyle(ChromeStyle(pinLeft, btnTop, 28.f, 24.f));

    // 4) 工具栏条：排在钉图下方、左对齐（不覆盖钉图）。
    if (toolbar_) {
        const float barX = 0.f;
        const float barY = bDip + ih + bDip + kBarGap;
        toolbar_->SetPlace(barX, barY);
        if (showSub) {
            float subX = barX;
            if (tool_ == sc::Tool::Mosaic || tool_ == sc::Tool::Eraser)
                subX = barX + toolbar_->ToolCenterOffsetDip(tool_, s) - ssz.x / 2.f;
            subX = std::clamp(subX, 0.f, std::max(0.f, cs.x - ssz.x));
            subToolbar_->SetAnchor(subX, barY + msz.y + kBarInnerGap);
        }
    }
    repositioning_ = false;
}

void PinnedWindow::OnStateChanged() { RepositionChrome(); }

// 撤销 / 重做等：只改形状 → 刷新马赛克下垫图并重绘形状层
void PinnedWindow::ApplyDoc() { RefreshShapes(); }

void PinnedWindow::RefreshShapes() {
    if (!shapeLayer_) return;
    RebuildMosaicUnderlaysIfNeeded();
    shapeLayer_->InvalidatePaint();
}

// 马赛克采样计入其下方已绘元素：离屏渲染"底图 + 该马赛克之前的形状"作采样纹理。
void PinnedWindow::RebuildMosaicUnderlaysIfNeeded() {
    if (!shapeLayer_) return;
    const bool ready = image_ && !doc_.base.empty() && image_->TextureId() != 0;
    if (!ready) {
        if (mosaicUnderlayKeyValid_) {
            shapeLayer_->SetMosaicUnderlays(sc::MosaicUnderlaySet{});
            mosaicUnderlayKeyValid_ = false;
        }
        return;
    }
    const sc::Shape* draftForUnderlay =
        (drawing_ && draft_.tool == sc::Tool::Mosaic) ? &draft_ : nullptr;
    const uint64_t key = sc::MosaicUnderlayHash(
        doc_.shapes, image_->TextureId(), doc_.base.w, doc_.base.h,
        image_->TextureId(), doc_.base.w, doc_.base.h, dui::Vec2{ 0.f, 0.f },
        draftForUnderlay != nullptr);
    if (mosaicUnderlayKeyValid_ && key == mosaicUnderlayKey_) return;
    sc::MosaicUnderlaySet under;
    sc::BuildMosaicUnderlays(*this, image_->TextureId(), doc_.base.w, doc_.base.h,
                             image_->TextureId(), doc_.base.w, doc_.base.h,
                             dui::Vec2{ 0.f, 0.f }, doc_.shapes, draftForUnderlay, under);
    shapeLayer_->SetMosaicUnderlays(std::move(under));
    mosaicUnderlayKey_ = key;
    mosaicUnderlayKeyValid_ = true;
}

void PinnedWindow::ApplyToolStyle(sc::Shape& shape) const {
    if (!subToolbar_) return;
    const ToolStyle st = subToolbar_->Style();
    shape.color = st.color;
    shape.width = ToolValuePx(st.width, Scale());
    shape.filled = st.toggle;
}

// 马赛克 / 橡皮擦有"矩形"与"涂抹"两态（目标项目 ScreenCapture 的
// isMosaicRect / isEraserRect）：工具栏开关开着 = 矩形，关着 = 涂抹（默认）。
bool PinnedWindow::StrokeMode() const {
    if (!sc::IsStrokeTool(tool_)) return false;
    if (subToolbar_ == nullptr) return true;
    return !subToolbar_->Style().toggle;
}

void PinnedWindow::SetTool(sc::Tool tool) {
    tool_ = tool;
    subToolbar_->SetTool(tool);
    ClearShapeSelection();
    RepositionChrome();
}

void PinnedWindow::ClearShapeSelection() {
    selectedShape_ = -1;
    hoverShape_ = -1;
    movingShape_ = resizingShape_ = false;
    shapeChanged_ = false;
    lastShapeDownIdx_ = -1;
    UpdateShapeOverlay();
}

void PinnedWindow::UpdateShapeOverlay() {
    if (!shapeOverlay_) return;
    const int count = static_cast<int>(doc_.shapes.size());
    // 选中态（无工具）优先；其次是工具激活时的悬停态（对齐 MainWindow：鼠标移入
    // 已绘元素显示滑块，移出隐藏）。两条路径互斥（工具状态不同）。
    const bool sel = tool_ == sc::Tool::None && !editingText_ &&
                     selectedShape_ >= 0 && selectedShape_ < count;
    const bool hov = !sel && tool_ != sc::Tool::None && tool_ != sc::Tool::Text &&
                     !editingText_ && !drawing_ &&
                     hoverShape_ >= 0 && hoverShape_ < count;
    const int idx = sel ? selectedShape_ : (hov ? hoverShape_ : -1);
    if (idx < 0) {
        shapeOverlay_->Set(dui::Prop::Visible, false);
        return;
    }
    shapeOverlay_->selDip = ImageToClientRect(doc_.shapes[idx].Bounds());
    shapeOverlay_->Set(dui::Prop::Visible, true);
    shapeOverlay_->UpdateLabel(Scale());
    shapeOverlay_->InvalidatePaint();
}

// 工具激活时的悬停判定（对齐 MainWindow::UpdateHover）：鼠标压在已绘元素的
// 路径（边框 / 笔画）或滑块盒上 → 记住它并显示滑块；移出 → 清掉并隐藏。
void PinnedWindow::UpdateHover(dui::Vec2 posDip) {
    int idx = -1;
    if (tool_ != sc::Tool::None && tool_ != sc::Tool::Text && !editingText_ &&
        !drawing_ && !movingWindow_ && !movingShape_ && !resizingShape_) {
        idx = HitShapeHover(posDip);
    }
    if (idx == hoverShape_) return;
    hoverShape_ = idx;
    UpdateShapeOverlay();
    UpdateCursor(posDip);
}

void PinnedWindow::UpdateCursor(dui::Vec2 posDip) {
    if (!image_) return;
    dui::Cursor c = dui::Cursor::Arrow;
    if (movingShape_) c = dui::Cursor::SizeAll;
    else if (resizingShape_) c = HandleCursor(shapeDragHandle_);
    else if (tool_ != sc::Tool::None && tool_ != sc::Tool::Text && hoverShape_ >= 0) {
        // 悬停在已绘元素上：滑块 = 调尺寸（光标按滑块方向变），边缘 = 移动。
        const int h = shapeOverlay_ ? shapeOverlay_->HitHandle(posDip, 7.f) : -1;
        c = h >= 0 ? HandleCursor(h) : dui::Cursor::SizeAll;
    }
    else if (tool_ == sc::Tool::Text) c = dui::Cursor::IBeam;
    else if (tool_ != sc::Tool::None) c = dui::Cursor::Crosshair;
    else if (HitShape(posDip) >= 0) c = dui::Cursor::SizeAll;
    // 指针命中图层是形状层 / 把手层（盖在图像上），光标要设在它们身上才生效。
    image_->Set(dui::Prop::Cursor, c);
    if (shapeLayer_) shapeLayer_->Set(dui::Prop::Cursor, c);
    if (shapeOverlay_) shapeOverlay_->Set(dui::Prop::Cursor, c);
}

int PinnedWindow::HitShape(dui::Vec2 posDip) const {
    if (doc_.shapes.empty()) return -1;
    const auto ip = ClientToImage(posDip);
    for (int i = static_cast<int>(doc_.shapes.size()) - 1; i >= 0; --i) {
        if (doc_.shapes[i].HitTest(int(ip.x), int(ip.y), 4)) return i;
    }
    return -1;
}

// 路径带命中（边框 / 笔画带，区别于 HitShape 的包围盒命中）。
int PinnedWindow::HitShapePath(dui::Vec2 posDip) const {
    if (doc_.shapes.empty()) return -1;
    const float s = Scale();
    const auto ip = ClientToImage(posDip);
    const int x = int(ip.x), y = int(ip.y);
    for (int i = static_cast<int>(doc_.shapes.size()) - 1; i >= 0; --i) {
        if (doc_.shapes[i].HitPath(x, y, s)) return i;
    }
    return -1;
}

// 悬停命中 = 路径带命中 ∪ 滑块盒命中（与 Overlay 画的 6 DIP 方块同位同尺寸）：
// 椭圆的角部滑块可能落在路径带之外，只判路径带的话一靠近滑块悬停就丢。
int PinnedWindow::HitShapeHover(dui::Vec2 posDip) const {
    if (doc_.shapes.empty()) return -1;
    const float s = Scale();
    const auto ip = ClientToImage(posDip);
    const int x = int(ip.x), y = int(ip.y);
    for (int i = static_cast<int>(doc_.shapes.size()) - 1; i >= 0; --i) {
        if (doc_.shapes[i].HitPath(x, y, s)) return i;
        const dui::Rect r = ImageToClientRect(doc_.shapes[i].Bounds());
        for (const auto& pt : HandlePoints(r)) {
            if (std::fabs(posDip.x - pt.x) <= 3.f && std::fabs(posDip.y - pt.y) <= 3.f) return i;
        }
    }
    return -1;
}

void PinnedWindow::DeleteSelectedShape() {
    if (selectedShape_ < 0 || editingText_) return;
    doc_.RemoveShape(selectedShape_);
    ClearShapeSelection();
    ApplyDoc();
}

void PinnedWindow::CommitShapeEdit() {
    if (shapeChanged_) doc_.Commit();
    shapeChanged_ = false;
    ApplyDoc();
    UpdateShapeOverlay();
}

void PinnedWindow::CopyColor(bool hex, bool rgb, bool cmyk) {
    POINT cur{}; ::GetCursorPos(&cur);
    const auto b = BoundsPx();
    const auto ip = ClientToImage({ float(cur.x - b.x) / Scale(), float(cur.y - b.y) / Scale() });
    auto [r, g, b2] = doc_.base.GetRGB(int(ip.x), int(ip.y));
    dui::String out;
    if (hex) {
        wchar_t buf[16]; swprintf_s(buf, L"%02X%02X%02X", r, g, b2); out = buf;
    } else if (rgb) {
        out = std::format(L"rgb({},{},{})", r, g, b2);
    } else if (cmyk) {
        const double rr = r / 255.0, gg = g / 255.0, bb = b2 / 255.0;
        const double k = 1.0 - std::max({ rr, gg, bb });
        int c = 0, m = 0, y = 0;
        if (k < 1.0) {
            c = int(std::lround((1 - rr - k) / (1 - k) * 100));
            m = int(std::lround((1 - gg - k) / (1 - k) * 100));
            y = int(std::lround((1 - bb - k) / (1 - k) * 100));
        }
        out = std::format(L"cmyk({},{},{},{})", c, m, y, int(std::lround(k * 100)));
    }
    if (!out.empty()) dui::Clipboard::WriteText(out);
    // 取色完成即退出：与复制图片 / 保存一致，复制颜色后关闭本窗口（最后一个窗口则退出进程）。
    Close();
}

void PinnedWindow::StartTextInput(dui::Vec2 posImg, int existingShape, dui::Vec2 clickDip) {
    CommitTextInput();              // 已有编辑器开着就先落账（正常流程到不了这）
    if (doc_.base.empty()) return;
    editingText_ = true;
    editingShape_ = existingShape;
    textPosImg_ = posImg;
    const float s = Scale();
    const auto p = ImageToClientRect({ posImg.x, posImg.y, 0.f, 0.f });
    dui::Color color = 0xFFFFFFFF;
    float fsDip = 18.f;             // 编辑框字号是 DIP：图像像素值要除回缩放，别二次放大
    bool isNumber = false;
    dui::String text;
    if (existingShape >= 0 && existingShape < static_cast<int>(doc_.shapes.size())) {
        const auto& sh = doc_.shapes[existingShape];
        isNumber = sh.tool == sc::Tool::Number;
        color = sh.color;
        fsDip = float(std::max(10, sh.width)) / s;
        text = isNumber ? std::to_wstring(sh.number) : sh.text;
    } else if (subToolbar_) {
        const ToolStyle st = subToolbar_->Style();
        color = st.color;
        fsDip = float(st.width);
    }
    // 按需创建（与 MainWindow 同一套：文本多行 TextArea 失焦/Esc 提交，序号单行
    // TextBox 回车提交），提交逻辑统一在 CommitTextInput。
    dui::TextBox* box = nullptr;
    if (isNumber) {
        auto* tb = Root()->AddChild<dui::TextBox>(NumberEditorStyle({ p.x, p.y }, fsDip, color));
        tb->SetText(text);
        tb->OnSubmit([this] { CommitTextInput(); });
        tb->OnBlur([this] { CommitTextInput(); });
        tb->OnKeyDown([this](dui::KeyEvent& e) {
            if (e.key != VK_ESCAPE || e.ctrl || e.alt) return;
            e.handled = true;
            dui::SetFocus(image_);      // 失焦 → OnBlur → 提交
        });
        textEditor_ = tb;
        textReader_ = [tb] { return tb->GetText(); };
        box = tb;
    } else {
        // 多行编辑框带 Padding(上下3/左右6)：框锚点 = 文字原点 − padding（同 MainWindow）
        auto* ta = Root()->AddChild<dui::TextArea>(
            TextEditorStyle({ p.x - 6.f, p.y - 3.f }, fsDip, color));
        ta->SetText(text);
        ta->OnBlur([this] { CommitTextInput(); });
        ta->OnKeyDown([this](dui::KeyEvent& e) {
            if (e.key != VK_ESCAPE || e.ctrl || e.alt) return;
            e.handled = true;
            dui::SetFocus(image_);      // 失焦 → OnBlur → 提交
        });
        textEditor_ = ta;
        textReader_ = [ta] { return ta->GetText(); };
        box = ta;
    }
    dui::SetFocus(textEditor_);
    // 再编辑：光标落在鼠标点击处（点击事件落在图像层上、新建的编辑器收不到）。
    if (existingShape >= 0 && box != nullptr && clickDip.x >= 0.f && clickDip.y >= 0.f) {
        box->SetCaretFromPoint(clickDip);
    }
}

// 提交：读回文字 → 生成/更新形状 → 失焦 + 销毁编辑器（与 MainWindow::CommitTextInput
// 同一套语义；这里是 ApplyDoc 走形状层刷新）。textEditor_ 为重入闸。
void PinnedWindow::CommitTextInput() {
    if (textEditor_ == nullptr) return;
    dui::Element* ed = textEditor_;
    textEditor_ = nullptr;
    const int idx = editingShape_;
    editingText_ = false;
    editingShape_ = -1;
    textCommitTick_ = ::GetTickCount64();

    const dui::String text = textReader_ ? textReader_() : dui::String();
    textReader_ = nullptr;   // 闭包里的编辑器指针马上要延迟销毁，先摘掉防悬空

    if (idx >= 0 && idx < static_cast<int>(doc_.shapes.size())) {
        sc::Shape s = doc_.shapes[idx];
        if (s.tool == sc::Tool::Number) {
            int n = 0;
            if (swscanf_s(text.c_str(), L"%d", &n) == 1 && n > 0 && n <= 9999) {
                s.number = n;
                doc_.ReplaceShape(idx, std::move(s));
            }
        } else if (!text.empty()) {
            s.text = text;
            doc_.ReplaceShape(idx, std::move(s));
        } else {
            doc_.RemoveShape(idx);   // 空文本不留痕（原项目 ShapeText::finishEdit 同款）
        }
    } else if (!text.empty()) {
        sc::Shape s;
        s.tool = sc::Tool::Text;
        ApplyToolStyle(s);
        s.x0 = s.x1 = int(textPosImg_.x);
        s.y0 = s.y1 = int(textPosImg_.y);
        s.text = text;
        doc_.AddShape(std::move(s));
    }

    dui::SetFocus(image_);           // 触发编辑器 blur → OnBlur → 重入被闸短路
    if (ed != nullptr && ed->Parent() != nullptr) Root()->RemoveChild(ed);  // 延迟到帧末销毁
    ApplyDoc();
    UpdateShapeOverlay();
}

void PinnedWindow::DoSave() {
    if (doc_.base.empty()) return;
    if (!doc_.ComposeForExport(*this, image_->TextureId(), image_->TextureId(),
                               doc_.base.w, doc_.base.h, dui::Vec2{ 0.f, 0.f }))
        return;  // 离屏渲染 → 导出前合成一次
    if (doc_.work.empty()) return;
    static const dui::FileTypeFilter kFilters[] = {
        { L"PNG 图片", L"*.png" }, { L"JPEG 图片", L"*.jpg" }, { L"BMP 图片", L"*.bmp" },
    };
    auto r = SaveFile(dui::SaveFileOptions{
        .title = L"保存图片", .filters = kFilters, .filterIndex = 0, .defaultExtension = L"png",
    });
    if (!r.IsOk()) return;
    const dui::String& path = r.Value();
    auto fmt = sc::ImageFormat::Png;
    if (path.size() >= 4) {
        dui::String ext = path.substr(path.size() - 4);
        if (ext == L".jpg" || ext == L".jpeg") fmt = sc::ImageFormat::Jpeg;
        else if (ext == L".bmp") fmt = sc::ImageFormat::Bmp;
    }
    if (doc_.work.Save(path.c_str(), fmt)) Close();
}

void PinnedWindow::DoCopy() {
    if (!doc_.ComposeForExport(*this, image_->TextureId(), image_->TextureId(),
                               doc_.base.w, doc_.base.h, dui::Vec2{ 0.f, 0.f }))
        return;  // 离屏渲染 → 导出前合成一次
    if (doc_.work.CopyToClipboard()) Close();
}

void PinnedWindow::OnImageDown(dui::PointerEvent& e) {
    if (editingText_) return;
    if (e.button == dui::PointerButton::Right) { e.handled = true; return; }
    // 结束编辑的那次点击只收尾（blur 已在指针派发前提交，靠提交时间戳识别）。
    if (::GetTickCount64() - textCommitTick_ < 100) { e.handled = true; return; }
    image_->SetCapture();

    if (tool_ != sc::Tool::None) {
        // 有工具时压在已绘元素上 = 编辑该元素（对齐 MainWindow：悬停态已在滑块上
        // 按下 = 调尺寸；压在元素路径上按下 = 移动整个元素），否则才开始画新标记。
        if (tool_ != sc::Tool::Text) {
            const int idx0 = (hoverShape_ >= 0 && hoverShape_ < static_cast<int>(doc_.shapes.size()))
                                 ? hoverShape_ : HitShapePath(e.pos);
            if (idx0 >= 0) {
                if (shapeOverlay_ && hoverShape_ == idx0) {
                    const int hh = shapeOverlay_->HitHandle(e.pos, 7.f);
                    if (hh >= 0) {
                        selectedShape_ = idx0;
                        resizingShape_ = true;
                        shapeDragHandle_ = hh;
                        shapeChanged_ = false;
                        shapeDownLocal = e.pos;
                        shapeBackup_ = doc_.shapes[idx0];
                        shapeDownBounds = shapeBackup_.Bounds();
                        UpdateShapeOverlay();
                        e.handled = true;
                        return;
                    }
                }
                const ULONGLONG now = ::GetTickCount64();
                const bool dblClick = (lastShapeDownIdx_ == idx0 && now - lastShapeDownTick_ < 400);
                lastShapeDownTick_ = now;
                lastShapeDownIdx_ = idx0;
                hoverShape_ = idx0;
                selectedShape_ = idx0;
                if (dblClick && (doc_.shapes[idx0].tool == sc::Tool::Text ||
                                 doc_.shapes[idx0].tool == sc::Tool::Number)) {
                    StartTextInput({ float(doc_.shapes[idx0].x0), float(doc_.shapes[idx0].y0) }, idx0, e.pos);
                    e.handled = true;
                    return;
                }
                movingShape_ = true;
                shapeChanged_ = false;
                shapeDownLocal = e.pos;
                shapeBackup_ = doc_.shapes[idx0];
                shapeDownBounds = shapeBackup_.Bounds();
                UpdateShapeOverlay();
                e.handled = true;
                return;
            }
        }
        ClearShapeSelection();
        const auto ip = ClientToImage(e.pos);
        if (tool_ == sc::Tool::Text) { StartTextInput(ip); e.handled = true; return; }
        drawing_ = true;
        draft_ = sc::Shape{};
        draft_.tool = tool_;
        ApplyToolStyle(draft_);
        draft_.x0 = draft_.x1 = int(ip.x); draft_.y0 = draft_.y1 = int(ip.y);
        if (tool_ == sc::Tool::Number) draft_.number = ++doc_.numberCounter;
        if (tool_ == sc::Tool::Curve) draft_.pts.push_back({ ip.x, ip.y });
        else if (tool_ == sc::Tool::Line) {
            // 线条：默认自由路径 → 先落起点；按住 Shift 才是直线。
            draft_.pts.push_back({ ip.x, ip.y });
        }
        else if (StrokeMode()) {
            // 涂抹笔画：按下先落一个点；按住 Shift 时补第二个点（直线模式）
            draft_.pts.push_back({ ip.x, ip.y });
            if ((::GetKeyState(VK_SHIFT) & 0x8000) != 0)
                draft_.pts.push_back({ ip.x, ip.y });
        }
        if (shapeLayer_) shapeLayer_->SetDraft(&draft_);   // 草稿交给形状层实时预览
        RefreshShapes();   // 草稿是马赛克 → 生成它的下垫采样纹理
        e.handled = true;
        return;
    }

    if (selectedShape_ >= 0 && shapeOverlay_) {
        const int h = shapeOverlay_->HitHandle(e.pos, 7.f);
        if (h >= 0) {
            resizingShape_ = true;
            shapeDragHandle_ = h;
            shapeChanged_ = false;
            shapeDownLocal = e.pos;
            shapeBackup_ = doc_.shapes[selectedShape_];
            shapeDownBounds = shapeBackup_.Bounds();
            e.handled = true;
            return;
        }
    }
    const int idx = HitShape(e.pos);
    if (idx >= 0) {
        const ULONGLONG now = ::GetTickCount64();
        const bool dblClick = (lastShapeDownIdx_ == idx && now - lastShapeDownTick_ < 400);
        lastShapeDownTick_ = now;
        lastShapeDownIdx_ = idx;
        selectedShape_ = idx;
        if (dblClick && (doc_.shapes[idx].tool == sc::Tool::Text ||
                         doc_.shapes[idx].tool == sc::Tool::Number)) {
            StartTextInput({ float(doc_.shapes[idx].x0), float(doc_.shapes[idx].y0) }, idx, e.pos);
            e.handled = true;
            return;
        }
        movingShape_ = true;
        shapeChanged_ = false;
        shapeDownLocal = e.pos;
        shapeBackup_ = doc_.shapes[idx];
        shapeDownBounds = shapeBackup_.Bounds();
        UpdateShapeOverlay();
        e.handled = true;
        return;
    }
    ClearShapeSelection();
    // 空白处左键拖动整个钉窗（原项目 WinPin 的行为）。
    movingWindow_ = true;
    ::GetCursorPos(&winDownCursor);
    winDownImage_ = imagePx_;
    e.handled = true;
}

void PinnedWindow::OnImageMove(dui::PointerEvent& e) {
    UpdateCursor(e.pos);
    if (movingWindow_) {
        // 用屏幕坐标（物理像素）算位移：窗口在拖动中不断移动，客户区坐标 e.pos
        // 会随之反向变化，拿它算位移会让窗口来回振荡（抖动）。屏幕坐标与窗口
        // 位置无关，位移 = 当前光标 - 按下时光标，始终相对快照计算。
        POINT cur{};
        ::GetCursorPos(&cur);
        imagePx_.x = winDownImage_.x + float(cur.x - winDownCursor.x);
        imagePx_.y = winDownImage_.y + float(cur.y - winDownCursor.y);
        RepositionChrome();
        e.handled = true;
        return;
    }
    if (movingShape_) {
        const dui::Vec2 ip = ClientToImage(e.pos);
        const dui::Vec2 down = ClientToImage(shapeDownLocal);
        const int dx = int(std::lround(ip.x - down.x));
        const int dy = int(std::lround(ip.y - down.y));
        shapeChanged_ = shapeChanged_ || dx != 0 || dy != 0;
        doc_.shapes[selectedShape_] = shapeBackup_;
        doc_.shapes[selectedShape_].Move(dx, dy);
        ApplyDoc();          // 标记直接改 shapes：只重绘形状层
        UpdateShapeOverlay();
        e.handled = true;
        return;
    }
    if (resizingShape_) {
        dui::Rect r = ImageToClientRect(shapeDownBounds);
        const float dx = e.pos.x - shapeDownLocal.x, dy = e.pos.y - shapeDownLocal.y;
        switch (shapeDragHandle_) {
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
        r.w = std::max(6.f, r.w);
        r.h = std::max(6.f, r.h);
        const auto p0 = ClientToImage({ r.x, r.y });
        const auto p1 = ClientToImage({ r.Right(), r.Bottom() });
        const dui::Rect next{ p0.x, p0.y, p1.x - p0.x, p1.y - p0.y };
        shapeChanged_ = true;
        doc_.shapes[selectedShape_] = shapeBackup_;
        doc_.shapes[selectedShape_].ResizeFromBounds(shapeDownBounds, next);
        ApplyDoc();          // 标记直接改 shapes：只重绘形状层
        UpdateShapeOverlay();
        e.handled = true;
        return;
    }
    if (!drawing_) return;
    const auto ip = ClientToImage(e.pos);
    draft_.x1 = int(ip.x); draft_.y1 = int(ip.y);
    const bool shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool stroke = StrokeMode();
    if (shift && !stroke) {
        if (draft_.tool == sc::Tool::Rect || draft_.tool == sc::Tool::Ellipse ||
            draft_.tool == sc::Tool::Mosaic || draft_.tool == sc::Tool::Eraser) {
            const int side = std::max(std::abs(draft_.x1 - draft_.x0), std::abs(draft_.y1 - draft_.y0));
            draft_.x1 = draft_.x0 + (draft_.x1 >= draft_.x0 ? side : -side);
            draft_.y1 = draft_.y0 + (draft_.y1 >= draft_.y0 ? side : -side);
        } else if (draft_.tool == sc::Tool::Arrow) {
            // 箭头 + Shift = 水平/垂直（线条的 Shift 改成"画直线"，不再轴对齐）
            if (std::abs(draft_.x1 - draft_.x0) >= std::abs(draft_.y1 - draft_.y0))
                draft_.y1 = draft_.y0;
            else
                draft_.x1 = draft_.x0;
        }
    }
    if (draft_.tool == sc::Tool::Line) {
        // 线条：默认自由路径（沿途追加点）；按住 Shift = 从起点到当前点的一条直线。
        const dui::Vec2 cur{ ip.x, ip.y };
        if (draft_.pts.empty()) draft_.pts.push_back(cur);
        if (shift) {
            draft_.pts = { draft_.pts.front(), cur };
        } else {
            draft_.pts.push_back(cur);
        }
        draft_.x0 = int(std::lround(draft_.pts.front().x));
        draft_.y0 = int(std::lround(draft_.pts.front().y));
        draft_.x1 = int(std::lround(draft_.pts.back().x));
        draft_.y1 = int(std::lround(draft_.pts.back().y));
    }
    else if (draft_.tool == sc::Tool::Curve) draft_.pts.push_back({ ip.x, ip.y });
    else if (stroke) {
        // 涂抹笔画：Shift 按住时拖动末点 → 一条直线；否则沿途追加点
        if (shift) {
            if (!draft_.pts.empty()) draft_.pts.back() = { ip.x, ip.y };
        } else {
            draft_.pts.push_back({ ip.x, ip.y });
        }
    }
    ApplyDoc();          // 草稿由形状层实时画：只重绘形状层
    e.handled = true;
}

void PinnedWindow::OnImageUp(dui::PointerEvent& e) {
    if (image_->HasCapture()) image_->ReleaseCapture();
    movingWindow_ = false;
    if (movingShape_ || resizingShape_) {
        movingShape_ = resizingShape_ = false;
        CommitShapeEdit();
        e.handled = true;
        return;
    }
    if (!drawing_) return;
    drawing_ = false;
    const bool valid = draft_.tool == sc::Tool::Number ||
                       (sc::IsStrokeShape(draft_) ? draft_.pts.size() >= 2
                                                 : (std::abs(draft_.x1 - draft_.x0) +
                                                    std::abs(draft_.y1 - draft_.y0) > 2)) ||
                       (draft_.tool == sc::Tool::Curve && draft_.pts.size() >= 2) ||
                       // 线条：自由路径（可能首尾重合）→ 按点数判有效
                       (draft_.tool == sc::Tool::Line && draft_.pts.size() >= 2);
    if (valid) doc_.AddShape(draft_);
    if (shapeLayer_) shapeLayer_->SetDraft(nullptr);   // 草稿收尾：不再作为草稿绘制
    ApplyDoc();
    e.handled = true;
}

bool PinnedWindow::OnKey(dui::KeyEvent& e) {
    if (!e.ctrl) {
        if ((e.key == VK_DELETE || e.key == VK_BACK) && selectedShape_ >= 0) {
            DeleteSelectedShape();
            return true;
        }
        return false;
    }
    switch (e.key) {
    case 'R': CopyColor(false, true, false); return true;
    case 'H': CopyColor(true, false, false); return true;
    case 'K': CopyColor(false, false, true); return true;
    case 'Z': if (doc_.Undo()) { ClearShapeSelection(); ApplyDoc(); } return true;
    case 'Y': if (doc_.Redo()) { ClearShapeSelection(); ApplyDoc(); } return true;
    case 'S': DoSave(); return true;
    case 'C': DoCopy(); return true;
    }
    return false;
}

bool PinnedWindow::OnClosing() {
    if (onCloseRequest) onCloseRequest();
    return true;
}
