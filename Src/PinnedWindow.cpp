#include "pch.h"
#include "PinnedWindow.h"
#include "CustomPrograms.h"
#include "../Res/Resource.h"

namespace {
constexpr float kIcon = 13.f;
constexpr float kCloseIcon = 12.f;   // 关闭图标略小于置顶图标
constexpr dui::Color kBlue = 0xFF1677FF;

// 钉图右上角的置顶 / 关闭按钮：黑色半透明底（默认很淡，悬停加深）、白色图标、
// 无边框、彼此紧贴无间隙、直角紧贴钉图图像右上角。
dui::Style ChromeStyle(float left, float top, float w, float h) {
    return dui::Style()
        .Position(dui::Position::Absolute).Left(left).Top(top)
        .Width(w).Height(h).FlexShrink(0.f).ZIndex(5)
        .Background(0x66000000).CornerRadius(0.f).AppRegion(dui::AppRegion::NoDrag)
        .JustifyContent(dui::Justify::Center).AlignItems(dui::Align::Center)
        .When(dui::State::Hover, dui::Style().Background(0xCC000000));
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
          // 钉图是独立普通窗口（非工具窗口），应出现在任务栏 / Alt-Tab。
          .toolWindow = false,
          .excludeFromCapture = true,    // 下次抓屏时不把钉窗拍进去
          .corner = dui::WindowCorner::NoRound,   // 本工具所有窗口都不带圆角
      }),
      doc_(std::move(doc)), boundsPx_(boundsPx) {
}

void PinnedWindow::OnCreate() {
    // 任务栏 / Alt-Tab 图标：使用 exe 内嵌的应用图标（Res\logo.ico）。
    if (HWND hwnd = NativeHandle(); hwnd != nullptr) {
        const HINSTANCE inst = ::GetModuleHandleW(nullptr);
        const UINT dpi = static_cast<UINT>(std::lround(96.f * Scale()));
        const int cx = ::GetSystemMetricsForDpi(SM_CXICON, dpi);
        const int cy = ::GetSystemMetricsForDpi(SM_CYICON, dpi);
        const int sx = ::GetSystemMetricsForDpi(SM_CXSMICON, dpi);
        const int sy = ::GetSystemMetricsForDpi(SM_CYSMICON, dpi);
        if (HICON big = static_cast<HICON>(::LoadImageW(
                inst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR))) {
            ::SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big));
        }
        if (HICON small = static_cast<HICON>(::LoadImageW(
                inst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, sx, sy, LR_DEFAULTCOLOR))) {
            ::SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(small));
        }
    }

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
    // 指针在钉图图像区域内滚动滚轮 → 以指针为锚点缩放钉图（钉图与窗口一起缩放）。
    // 根走隧道阶段：图像上的命中链可能是图像 / 形状层 / 把手层及其子项，都能收到。
    root->OnWheel([this](dui::WheelEvent& e) { OnImageWheel(e); }, dui::Phase::Tunnel);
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
    // 根可聚焦作兜底：图像上覆盖着不可聚焦的形状层/把手层（以及下方工具栏按钮），
    // 点击它们时 DUI 会清掉焦点 → 键盘事件不再派发、Ctrl+C 等快捷键失效。
    // 根作为可聚焦祖先接住焦点，并统一在根隧道阶段处理按键。
    root->SetFocusable(true);
    root->OnKeyDown([this](dui::KeyEvent& e) { if (OnKey(e)) e.handled = true; }, dui::Phase::Tunnel);
    image_->SetFocusable(true);
    dui::SetFocus(image_);

    shapeOverlay_ = root->AddChild<Overlay>(dui::Style()
        .Position(dui::Position::Absolute).Left(kBorder).Top(kBorder)
        .Width(1.f).Height(1.f).ZIndex(2).Visible(false));
    shapeOverlay_->drawMask = false;
    shapeOverlay_->showLabel = false;
    shapeOverlay_->showHandles = false;   // 由 UpdateShapeOverlay 按形状夹点是否为空设置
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
    // 默认置顶（钉住）状态 → 显示 DUI 的 Unpin 图标；点击取消置顶后换成 Pinned 图标，
    // 再次点击恢复置顶并切回 Unpin。
    pinIcon_->SetIcon(dui::IconName::Unpin);
    pinBtn_->OnClick([this](dui::PointerEvent&) {
        topmost_ = !topmost_;
        SetTopmost(topmost_);
        pinIcon_->SetIcon(topmost_ ? dui::IconName::Unpin : dui::IconName::Pinned);
        pinIcon_->Set(dui::Prop::Color, topmost_ ? 0xFFFFFFFF : 0x80FFFFFF);
    });

    closeBtn_ = root->AddChild<dui::Panel>(ChromeStyle(0.f, 0.f, 28.f, 24.f));
    auto* closeIcon = closeBtn_->AddChild<dui::Icon>(dui::Style()
        .Width(kCloseIcon).Height(kCloseIcon).Color(0xFFFFFFFF));
    // dui::Icon 的实际渲染字号由 SetFontSize 决定，样式里的 FontSize 不参与；必须显式调用，
    // 否则仍是默认 16，看起来和置顶图标一样大。
    closeIcon->SetFontSize(kCloseIcon);
    closeIcon->SetIcon(dui::IconName::Close);   // DUI 内置关闭图标（MDL2）
    closeBtn_->OnClick([this](dui::PointerEvent&) { sc::SetExitCode(sc::kExitCloseButton); Close(); });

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

