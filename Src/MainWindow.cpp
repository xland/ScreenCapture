#include "pch.h"
#include "MainWindow.h"
#include "CustomPrograms.h"
#include "WindowHighlight.h"

namespace {
// 坐标口径：全屏窗口原点、客户区原点、整屏底图(screen_)原点三者都对齐"虚拟桌面原点"，
// 因此"客户区 DIP → 图像物理像素"只需乘 scale，不应再加减窗口原点。
// 注意：形状坐标是相对**形状坐标系原点**（shapeAnchorPx_，拖选区期间不逐帧平移）
// 的图像像素；客户区 DIP ↔ 形状坐标统一走 ShapeXform()（含 DPI 缩放与拖选区偏移）。
inline dui::Rect ClientToImageRect(const dui::Rect& r, float s) {
    return { r.x * s, r.y * s, r.w * s, r.h * s };
}
// 屏幕全局物理像素 → 图像物理像素（减去窗口原点）。
inline dui::Vec2 ScreenToImage(dui::Vec2 scr, const dui::Rect& winBoundsPx) {
    return { scr.x - winBoundsPx.x, scr.y - winBoundsPx.y };
}

// 选区/形状改变后，重裁底图并把已有标记平移到新坐标系，避免标记丢失。
// 形状坐标锚在**屏幕绝对位置**上：形状坐标 = 选区图像坐标，所以选区原点变了
// 就要把形状按 (旧原点 - 新原点) 平移，屏幕位置不变（马赛克路径不会跟着选区跑）。
void RebaseDoc(EditorDoc& doc, const sc::Raster& screen, const dui::Rect& newSelPx) {
    sc::Raster crop = sc::Raster::Crop(screen, int(newSelPx.x), int(newSelPx.y),
                                       int(newSelPx.w), int(newSelPx.h));
    if (crop.empty()) return;
    doc.base.Assign(crop);
    doc.Commit();
    // 底图换了 → 形状层要重新拿底图纹理（调用方负责刷新）
}
}

MainWindow::MainWindow()
    : dui::Window(dui::WindowOptions{
          .title = L"截图",
          .frameless = true,
          .transparent = true,          // 透明起步，避免首帧前的黑底闪一下
          .center = false,
          .resizable = false,
          .doubleClickMaximize = false,
          .topmost = true,
          .toolWindow = true,
          .excludeFromCapture = false,  // 允许被 PrintScreen 等截屏拍摄到
          .corner = dui::WindowCorner::NoRound,   // 本工具所有窗口都不带圆角
      }) {}

void MainWindow::OnCreate() {
    // 自定义绘制程序必须在首帧渲染前启用：AddWindow 会在 Show 之前先渲染并
    // Present 首帧（否则窗口会先显示一块白色占位再被内容替换），底图走的是
    // sc.image 程序，晚启用会让首帧丢失图像。
    {
        dui::String err;
        if (!sc::EnableCustomPrograms(*this, err)) {
            OutputDebugStringW((L"[ScreenCapture] custom programs failed: " + err + L"\n").c_str());
        }
    }
    const dui::Rect vb = dui::Screen::VirtualBounds();
    virtual_ = vb;
    SetBoundsPx(vb);

    dui::Panel* root = Root();
    // 透明窗口下不再铺不透明黑底；底图 shot_ 就绪后会铺满整个客户区。
    root->SetStyle(dui::Style());

    const dui::Vec2 clientDip = ClientSizeDip();
    auto* canvas = root->AddChild<dui::Panel>(dui::Style()
        .Width(clientDip.x).Height(clientDip.y).FlexShrink(0.f));
    canvas_ = canvas;
    shot_ = canvas->AddChild<BitmapImage>(dui::Style()
        .Width(clientDip.x).Height(clientDip.y).FlexShrink(0.f));
    mark_ = canvas->AddChild<BitmapImage>(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
        .Width(1.f).Height(1.f).ZIndex(1).Visible(false));
    // 形状层：画所有标记（GPU）。ZIndex 1 → 在底图 mark_(1) 之上、遮罩 overlay(2)
    // 之下：绘制的元素永远被选区遮罩压住（选区外会被遮罩变暗，这是预期）。
    // 不加 Overflow(Hidden)：形状层的矩形只是"图像显示矩形"，不是绘制裁剪框；
    // 标记既要画在选区内，也要画在选区外（选区外只是不保存到导出图像）。
    shapeLayer_ = canvas->AddChild<ShapeLayer>(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
        .Width(1.f).Height(1.f).ZIndex(1).Visible(false));
    shapeLayer_->SetDoc(&doc_);
    // 标记的任何变化（增删改 / 撤销重做 / 选区变化）都走这里 → 只重绘形状层
    doc_.onChanged = [this] { RefreshShapes(); };
    overlay_ = canvas->AddChild<Overlay>(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
        .Width(clientDip.x).Height(clientDip.y).ZIndex(2));
    // 选中形状的把手单独一层，避免把遮罩/选区蓝框移到形状包围盒上。
    shapeOverlay_ = canvas->AddChild<Overlay>(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
        .Width(clientDip.x).Height(clientDip.y).ZIndex(3).Visible(false));
    shapeOverlay_->drawMask = false;
    shapeOverlay_->showLabel = false;
    shapeOverlay_->showHandles = true;

    // 取景放大镜：主窗口内的绝对定位元素（不再是独立窗口），ZIndex 4 最上层。
    picker_ = canvas->AddChild<Picker>(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
        .Width(1.f).Height(1.f).ZIndex(4).Visible(false));

    canvas->SetFocusable(true);
    dui::SetFocus(canvas);
    // 框选阶段全程十字光标（UpdateCursor 只在 Marking 阶段跑，这里给基础值；
    // DUI 按"命中元素沿父链就近取"解析光标，设在 canvas 上各覆盖层都能取到）。
    canvas->Set(dui::Prop::Cursor, dui::Cursor::Crosshair);
    canvas->OnPointerDown(this, &MainWindow::OnCanvasDown);
    canvas->OnPointerMove(this, &MainWindow::OnCanvasMove);
    canvas->OnPointerUp(this, &MainWindow::OnCanvasUp);
    canvas->OnWheel(this, &MainWindow::OnCanvasWheel);
    canvas->OnKeyDown([this](dui::KeyEvent& e) { OnKey(e); }, dui::Phase::Tunnel);

    toolbar_ = root->AddChild<MainToolbar>();
    subToolbar_ = root->AddChild<SubToolbar>();
    toolbar_->SetShown(false);
    toolbar_->onTool = [this](sc::Tool t) {
        tool_ = t;
        subToolbar_->SetTool(t);
        ClearShapeSelection();
        LayoutToolbar();
    };
    toolbar_->onPin = [this] { DoPin(); };
    toolbar_->onSave = [this] { DoSave(); };
    toolbar_->onCopy = [this] { DoCopy(); };
    toolbar_->onUndo = [this] { if (doc_.Undo()) { ClearShapeSelection(); ApplyDoc(); } };
    toolbar_->onRedo = [this] { if (doc_.Redo()) { ClearShapeSelection(); ApplyDoc(); } };

    // 文本/序号编辑器不再常驻：StartTextInput 按需创建（多行 TextArea / 单行
    // TextBox），CommitTextInput 读回文字、销毁编辑器、把文字交给形状层。
    GrabScreen();
}

