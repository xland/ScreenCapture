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
          .excludeFromCapture = false,   // 允许被 PrintScreen 等截屏拍摄到
          .corner = dui::WindowCorner::NoRound,   // 本工具所有窗口都不带圆角
          // 允许窗口超出屏幕默认最大尺寸（SM_CXMAXTRACK / SM_CYMAXTRACK）：滚轮放大
          // 钉图窗口可以比工作区大，不被系统截断。上限取 D3D11 纹理上限 16384。
          .maxTrackSize = 16384,
      }),
      doc_(std::move(doc)), imagePx_(boundsPx) {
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
    // 就位：imagePx_ 已在构造初始化列表 = 钉图在屏幕上的目标矩形（物理像素，
    // 即选区原位）。窗口比钉图略高：上方画钉图（蓝边加在目标矩形外侧，使图像
    // 内容恰好盖住原选区），下方画工具栏条；窗口尺寸由 RepositionChrome 按
    // 钉图矩形 + 工具栏实际尺寸算出（见 DesiredBounds），同一钉图位置下窗口
    // 只会向下变高。

    dui::Panel* root = Root();
    // 透明窗口：根不铺底色，只有钉图区域（蓝边底板 + 图像）与工具栏条有内容。
    root->SetStyle(dui::Style().AppRegion(dui::AppRegion::NoDrag));
    // 悬停显示夹点（对齐 MainWindow 的悬停编辑）：根走隧道阶段，窗口内任意指针
    // 移动都按客户区坐标重算悬停的已绘元素（不管命中链落在哪个子元素上）；
    // 指针整个离开窗口时清掉悬停（拖动中不处理，避免捕获期间误清）。
    root->OnPointerMove([this](dui::PointerEvent& e) { UpdateHover(e.pos); }, dui::Phase::Tunnel);
    // 指针在钉图图像区域内滚动滚轮 → 以指针为锚点缩放钉图（钉图与窗口一起缩放）。
    // 根走隧道阶段：图像上的命中链可能是图像 / 形状层 / 把手层及其子项，都能收到。
    root->OnWheel([this](dui::WheelEvent& e) { OnImageWheel(e); }, dui::Phase::Tunnel);
    root->OnPointerLeave([this](dui::PointerEvent&) {
        if (drawing_ || movingWindow_ || drag_.moving || drag_.resizing) return;
        if (drag_.hover >= 0) {
            drag_.hover = -1;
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

    // 工具栏 / 子工具栏 / 图标按钮都是刚刚挂上来的：丢弃建窗过程中可能算过的
    // 测量与布局缓存，按最终窗口树完整算一遍。
    measureValid_ = false;
    layoutValid_ = false;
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

void PinnedWindow::EnsureToolbarSizes(float s) {
    if (measureValid_ && measureScale_ == s && measureTool_ == tool_) return;
    msz_ = toolbar_ ? toolbar_->MeasuredSize(s) : dui::Vec2{ 0.f, 0.f };
    const bool showSub = subToolbar_ && tool_ != sc::Tool::None;
    ssz_ = showSub ? subToolbar_->MeasuredSize(s) : dui::Vec2{ 0.f, 0.f };
    measureScale_ = s;
    measureTool_ = tool_;
    measureValid_ = true;
}

void PinnedWindow::RepositionChrome() {
    if (repositioning_) return;
    repositioning_ = true;
    float s = Scale();
    EnsureToolbarSizes(s);
    const dui::Vec2 msz = msz_;
    const bool showSub = subToolbar_ && tool_ != sc::Tool::None;
    const dui::Vec2 ssz = ssz_;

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

    // 2) 布局缓存键未变：子元素的位置 / 尺寸只由键决定，与窗口屏幕坐标无关。
    //    典型场景是拖动窗口（只有 imagePx_ 的 x/y 变）：上面已把窗口移到新位置，
    //    这里直接返回，跳过全部 SetStyle / SetMapping / UpdateShapeOverlay。
    if (layoutValid_ && layoutScale_ == s &&
        layoutImgSize_.x == imagePx_.w && layoutImgSize_.y == imagePx_.h &&
        layoutTool_ == tool_ && layoutShowSub_ == showSub &&
        layoutMsz_.x == msz.x && layoutMsz_.y == msz.y &&
        layoutSsz_.x == ssz.x && layoutSsz_.y == ssz.y) {
        repositioning_ = false;
        return;
    }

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
    layoutScale_ = s;
    layoutImgSize_ = dui::Vec2{ imagePx_.w, imagePx_.h };
    layoutTool_ = tool_;
    layoutShowSub_ = showSub;
    layoutMsz_ = msz;
    layoutSsz_ = ssz;
    layoutValid_ = true;
    repositioning_ = false;
}

void PinnedWindow::OnStateChanged() { RepositionChrome(); }

// 撤销 / 重做等：只改形状 → 刷新马赛克下垫图并重绘形状层
void PinnedWindow::ApplyDoc() { RefreshShapes(); }

void PinnedWindow::RefreshShapes() {
    if (!shapeLayer_) return;
    // 马赛克/橡皮擦手势（画草稿 / 拖拽移动缩放已有元素）：草稿与被拖拽的那一条
    // 切粉色轮廓，其余已提交形状保持真实渲染；跳过下垫图重建，松手再重建
    //（与 MainWindow 同一套逻辑）。
    const bool gesture = drawing_ || drag_.moving || drag_.resizing;
    if (gesture) {
        previewShapes_ = true;
        shapeLayer_->SetPreview(true);
        shapeLayer_->SetPreviewIndex(
            (drag_.moving || drag_.resizing) ? drag_.selected : -1);
        shapeLayer_->InvalidatePaint();
        return;
    }
    if (previewShapes_) {
        previewShapes_ = false;
        shapeLayer_->SetPreview(false);
        shapeLayer_->SetPreviewIndex(-1);
        mosaicUnderlays_.valid = false;   // 手势期间的形状变化全部走这次重建
    }
    // 马赛克采样计入其下方已绘元素：离屏渲染"底图 + 该马赛克之前的形状"作采样纹理
    //（公共层按缓存键判断是否要重建）。
    const bool ready = image_ && !doc_.base.empty() && image_->TextureId() != 0;
    sc::RebuildMosaicUnderlays(mosaicUnderlays_, *this, shapeLayer_, ready,
                               image_ ? image_->TextureId() : 0, doc_.base.w, doc_.base.h,
                               dui::Vec2{ 0.f, 0.f }, doc_.shapes);
    shapeLayer_->InvalidatePaint();
}

const ToolStyle* PinnedWindow::ToolStyleOrNull() const {
    if (!subToolbar_) return nullptr;
    styleCache_ = subToolbar_->Style();
    return &styleCache_;
}

void PinnedWindow::SetTool(sc::Tool tool) {
    tool_ = tool;
    subToolbar_->SetTool(tool);
    ClearShapeSelection();
    RepositionChrome();
}

void PinnedWindow::ClearShapeSelection() {
    sc::ResetShapeDrag(drag_);
    UpdateShapeOverlay();
}

void PinnedWindow::UpdateShapeOverlay() {
    if (!shapeOverlay_) return;
    const int count = static_cast<int>(doc_.shapes.size());
    // 夹点 / 包围盒的显示目标：
    //   · 拖动 / 缩放某元素过程中 → 显示正在操作的元素（drag_.selected），不随移动中
    //     指针命中变化而闪烁或消失；
    //   · 空闲时 → 显示 drag_.hover。hover 只在**展开子工具栏**（选了非文本工具）时才
    //     会被 UpdateHover 计算，无工具时恒为 -1 → 夹点不显示（此时绘图区只拖窗口）。
    // 文本工具 / 文本编辑 / 正在画新标记时不显示。
    int idx = -1;
    if (drag_.moving || drag_.resizing) {
        idx = drag_.selected;
    } else if (!text_.editing && !drawing_ && tool_ != sc::Tool::Text) {
        idx = drag_.hover;
    }
    if (idx < 0 || idx >= count) {
        shapeOverlay_->handles.clear();
        shapeOverlay_->showHandles = false;
        shapeOverlay_->Set(dui::Prop::Visible, false);
        return;
    }
    const sc::Shape& sh = doc_.shapes[idx];
    const sc::ShapeView view = ShapeXform();
    shapeOverlay_->selDip = view.ToDip(sh.Bounds());
    // 夹点与截图窗口共用同一份 sc::ShapeDraggersDip：箭头/直线/涂抹模式马赛克/橡皮 2
    //（起终点）、序号 3（圆心/嘴尖/对面中点）、矩形/椭圆/矩形模式马赛克/橡皮 8（包围盒）、
    // 文本 0（只能整体拖动）。
    // 空夹点时 showHandles 必须为 false，否则 Overlay 会退回默认 8 个包围盒夹点。
    shapeOverlay_->handles = sc::ShapeDraggersDip(sh, view);
    shapeOverlay_->showHandles = !shapeOverlay_->handles.empty();
    shapeOverlay_->Set(dui::Prop::Visible, true);
    shapeOverlay_->UpdateLabel(Scale());
    shapeOverlay_->InvalidatePaint();
}

// 悬停判定（对齐截图窗口的夹点逻辑）：鼠标压在已绘元素的路径（边框 / 笔画）或夹点盒上
// → 记住它并显示夹点；移出 → 清掉并隐藏。只在展开子工具栏（tool_ 非 None / 非 Text）
// 时才判定 —— 无工具时绘图区只拖窗口，不命中任何形状。
// 拖动窗口 / 画新标记 / 拖拽或缩放已有元素 / 文本编辑期间不重算（保持当前悬停目标，
// 拖动结束后指针仍在元素上时夹点保持显示，移开再隐藏）。
void PinnedWindow::UpdateHover(dui::Vec2 posDip) {
    if (movingWindow_ || drawing_ || drag_.moving || drag_.resizing || text_.editing) return;
    int idx = -1;
    // 只有展开子工具栏（选了工具）时才允许操作已有元素；无工具时绘图区只拖窗口。
    if (tool_ != sc::Tool::None && tool_ != sc::Tool::Text)
        idx = sc::HitShapeHoverAt(doc_.shapes, ShapeXform(), posDip, Scale());
    if (idx == drag_.hover) return;
    drag_.hover = idx;
    UpdateShapeOverlay();
    UpdateCursor(posDip);
}

void PinnedWindow::UpdateCursor(dui::Vec2 posDip) {
    if (!image_) return;
    dui::Cursor c = dui::Cursor::Arrow;
    if (drag_.moving) c = dui::Cursor::SizeAll;
    else if (drag_.resizing) {
        c = sc::BoxResizeShape(drag_.backup) ? HandleCursor(drag_.handle)
                                             : dui::Cursor::SizeAll;
    }
    else if (tool_ != sc::Tool::Text && tool_ != sc::Tool::None && drag_.hover >= 0) {
        // 展开子工具栏且悬停在已绘元素上：包围盒夹点 = 调尺寸（光标按把手方向变，
        // 对齐截图窗口），端点/锚点夹点 = 移动光标（拖起来都是挪锚点），其他位置 = 移动。
        const int h = shapeOverlay_ ? shapeOverlay_->HitHandle(posDip, 7.f) : -1;
        if (h >= 0 && drag_.hover < static_cast<int>(doc_.shapes.size()) &&
            sc::BoxResizeShape(doc_.shapes[drag_.hover])) {
            c = HandleCursor(h);
        } else {
            c = dui::Cursor::SizeAll;
        }
    }
    else if (tool_ == sc::Tool::Text) c = dui::Cursor::IBeam;
    else if (tool_ != sc::Tool::None) c = dui::Cursor::Crosshair;
    // 未选工具（子工具栏关闭）时整个图像区 = 移动光标，按下始终拖拽移动整个钉图窗口。
    else c = dui::Cursor::SizeAll;
    // 指针命中图层是形状层 / 把手层（盖在图像上），光标要设在它们身上才生效。
    image_->Set(dui::Prop::Cursor, c);
    if (shapeLayer_) shapeLayer_->Set(dui::Prop::Cursor, c);
    if (shapeOverlay_) shapeOverlay_->Set(dui::Prop::Cursor, c);
}

void PinnedWindow::DeleteSelectedShape() {
    if (drag_.selected < 0 || text_.editing) return;
    sc::RemoveShapeAt(drag_, doc_, drag_.selected);   // 内部收掉过期索引 + 触发形状层重绘
    ClearShapeSelection();
    ApplyDoc();
}

void PinnedWindow::CommitShapeEdit() {
    sc::EndShapeDrag(drag_, doc_);
    ApplyDoc();
    UpdateShapeOverlay();
}

void PinnedWindow::CopyColor(bool hex, bool rgb, bool cmyk) {
    POINT cur{}; ::GetCursorPos(&cur);
    const auto b = BoundsPx();
    const dui::Vec2 ip = ShapeXform().ToShapePx(dui::Vec2{
        float(cur.x - b.x) / Scale(), float(cur.y - b.y) / Scale() });
    auto [r, g, b2] = doc_.base.GetRGB(int(ip.x), int(ip.y));
    sc::CopyColorText(r, g, b2, hex, rgb, cmyk);
    // 取色完成即退出：与复制图片 / 保存一致，复制颜色后关闭本窗口（最后一个窗口则退出进程）。
    Close();
}

void PinnedWindow::CopyMousePos() {
    sc::CopyMousePosText();
    Close();
}

// 文本 / 序号编辑：全部委托公共层 sc::StartTextEdit / sc::CommitTextEdit /
// sc::TextEditorEdgeDown（两个窗口同一份实现），这里只提供坐标换算、界面元素
// （Root / image_ / shapeLayer_）与收尾刷新。
void PinnedWindow::StartTextInput(dui::Vec2 posImg, int existingShape, dui::Vec2 clickDip) {
    if (doc_.base.empty()) return;
    sc::StartTextEdit(text_, Root(), image_, doc_, ShapeXform(), Scale(),
                      ToolStyleOrNull(), shapeLayer_, posImg, existingShape, clickDip,
                      [this] { CommitTextInput(); },
                      [this](dui::PointerEvent& e) { return OnTextEditorDown(e); });
}

// 编辑中压在多行编辑框边缘带：提交（文字画回画布）并转入拖动移动。
bool PinnedWindow::OnTextEditorDown(dui::PointerEvent& e) {
    if (!sc::TextEditorEdgeDown(text_, e, doc_, [this] { CommitTextInput(); }, drag_)) return false;
    UpdateShapeOverlay();
    return true;
}

void PinnedWindow::CommitTextInput() {
    sc::CommitTextEdit(text_, Root(), image_, doc_, ToolStyleOrNull(), Scale(), shapeLayer_,
                       [this] { ApplyDoc(); UpdateShapeOverlay(); });
}

// 保存 / 复制：离屏合成 + 写出 / 写剪贴板都走公共层（sc::ComposeAndSave /
// sc::ComposeAndCopy），这里只提供纹理参数、窗口自己的保存对话框（带对话框深度
// 计数：弹窗期间宿主失活不清编辑控件焦点）与成功后的退出码 / 关窗。
void PinnedWindow::DoSave() {
    if (!image_) return;
    const bool ok = sc::ComposeAndSave(*this, doc_, image_->TextureId(), image_->TextureId(),
                                       doc_.base.w, doc_.base.h, dui::Vec2{ 0.f, 0.f },
                                       [this](const dui::SaveFileOptions& o) { return SaveFile(o); });
    if (ok) {
        sc::SetExitCode(sc::kExitSaveFile);
        Close();
    }
}

void PinnedWindow::DoCopy() {
    if (!image_) return;
    if (sc::ComposeAndCopy(*this, doc_, image_->TextureId(), image_->TextureId(),
                           doc_.base.w, doc_.base.h, dui::Vec2{ 0.f, 0.f })) {
        sc::SetExitCode(sc::kExitCopyClipboard);
        Close();
    }
}

void PinnedWindow::OnImageDown(dui::PointerEvent& e) {
    if (text_.editing) return;
    if (e.button == dui::PointerButton::Right) { e.handled = true; return; }
    // 结束编辑的那次点击只收尾（blur 已在指针派发前提交，靠提交时间戳识别）。
    if (::GetTickCount64() - text_.commitTick < 100) { e.handled = true; return; }
    image_->SetCapture();

    if (tool_ != sc::Tool::None) {
        // 有工具时压在已绘元素上 = 编辑该元素（对齐 MainWindow：悬停态已在夹点上
        // 按下 = 调尺寸；压在元素路径上按下 = 移动整个元素），否则才开始画新标记。
        if (tool_ != sc::Tool::Text) {
            const int idx0 = (drag_.hover >= 0 && drag_.hover < static_cast<int>(doc_.shapes.size()))
                                 ? drag_.hover
                                 : sc::HitShapePathAt(doc_.shapes, ShapeXform(), e.pos, Scale());
            if (idx0 >= 0) {
                if (shapeOverlay_ && drag_.hover == idx0) {
                    const int hh = shapeOverlay_->HitHandle(e.pos, 7.f);
                    if (hh >= 0) {
                        sc::BeginShapeResize(drag_, idx0, hh, doc_.shapes, e.pos);
                        UpdateShapeOverlay();
                        e.handled = true;
                        return;
                    }
                }
                const ULONGLONG now = ::GetTickCount64();
                const bool dblClick = (drag_.lastDownIdx == idx0 && now - drag_.lastDownTick < 400);
                drag_.lastDownTick = now;
                drag_.lastDownIdx = idx0;
                drag_.hover = idx0;
                drag_.selected = idx0;
                if (dblClick && (doc_.shapes[idx0].tool == sc::Tool::Text ||
                                 doc_.shapes[idx0].tool == sc::Tool::Number)) {
                    StartTextInput({ float(doc_.shapes[idx0].x0), float(doc_.shapes[idx0].y0) }, idx0, e.pos);
                    e.handled = true;
                    return;
                }
                sc::BeginShapeMove(drag_, idx0, doc_.shapes, e.pos);
                UpdateShapeOverlay();
                e.handled = true;
                return;
            }
        }
        ClearShapeSelection();
        const dui::Vec2 ip = ShapeXform().ToShapePx(e.pos);
        if (tool_ == sc::Tool::Text) { StartTextInput(ip); e.handled = true; return; }
        drawing_ = true;
        sc::BeginDraft(draft_, tool_, ToolStyleOrNull(), Scale(), doc_.numberCounter, ip,
                       sc::StrokeModeFor(tool_, ToolStyleOrNull()),
                       (::GetKeyState(VK_SHIFT) & 0x8000) != 0);
        if (shapeLayer_) shapeLayer_->SetDraft(&draft_);   // 草稿交给形状层实时预览
        RefreshShapes();   // 草稿是马赛克 → 生成它的下垫采样纹理
        e.handled = true;
        return;
    }

    // 子工具栏关闭（无工具）时禁止拖拽/缩放已有元素：双击文本/序号仍可进入编辑，
    // 其余任意位置（含元素上方）按下拖动都只移动整个钉图窗口。
    {
        const ULONGLONG now = ::GetTickCount64();
        const bool dbl = now - lastClickTick_ < 400 &&
                         std::fabs(e.pos.x - lastClickPos_.x) <= 4.f &&
                         std::fabs(e.pos.y - lastClickPos_.y) <= 4.f;
        lastClickTick_ = now;
        lastClickPos_ = e.pos;
        const int hit = sc::HitShapeAt(doc_.shapes, ShapeXform(), e.pos);
        const bool textShape = hit >= 0 &&
            (doc_.shapes[hit].tool == sc::Tool::Text || doc_.shapes[hit].tool == sc::Tool::Number);
        if (dbl) {
            // 双击钉图 = 复制（含已绘元素）到剪切板，与工具栏复制按钮同一条 DoCopy 路径。
            // 文本/序号的双击进入文字编辑。
            if (textShape) {
                StartTextInput({ float(doc_.shapes[hit].x0), float(doc_.shapes[hit].y0) }, hit, e.pos);
            } else {
                DoCopy();
            }
            e.handled = true;
            return;
        }
    }
    ClearShapeSelection();
    // 左键拖动整个钉窗（原项目 WinPin 的行为）。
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
        // 拖窗只移窗口：子元素布局只与钉图尺寸 / DPI 有关，与窗口屏幕坐标无关，
        // 尺寸未变时用 MoveToPx 仅改位置（不触发 WM_SIZE，也就不重排任何子元素）。
        // 只在跨 DPI 显示器（Scale 变了）或尺寸真变了时回退完整重排。
        const float s = Scale();
        EnsureToolbarSizes(s);
        const bool showSub = subToolbar_ && tool_ != sc::Tool::None;
        const dui::Rect want = DesiredBounds(msz_, showSub, ssz_);
        const dui::Rect actual = BoundsPx();
        const bool sizeSame = std::lround(want.w) == std::lround(actual.w) &&
                              std::lround(want.h) == std::lround(actual.h);
        if (sizeSame && layoutValid_ && layoutScale_ == s) {
            repositioning_ = true;   // 拖动中若系统插进来 WM_SIZE/OnStateChanged，先挡掉
            MoveToPx(want.x, want.y);
            repositioning_ = false;
            if (Scale() != s) RepositionChrome();   // 移到别的 DPI 显示器：完整重排
        } else {
            RepositionChrome();
        }
        e.handled = true;
        return;
    }
    if (drag_.moving) {
        sc::DragShapeMove(drag_, doc_.shapes, ShapeXform(), e.pos);
        ApplyDoc();          // 标记直接改 shapes：只重绘形状层
        UpdateShapeOverlay();
        e.handled = true;
        return;
    }
    if (drag_.resizing) {
        sc::DragShapeResize(drag_, doc_.shapes, ShapeXform(), e.pos,
                            (::GetKeyState(VK_SHIFT) & 0x8000) != 0);
        ApplyDoc();          // 标记直接改 shapes：只重绘形状层
        UpdateShapeOverlay();
        e.handled = true;
        return;
    }
    if (!drawing_) return;
    sc::UpdateDraft(draft_, ShapeXform().ToShapePx(e.pos),
                    (::GetKeyState(VK_SHIFT) & 0x8000) != 0,
                    sc::StrokeModeFor(tool_, ToolStyleOrNull()));
    ApplyDoc();          // 草稿由形状层实时画：只重绘形状层
    e.handled = true;
}

void PinnedWindow::OnImageUp(dui::PointerEvent& e) {
    if (image_->HasCapture()) image_->ReleaseCapture();
    movingWindow_ = false;
    if (drag_.moving || drag_.resizing) {
        CommitShapeEdit();   // 内部 sc::EndShapeDrag 收尾拖拽状态并记撤销
        e.handled = true;
        return;
    }
    if (!drawing_) return;
    drawing_ = false;
    if (sc::DraftIsValid(draft_)) doc_.AddShape(draft_);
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
    if (doc_.base.empty() || text_.editing || drawing_ || drag_.moving || drag_.resizing ||
        movingWindow_ || repositioning_)
        return;
    const float s = Scale();
    const float bp = std::round(kBorder * s);
    const float bDip = bp / s;
    const float iw = std::max(1.f, imagePx_.w / s);
    const float ih = std::max(1.f, imagePx_.h / s);
    if (e.pos.x < bDip || e.pos.x > bDip + iw || e.pos.y < bDip || e.pos.y > bDip + ih) return;

    // 每格滚轮缩放 10%（向上放大、向下缩小）。不限制最大放大倍率；只受窗口
    // 最大跟踪尺寸（maxTrackSize = 16384，D3D11 纹理上限）约束，避免 SetWindowPos
    // 被系统截断。工具栏条尺寸与显示器工作区用于缩放后把工具栏拉回可见区。
    constexpr float kMinPx = 16.f;
    constexpr float kMaxWinPx = 16384.f;
    const float minK = std::max(kMinPx / imagePx_.w, kMinPx / imagePx_.h);

    EnsureToolbarSizes(s);
    const auto msz = msz_;
    const bool showSub = subToolbar_ && tool_ != sc::Tool::None;
    const auto ssz = ssz_;
    const float barW = std::max(msz.x, showSub ? ssz.x : 0.f) * s;
    const float groupH = msz.y + (showSub ? kBarInnerGap + ssz.y : 0.f);
    const float footerH = (kBarGap + groupH + kBarPad) * s;
    const float fitImgW = std::max(kMinPx, kMaxWinPx - bp * 2.f);
    const float fitImgH = std::max(kMinPx, kMaxWinPx - bp * 2.f - footerH);
    const float maxK = std::min(fitImgW / imagePx_.w, fitImgH / imagePx_.h);
    MONITORINFO mi{}; mi.cbSize = sizeof(mi);
    const HWND hwnd = NativeHandle();
    const bool haveWork = hwnd != nullptr &&
        ::GetMonitorInfoW(::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    e.handled = true;   // 即使已到缩放极限也消费掉
    if (maxK < minK) return;
    const float k = std::clamp(std::pow(1.1f, e.delta), minK, maxK);
    if (std::fabs(k - 1.f) < 1e-4f) return;

    // 指针相对图像原点（左上角）的物理像素偏移；缩放后保持不变。
    const float dx = e.pos.x * s - bp;
    const float dy = e.pos.y * s - bp;
    // 宽高比严格保持底图比例：若宽、高各自 round，连续缩放会累积比例误差
    // （最多偏出 1px 以上）。DUI 的 Image 按 contain 居中显示，偏出的那一维会被
    // 左右/上下平分后再 SnapPx 取整到一侧，表现就是某条蓝边比其他边粗 1px。
    // 这里从较小边推导较大边，使比例误差始终 ≤ 0.5 物理像素，取整后四边等宽。
    const float baseW = float(doc_.base.w);
    const float baseH = float(doc_.base.h);
    const bool wide = baseW >= baseH;
    const auto derive = [&](float wantW, float wantH) -> dui::Vec2 {
        if (wide) {
            const float h = std::max(1.f, std::round(wantH));
            return dui::Vec2{ std::max(1.f, std::round(h * baseW / baseH)), h };
        }
        const float w = std::max(1.f, std::round(wantW));
        return dui::Vec2{ w, std::max(1.f, std::round(w * baseH / baseW)) };
    };
    dui::Vec2 dim = derive(imagePx_.w * k, imagePx_.h * k);
    float nw = dim.x;
    float nh = dim.y;
    // 夹在窗口最大尺寸内（取整可能多出 1px，且避免到顶后来回抖动）；
    // 夹住一边时另一边按原宽高比同步收缩，不把图像拉变形。
    if (k > 1.f) {
        const float maxW = std::floor(fitImgW);
        const float maxH = std::floor(fitImgH);
        if (wide) {
            const float maxNh = std::max(1.f,
                std::min(maxH, std::floor(maxW * baseH / baseW)));
            if (nh > maxNh) {
                dim = derive(maxW, maxNh);
                nw = dim.x;
                nh = dim.y;
            }
        } else {
            const float maxNw = std::max(1.f,
                std::min(maxW, std::floor(maxH * baseW / baseH)));
            if (nw > maxNw) {
                dim = derive(maxNw, maxH);
                nw = dim.x;
                nh = dim.y;
            }
        }
        if (nw <= imagePx_.w && nh <= imagePx_.h) return;   // 已到上限（两个方向都不能再变大）
    }
    if (nw == imagePx_.w && nh == imagePx_.h) return;
    imagePx_ = dui::Rect{
        std::round(imagePx_.x + dx * (1.f - k)),
        std::round(imagePx_.y + dy * (1.f - k)),
        nw,
        nh,
    };
    // 以指针为锚放大时窗口左上角会被推到屏幕外，贴在窗口左下角的工具栏随之
    // 移出可见区。平移窗口（即平移 imagePx_）把窗口的可见部分拉回工作区内：
    // 工具栏始终可见；窗口比工作区大时，底部（工具栏）贴工作区底缘、左侧贴左缘。
    if (haveWork) {
        const dui::Rect want = DesiredBounds(msz, showSub, ssz);
        const RECT& work = mi.rcWork;
        float shiftX = 0.f, shiftY = 0.f;
        if (want.x < float(work.left)) shiftX = float(work.left) - want.x;
        else if (want.x + barW > float(work.right))
            shiftX = std::max(float(work.left), float(work.right) - barW) - want.x;
        const float bottom = want.y + want.h;
        if (bottom > float(work.bottom)) shiftY = float(work.bottom) - bottom;
        else if (bottom - footerH < float(work.top))
            shiftY = float(work.top) + footerH - bottom;
        imagePx_.x += shiftX;
        imagePx_.y += shiftY;
    }
    RepositionChrome();
}

bool PinnedWindow::OnKey(dui::KeyEvent& e) {
    // 文本编辑中按键归编辑器（复制文字、删除、撤销输入等），不抢。
    if (text_.editing) return false;
    if (!e.ctrl) {
        if ((e.key == VK_DELETE || e.key == VK_BACK) && drag_.selected >= 0) {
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