sc::ShapeView PinnedWindow::ShapeXform() const {
    if (doc_.base.empty()) return {};
    const dui::Rect r = ImageRectDip();
    if (r.w <= 0.f || r.h <= 0.f) return {};
    return sc::ShapeView{ { r.x, r.y },
                          { r.w / float(doc_.base.w), r.h / float(doc_.base.h) } };
}

dui::Vec2 PinnedWindow::ClientToImage(dui::Vec2 pDip) const {
    if (doc_.base.empty()) return {};
    const dui::Rect r = ImageRectDip();
    if (r.w <= 0.f || r.h <= 0.f) return {};
    return ShapeXform().ToShapePx(pDip);
}

dui::Rect PinnedWindow::ImageToClientRect(const dui::Rect& img) const {
    if (doc_.base.empty()) return {};
    const dui::Rect r = ImageRectDip();
    if (r.w <= 0.f || r.h <= 0.f) return {};
    return ShapeXform().ToDip(img);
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
    extendTrail_.clear();
    UpdateShapeOverlay();
}

void PinnedWindow::UpdateShapeOverlay() {
    if (!shapeOverlay_) return;
    const int count = static_cast<int>(doc_.shapes.size());
    // 钉图窗口默认无工具（tool_ == None），滑块按"悬停"显示、与是否选中工具无关：
    //   · 拖动 / 缩放某元素过程中 → 显示正在操作的元素（selectedShape_），不随移动中
    //     指针命中变化而闪烁或消失；
    //   · 空闲时 → 显示鼠标所在元素（hoverShape_），鼠标移出元素/离开窗口即隐藏
    //     （不再因之前拖过而长期停留在"选中态"）。
    // 文本工具 / 文本编辑 / 正在画新标记时不显示。
    int idx = -1;
    if (movingShape_ || resizingShape_) {
        idx = selectedShape_;
    } else if (!editingText_ && !drawing_ && tool_ != sc::Tool::Text) {
        idx = hoverShape_;
    }
    if (idx < 0 || idx >= count) {
        shapeOverlay_->handles.clear();
        shapeOverlay_->showHandles = false;
        shapeOverlay_->Set(dui::Prop::Visible, false);
        return;
    }
    const sc::Shape& sh = doc_.shapes[idx];
    shapeOverlay_->selDip = ImageToClientRect(sh.Bounds());
    // 夹点与截图窗口共用同一份 sc::ShapeDraggersDip：箭头/直线/涂抹模式马赛克/橡皮 2
    //（起终点）、序号 3（圆心/嘴尖/对面中点）、矩形/椭圆/矩形模式马赛克/橡皮 8（包围盒）、
    // 文本/曲线 0（只能整体拖动）。
    // 空夹点时 showHandles 必须为 false，否则 Overlay 会退回默认 8 个包围盒夹点。
    shapeOverlay_->handles = sc::ShapeDraggersDip(sh, ShapeXform());
    shapeOverlay_->showHandles = !shapeOverlay_->handles.empty();
    shapeOverlay_->Set(dui::Prop::Visible, true);
    shapeOverlay_->UpdateLabel(Scale());
    shapeOverlay_->InvalidatePaint();
}