void MainWindow::GrabScreen() {
    const dui::Rect vb = dui::Screen::VirtualBounds();
    screen_ = sc::Raster::CaptureScreen(vb);
    shot_->Set(screen_);
    RefreshBase();
}

// 底图变了才重新上传（选区确认 / 调整）。框选（Selecting）阶段不走这里 —— 预览
// 走 PreviewSelectionCrop（拖选区期间不每步重裁重传整张图），这里只把 mark_ /
// 形状层藏起来。
// 拖动标记时不走这里 —— 否则每帧重传整张图，白费。
void MainWindow::RefreshBase() {
    if (!shot_ || !mark_) return;
    if (stage_ == Stage::Selecting) {
        mark_->Set(dui::Prop::Visible, false);
        if (shapeLayer_) shapeLayer_->Set(dui::Prop::Visible, false);
        return;
    }
    mark_->Set(doc_.base);
    mark_->Set(dui::Prop::Visible, true);
    dispBaseW_ = doc_.base.w;      // 当前显示的底图尺寸（形状层适配要用它）
    dispBaseH_ = doc_.base.h;
    if (shapeLayer_) {
        // 马赛克 / 橡皮擦采样**整屏截图**：选区外的坐标也落在纹理内 → 方块颜色
        // 在选区外同样正常（之前采样选区裁剪图，越界被 Clamp 成一片边缘色）。
        SyncShapeSourceTexture();
        shapeLayer_->Set(dui::Prop::Visible, true);
    }
    LayoutLayers();
    RefreshShapes();   // 底图纹理 / 选区变了 → 马赛克下垫图跟着刷新
}

// 标记变了：只让形状层重绘（GPU），底图与纹理都不动。
void MainWindow::RefreshShapes() {
    if (!shapeLayer_) return;
    // 马赛克/橡皮擦手势（画草稿 / 拖拽移动缩放已有元素）：草稿与被拖拽的那一条
    // 切粉色轮廓，其余已提交形状保持真实渲染；跳过下垫图重建 —— 手势期间不影响
    // 显示，松手再重建。拖马赛克时旧实现每个鼠标事件都重建一次（审查报告 P0-2）。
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
    // 马赛克采样要计入它下方已绘的元素（文本 / 矩形 / 椭圆等）：离屏渲染
    // "底图 + 该马赛克之前的全部形状"作为它的采样纹理（按缓存键判断是否要重建）。
    const bool ready = stage_ == Stage::Marking && mark_ && shot_ && !doc_.base.empty() &&
                       mark_->TextureId() != 0 && shot_->TextureId() != 0;
    sc::RebuildMosaicUnderlays(mosaicUnderlays_, *this, shapeLayer_, ready,
                               shot_ ? shot_->TextureId() : 0, screen_.w, screen_.h,
                               SelOriginPx(), doc_.shapes);
    shapeLayer_->InvalidatePaint();
}

void MainWindow::PreviewSelectionCrop() {
    if (!mark_ || !overlay_) return;
    // 拖选区（移动 / 缩放）期间的预览：不再每步重新裁剪底图。大选区（窗口高亮
    // 单击选中的往往是大窗口甚至近整屏）每个鼠标事件都 Crop 一张整块位图 + 复制
    // + 重传整张纹理，拖动会明显卡顿。选区内部本来就有底层整屏截图 shot_
    // （与裁剪图逐像素一致），只需藏起 mark_、遮罩罩住选区外；松开后在
    // OnCanvasUp 里 RebaseDoc + RefreshBase 换上真正的裁剪图并恢复 mark_。
    const dui::Rect sp = SelPx();
    dispBaseW_ = int(sp.w);
    dispBaseH_ = int(sp.h);
    // 拖选区期间形状不逐帧平移（锚在 shapeAnchorPx_），马赛克/橡皮擦的采样原点
    // 也不变 → SyncShapeSourceTexture 稳态下不重复下发。
    SyncShapeSourceTexture();
    LayoutLayers();
    mark_->Set(dui::Prop::Visible, false);
}

void MainWindow::SyncShapeSourceTexture() {
    if (!shapeLayer_ || !shot_) return;
    const uint32_t tex = shot_->TextureId();
    const dui::Vec2 org = SelOriginPx();
    if (srcTexOriginValid_ && srcTexId_ == tex &&
        srcTexOriginPx_.x == org.x && srcTexOriginPx_.y == org.y) {
        return;
    }
    shapeLayer_->SetSourceTexture(tex, screen_.w, screen_.h, org);
    srcTexId_ = tex;
    srcTexOriginPx_ = org;
    srcTexOriginValid_ = true;
}

// 撤销 / 重做：只改形状，底图不变 → 只重绘形状层
void MainWindow::ApplyDoc() { RefreshShapes(); }

void MainWindow::LayoutLayers() {
    if (!mark_ || !overlay_) return;
    const float s = Scale();
    const dui::Vec2 clientDip = ClientSizeDip();
    // overlay_ / shapeOverlay_ 铺满整个客户区：只随客户区 DIP 尺寸变。拖选区每帧
    // 调 LayoutLayers 时尺寸不变，跳过这两次 SetStyle（每次都会标脏布局）。
    if (!layersStyleValid_ || layersClientDip_.x != clientDip.x ||
        layersClientDip_.y != clientDip.y) {
        overlay_->SetStyle(dui::Style()
            .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
            .Width(clientDip.x).Height(clientDip.y).ZIndex(2));
        shapeOverlay_->SetStyle(dui::Style()
            .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
            .Width(clientDip.x).Height(clientDip.y).ZIndex(3));
        layersClientDip_ = clientDip;
        layersStyleValid_ = true;
    }
    UpdateShapeOverlay();  // SetStyle 会重置 Visible，这里按选中状态恢复
    if (stage_ != Stage::Marking) return;
    const dui::Rect sp = SelPx();
    // 图像元素的内容盒（DIP，客户区绝对）= 选区
    const dui::Rect content{ sp.x / s, sp.y / s, sp.w / s, sp.h / s };
    mark_->SetStyle(dui::Style()
        .Position(dui::Position::Absolute)
        .Left(content.x).Top(content.y)
        .Width(content.w).Height(content.h).ZIndex(1));
    if (shapeLayer_) {
        // 底图的实际显示矩形（object-fit: contain 适配后）；形状层与之重合 →
        // 标记与底图严丝合缝。矩形只是定位基准，**不裁剪**：选区外的标记照常画。
        // ZIndex 保持 1 < overlay(2)：绘制元素永远在选区遮罩下面。
        // 用**当前显示的**底图尺寸（拖选区时是预览裁剪图）算适配：doc_.base
        // 还是旧尺寸时 contain 会把底图居中，形状就会在拖拽中漂移。
        const int baseW = dispBaseW_ > 0 ? dispBaseW_ : doc_.base.w;
        const int baseH = dispBaseH_ > 0 ? dispBaseH_ : doc_.base.h;
        const sc::BaseImageFit fit = sc::FitBaseImage(content, baseW, baseH, s);
        shapeLayer_->SetStyle(dui::Style()
            .Position(dui::Position::Absolute)
            .Left(fit.dstDip.x).Top(fit.dstDip.y)
            .Width(fit.dstDip.w).Height(fit.dstDip.h).ZIndex(1));
        shapeLayer_->Set(dui::Prop::Visible, true);   // SetStyle 会重置 Visible
        // 图像左上角（客户区物理像素）与显示缩放（1 图像像素 = 多少物理像素）。
        // 拖选区期间形状坐标仍锚在 shapeAnchorPx_（未平移），映射原点要加上
        // 累计偏移（ShapeShiftPx），形状的屏幕绝对位置才不动。
        const dui::Vec2 shift = ShapeShiftPx();
        shapeLayer_->SetMapping(
            dui::Vec2{ fit.dstDip.x * s + shift.x * fit.pxPerImagePx,
                       fit.dstDip.y * s + shift.y * fit.pxPerImagePx },
            fit.pxPerImagePx);
    }
}

// 选区（客户区物理像素）：对齐到**整数像素**。裁剪图按整数像素取，显示框
// 也按整数像素放 —— 若保留亚像素，裁剪原点每帧在 0~1px 间跳，选区里的图像
// 看起来就会抖（马赛克这种贴上去的内容会把这点抖动放大得很明显）。
dui::Rect MainWindow::SelPx() const {
    const dui::Rect r = ClientToImageRect(selDip_, Scale());
    return { std::round(r.x), std::round(r.y), std::round(r.w), std::round(r.h) };
}

dui::Vec2 MainWindow::SelOriginPx() const {
    // 形状坐标系的屏幕原点（客户区物理像素）：形状坐标锚在 shapeAnchorPx_ 上，
    // 未拖选区时它就等于选区左上角；拖选区期间形状尚未平移（松手才应用），
    // 所以原点保持按下时的选区，纹理映射 / 马赛克采样不逐帧变。
    return { shapeAnchorPx_.x, shapeAnchorPx_.y };
}

dui::Vec2 MainWindow::ShapeShiftPx() const {
    const dui::Rect sp = SelPx();
    return { shapeAnchorPx_.x - sp.x, shapeAnchorPx_.y - sp.y };
}

// 选区变了 → 形状按 (旧选区原点 - 新选区原点) 平移，屏幕绝对位置不变。
// 马赛克路径因此不会跟着选区跑（它标的是屏幕上的某块内容）。
// 现在只在拖选区松手（OnCanvasUp）时调用一次：拖拽期间不动形状，靠 ShapeShiftPx
// 累计偏移，手起一次 Move 到底。
void MainWindow::RebaseShapesToSelection(const dui::Rect& newSelPx) {
    const int dx = int(std::lround(shapeAnchorPx_.x - newSelPx.x));
    const int dy = int(std::lround(shapeAnchorPx_.y - newSelPx.y));
    if (dx != 0 || dy != 0) {
        for (auto& s : doc_.shapes) s.Move(dx, dy);
    }
    shapeAnchorPx_ = newSelPx;
}

dui::Vec2 MainWindow::CursorImagePt() const {
    POINT cur{}; ::GetCursorPos(&cur);
    return ScreenToImage({ float(cur.x), float(cur.y) }, BoundsPx());
}

void MainWindow::UpdateSelDip() {
    if (!overlay_) return;
    // 选区吸附到物理像素网格：裁剪、显示框、形状映射三者都用同一组整数像素，
    // 否则选区里的图像在拖动时会以亚像素跳动（看起来像抖动）。
    const float s = Scale();
    if (s > 0.f) {
        const auto snap = [s](float v) { return std::round(v * s) / s; };
        selDip_.x = snap(selDip_.x);
        selDip_.y = snap(selDip_.y);
        selDip_.w = std::max(1.f, snap(selDip_.w));
        selDip_.h = std::max(1.f, snap(selDip_.h));
    }
    overlay_->selDip = selDip_;
    // 选区蓝框上不再画八把手：可拖拽的暗示由光标承担（压到边框带上按方位变
    // 方向箭头），按下行为与矩形 shape 一致 —— 边框带 = 调尺寸，内部 = 移动。
    overlay_->showLabel = true;
    overlay_->UpdateLabel(Scale());
    overlay_->InvalidatePaint();
}

void MainWindow::ClearShapeSelection() {
    sc::ResetShapeDrag(drag_);
    UpdateShapeOverlay();
}

sc::ShapeView MainWindow::ShapeXform() const {
    const float s = Scale();
    // 形状坐标锚在 shapeAnchorPx_ 上；拖选区期间形状未平移（显示的选区原点
    // selDip_ 已在移动）→ 换算原点加回累计偏移 (anchor - 当前选区)，形状屏幕
    // 位置不动；松手时 RebaseShapesToSelection 一次性应用并归零。
    const dui::Vec2 off = ShapeShiftPx();
    return sc::ShapeView{ { selDip_.x + off.x / s, selDip_.y + off.y / s },
                          { 1.f / s, 1.f / s } };
}

void MainWindow::UpdateShapeOverlay() {
    if (!shapeOverlay_) return;
    const int count = static_cast<int>(doc_.shapes.size());
    // 选中态（无工具）优先；其次是工具激活时的悬停态 —— 原项目 hover 到已绘元素
    // 时同样画 8 个夹点（WinPin::paint → shapeHover->paintDragger），两条路径复用
    // 同一层，它们不会同时成立（工具状态互斥）。
    const bool sel = stage_ == Stage::Marking && tool_ == sc::Tool::None && !text_.editing &&
                     drag_.selected >= 0 && drag_.selected < count;
    const bool hov = !sel && stage_ == Stage::Marking && tool_ != sc::Tool::None &&
                     !text_.editing && !drawing_ &&
                     drag_.hover >= 0 && drag_.hover < count;
    const int idx = sel ? drag_.selected : (hov ? drag_.hover : -1);
    if (idx < 0) {
        // 把手层隐藏时把夹点一起清掉：否则 OnCanvasDown 里的 HitHandle 仍会拿上一条
        // 形状的旧夹点误判命中，配上一个已失效的 drag_.selected 就去拖不存在的形状。
        shapeOverlay_->handles.clear();
        shapeOverlay_->showHandles = false;
        shapeOverlay_->Set(dui::Prop::Visible, false);
        return;
    }
    const float s = Scale();
    const auto b = doc_.shapes[idx].Bounds();
    // 形状坐标是相对"选区裁剪图左上角"的图像像素：用 ShapeXform 换算成客户区
    // DIP（含 DPI 缩放与拖选区期间的累计偏移）——否则把手整体跑向窗口左上角。
    const sc::ShapeView view = ShapeXform();
    shapeOverlay_->selDip = view.ToDip(b);
    // 夹点按形状类型生成（共用 sc::ShapeDraggersDip：文本为空 = 无夹点，只能整体拖动）。
    shapeOverlay_->handles = sc::ShapeDraggersDip(doc_.shapes[idx], view);
    shapeOverlay_->showHandles = !shapeOverlay_->handles.empty();
    shapeOverlay_->Set(dui::Prop::Visible, true);
    shapeOverlay_->UpdateLabel(s);   // showLabel=false：隐藏标签
    shapeOverlay_->InvalidatePaint();
}