// 悬停判定（对齐截图窗口的滑块逻辑，但钉图窗口无工具时同样生效）：鼠标压在已绘
// 元素的路径（边框 / 笔画）或夹点盒上 → 记住它并显示滑块；移出 → 清掉并隐藏。
// 拖动窗口 / 画新标记 / 拖拽或缩放已有元素 / 文本编辑期间不重算（保持当前悬停目标，
// 拖动结束后指针仍在元素上时滑块保持显示，移开再隐藏）。
void PinnedWindow::UpdateHover(dui::Vec2 posDip) {
    if (movingWindow_ || drawing_ || movingShape_ || resizingShape_ || editingText_) return;
    int idx = -1;
    if (tool_ != sc::Tool::Text) idx = HitShapeHover(posDip);
    if (idx == hoverShape_) return;
    hoverShape_ = idx;
    UpdateShapeOverlay();
    UpdateCursor(posDip);
}

void PinnedWindow::UpdateCursor(dui::Vec2 posDip) {
    if (!image_) return;
    dui::Cursor c = dui::Cursor::Arrow;
    if (movingShape_) c = dui::Cursor::SizeAll;
    else if (resizingShape_) {
        c = sc::BoxResizeShape(shapeBackup_) ? HandleCursor(shapeDragHandle_)
                                             : dui::Cursor::SizeAll;
    }
    else if (tool_ != sc::Tool::Text && hoverShape_ >= 0) {
        // 悬停在已绘元素上（无工具时同样生效，与滑块显示一致）：包围盒夹点 = 调尺寸
        // （光标按把手方向变，对齐截图窗口），端点/锚点夹点 = 移动光标（拖起来都是
        // 挪锚点），其他位置 = 移动。
        const int h = shapeOverlay_ ? shapeOverlay_->HitHandle(posDip, 7.f) : -1;
        if (h >= 0 && hoverShape_ < static_cast<int>(doc_.shapes.size()) &&
            sc::BoxResizeShape(doc_.shapes[hoverShape_])) {
            c = HandleCursor(h);
        } else {
            c = dui::Cursor::SizeAll;
        }
    }
    else if (tool_ == sc::Tool::Text) c = dui::Cursor::IBeam;
    else if (tool_ != sc::Tool::None) c = dui::Cursor::Crosshair;
    else if (HitShape(posDip) >= 0) c = dui::Cursor::SizeAll;
    // 未选工具（二级菜单未展开）时图像空白处 = 移动光标，表示按下可拖拽移动整个钉图窗口。
    else c = dui::Cursor::SizeAll;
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
    const float x = ip.x, y = ip.y;
    const sc::ShapeView view = ShapeXform();
    for (int i = static_cast<int>(doc_.shapes.size()) - 1; i >= 0; --i) {
        if (doc_.shapes[i].HitPath(int(x), int(y), s)) return i;
        // 夹点盒与截图窗口同一份生成（各形状专属夹点，不再是默认 8 点）。
        for (const auto& pt : sc::ShapeDraggersDip(doc_.shapes[i], view)) {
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
    extendTrail_.clear();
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
        wchar_t buf[32]; swprintf_s(buf, L"rgb(%d,%d,%d)", r, g, b2); out = buf;
    } else if (cmyk) {
        const double rr = r / 255.0, gg = g / 255.0, bb = b2 / 255.0;
        const double k = 1.0 - std::max({ rr, gg, bb });
        int c = 0, m = 0, y = 0;
        if (k < 1.0) {
            c = int(std::lround((1 - rr - k) / (1 - k) * 100));
            m = int(std::lround((1 - gg - k) / (1 - k) * 100));
            y = int(std::lround((1 - bb - k) / (1 - k) * 100));
        }
        wchar_t buf[48];
        swprintf_s(buf, L"cmyk(%d,%d,%d,%d)", c, m, y, int(std::lround(k * 100)));
        out = buf;
    }
    if (!out.empty()) dui::Clipboard::WriteText(out);
    sc::SetExitCode(hex ? sc::kExitCopyHex : rgb ? sc::kExitCopyRgb : sc::kExitCopyCmyk);
    // 取色完成即退出：与复制图片 / 保存一致，复制颜色后关闭本窗口（最后一个窗口则退出进程）。
    Close();
}

void PinnedWindow::CopyMousePos() {
    POINT cur{}; ::GetCursorPos(&cur);
    wchar_t buf[32]; swprintf_s(buf, L"%ld,%ld", cur.x, cur.y);
    dui::Clipboard::WriteText(buf);
    sc::SetExitCode(sc::kExitCopyMousePos);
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
        if (isNumber) { wchar_t nb[16]; swprintf_s(nb, L"%d", sh.number); text = nb; }
        else text = sh.text;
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
        // Tunnel 相位抢在 TextBox 光标定位之前：压在编辑框边缘带 = 提交并转入
        // 拖动移动（与截图窗口 MainWindow::StartTextInput 一致）。
        ta->OnPointerDown([this](dui::PointerEvent& e) { OnTextEditorDown(e); },
                          dui::Phase::Tunnel);
        // 边缘带悬停光标 = 可拖动；框内照常文本光标。
        ta->OnPointerMove([ta](dui::PointerEvent& e) {
            const dui::Rect b = ta->Bounds();
            constexpr float kBand = 5.f;
            const bool nearEdge = e.pos.x <= b.x + kBand || e.pos.x >= b.Right() - kBand ||
                                  e.pos.y <= b.y + kBand || e.pos.y >= b.Bottom() - kBand;
            ta->Set(dui::Prop::Cursor, nearEdge ? dui::Cursor::SizeAll : dui::Cursor::IBeam);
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
// 编辑中压在多行编辑框边缘带：提交（文字画回画布）并转入拖动移动，
// 与截图窗口 MainWindow::OnTextEditorDown 同一语义。
void PinnedWindow::OnTextEditorDown(dui::PointerEvent& e) {
    dui::Element* ed = textEditor_;
    if (ed == nullptr) return;
    const dui::Rect b = ed->Bounds();
    constexpr float kBand = 5.f;   // 边缘带半宽（DIP）
    const bool inBox = e.pos.x >= b.x - kBand && e.pos.x <= b.Right() + kBand &&
                       e.pos.y >= b.y - kBand && e.pos.y <= b.Bottom() + kBand;
    const bool nearEdge = e.pos.x <= b.x + kBand || e.pos.x >= b.Right() - kBand ||
                          e.pos.y <= b.y + kBand || e.pos.y >= b.Bottom() - kBand;
    if (!inBox || !nearEdge) return;    // 框内 / 框外：照常走文本编辑 / 失焦逻辑
    e.handled = true;
    const dui::Vec2 down = e.pos;       // 先抄坐标：提交会销毁编辑器（延迟到帧末）
    const int editIdx = editingShape_;
    const int preCount = static_cast<int>(doc_.shapes.size());
    CommitTextInput();
    // 再编辑 → 原索引；新建 → 提交时追加到末尾；空文本提交 = 删形状，没得拖。
    int idx = editIdx;
    if (idx < 0 && static_cast<int>(doc_.shapes.size()) > preCount)
        idx = static_cast<int>(doc_.shapes.size()) - 1;
    if (idx < 0 || idx >= static_cast<int>(doc_.shapes.size())) return;
    selectedShape_ = idx;
    movingShape_ = true;
    shapeChanged_ = false;
    shapeDownLocal = down;
    shapeBackup_ = doc_.shapes[idx];
    shapeDownBounds = shapeBackup_.Bounds();
    UpdateShapeOverlay();
}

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
    // --path 指定了保存路径：不弹对话框，直接写入（目录自动取名，文件覆盖写）。
    if (sc::HasSavePath()) {
        sc::ImageFormat fmt = sc::ImageFormat::Png;
        const std::wstring path = sc::ResolveSavePath(fmt);
        if (!path.empty() && doc_.work.Save(path.c_str(), fmt)) {
            sc::SetExitCode(sc::kExitSaveFile);
            Close();
        }
        return;
    }
    static const dui::FileTypeFilter kFilters[] = {
        { L"PNG 图片", L"*.png" }, { L"JPEG 图片", L"*.jpg" }, { L"BMP 图片", L"*.bmp" },
    };
    // 保存对话框预填默认文件名：YYMMDDHHmmSS毫秒.png（如 261223143005123.png）
    const std::wstring defaultName = sc::TimestampFileName();
    auto r = SaveFile(dui::SaveFileOptions{
        .title = L"保存图片", .initialPath = defaultName.c_str(), .filters = kFilters,
        .filterIndex = 0, .defaultExtension = L"png",
    });
    if (!r.IsOk()) return;
    const dui::String& path = r.Value();
    auto fmt = sc::ImageFormat::Png;
    if (path.size() >= 4) {
        dui::String ext = path.substr(path.size() - 4);
        if (ext == L".jpg" || ext == L".jpeg") fmt = sc::ImageFormat::Jpeg;
        else if (ext == L".bmp") fmt = sc::ImageFormat::Bmp;
    }
    if (doc_.work.Save(path.c_str(), fmt)) {
        sc::SetExitCode(sc::kExitSaveFile);
        Close();
    }
}

void PinnedWindow::DoCopy() {
    if (!doc_.ComposeForExport(*this, image_->TextureId(), image_->TextureId(),
                               doc_.base.w, doc_.base.h, dui::Vec2{ 0.f, 0.f }))
        return;  // 离屏渲染 → 导出前合成一次
    if (doc_.work.CopyToClipboard()) {
        sc::SetExitCode(sc::kExitCopyClipboard);
        Close();
    }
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
                        extendTrail_.clear();   // 新一轮端点拖拽：延伸轨迹从头记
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

    // 空闲时把手层显示的是悬停元素（hoverShape_，见 UpdateShapeOverlay）的夹点，
    // 所以按夹点缩放也以悬停元素为准；只有确实悬停在元素上（路径/夹点命中）才判
    // 夹点，避免残留的选中元素与当前显示的夹点不是同一个。
    if (hoverShape_ >= 0 && hoverShape_ < static_cast<int>(doc_.shapes.size()) &&
        shapeOverlay_) {
        const int h = shapeOverlay_->HitHandle(e.pos, 7.f);
        if (h >= 0) {
            selectedShape_ = hoverShape_;
            resizingShape_ = true;
            shapeDragHandle_ = h;
            shapeChanged_ = false;
            extendTrail_.clear();   // 新一轮端点拖拽：延伸轨迹从头记
            shapeDownLocal = e.pos;
            shapeBackup_ = doc_.shapes[selectedShape_];
            shapeDownBounds = shapeBackup_.Bounds();
            UpdateShapeOverlay();
            e.handled = true;
            return;
        }
    }
    // 空闲态双击钉图 = 复制（含已绘元素）到剪切板，与工具栏复制按钮同一条 DoCopy 路径
    // （合成导出 → 写剪贴板 → 关闭钉窗）。文本/序号的双击仍是进入文字编辑，交由下方
    // 分支自带的 dblClick 处理，不在这里拦截。
    {
        const ULONGLONG now = ::GetTickCount64();
        const bool dbl = lastClickValid_ && now - lastClickTick_ < 400 &&
                         std::fabs(e.pos.x - lastClickPos_.x) <= 4.f &&
                         std::fabs(e.pos.y - lastClickPos_.y) <= 4.f;
        lastClickTick_ = now;
        lastClickPos_ = e.pos;
        lastClickValid_ = true;
        const int hit = HitShape(e.pos);
        const bool textShape = hit >= 0 &&
            (doc_.shapes[hit].tool == sc::Tool::Text || doc_.shapes[hit].tool == sc::Tool::Number);
        if (dbl && !textShape) {
            DoCopy();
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
        if (!sc::BoxResizeShape(shapeBackup_)) {
            // 端点/圆心拖拽：与截图窗口共用 sc::DragShapeAnchor —— 箭头/直线改起终点、
            // 自由路径/涂抹端点续画（Shift 拉直）、序号挪圆心/转向/改半径。
            doc_.shapes[selectedShape_] = shapeBackup_;
            auto& sh = doc_.shapes[selectedShape_];
            const dui::Vec2 pPx = ShapeXform().ToShapePx(e.pos);
            const bool shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
            sc::DragShapeAnchor(sh, shapeBackup_, shapeDragHandle_, pPx, extendTrail_, shift);
            shapeChanged_ = true;
            ApplyDoc();          // 标记直接改 shapes：只重绘形状层
            UpdateShapeOverlay();
            e.handled = true;
            return;
        }
        const dui::Rect r = ResizeRectByHandle(
            ImageToClientRect(shapeDownBounds), shapeDragHandle_,
            e.pos.x - shapeDownLocal.x, e.pos.y - shapeDownLocal.y, 6.f);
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

// 滚轮缩放钉图：仅当指针位于钉图图像区域内时生效（工具栏/空白区滚轮不缩放）。
// 以指针所在的图像点为锚：缩放后该点仍停在指针下方，窗口（蓝边、图像、形状层、
// 右上角按钮、下方工具栏）由 RepositionChrome 按新的 imagePx_ 统一重排。
// 标注只按显示缩放绘制/换算，doc_ 中仍是原始图像像素，导出不受影响。
void PinnedWindow::OnImageWheel(dui::WheelEvent& e) {
    if (e.horizontal || e.delta == 0.f) return;
    if (doc_.base.empty() || editingText_ || drawing_ || movingShape_ || resizingShape_ ||
        movingWindow_ || repositioning_)
        return;
    const float s = Scale();
    const float bp = std::round(kBorder * s);
    const float bDip = bp / s;
    const float iw = std::max(1.f, imagePx_.w / s);
    const float ih = std::max(1.f, imagePx_.h / s);
    if (e.pos.x < bDip || e.pos.x > bDip + iw || e.pos.y < bDip || e.pos.y > bDip + ih) return;

    // 每格滚轮缩放 10%（向上放大、向下缩小）；尺寸夹在 [16, 16384] 物理像素内。
    constexpr float kMinPx = 16.f;
    constexpr float kMaxPx = 16384.f;
    const float minK = std::max(kMinPx / imagePx_.w, kMinPx / imagePx_.h);
    const float maxK = std::min(kMaxPx / imagePx_.w, kMaxPx / imagePx_.h);
    e.handled = true;   // 即使已到缩放极限也消费掉
    if (maxK < minK) return;
    const float k = std::clamp(std::pow(1.1f, e.delta), minK, maxK);
    if (std::fabs(k - 1.f) < 1e-4f) return;

    // 指针相对图像原点（左上角）的物理像素偏移；缩放后保持不变。
    const float dx = e.pos.x * s - bp;
    const float dy = e.pos.y * s - bp;
    imagePx_ = dui::Rect{
        std::round(imagePx_.x + dx * (1.f - k)),
        std::round(imagePx_.y + dy * (1.f - k)),
        std::round(imagePx_.w * k),
        std::round(imagePx_.h * k),
    };
    // 以指针为锚放大时窗口左上角会被推到屏幕外，贴在窗口左下角的工具栏随之
    // 移出可见区（看起来像"工具栏消失"）。按锚点缩放后若工具栏会越出当前显示器
    // 工作区，则平移窗口（即平移 imagePx_）把工具栏拉回工作区内；图像本身可以
    // 继续超出屏幕。
    if (toolbar_) {
        const auto msz = toolbar_->MeasuredSize(s);
        const bool showSub = subToolbar_ && tool_ != sc::Tool::None;
        const auto ssz = showSub ? subToolbar_->MeasuredSize(s) : dui::Vec2{ 0.f, 0.f };
        const dui::Rect want = DesiredBounds(msz, showSub, ssz);
        MONITORINFO mi{}; mi.cbSize = sizeof(mi);
        const HWND hwnd = NativeHandle();
        if (hwnd != nullptr &&
            ::GetMonitorInfoW(::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
            const RECT& work = mi.rcWork;
            const float barW = std::max(msz.x, showSub ? ssz.x : 0.f) * s;
            const float groupH = msz.y + (showSub ? kBarInnerGap + ssz.y : 0.f);
            const float footerH = (kBarGap + groupH + kBarPad) * s;
            float shiftX = 0.f, shiftY = 0.f;
            // 水平：工具栏贴窗口左侧，保证窗口左缘 >= 工作区左缘且工具栏右缘 <= 工作区右缘。
            if (want.x < float(work.left)) shiftX = float(work.left) - want.x;
            else if (want.x + barW > float(work.right))
                shiftX = std::max(float(work.left), float(work.right) - barW) - want.x;
            // 垂直：工具栏在窗口底部，保证窗口底缘 <= 工作区底缘且工具栏顶部 >= 工作区顶缘。
            const float bottom = want.y + want.h;
            if (bottom > float(work.bottom)) shiftY = float(work.bottom) - bottom;
            else if (bottom - footerH < float(work.top))
                shiftY = float(work.top) + footerH - bottom;
            imagePx_.x += shiftX;
            imagePx_.y += shiftY;
        }
    }
    RepositionChrome();
}

bool PinnedWindow::OnKey(dui::KeyEvent& e) {
    // 文本编辑中按键归编辑器（复制文字、删除、撤销输入等），不抢。
    if (editingText_) return false;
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
    case 'P': CopyMousePos(); return true;
    case 'Z': if (doc_.Undo()) { ClearShapeSelection(); ApplyDoc(); } return true;
    case 'Y': if (doc_.Redo()) { ClearShapeSelection(); ApplyDoc(); } return true;
    case 'S': DoSave(); return true;
    case 'C': DoCopy(); return true;
    }
    return false;
}

bool PinnedWindow::OnClosing() {
    // 未显式指定退出原因的关闭（如系统关闭消息 / Alt+F4）按关闭按钮处理。
    if (sc::ExitCode() == sc::kExitUndefined) sc::SetExitCode(sc::kExitCloseButton);
    if (onCloseRequest) onCloseRequest();
    return true;
}