void MainWindow::UpdateCursor(dui::Vec2 posDip) {
    if (!overlay_) return;
    dui::Cursor c = dui::Cursor::Crosshair;
    if (stage_ == Stage::Selecting) {
        c = dui::Cursor::Crosshair;
    } else if (movingSel_) {
        c = dui::Cursor::SizeAll;
    } else if (drag_.moving) {
        c = dui::Cursor::SizeAll;
    } else if (drag_.resizing) {
        // 包围盒夹点 = 方向箭头；端点/圆心夹点 = 移动光标（拖起来都是挪锚点）。
        c = sc::BoxResizeShape(drag_.backup) ? HandleCursor(drag_.handle)
                                             : dui::Cursor::SizeAll;
    } else if (resizingSel_) {
        c = HandleCursor(dragHandle_);
    } else if (tool_ != sc::Tool::None && drag_.hover >= 0) {
        // 压在已绘元素上：夹点 = 调尺寸（光标按把手方向变），边缘其他位置 = 移动。
        // shapeOverlay_->selDip 由 UpdateHover → UpdateShapeOverlay 同步成悬停元素。
        const int h = shapeOverlay_ ? shapeOverlay_->HitHandle(posDip, 7.f) : -1;
        if (h >= 0 && drag_.hover < static_cast<int>(doc_.shapes.size()) &&
            sc::BoxResizeShape(doc_.shapes[drag_.hover])) {
            c = HandleCursor(h);
        } else {
            c = dui::Cursor::SizeAll;
        }
    } else if (HitSelBorder(posDip, 5.f) >= 0) {
        // 选区蓝框的边框带：按方位给方向箭头，暗示可拖拽调边/角（不画把手）。
        c = HandleCursor(HitSelBorder(posDip, 5.f));
    } else if (tool_ == sc::Tool::Text) {
        // 压在已提交文本边缘带 = 可拖动（原项目 ShapeText::setCursor IDC_SIZEALL）；
        // 其余（框内 / 空白处）= 文本光标。
        bool onBorder = false;
        const int t = text_.editing ? -1
            : sc::HitTextShapeAt(doc_.shapes, ShapeXform(), posDip, Scale(), onBorder);
        c = (t >= 0 && onBorder) ? dui::Cursor::SizeAll : dui::Cursor::IBeam;
    } else if (tool_ != sc::Tool::None) {
        c = dui::Cursor::Crosshair;
    } else if (sc::HitShapeAt(doc_.shapes, ShapeXform(), posDip) >= 0) {
        c = dui::Cursor::SizeAll;
    } else if (posDip.x >= selDip_.x && posDip.x <= selDip_.Right() &&
               posDip.y >= selDip_.y && posDip.y <= selDip_.Bottom()) {
        c = dui::Cursor::SizeAll;   // 选区内部：按住可整体移动
    } else {
        c = dui::Cursor::Arrow;
    }
    // 光标要设到 canvas_（各覆盖层的公共祖先）：DUI 按"命中元素沿父链就近取"
    // 解析光标，悬停夹点层可见时命中元素是 shapeOverlay_（overlay_ 的兄弟），
    // 只设 overlay_ 的光标在它的链上取不到。
    overlay_->Set(dui::Prop::Cursor, c);
    if (canvas_) canvas_->Set(dui::Prop::Cursor, c);
}

// 选区蓝框的边框带命中（与矩形 shape 的 HitPath 边框带同语义，tol = 半带宽）：
// 外扩 tol 的矩形内且贴着任一条边才算。返回 0..3 = 左/上/右/下边，4..7 =
// 左上/右上/右下/左下角，-1 = 不在边框上（选区内部 / 外部远区）。
// 角部只认角点 ± kSelCornerZone 的小方块（不能用"最近把手点"分区：那会让
// 半条边都变成角光标）；方块外边框带的其余位置按就近边给边光标。
int MainWindow::HitSelBorder(dui::Vec2 posDip, float tol) const {
    if (stage_ != Stage::Marking) return -1;
    const dui::Rect& r = selDip_;
    if (r.w <= 0.f || r.h <= 0.f) return -1;
    if (posDip.x < r.x - tol || posDip.x > r.Right() + tol ||
        posDip.y < r.y - tol || posDip.y > r.Bottom() + tol) return -1;
    const bool nearEdge = posDip.x <= r.x + tol || posDip.x >= r.Right() - tol ||
                          posDip.y <= r.y + tol || posDip.y >= r.Bottom() - tol;
    if (!nearEdge) return -1;
    constexpr float kSelCornerZone = 6.f;   // 角部小方块半径（DIP）
    const auto pts = HandlePoints(r);
    for (int i = 4; i < 8; ++i) {
        if (std::fabs(posDip.x - pts[i].x) <= kSelCornerZone &&
            std::fabs(posDip.y - pts[i].y) <= kSelCornerZone) return i;
    }
    // 方块外：按离哪条边最近给边方位（0 左 1 上 2 右 3 下）
    const float dL = std::fabs(posDip.x - r.x),  dR = std::fabs(posDip.x - r.Right());
    const float dT = std::fabs(posDip.y - r.y),  dB = std::fabs(posDip.y - r.Bottom());
    if (std::min(dL, dR) < std::min(dT, dB)) return dL < dR ? 0 : 2;
    return dT < dB ? 1 : 3;
}

// 工具激活时的悬停判定（原项目 WinPin::onMove 空闲分支）：鼠标压在已绘元素的
// 路径上 → 记住它，显示夹点、滚轮可调尺寸、按下可拖走。
void MainWindow::UpdateHover(dui::Vec2 posDip) {
    int idx = -1;
    if (stage_ == Stage::Marking && tool_ != sc::Tool::None && tool_ != sc::Tool::Text &&
        !text_.editing && !drawing_ && !drag_.moving && !drag_.resizing &&
        !movingSel_ && !resizingSel_) {
        idx = sc::HitShapeHoverAt(doc_.shapes, ShapeXform(), posDip, Scale());
    }
    if (idx == drag_.hover) return;
    drag_.hover = idx;
    UpdateShapeOverlay();
    UpdateCursor(posDip);
}

// 滚轮调整已绘元素（原项目 ShapeRect/Ellipse/Arrow/Number::mouseWheel）：
// 一格 = 1 个滑块刻度（逻辑像素），值域用滑块表夹，并同步回子工具条滑块
// （ToolSub::setShapeSliderVal）；调整不产生新的撤销记录（undo 粒度是整个形状）。
void MainWindow::AdjustShapeSize(int idx, int dir) {
    if (idx < 0 || idx >= static_cast<int>(doc_.shapes.size())) return;
    sc::Shape& sh = doc_.shapes[idx];
    switch (sh.tool) {
    case sc::Tool::Rect:
    case sc::Tool::Ellipse:
        if (sh.filled) return;   // 填充矩形/椭圆没有线宽可调（原项目 isFill 分支）
        break;
    case sc::Tool::Arrow:
    case sc::Tool::Number:
        break;
    default:
        return;                  // 直线/马赛克/橡皮/文本没有滚轮调整
    }
    float lo = 0.f, hi = 0.f;
    if (!SliderRangeFor(sh.tool, lo, hi)) return;
    const float s = Scale();
    const int cur = static_cast<int>(std::lround(static_cast<float>(sh.width) / s));
    const int next = static_cast<int>(std::clamp(cur + dir,
        static_cast<int>(lo), static_cast<int>(hi)));
    if (next == cur) return;     // 已顶到值域的头，不用重画
    sh.width = ToolValuePx(next, s);
    subToolbar_->SyncSliderValue(sh.tool, next);
    RefreshShapes();
    if (idx == drag_.hover) UpdateShapeOverlay();   // 序号的包围盒跟半径走
}

// 滚轮：原项目只在"悬停到已绘元素上"时把滚轮转给该元素调尺寸
// （WinPin::onWheel → shapeHover->mouseWheel），其余情况不消费。
void MainWindow::OnCanvasWheel(dui::WheelEvent& e) {
    if (stage_ != Stage::Marking || text_.editing || e.horizontal) return;
    if (drawing_ || drag_.moving || drag_.resizing || movingSel_ || resizingSel_) return;
    if (drag_.hover < 0 || drag_.hover >= static_cast<int>(doc_.shapes.size())) return;
    AdjustShapeSize(drag_.hover, e.delta > 0.f ? 1 : -1);
    e.handled = true;
}

void MainWindow::DeleteSelectedShape() {
    if (drag_.selected < 0 || text_.editing) return;
    sc::RemoveShapeAt(drag_, doc_, drag_.selected);   // 内部收掉过期索引 + 触发形状层重绘
    ClearShapeSelection();
}

void MainWindow::CommitShapeEdit() {
    sc::EndShapeDrag(drag_, doc_);
    RefreshShapes();
    UpdateShapeOverlay();
}

void MainWindow::RefreshWinRects() {
    winRects_ = sc::EnumVisibleWindowRects(::GetCurrentProcessId());
    winRectsTick_ = ::GetTickCount64();
    winRectsValid_ = true;
}

void MainWindow::UpdateHoverWindow(dui::Vec2 posDip) {
    if (!overlay_ || stage_ != Stage::Selecting || selecting_) return;
    // 窗口矩形缓存 500ms 刷新一次：桌面窗口随时会开合，悬停时不能永远吃旧缓存；
    // 但也不必每次鼠标移动都 EnumWindows。
    const ULONGLONG now = ::GetTickCount64();
    if (!winRectsValid_ || now - winRectsTick_ > 500) RefreshWinRects();
    const float s = Scale();
    const float px = virtual_.x + posDip.x * s;
    const float py = virtual_.y + posDip.y * s;
    dui::Rect rc{};
    dui::Rect dip{};
    if (sc::WindowRectAt(winRects_, px, py, rc)) {
        dip = dui::Rect{ (rc.x - virtual_.x) / s, (rc.y - virtual_.y) / s, rc.w / s, rc.h / s };
    }
    if (dip.x == selDip_.x && dip.y == selDip_.y && dip.w == selDip_.w && dip.h == selDip_.h) return;
    selDip_ = dip;
    UpdateSelDip();
}

void MainWindow::FinishSelection() {
    if (selDip_.w < 0) { selDip_.x += selDip_.w; selDip_.w = -selDip_.w; }
    if (selDip_.h < 0) { selDip_.y += selDip_.h; selDip_.h = -selDip_.h; }
    stage_ = Stage::Marking;
    // 选区动作结束：取景框用不到了，整个销毁（RemoveChild 帧末延迟 delete，
    // 连同放大镜纹理一起释放）。主窗口一生只框选一次，不需要再造。
    if (picker_) {
        canvas_->RemoveChild(picker_);
        picker_ = nullptr;
    }
    tool_ = sc::Tool::None;
    toolbar_->SetTool(sc::Tool::None);
    subToolbar_->SetTool(sc::Tool::None);
    const dui::Rect sp = SelPx();
    sc::Raster crop = sc::Raster::Crop(screen_, int(sp.x), int(sp.y), int(sp.w), int(sp.h));
    doc_.SetBase(std::move(crop));
    // 形状坐标锚在这个选区上（之后选区再变，形状按原点差平移 → 屏幕位置不变）。
    shapeAnchorPx_ = sp;
    UpdateSelDip();
    RefreshBase();
    // --cap:custom：框选完成后不显示工具栏，直接按参数保存到剪贴板或文件并退出。
    const sc::CaptureOptions& cap = sc::GetCaptureOptions();
    if (cap.mode == sc::CapMode::Custom) {
        if (cap.clipboard) DoCopy();
        else DoSave();
        return;
    }
    ShowToolbar();
}

void MainWindow::ShowToolbar() {
    if (!toolbar_) return;
    toolbar_->SetShown(true);
    LayoutToolbar();
}

// 拖拽选区（移动 / 缩放）开始：工具栏整个让路。子工具栏连带收起、工具复位
// —— 抬起后只回来主工具栏，让用户重新选工具。
void MainWindow::HideToolbarForSelDrag() {
    if (!toolbar_ || dui::ResolveProperty(toolbar_, dui::Prop::Visible).u == 0) return;
    toolbar_->SetShown(false);
    toolbar_->SetTool(sc::Tool::None);          // 清掉主工具栏的按钮选中高亮
    if (subToolbar_) subToolbar_->SetTool(sc::Tool::None);
    tool_ = sc::Tool::None;
    tbMeasureValid_ = false;   // showSub 随 tool_ 变了，测量缓存作废
}

// 工具栏尺寸只随 (DPI 缩放, 当前工具) 变，工作区只随 (DPI 缩放, 窗口矩形) 变；
// 拖选区时两者都不变，缓存后每个鼠标事件不再递归测量工具栏子树 / 查显示器。
void MainWindow::EnsureToolbarLayoutInputs(float s) {
    if (!tbMeasureValid_ || tbMeasureScale_ != s || tbMeasureTool_ != tool_) {
        tbMsz_ = toolbar_ ? toolbar_->MeasuredSize(s) : dui::Vec2{ 0.f, 0.f };
        const bool showSub = subToolbar_ && tool_ != sc::Tool::None;
        tbSsz_ = showSub ? subToolbar_->MeasuredSize(s) : dui::Vec2{ 0.f, 0.f };
        tbMeasureScale_ = s;
        tbMeasureTool_ = tool_;
        tbMeasureValid_ = true;
    }
    const dui::Rect winPx = BoundsPx();
    if (!tbWaValid_ || tbWaScale_ != s || tbWaWinPx_.x != winPx.x || tbWaWinPx_.y != winPx.y ||
        tbWaWinPx_.w != winPx.w || tbWaWinPx_.h != winPx.h) {
        const dui::Rect wa = dui::Screen::FromWindow(*this).workAreaPx;
        tbWaDip_ = dui::Rect{ (wa.x - winPx.x) / s, (wa.y - winPx.y) / s, wa.w / s, wa.h / s };
        tbWaScale_ = s;
        tbWaWinPx_ = winPx;
        tbWaValid_ = true;
    }
}

void MainWindow::LayoutToolbar() {
    if (!toolbar_) return;
    const float s = Scale();
    EnsureToolbarLayoutInputs(s);
    const dui::Vec2 msz = tbMsz_;
    const bool showSub = subToolbar_ && tool_ != sc::Tool::None;
    const dui::Vec2 ssz = tbSsz_;
    const float gap = 2.f, outside = 5.f;   // 原项目 mainGap=2、工具栏离选区 5
    const float groupH = msz.y + (showSub ? gap + ssz.y : 0.f);
    const dui::Rect waDip = tbWaDip_;
    float y;
    float x = selDip_.Right() - msz.x;
    if (selDip_.Bottom() + outside + groupH <= waDip.Bottom()) {
        y = selDip_.Bottom() + outside;
        x = std::clamp(x, waDip.x, waDip.Right() - msz.x);
        y = std::clamp(y, waDip.y, waDip.Bottom() - groupH);
    } else if (selDip_.y - outside - groupH >= waDip.y) {
        y = selDip_.y - outside - groupH;
        x = std::clamp(x, waDip.x, waDip.Right() - msz.x);
        y = std::clamp(y, waDip.y, waDip.Bottom() - groupH);
    } else {
        // 选区上下都贴屏幕边缘，工具栏叠在选区右下角：右/下各留 4 DIP 间隙，
        // 不再按工作区让出任务栏高度。
        const float inset = 4.f;
        x = selDip_.Right() - inset - msz.x;
        y = selDip_.Bottom() - inset - groupH;
    }
    if (!tbPlaceValid_ || tbPlaceDip_.x != x || tbPlaceDip_.y != y) {
        toolbar_->SetPlace(x, y);
        tbPlaceDip_ = dui::Vec2{ x, y };
        tbPlaceValid_ = true;
    }
    if (!showSub) return;
    float subX = x;
    if (tool_ == sc::Tool::Mosaic || tool_ == sc::Tool::Eraser)
        subX = x + toolbar_->ToolCenterOffsetDip(tool_, s) - ssz.x / 2.f;
    subX = std::clamp(subX, waDip.x, waDip.Right() - ssz.x);
    const dui::Vec2 anchor{ subX, y + msz.y + gap };
    if (!subAnchorValid_ || subAnchorDip_.x != anchor.x || subAnchorDip_.y != anchor.y) {
        subToolbar_->SetAnchor(anchor.x, anchor.y);
        subAnchorDip_ = anchor;
        subAnchorValid_ = true;
    }
}

const ToolStyle* MainWindow::ToolStyleOrNull() const {
    if (!subToolbar_) return nullptr;
    styleCache_ = subToolbar_->Style();
    return &styleCache_;
}

void MainWindow::CopyColor(bool hex, bool rgb, bool cmyk) {
    const auto p = CursorImagePt();
    auto [r, g, b] = screen_.GetRGB(int(p.x), int(p.y));
    sc::CopyColorText(r, g, b, hex, rgb, cmyk);
    // 取色完成即退出：与复制图片 / 保存一致，复制颜色后立即关闭（无钉窗则退出进程）。
    Close();
}

void MainWindow::CopyMousePos() {
    sc::CopyMousePosText();
    Close();
}

void MainWindow::OnCanvasDown(dui::PointerEvent& e) {
    if (stage_ == Stage::Selecting) {
        if (picker_) picker_->Hide();
        if (e.button == dui::PointerButton::Right) { sc::SetExitCode(sc::kExitRightClick); Close(); return; }
        // 按下不立刻清空选区：按落点处命中的窗口高亮矩形作为候选 —— 直接松开
        // 就是"单击选中该窗口"，按住拖动超过 3 DIP 才切换为自由框选。
        selDip_ = dui::Rect{};
        UpdateHoverWindow(e.pos);
        selecting_ = true;
        dragMoved_ = false;
        anchorDip = e.pos; curDip = e.pos;
        UpdateSelDip();
        e.handled = true;
        return;
    }
    if (e.button == dui::PointerButton::Right) { sc::SetExitCode(sc::kExitRightClick); Close(); return; }

    // 结束编辑的那次点击只收尾（原项目 ShapeText::mouseDown 的"点框外 = 结束编辑"）：
    // blur 在指针派发前就完成了提交，靠提交时间戳识别这次点击，不再新建文本 / 开笔。
    if (::GetTickCount64() - text_.commitTick < 100) { e.handled = true; return; }

    // 已选中形状的把手优先于选区把手。
    if (drag_.selected >= 0 && tool_ == sc::Tool::None && shapeOverlay_) {
        const int h = shapeOverlay_->HitHandle(e.pos, 7.f);
        if (h >= 0) {
            sc::BeginShapeResize(drag_, drag_.selected, h, doc_.shapes, e.pos);
            e.handled = true;
            return;
        }
    }
    // 选区蓝框的边框带 = 调尺寸（按最近边/角），与矩形 shape 的交互一致；
    // 选区内部按下（无工具）= 整体移动，见下面 tool_ == None 分支。
    const int h = HitSelBorder(e.pos, 5.f);
    if (h >= 0) {
        drawing_ = false;
        ClearShapeSelection();
        HideToolbarForSelDrag();   // 拖拽选区期间工具栏让路，抬起再回来
        downSelDip = selDip_;
        downLocal = e.pos;
        resizingSel_ = true;
        dragHandle_ = h;
        e.handled = true;
        return;
    }

    if (tool_ == sc::Tool::None) {
        const int idx = sc::HitShapeAt(doc_.shapes, ShapeXform(), e.pos);
        if (idx >= 0) {
            const ULONGLONG now = ::GetTickCount64();
            const bool dblClick = (drag_.lastDownIdx == idx && now - drag_.lastDownTick < 400);
            drag_.lastDownTick = now;
            drag_.lastDownIdx = idx;
            drag_.selected = idx;
            if (dblClick && (doc_.shapes[idx].tool == sc::Tool::Text ||
                             doc_.shapes[idx].tool == sc::Tool::Number)) {
                StartTextInput({ float(doc_.shapes[idx].x0), float(doc_.shapes[idx].y0) }, idx, e.pos);
                e.handled = true;
                return;
            }
            sc::BeginShapeMove(drag_, idx, doc_.shapes, e.pos);
            UpdateShapeOverlay();
            e.handled = true;
            return;
        }
        ClearShapeSelection();
        if (e.pos.x >= selDip_.x && e.pos.x <= selDip_.Right() &&
            e.pos.y >= selDip_.y && e.pos.y <= selDip_.Bottom()) {
            HideToolbarForSelDrag();   // 拖拽选区期间工具栏让路，抬起再回来
            movingSel_ = true;
            downSelDip = selDip_;
            downLocal = e.pos;
        }
        e.handled = true;
        return;
    }
    // 有工具时压在已绘元素的路径上 = 编辑该元素（原项目 shapeHover 语义）：
    // 夹点上按下 = 拖拽调整尺寸；边缘其他位置按下 = 移动整个元素。
    // HitPath 只认边框/笔画带，粗笔画内部让给了"再画新的一笔"；文本工具的
    // 已提交文本命中在下面 tool_ == Text 分支单独处理（框内再编辑 / 边缘带拖动）。
    if (tool_ != sc::Tool::Text) {
        const int idx0 = drag_.hover >= 0 && drag_.hover < static_cast<int>(doc_.shapes.size())
                             ? drag_.hover : sc::HitShapePathAt(doc_.shapes, ShapeXform(), e.pos, Scale());
        if (idx0 >= 0) {
            // 悬停夹点上按下 = 调尺寸（与无工具模式同一条 drag_.resizing 流程）。
            // 只在悬停态已建立时判夹点，保证 selDip 与悬停元素对应。
            if (shapeOverlay_ && drag_.hover == idx0) {
                const int hh = shapeOverlay_->HitHandle(e.pos, 7.f);
                if (hh >= 0) {
                    drag_.hover = idx0;
                    sc::BeginShapeResize(drag_, idx0, hh, doc_.shapes, e.pos);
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
    // 落点换算成形状坐标（含拖选区期间的累计偏移，与命中/夹点同一口径）。
    const dui::Vec2 lp = ShapeXform().ToShapePx(e.pos);
    if (tool_ == sc::Tool::Text) {
        // 原项目 WinPin::onDown：hover 命中已有形状时点击归形状 —— 框内 = 再编辑
        // （ShapeText::mouseDown hoverDraggerIndex==1），边缘带 = 拖动移动（==8）；
        // 都没命中才落一个新文本框。再编辑沿用现有 StartTextInput(existingShape)。
        bool onBorder = false;
        const int idx = sc::HitTextShapeAt(doc_.shapes, ShapeXform(), e.pos, Scale(), onBorder);
        if (idx >= 0) {
            drag_.selected = idx;
            if (onBorder) {
                sc::BeginShapeMove(drag_, idx, doc_.shapes, e.pos);
                UpdateShapeOverlay();
            } else {
                StartTextInput({ float(doc_.shapes[idx].x0), float(doc_.shapes[idx].y0) }, idx, e.pos);
            }
            e.handled = true;
            return;
        }
        StartTextInput(lp);
        e.handled = true;
        return;
    }
    drawing_ = true;
    sc::BeginDraft(draft_, tool_, ToolStyleOrNull(), Scale(), doc_.numberCounter, lp,
                   sc::StrokeModeFor(tool_, ToolStyleOrNull()),
                   (::GetKeyState(VK_SHIFT) & 0x8000) != 0);
    // 草稿交给形状层：拖拽过程中的实时预览由 GPU 画
    if (shapeLayer_) shapeLayer_->SetDraft(&draft_);
    RefreshShapes();   // 草稿是马赛克 → 生成它的下垫采样纹理
    e.handled = true;
}

void MainWindow::OnCanvasMove(dui::PointerEvent& e) {
    if (stage_ == Stage::Selecting) {
        if (picker_ && !screen_.empty()) {
            const auto p = CursorImagePt();
            picker_->Update(screen_, int(p.x), int(p.y), Scale());
            POINT cur{}; ::GetCursorPos(&cur);
            picker_->Follow(cur.x, cur.y, dui::Screen::VirtualBounds(), Scale());
        }
        if (!selecting_) {
            UpdateHoverWindow(e.pos);   // 悬停：高亮鼠标下的窗口区域（遮罩挖空 + 蓝框）
            return;
        }
        curDip = e.pos;
        if (!dragMoved_) {
            // 超过 3 DIP 才算拖拽框选；否则视为单击高亮窗口（对齐 ScreenRecorder）。
            if (std::fabs(curDip.x - anchorDip.x) > 3.f ||
                std::fabs(curDip.y - anchorDip.y) > 3.f)
                dragMoved_ = true;
        }
        if (!dragMoved_) { e.handled = true; return; }
        selDip_ = dui::Rect{ std::min(anchorDip.x, curDip.x), std::min(anchorDip.y, curDip.y),
                             std::fabs(curDip.x - anchorDip.x), std::fabs(curDip.y - anchorDip.y) };
        UpdateSelDip();
        e.handled = true;
        return;
    }

    UpdateCursor(e.pos);
    if (drag_.moving) {
        sc::DragShapeMove(drag_, doc_.shapes, ShapeXform(), e.pos);
        RefreshShapes();
        UpdateShapeOverlay();
        e.handled = true;
        return;
    }
    if (drag_.resizing) {
        sc::DragShapeResize(drag_, doc_.shapes, ShapeXform(), e.pos,
                            (::GetKeyState(VK_SHIFT) & 0x8000) != 0);
        RefreshShapes();
        UpdateShapeOverlay();
        e.handled = true;
        return;
    }
    if (movingSel_) {
        const auto cs = ClientSizeDip();
        dui::Rect r = downSelDip;
        r.x = std::clamp(r.x + (e.pos.x - downLocal.x), 0.f, std::max(0.f, cs.x - r.w));
        r.y = std::clamp(r.y + (e.pos.y - downLocal.y), 0.f, std::max(0.f, cs.y - r.h));
        selDip_ = r;
        UpdateSelDip();
        // 选区平移 → 形状屏幕位置不动（马赛克路径不跟着跑）：不在每帧平移 doc_
        // 里的形状，只由 ShapeShiftPx（= shapeAnchorPx_ - SelPx()）把累计偏移喂给
        // 显示/命中换算，松手在 OnCanvasUp 一次性应用到形状。
        PreviewSelectionCrop();
        e.handled = true;
        return;
    }
    if (resizingSel_) {
        selDip_ = ResizeRectByHandle(downSelDip, dragHandle_,
                                     e.pos.x - downLocal.x, e.pos.y - downLocal.y, 8.f);
        UpdateSelDip();
        // 同上：选区缩放（原点变了）→ 形状坐标不动，靠 ShapeShiftPx 显示，
        // 松手一次性平移。
        PreviewSelectionCrop();
        e.handled = true;
        return;
    }
    if (!drawing_) {
        UpdateHover(e.pos);   // 空闲移动：悬停判定（夹点 / 滚轮可调 / 按下可拖）
        return;
    }
    sc::UpdateDraft(draft_, ShapeXform().ToShapePx(e.pos),
                    (::GetKeyState(VK_SHIFT) & 0x8000) != 0,
                    sc::StrokeModeFor(tool_, ToolStyleOrNull()));
    // 实时预览：形状层画"已确定形状 + 当前草稿"
    RefreshShapes();
    e.handled = true;
}

void MainWindow::OnCanvasUp(dui::PointerEvent& e) {
    if (stage_ == Stage::Selecting) {
        if (!selecting_) return;
        selecting_ = false;
        // 没拖动 = 单击确认：selDip_ 保持为按下时命中的高亮窗口矩形（悬停时也已
        // 同步更新）；拖动过则 selDip_ 已是拖拽出的框选矩形。
        if (dragMoved_) UpdateSelDip();
        if (selDip_.w >= 4.f && selDip_.h >= 4.f) FinishSelection();
        e.handled = true;
        return;
    }
    if (drag_.moving || drag_.resizing) {
        CommitShapeEdit();   // 内部 sc::EndShapeDrag 收尾拖拽状态并记撤销
        e.handled = true;
        return;
    }
    if (movingSel_ || resizingSel_) {
        movingSel_ = resizingSel_ = false;
        dragHandle_ = -1;
        // 拖选区期间形状没有逐帧平移，只把累计偏移记在 ShapeShiftPx；这里一次性
        // 应用（形状坐标回到新选区坐标系，屏幕绝对位置不变）。
        RebaseShapesToSelection(SelPx());
        RebaseDoc(doc_, screen_, SelPx());   // 底图按新选区重裁
        RefreshBase();       // 底图重裁了 → 重新上传原图 + 形状层换纹理
        RefreshShapes();
        ShowToolbar();       // 选区动作结束：主工具栏回来（工具已复位，无子工具栏）
        e.handled = true;
        return;
    }
    if (!drawing_) return;
    drawing_ = false;
    if (sc::DraftIsValid(draft_)) {
        doc_.AddShape(draft_);   // 内部触发 onChanged → 形状层重绘
        // 松手即悬停：夹点立刻出现在新元素上，滚轮接着调尺寸（原项目同款）
        drag_.hover = static_cast<int>(doc_.shapes.size()) - 1;
    } else {
        drag_.hover = -1;
    }
    if (shapeLayer_) shapeLayer_->SetDraft(nullptr);   // 草稿收尾：不再作为草稿绘制
    RefreshShapes();
    UpdateShapeOverlay();
    e.handled = true;
}

bool MainWindow::OnKey(dui::KeyEvent& e) {
    // 取景框出现时：方向键每次把鼠标移动 1 个物理像素，取景内容与坐标即时刷新。
    if (picker_ && picker_->IsShown() && !e.ctrl && !e.alt) {
        int dx = 0, dy = 0;
        switch (e.key) {
        case VK_LEFT:  dx = -1; break;
        case VK_RIGHT: dx =  1; break;
        case VK_UP:    dy = -1; break;
        case VK_DOWN:  dy =  1; break;
        default: break;
        }
        if (dx != 0 || dy != 0) {
            POINT cur{}; ::GetCursorPos(&cur);
            const int nx = cur.x + dx, ny = cur.y + dy;
            ::SetCursorPos(nx, ny);
            const auto b = BoundsPx();
            picker_->Update(screen_, int(std::lround(nx - b.x)), int(std::lround(ny - b.y)), Scale());
            picker_->Follow(nx, ny, dui::Screen::VirtualBounds(), Scale());
            // 鼠标被程序移动了：悬停高亮也按新位置重算（不会再来 PointerMove）。
            if (!selecting_)
                UpdateHoverWindow(dui::Vec2{ (nx - virtual_.x) / Scale(), (ny - virtual_.y) / Scale() });
            return true;
        }
    }
    if (!e.ctrl) {
        if (e.key == VK_ESCAPE) { sc::SetExitCode(sc::kExitEscape); Close(); return true; }
        if ((e.key == VK_DELETE || e.key == VK_BACK) && drag_.selected >= 0) {
            DeleteSelectedShape();
            return true;
        }
        if ((e.key == VK_DELETE || e.key == VK_BACK) && drag_.hover >= 0) {
            // 没有选中但有悬停：删悬停元素（原项目 History::removeHoverShape）。
            // 走 sc::RemoveShapeAt 而不是裸 doc_.RemoveShape：删掉这条后 selected
            // 可能还指着后面某条（列表长度 -1，它已越界或指向了另一条），必须一起收掉。
            sc::RemoveShapeAt(drag_, doc_, drag_.hover);
            UpdateShapeOverlay();
            return true;
        }
        return false;
    }
    switch (e.key) {
    case 'R': CopyColor(false, true, false); return true;
    case 'H': CopyColor(true, false, false); return true;
    case 'K': CopyColor(false, false, true); return true;
    case 'P': CopyMousePos(); return true;
    }
    if (stage_ == Stage::Marking) {
        switch (e.key) {
        case 'S': DoSave(); return true;
        case 'C': DoCopy(); return true;
        case 'Z': if (doc_.Undo()) { ClearShapeSelection(); ApplyDoc(); } return true;
        case 'Y': if (doc_.Redo()) { ClearShapeSelection(); ApplyDoc(); } return true;
        }
    }
    return false;
}

// 文本 / 序号编辑：全部委托公共层 sc::StartTextEdit / sc::CommitTextEdit /
// sc::TextEditorEdgeDown（两个窗口同一份实现），这里只提供坐标换算、界面元素
// （Root / canvas_ / shapeLayer_）与收尾刷新。
void MainWindow::StartTextInput(dui::Vec2 posImg, int existingShape, dui::Vec2 clickDip) {
    sc::StartTextEdit(text_, Root(), canvas_, doc_, ShapeXform(), Scale(),
                      ToolStyleOrNull(), shapeLayer_, posImg, existingShape, clickDip,
                      [this] { CommitTextInput(); },
                      [this](dui::PointerEvent& e) { return OnTextEditorDown(e); });
}

// 编辑中压在多行编辑框边缘带：提交（文字画回画布）并转入拖动移动。
// e.pos 是编辑器单元空间 = 客户区 DIP（编辑器无变换），与画布事件同一坐标系。
bool MainWindow::OnTextEditorDown(dui::PointerEvent& e) {
    if (!sc::TextEditorEdgeDown(text_, e, doc_, [this] { CommitTextInput(); }, drag_)) return false;
    UpdateShapeOverlay();
    return true;
}

// 提交：读回文字 → 生成/更新形状 → 失焦 + 销毁编辑器。
// 触发源 = 编辑器 OnBlur（点框外 / Esc / 窗口失焦）与序号编辑器 OnSubmit（回车）。
void MainWindow::CommitTextInput() {
    sc::CommitTextEdit(text_, Root(), canvas_, doc_, ToolStyleOrNull(), Scale(), shapeLayer_,
                       [this] { RefreshShapes(); UpdateShapeOverlay(); });
}

void MainWindow::DoPin() {
    if (doc_.base.empty() || !onPin) return;
    // 不再合成整图：钉窗拿到的是「底图 + 形状列表」，由它自己的形状层画标记
    // （与编辑期同一条 GPU 路径）。这里只把文档交出去。
    EditorDoc copy = doc_;
    // 就地钉图：选区在屏幕上的物理像素矩形一起交出去（虚拟桌面坐标；
    // 主窗口客户区原点 = 虚拟桌面原点，见文件头坐标口径）。
    const dui::Rect sp = SelPx();
    const dui::Rect selScreen{ virtual_.x + sp.x, virtual_.y + sp.y, sp.w, sp.h };
    onPin(std::move(copy), selScreen);
    Close();
}

// 保存 / 复制：离屏合成 + 写出 / 写剪贴板都走公共层（sc::ComposeAndSave /
// sc::ComposeAndCopy），这里只提供纹理参数、窗口自己的保存对话框（带对话框深度
// 计数：弹窗期间宿主失活不清编辑控件焦点）与成功后的退出码 / 关窗。
void MainWindow::DoSave() {
    if (!mark_ || !shot_) return;
    const bool ok = sc::ComposeAndSave(*this, doc_, mark_->TextureId(), shot_->TextureId(),
                                       screen_.w, screen_.h, SelOriginPx(),
                                       [this](const dui::SaveFileOptions& o) { return SaveFile(o); });
    if (ok) {
        sc::SetExitCode(sc::kExitSaveFile);
        Close();
    }
}

void MainWindow::DoCopy() {
    if (!mark_ || !shot_) return;
    if (sc::ComposeAndCopy(*this, doc_, mark_->TextureId(), shot_->TextureId(),
                           screen_.w, screen_.h, SelOriginPx())) {
        sc::SetExitCode(sc::kExitCopyClipboard);
        Close();
    }
}

bool MainWindow::OnClosing() {
    // 退出码不在这里设：各退出路径（右键 / Esc / 关闭按钮 / 取色 / 保存 / 复制）已各自
    // 调 sc::SetExitCode。这里只触发 onExit —— main.cpp 的回调在无钉窗时按
    // sc::ExitCode() 结束进程，有钉窗则让钉窗继续。
    if (onExit) onExit();
    return true;
}

void MainWindow::OnDpiChanged(const dui::DpiChanged&) {
    // DPI 变了：工具栏测量 / 工作区缓存失效，层样式按新客户区尺寸重算。
    tbMeasureValid_ = false;
    tbWaValid_ = false;
    layersStyleValid_ = false;
    if (stage_ == Stage::Marking) {
        UpdateSelDip();     // 信息框按新缩放更新
        LayoutLayers();
        LayoutToolbar();
    }
}
