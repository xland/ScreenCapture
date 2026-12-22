#include "pch.h"
#include "MainWindow.h"
#include "Picker.h"
#include "CustomPrograms.h"
#include "WindowHighlight.h"

namespace {
// 坐标口径：全屏窗口原点、客户区原点、整屏底图(screen_)原点三者都对齐"虚拟桌面原点"，
// 因此"客户区 DIP → 图像物理像素"只需乘 scale，不应再加减窗口原点。
// 注意：形状坐标是相对**选区**左上角的图像像素，转客户区 DIP = selDip_ + px / s
//（各调用点自行加 selDip_，别再造一个不带货偏移的转换器）。
inline dui::Vec2 ClientToImage(dui::Vec2 pDip, float s) { return { pDip.x * s, pDip.y * s }; }
inline dui::Rect ClientToImageRect(const dui::Rect& r, float s) {
    return { r.x * s, r.y * s, r.w * s, r.h * s };
}
// 屏幕全局物理像素 → 图像物理像素（减去窗口原点）。
inline dui::Vec2 ScreenToImage(dui::Vec2 scr, const dui::Rect& winBoundsPx) {
    return { scr.x - winBoundsPx.x, scr.y - winBoundsPx.y };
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
          .excludeFromCapture = true,   // 抓屏时排除覆盖窗自身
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
    screen_.Assign(sc::Raster::CaptureScreen(vb));
    shot_->Set(screen_);
    RefreshBase();
}

// 底图变了才重新上传（选区确认 / 调整 / 框选预览）。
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
        shapeLayer_->SetSourceTexture(shot_->TextureId(), screen_.w, screen_.h, SelOriginPx());
        shapeLayer_->Set(dui::Prop::Visible, true);
    }
    LayoutLayers();
    RefreshShapes();   // 底图纹理 / 选区变了 → 马赛克下垫图跟着刷新
}

// 标记变了：只让形状层重绘（GPU），底图与纹理都不动。
void MainWindow::RefreshShapes() {
    if (!shapeLayer_) return;
    RebuildMosaicUnderlaysIfNeeded();
    shapeLayer_->InvalidatePaint();
}

// 马赛克采样要计入它下方已绘的元素（文本 / 矩形 / 椭圆等）：离屏渲染
// "底图 + 该马赛克之前的全部形状"作为它的采样纹理。按缓存键判断是否需要重建。
void MainWindow::RebuildMosaicUnderlaysIfNeeded() {
    if (!shapeLayer_) return;
    const bool ready = stage_ == Stage::Marking && mark_ && shot_ && !doc_.base.empty() &&
                       mark_->TextureId() != 0 && shot_->TextureId() != 0;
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
        doc_.shapes, mark_->TextureId(), doc_.base.w, doc_.base.h,
        shot_->TextureId(), screen_.w, screen_.h, SelOriginPx(),
        draftForUnderlay != nullptr);
    if (mosaicUnderlayKeyValid_ && key == mosaicUnderlayKey_) return;
    sc::MosaicUnderlaySet under;
    sc::BuildMosaicUnderlays(*this, mark_->TextureId(), doc_.base.w, doc_.base.h,
                             shot_->TextureId(), screen_.w, screen_.h, SelOriginPx(),
                             doc_.shapes, draftForUnderlay, under);
    shapeLayer_->SetMosaicUnderlays(std::move(under));
    mosaicUnderlayKey_ = key;
    mosaicUnderlayKeyValid_ = true;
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
    // 选区变了 → 马赛克/橡皮擦的纹理原点跟着变（选区在整屏里的位置）。
    if (shapeLayer_ && shot_)
        shapeLayer_->SetSourceTexture(shot_->TextureId(), screen_.w, screen_.h, SelOriginPx());
    LayoutLayers();
    mark_->Set(dui::Prop::Visible, false);
}

// 撤销 / 重做：只改形状，底图不变 → 只重绘形状层
void MainWindow::ApplyDoc() { RefreshShapes(); }

void MainWindow::LayoutLayers() {
    if (!mark_ || !overlay_) return;
    const float s = Scale();
    const dui::Vec2 clientDip = ClientSizeDip();
    overlay_->SetStyle(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
        .Width(clientDip.x).Height(clientDip.y).ZIndex(2));
    shapeOverlay_->SetStyle(dui::Style()
        .Position(dui::Position::Absolute).Left(0.f).Top(0.f)
        .Width(clientDip.x).Height(clientDip.y).ZIndex(3));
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
        // 图像左上角（客户区物理像素）与显示缩放（1 图像像素 = 多少物理像素）
        shapeLayer_->SetMapping(dui::Vec2{ fit.dstDip.x * s, fit.dstDip.y * s },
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
    const dui::Rect sp = SelPx();
    return { sp.x, sp.y };
}

// 选区变了 → 形状按 (旧选区原点 - 新选区原点) 平移，屏幕绝对位置不变。
// 马赛克路径因此不会跟着选区跑（它标的是屏幕上的某块内容）。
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
    selectedShape_ = -1;
    movingShape_ = resizingShape_ = false;
    shapeChanged_ = false;
    lastShapeDownIdx_ = -1;
    hoverShape_ = -1;
    extendTrail_.clear();
    UpdateShapeOverlay();
}

bool MainWindow::BoxResizeShape(const sc::Shape& sh) const {
    return sh.tool == sc::Tool::Rect || sh.tool == sc::Tool::Ellipse;
}

std::vector<dui::Vec2> MainWindow::ShapeDraggersDip(const sc::Shape& sh, float s) const {
    std::vector<dui::Vec2> out;
    const auto pt = [&](float px, float py) {
        out.push_back({ selDip_.x + px / s, selDip_.y + py / s });
    };
    switch (sh.tool) {
    case sc::Tool::Rect:
    case sc::Tool::Ellipse: {
        // 包围盒 8 夹点（四角 + 四边中点，目标项目 ShapeRect/ShapeEllipse 同款）。
        const auto b = sh.Bounds();
        const dui::Rect dip{ selDip_.x + b.x / s, selDip_.y + b.y / s, b.w / s, b.h / s };
        for (const auto& p : HandlePoints(dip)) out.push_back(p);
        break;
    }
    case sc::Tool::Arrow:
        pt(float(sh.x0), float(sh.y0));   // 起点
        pt(float(sh.x1), float(sh.y1));   // 终点
        break;
    case sc::Tool::Line:
        // 线条：自由路径 → 夹点是路径首/尾；Shift 直线时同样就是起终点。
        if (sh.pts.size() >= 2) {
            pt(sh.pts.front().x, sh.pts.front().y);
            pt(sh.pts.back().x, sh.pts.back().y);
        } else {
            pt(float(sh.x0), float(sh.y0));
            pt(float(sh.x1), float(sh.y1));
        }
        break;
    case sc::Tool::Mosaic:
    case sc::Tool::Eraser:
        if (sh.filled) {                  // 矩形模式：起点/终点两角（目标项目同款）
            pt(float(sh.x0), float(sh.y0));
            pt(float(sh.x1), float(sh.y1));
        } else if (sh.pts.size() >= 2) {  // 涂抹模式：笔画首/尾
            pt(sh.pts.front().x, sh.pts.front().y);
            pt(sh.pts.back().x, sh.pts.back().y);
        }
        break;
    case sc::Tool::Number: {
        // 圆心 / 嘴尖 / 对面中点（目标项目 ShapeNumber 三个 dragger 同款）
        const float r = float(std::max(8, sh.width));
        constexpr float kPi = 3.14159265358979323846f;
        const float rad = sh.angleDeg * kPi / 180.f;
        pt(float(sh.x0), float(sh.y0));
        const float tr = r + r / 3.f;
        pt(float(sh.x0) + tr * std::cos(rad), float(sh.y0) + tr * std::sin(rad));
        pt(float(sh.x0) - r * std::cos(rad), float(sh.y0) - r * std::sin(rad));
        break;
    }
    case sc::Tool::Text:
    case sc::Tool::Curve:
    default:
        break;                            // 无夹点（目标项目文本/画笔同款）
    }
    return out;
}

void MainWindow::UpdateShapeOverlay() {
    if (!shapeOverlay_) return;
    const int count = static_cast<int>(doc_.shapes.size());
    // 选中态（无工具）优先；其次是工具激活时的悬停态 —— 原项目 hover 到已绘元素
    // 时同样画 8 个夹点（WinPin::paint → shapeHover->paintDragger），两条路径复用
    // 同一层，它们不会同时成立（工具状态互斥）。
    const bool sel = stage_ == Stage::Marking && tool_ == sc::Tool::None && !editingText_ &&
                     selectedShape_ >= 0 && selectedShape_ < count;
    const bool hov = !sel && stage_ == Stage::Marking && tool_ != sc::Tool::None &&
                     !editingText_ && !drawing_ &&
                     hoverShape_ >= 0 && hoverShape_ < count;
    const int idx = sel ? selectedShape_ : (hov ? hoverShape_ : -1);
    if (idx < 0) {
        shapeOverlay_->Set(dui::Prop::Visible, false);
        return;
    }
    const float s = Scale();
    const auto b = doc_.shapes[idx].Bounds();
    // 形状坐标是相对"选区裁剪图左上角"的图像像素：换算成客户区 DIP 除了除以
    // DPI 缩放，还要加上选区自身的偏移（底图 mark_ 的显示矩形就是 selDip_，
    // 见 LayoutLayers）——否则把手整体跑向窗口左上角。
    shapeOverlay_->selDip = { selDip_.x + b.x / s, selDip_.y + b.y / s,
                              b.w / s, b.h / s };
    // 夹点按形状类型生成（文本/画笔为空 = 无夹点，只能整体拖动）。
    shapeOverlay_->handles = ShapeDraggersDip(doc_.shapes[idx], s);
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
    } else if (movingShape_) {
        c = dui::Cursor::SizeAll;
    } else if (resizingShape_) {
        // 包围盒夹点 = 方向箭头；端点/圆心夹点 = 移动光标（拖起来都是挪锚点）。
        c = BoxResizeShape(shapeBackup_) ? HandleCursor(shapeDragHandle_)
                                         : dui::Cursor::SizeAll;
    } else if (resizingSel_) {
        c = HandleCursor(dragHandle_);
    } else if (tool_ != sc::Tool::None && hoverShape_ >= 0) {
        // 压在已绘元素上：夹点 = 调尺寸（光标按把手方向变），边缘其他位置 = 移动。
        // shapeOverlay_->selDip 由 UpdateHover → UpdateShapeOverlay 同步成悬停元素。
        const int h = shapeOverlay_ ? shapeOverlay_->HitHandle(posDip, 7.f) : -1;
        if (h >= 0 && hoverShape_ < static_cast<int>(doc_.shapes.size()) &&
            BoxResizeShape(doc_.shapes[hoverShape_])) {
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
        c = (HitTextShape(posDip, onBorder) >= 0 && onBorder)
                ? dui::Cursor::SizeAll : dui::Cursor::IBeam;
    } else if (tool_ != sc::Tool::None) {
        c = dui::Cursor::Crosshair;
    } else if (HitShape(posDip) >= 0) {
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

int MainWindow::HitShape(dui::Vec2 posDip) const {
    if (stage_ != Stage::Marking || doc_.shapes.empty()) return -1;
    const auto ip = ClientToImage(posDip, Scale());
    const auto sp = SelPx();
    const int x = int(ip.x - sp.x), y = int(ip.y - sp.y);
    for (int i = static_cast<int>(doc_.shapes.size()) - 1; i >= 0; --i) {
        if (doc_.shapes[i].HitTest(x, y, 4)) return i;
    }
    return -1;
}

// 已提交文本命中（原项目 ShapeText::mouseMove 的分区语义，tol/band 换算成图像
// 像素）：先按包围盒外扩 band 判命中，再判是否压在四边边缘带 —— 原项目
// hoverDraggerIndex 8（框边缘 = 拖动移动）与 1（框内部 = 再编辑）的等价物。
int MainWindow::HitTextShape(dui::Vec2 posDip, bool& onBorder) const {
    onBorder = false;
    if (stage_ != Stage::Marking || editingText_ || doc_.shapes.empty()) return -1;
    const float s = Scale();
    const auto ip = ClientToImage(posDip, s);
    const auto sp = SelPx();
    const float x = ip.x - sp.x, y = ip.y - sp.y;
    const float band = 5.f * s;   // 边缘带半宽（图像像素），与选区边框带 tol=5 DIP 同量级
    for (int i = static_cast<int>(doc_.shapes.size()) - 1; i >= 0; --i) {
        const sc::Shape& sh = doc_.shapes[i];
        if (sh.tool != sc::Tool::Text || sh.text.empty()) continue;
        const dui::Rect b = sh.Bounds();
        if (x < b.x - band || x > b.Right() + band ||
            y < b.y - band || y > b.Bottom() + band) continue;
        onBorder = x <= b.x + band || x >= b.Right() - band ||
                   y <= b.y + band || y >= b.Bottom() - band;
        return i;
    }
    return -1;
}

// 路径带命中（区别于 HitShape 的包围盒命中）：鼠标压在元素的边框/笔画路径上。
int MainWindow::HitShapePath(dui::Vec2 posDip) const {
    if (stage_ != Stage::Marking || doc_.shapes.empty()) return -1;
    const auto ip = ClientToImage(posDip, Scale());
    const auto sp = SelPx();
    const int x = int(ip.x - sp.x), y = int(ip.y - sp.y);
    for (int i = static_cast<int>(doc_.shapes.size()) - 1; i >= 0; --i) {
        if (doc_.shapes[i].HitPath(x, y, Scale())) return i;
    }
    return -1;
}

// 悬停命中 = 路径带命中 ∪ 夹点盒命中。原项目各 Shape::mouseMove 都是先查 8 个
// dragger 盒（ShapeBase::isInRect，6 逻辑像素见方）再查形状本体 —— 椭圆角部的
// 夹点在椭圆路径带之外，只判路径带的话鼠标一靠近夹点 hover 就丢了（夹点随
// hover 消失，永远悬不上）。夹点盒与 Overlay 画的 6 DIP 方块同位同尺寸。
int MainWindow::HitShapeHover(dui::Vec2 posDip) const {
    if (stage_ != Stage::Marking || doc_.shapes.empty()) return -1;
    const float s = Scale();
    const auto ip = ClientToImage(posDip, s);
    const auto sp = SelPx();
    const int x = int(ip.x - sp.x), y = int(ip.y - sp.y);
    for (int i = static_cast<int>(doc_.shapes.size()) - 1; i >= 0; --i) {
        if (doc_.shapes[i].HitPath(x, y, s)) return i;
        for (const auto& pt : ShapeDraggersDip(doc_.shapes[i], s)) {
            if (std::fabs(posDip.x - pt.x) <= 3.f && std::fabs(posDip.y - pt.y) <= 3.f) return i;
        }
    }
    return -1;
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
        !editingText_ && !drawing_ && !movingShape_ && !resizingShape_ &&
        !movingSel_ && !resizingSel_) {
        idx = HitShapeHover(posDip);
    }
    if (idx == hoverShape_) return;
    hoverShape_ = idx;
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
        return;                  // 曲线/直线/马赛克/橡皮/文本没有滚轮调整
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
    if (idx == hoverShape_) UpdateShapeOverlay();   // 序号的包围盒跟半径走
}

// 滚轮：原项目只在"悬停到已绘元素上"时把滚轮转给该元素调尺寸
// （WinPin::onWheel → shapeHover->mouseWheel），其余情况不消费。
void MainWindow::OnCanvasWheel(dui::WheelEvent& e) {
    if (stage_ != Stage::Marking || editingText_ || e.horizontal) return;
    if (drawing_ || movingShape_ || resizingShape_ || movingSel_ || resizingSel_) return;
    if (hoverShape_ < 0 || hoverShape_ >= static_cast<int>(doc_.shapes.size())) return;
    AdjustShapeSize(hoverShape_, e.delta > 0.f ? 1 : -1);
    e.handled = true;
}

void MainWindow::DeleteSelectedShape() {
    if (selectedShape_ < 0 || editingText_) return;
    doc_.RemoveShape(selectedShape_);   // 内部会触发 onChanged → 形状层重绘
    ClearShapeSelection();
}

void MainWindow::CommitShapeEdit() {
    if (shapeChanged_) doc_.Commit();
    shapeChanged_ = false;
    extendTrail_.clear();
    RefreshShapes();
    UpdateShapeOverlay();
}

void MainWindow::AppendExtendTrail(dui::Vec2 p, dui::Vec2 anchor) {
    // 鼠标事件比像素密：与上一个点（首点则与锚点）距离不足 1 图像像素的抖动
    // 丢掉，否则路径会堆满重合点（SDF 描边每点都要算一遍距离）。
    const dui::Vec2& ref = extendTrail_.empty() ? anchor : extendTrail_.back();
    const float dx = p.x - ref.x, dy = p.y - ref.y;
    if (dx * dx + dy * dy < 1.f) return;
    extendTrail_.push_back(p);
}

void MainWindow::ExtendFreePath(sc::Shape& sh, bool first, float px, float py) {
    if (sh.pts.size() >= 2) {
        const bool straight = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (straight) {
            extendTrail_.clear();     // 切到直线：丢掉已累积的自由延伸
            if (first) sh.pts.front() = { px, py };
            else       sh.pts.back()  = { px, py };
        } else {
            // 锚点取拖拽开始时的原端点（shapeBackup_），避免把延伸轨迹本身当锚点
            const dui::Vec2 anchor = first ? shapeBackup_.pts.front()
                                           : shapeBackup_.pts.back();
            AppendExtendTrail({ px, py }, anchor);
            std::vector<dui::Vec2> pts;
            pts.reserve(shapeBackup_.pts.size() + extendTrail_.size());
            if (first) {
                // 首端延伸：轨迹是按时间顺序记的，倒序插到路径最前
                for (auto it = extendTrail_.rbegin(); it != extendTrail_.rend(); ++it)
                    pts.push_back(*it);
            }
            for (const auto& q : shapeBackup_.pts) pts.push_back(q);
            if (!first) {
                for (const auto& q : extendTrail_) pts.push_back(q);
            }
            sh.pts = std::move(pts);
        }
        // 端点字段同步镜像（夹点 / 命中 / 包围盒都按起终点读）
        sh.x0 = int(std::lround(sh.pts.front().x));
        sh.y0 = int(std::lround(sh.pts.front().y));
        sh.x1 = int(std::lround(sh.pts.back().x));
        sh.y1 = int(std::lround(sh.pts.back().y));
    } else {
        if (first) { sh.x0 = int(std::lround(px)); sh.y0 = int(std::lround(py)); }
        else       { sh.x1 = int(std::lround(px)); sh.y1 = int(std::lround(py)); }
    }
}

void MainWindow::SetPickerCaptureVisible(bool visible) {
    if (pickerCaptureVisible_ == visible) return;
    pickerCaptureVisible_ = visible;
    // 主窗口构造时 excludeFromCapture = true（WDA_EXCLUDEFROMCAPTURE），整窗
    // 不进任何屏幕捕获；取景窗是窗口内元素，一并被排除。显示取景窗期间放开
    // 排除，PrintScreen 就能拍到取景窗（此时窗口画面 = 整屏截图 + 取景窗）。
    SetExcludeFromCapture(!visible);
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
    SetPickerCaptureVisible(false);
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
    ShowToolbar();
}

void MainWindow::ShowToolbar() {
    if (!toolbar_) return;
    toolbar_->SetShown(true);
    LayoutToolbar();
}

void MainWindow::LayoutToolbar() {
    if (!toolbar_) return;
    const float s = Scale();
    const auto msz = toolbar_->MeasuredSize(s);
    const bool showSub = subToolbar_ && tool_ != sc::Tool::None;
    const auto ssz = showSub ? subToolbar_->MeasuredSize(s) : dui::Vec2{ 0.f, 0.f };
    const float gap = 2.f, outside = 5.f;   // 原项目 mainGap=2、工具栏离选区 5
    const float groupH = msz.y + (showSub ? gap + ssz.y : 0.f);
    const dui::Rect winPx = BoundsPx();
    const dui::Rect wa = dui::Screen::FromWindow(*this).workAreaPx;
    const dui::Rect waDip{ (wa.x - winPx.x) / s, (wa.y - winPx.y) / s, wa.w / s, wa.h / s };
    float y;
    if (selDip_.Bottom() + outside + groupH <= waDip.Bottom())
        y = selDip_.Bottom() + outside;
    else if (selDip_.y - outside - groupH >= waDip.y)
        y = selDip_.y - outside - groupH;
    else
        y = selDip_.Bottom() - groupH;
    float x = selDip_.Right() - msz.x;
    x = std::clamp(x, waDip.x, waDip.Right() - msz.x);
    y = std::clamp(y, waDip.y, waDip.Bottom() - groupH);
    toolbar_->SetPlace(x, y);
    if (!showSub) return;
    float subX = x;
    if (tool_ == sc::Tool::Mosaic || tool_ == sc::Tool::Eraser)
        subX = x + toolbar_->ToolCenterOffsetDip(tool_, s) - ssz.x / 2.f;
    subX = std::clamp(subX, waDip.x, waDip.Right() - ssz.x);
    subToolbar_->SetAnchor(subX, y + msz.y + gap);
}

void MainWindow::ApplyToolStyle(sc::Shape& shape) const {
    if (!subToolbar_) return;
    const ToolStyle st = subToolbar_->Style();
    shape.color = st.color;
    shape.width = ToolValuePx(st.width, Scale());
    shape.filled = st.toggle;
}

// 马赛克 / 橡皮擦有"矩形"与"涂抹"两态（目标项目 ScreenCapture 的
// isMosaicRect / isEraserRect）：工具栏开关开着 = 矩形，关着 = 涂抹（默认）。
bool MainWindow::StrokeMode() const {
    if (!sc::IsStrokeTool(tool_)) return false;
    if (subToolbar_ == nullptr) return true;
    return !subToolbar_->Style().toggle;
}

void MainWindow::CopyColor(bool hex, bool rgb, bool cmyk) {
    const auto p = CursorImagePt();
    auto [r, g, b] = screen_.GetRGB(int(p.x), int(p.y));
    dui::String out;
    if (hex) {
        wchar_t buf[16]; swprintf_s(buf, L"%02X%02X%02X", r, g, b); out = buf;
    } else if (rgb) {
        out = std::format(L"rgb({},{},{})", r, g, b);
    } else if (cmyk) {
        const double rr = r / 255.0, gg = g / 255.0, bb = b / 255.0;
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
    // 取色完成即退出：与复制图片 / 保存一致，复制颜色后立即关闭（无钉窗则退出进程）。
    Close();
}

void MainWindow::OnCanvasDown(dui::PointerEvent& e) {
    if (stage_ == Stage::Selecting) {
        if (picker_) { picker_->Hide(); SetPickerCaptureVisible(false); }
        if (e.button == dui::PointerButton::Right) { Close(); return; }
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
    if (e.button == dui::PointerButton::Right) { Close(); return; }

    // 结束编辑的那次点击只收尾（原项目 ShapeText::mouseDown 的"点框外 = 结束编辑"）：
    // blur 在指针派发前就完成了提交，靠提交时间戳识别这次点击，不再新建文本 / 开笔。
    if (::GetTickCount64() - textCommitTick_ < 100) { e.handled = true; return; }

    // 已选中形状的把手优先于选区把手。
    if (selectedShape_ >= 0 && tool_ == sc::Tool::None && shapeOverlay_) {
        const int h = shapeOverlay_->HitHandle(e.pos, 7.f);
        if (h >= 0) {
            resizingShape_ = true;
            shapeDragHandle_ = h;
            extendTrail_.clear();      // 新一轮端点拖拽：延伸轨迹从头记
            shapeChanged_ = false;
            shapeDownLocal = e.pos;
            shapeBackup_ = doc_.shapes[selectedShape_];
            shapeDownBounds = shapeBackup_.Bounds();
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
        downSelDip = selDip_;
        downLocal = e.pos;
        resizingSel_ = true;
        dragHandle_ = h;
        e.handled = true;
        return;
    }

    if (tool_ == sc::Tool::None) {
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
        if (e.pos.x >= selDip_.x && e.pos.x <= selDip_.Right() &&
            e.pos.y >= selDip_.y && e.pos.y <= selDip_.Bottom()) {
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
        const int idx0 = hoverShape_ >= 0 && hoverShape_ < static_cast<int>(doc_.shapes.size())
                             ? hoverShape_ : HitShapePath(e.pos);
        if (idx0 >= 0) {
            // 悬停夹点上按下 = 调尺寸（与无工具模式同一条 resizingShape_ 流程）。
            // 只在悬停态已建立时判夹点，保证 selDip 与悬停元素对应。
            if (shapeOverlay_ && hoverShape_ == idx0) {
                const int hh = shapeOverlay_->HitHandle(e.pos, 7.f);
                if (hh >= 0) {
                    hoverShape_ = idx0;
                    selectedShape_ = idx0;
                    resizingShape_ = true;
                    shapeDragHandle_ = hh;
                    extendTrail_.clear();  // 新一轮端点拖拽：延伸轨迹从头记
                    shapeChanged_ = false;
                    shapeDownLocal = e.pos;
                    shapeBackup_ = doc_.shapes[idx0];
                    shapeDownBounds = shapeBackup_.Bounds();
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
    const auto ip = ClientToImage(e.pos, Scale());
    const auto sp = SelPx();
    if (tool_ == sc::Tool::Text) {
        // 原项目 WinPin::onDown：hover 命中已有形状时点击归形状 —— 框内 = 再编辑
        // （ShapeText::mouseDown hoverDraggerIndex==1），边缘带 = 拖动移动（==8）；
        // 都没命中才落一个新文本框。再编辑沿用现有 StartTextInput(existingShape)。
        bool onBorder = false;
        const int idx = HitTextShape(e.pos, onBorder);
        if (idx >= 0) {
            selectedShape_ = idx;
            if (onBorder) {
                movingShape_ = true;
                shapeChanged_ = false;
                shapeDownLocal = e.pos;
                shapeBackup_ = doc_.shapes[idx];
                shapeDownBounds = shapeBackup_.Bounds();
                UpdateShapeOverlay();
            } else {
                StartTextInput({ float(doc_.shapes[idx].x0), float(doc_.shapes[idx].y0) }, idx, e.pos);
            }
            e.handled = true;
            return;
        }
        StartTextInput({ ip.x - sp.x, ip.y - sp.y });
        e.handled = true;
        return;
    }
    drawing_ = true;
    draft_ = sc::Shape{};
    draft_.tool = tool_;
    ApplyToolStyle(draft_);
    draft_.x0 = draft_.x1 = int(ip.x - sp.x);
    draft_.y0 = draft_.y1 = int(ip.y - sp.y);
    if (tool_ == sc::Tool::Number) draft_.number = ++doc_.numberCounter;
    if (tool_ == sc::Tool::Curve) draft_.pts.push_back({ ip.x - sp.x, ip.y - sp.y });
    else if (tool_ == sc::Tool::Line) {
        // 线条：默认自由路径 → 先落起点，沿途追加点；按住 Shift 才是直线。
        draft_.pts.push_back({ ip.x - sp.x, ip.y - sp.y });
    }
    else if (StrokeMode()) {
        // 涂抹笔画：按下先落一个点；按住 Shift 时补第二个点
        // （直线模式：末点跟着鼠标走，见目标项目 ShapeMosaic::mouseDown）。
        draft_.pts.push_back({ ip.x - sp.x, ip.y - sp.y });
        if ((::GetKeyState(VK_SHIFT) & 0x8000) != 0)
            draft_.pts.push_back({ ip.x - sp.x, ip.y - sp.y });
    }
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
            SetPickerCaptureVisible(true);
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
    if (movingShape_) {
        const float s = Scale();
        const int dx = int(std::lround((e.pos.x - shapeDownLocal.x) * s));
        const int dy = int(std::lround((e.pos.y - shapeDownLocal.y) * s));
        shapeChanged_ = shapeChanged_ || dx != 0 || dy != 0;
        doc_.shapes[selectedShape_] = shapeBackup_;
        doc_.shapes[selectedShape_].Move(dx, dy);
        RefreshShapes();
        UpdateShapeOverlay();
        e.handled = true;
        return;
    }
    if (resizingShape_) {
        const float s = Scale();
        if (!BoxResizeShape(shapeBackup_)) {
            // 端点/圆心拖拽：直接改锚点（图像像素），不走包围盒等比映射 ——
            // 对齐目标项目各 Shape 拖 dragger 的语义（箭头/直线改起终点、
            // 涂抹改笔画首尾、序号挪圆心）。
            doc_.shapes[selectedShape_] = shapeBackup_;
            auto& sh = doc_.shapes[selectedShape_];
            const auto ip = ClientToImage(e.pos, s);
            const auto sp = SelPx();
            const float px = ip.x - sp.x, py = ip.y - sp.y;
            const bool first = shapeDragHandle_ == 0;
            switch (shapeBackup_.tool) {
            case sc::Tool::Arrow:
                if (first) { sh.x0 = int(std::lround(px)); sh.y0 = int(std::lround(py)); }
                else       { sh.x1 = int(std::lround(px)); sh.y1 = int(std::lround(py)); }
                break;
            case sc::Tool::Line:
                // 自由路径的端点拖拽：继续画自由路径 / Shift 直线（见 ExtendFreePath）
                ExtendFreePath(sh, first, px, py);
                break;
            case sc::Tool::Mosaic:
            case sc::Tool::Eraser:
                if (shapeBackup_.filled) {
                    if (first) { sh.x0 = int(std::lround(px)); sh.y0 = int(std::lround(py)); }
                    else       { sh.x1 = int(std::lround(px)); sh.y1 = int(std::lround(py)); }
                } else {
                    // 涂抹模式：端点拖拽与自由路径线条同一语义 —— 继续画自由路径
                    //（Shift 直线），而不是把首/尾点直接拉过去连成一条直线。
                    ExtendFreePath(sh, first, px, py);
                }
                break;
            case sc::Tool::Number:
                if (first) {   // 圆心 = 整体移动
                    sh.x0 = int(std::lround(px));
                    sh.y0 = int(std::lround(py));
                } else if (shapeDragHandle_ == 1) {   // 嘴尖 = 转向
                    constexpr float kPi = 3.14159265358979323846f;
                    sh.angleDeg = std::atan2(py - float(shapeBackup_.y0),
                                             px - float(shapeBackup_.x0)) * 180.f / kPi;
                } else {                              // 对面中点 = 改半径（8..86 = 滑块值域）
                    const float d = std::hypot(px - float(shapeBackup_.x0),
                                               py - float(shapeBackup_.y0));
                    sh.width = int(std::clamp(std::lround(d), 8L, 86L));
                }
                break;
            default: break;
            }
            shapeChanged_ = true;
            RefreshShapes();
            UpdateShapeOverlay();
            e.handled = true;
            return;
        }
        dui::Rect r{ shapeDownBounds.x / s, shapeDownBounds.y / s,
                     shapeDownBounds.w / s, shapeDownBounds.h / s };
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
        shapeChanged_ = true;
        doc_.shapes[selectedShape_] = shapeBackup_;
        doc_.shapes[selectedShape_].ResizeFromBounds(shapeDownBounds, ClientToImageRect(r, s));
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
        // 选区平移 → 形状按原点差反向平移，屏幕位置不动（马赛克路径不跟着跑）。
        RebaseShapesToSelection(SelPx());
        PreviewSelectionCrop();
        LayoutToolbar();
        e.handled = true;
        return;
    }
    if (resizingSel_) {
        const float dx = e.pos.x - downLocal.x, dy = e.pos.y - downLocal.y;
        dui::Rect r = downSelDip;
        switch (dragHandle_) {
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
        r.w = std::max(8.f, r.w);
        r.h = std::max(8.f, r.h);
        selDip_ = r;
        UpdateSelDip();
        // 同上：选区缩放（原点变了）→ 形状按原点差反向平移，屏幕位置不动。
        RebaseShapesToSelection(SelPx());
        PreviewSelectionCrop();
        LayoutToolbar();
        e.handled = true;
        return;
    }
    if (!drawing_) {
        UpdateHover(e.pos);   // 空闲移动：悬停判定（夹点 / 滚轮可调 / 按下可拖）
        return;
    }
    const auto ip = ClientToImage(e.pos, Scale());
    const auto sp = SelPx();
    draft_.x1 = int(ip.x - sp.x);
    draft_.y1 = int(ip.y - sp.y);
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
        const dui::Vec2 cur{ ip.x - sp.x, ip.y - sp.y };
        if (draft_.pts.empty()) draft_.pts.push_back(cur);
        if (shift) {
            draft_.pts = { draft_.pts.front(), cur };
        } else {
            draft_.pts.push_back(cur);
        }
        // 端点字段镜像（夹点、命中、包围盒都按起终点读）
        draft_.x0 = int(std::lround(draft_.pts.front().x));
        draft_.y0 = int(std::lround(draft_.pts.front().y));
        draft_.x1 = int(std::lround(draft_.pts.back().x));
        draft_.y1 = int(std::lround(draft_.pts.back().y));
    }
    else if (draft_.tool == sc::Tool::Curve) draft_.pts.push_back({ ip.x - sp.x, ip.y - sp.y });
    else if (stroke) {
        // 涂抹笔画：Shift 按住时不追加点，改为拖动末点 → 一条直线；
        // 松开 Shift 就是自由涂抹（目标项目 ShapeMosaic::mouseDrag 同款）。
        if (shift) {
            if (!draft_.pts.empty()) draft_.pts.back() = { ip.x - sp.x, ip.y - sp.y };
        } else {
            draft_.pts.push_back({ ip.x - sp.x, ip.y - sp.y });
        }
    }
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
    if (movingShape_ || resizingShape_) {
        movingShape_ = resizingShape_ = false;
        CommitShapeEdit();
        e.handled = true;
        return;
    }
    if (movingSel_ || resizingSel_) {
        movingSel_ = resizingSel_ = false;
        dragHandle_ = -1;
        RebaseDoc(doc_, screen_, SelPx());   // 底图按新选区重裁（形状已实时平移过）
        RefreshBase();       // 底图重裁了 → 重新上传原图 + 形状层换纹理
        RefreshShapes();
        LayoutToolbar();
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
                       // 线条：自由路径（可能首尾重合，如画个圈）→ 按点数判有效
                       (draft_.tool == sc::Tool::Line && draft_.pts.size() >= 2);
    if (valid) {
        doc_.AddShape(draft_);   // 内部触发 onChanged → 形状层重绘
        // 松手即悬停：夹点立刻出现在新元素上，滚轮接着调尺寸（原项目同款）
        hoverShape_ = static_cast<int>(doc_.shapes.size()) - 1;
    } else {
        hoverShape_ = -1;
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
        if (e.key == VK_ESCAPE) { Close(); return true; }
        if ((e.key == VK_DELETE || e.key == VK_BACK) && selectedShape_ >= 0) {
            DeleteSelectedShape();
            return true;
        }
        if ((e.key == VK_DELETE || e.key == VK_BACK) && hoverShape_ >= 0) {
            // 没有选中但有悬停：删悬停元素（原项目 History::removeHoverShape）
            doc_.RemoveShape(hoverShape_);
            hoverShape_ = -1;
            UpdateShapeOverlay();
            return true;
        }
        return false;
    }
    switch (e.key) {
    case 'R': CopyColor(false, true, false); return true;
    case 'H': CopyColor(true, false, false); return true;
    case 'K': CopyColor(false, false, true); return true;
    }
    if (stage_ == Stage::Marking) {
        switch (e.key) {
        case 'P': DoPin(); return true;
        case 'S': DoSave(); return true;
        case 'C': DoCopy(); return true;
        case 'Z': if (doc_.Undo()) { ClearShapeSelection(); ApplyDoc(); } return true;
        case 'Y': if (doc_.Redo()) { ClearShapeSelection(); ApplyDoc(); } return true;
        }
    }
    return false;
}

void MainWindow::StartTextInput(dui::Vec2 posImg, int existingShape, dui::Vec2 clickDip) {
    CommitTextInput();              // 已有编辑器开着就先落账（正常流程到不了这）
    editingText_ = true;
    editingShape_ = existingShape;
    textPosImg_ = posImg;
    const float s = Scale();
    // 形状坐标（相对选区左上角）→ 客户区 DIP：除以缩放后必须加上选区自身偏移
    // selDip_（与 ShapeDraggersDip 等换算同一口径），漏加会让编辑框整体跑偏。
    const dui::Vec2 pos{ selDip_.x + posImg.x / s, selDip_.y + posImg.y / s };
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
        fsDip = float(st.width);    // 滑块值本来就是逻辑像素
    }
    // 按需创建（对齐原项目 Ling TextBox 的语义，但每次新建+销毁，状态零残留）：
    //   文本 = 多行 TextArea —— 回车换行（原项目 TextBox.cpp VK_RETURN → insertText("\n")），
    //          点框外 / Esc / 窗口失焦提交（失焦 → OnBlur 统一收口）；
    //   序号 = 单行 TextBox —— 回车提交。
    // 提交时序号解析失败保持原值；文本清空提交 = 删形状（原项目"空文本不留痕"）。
    dui::TextBox* box = nullptr;
    if (isNumber) {
        auto* tb = Root()->AddChild<dui::TextBox>(NumberEditorStyle(pos, fsDip, color));
        tb->SetText(text);
        tb->OnSubmit([this] { CommitTextInput(); });
        tb->OnBlur([this] { CommitTextInput(); });
        tb->OnKeyDown([this](dui::KeyEvent& e) {
            if (e.key != VK_ESCAPE || e.ctrl || e.alt) return;
            e.handled = true;
            dui::SetFocus(canvas_);     // 失焦 → OnBlur → 提交
        });
        textEditor_ = tb;
        textReader_ = [tb] { return tb->GetText(); };
        box = tb;
    } else {
        // 多行编辑框带 Padding(上下3/左右6)：框锚点 = 文字原点 − padding，编辑态
        // 文字仍从 textPosImg_/形状 (x0,y0) 起画，与提交态 DrawTextRun 一致。
        auto* ta = Root()->AddChild<dui::TextArea>(
            TextEditorStyle(dui::Vec2{ pos.x - 6.f, pos.y - 3.f }, fsDip, color));
        ta->SetText(text);
        ta->OnBlur([this] { CommitTextInput(); });
        ta->OnKeyDown([this](dui::KeyEvent& e) {
            if (e.key != VK_ESCAPE || e.ctrl || e.alt) return;
            e.handled = true;
            dui::SetFocus(canvas_);     // 失焦 → OnBlur → 提交
        });
        // Tunnel 相位抢在 TextBox 光标定位之前：压在编辑框边缘带 = 提交并转入
        // 拖动移动（原项目 ShapeText::mouseDown hoverDraggerIndex==8）。
        ta->OnPointerDown([this](dui::PointerEvent& e) { OnTextEditorDown(e); },
                          dui::Phase::Tunnel);
        // 边缘带悬停光标 = 可拖动（原项目 ShapeText::setCursor IDC_SIZEALL）；
        // 框内照常文本光标。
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
    // 再编辑：光标落在鼠标点击处（点击事件落在画布上、新建的编辑器收不到，不设的
    // 话取得焦点时默认落在文末）。排版未就绪时由 TextBox 记下坐标、首帧排版后落位。
    if (existingShape >= 0 && box != nullptr && clickDip.x >= 0.f && clickDip.y >= 0.f) {
        box->SetCaretFromPoint(clickDip);
    }
    // 再编辑期间画布上先"擦掉"该文本，由编辑器呈现（原项目 ShapeText::paint 的
    // isEditing 分支）；序号编辑框叠在圆上，圆要留着。
    if (shapeLayer_) {
        shapeLayer_->SetEditingIndex(existingShape >= 0 && !isNumber ? existingShape : -1);
    }
}

// 编辑中压在多行编辑框边缘带：提交（文字画回画布）并转入拖动移动。
// e.pos 是编辑器单元空间 = 客户区 DIP（编辑器无变换），与画布事件同一坐标系。
void MainWindow::OnTextEditorDown(dui::PointerEvent& e) {
    dui::Element* ed = textEditor_;
    if (ed == nullptr) return;
    const dui::Rect b = ed->Bounds();
    constexpr float kBand = 5.f;   // 边缘带半宽（DIP），与 HitTextShape 同口径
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

// 提交：读回文字 → 生成/更新形状 → 失焦 + 销毁编辑器。
// 触发源 = 编辑器 OnBlur（点框外 / Esc / 窗口失焦）与序号编辑器 OnSubmit（回车）。
// textEditor_ 是重入闸：SetFocus 触发的 blur 会再次进本函数，此时直接短路。
void MainWindow::CommitTextInput() {
    if (textEditor_ == nullptr) return;
    dui::Element* ed = textEditor_;
    textEditor_ = nullptr;
    const int idx = editingShape_;
    editingText_ = false;
    editingShape_ = -1;
    textCommitTick_ = ::GetTickCount64();

    const dui::String text = textReader_ ? textReader_() : dui::String();
    textReader_ = nullptr;   // 闭包里的编辑器指针马上要延迟销毁，先摘掉防悬空

    // 再编辑：序号按解析结果更新（失败保持原值）；文本空 = 删形状，非空 = 更新。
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

    if (shapeLayer_) shapeLayer_->SetEditingIndex(-1);   // 编辑器收摊，文本画回画布
    dui::SetFocus(canvas_);          // 触发编辑器 blur → OnBlur → 重入被闸短路
    if (ed != nullptr && ed->Parent() != nullptr) Root()->RemoveChild(ed);  // 延迟到帧末销毁
    RefreshShapes();
    UpdateShapeOverlay();
}

// 自动化端到端测试钩子：按真实交互时序推进到"文本编辑中"（见 MainWindow.h 注释）。
dui::Element* MainWindow::DriveTextTestForAutomation(bool typeText) {
    // 1) 框选：按下 (500,400) → 拖到 (1100,800) → 抬起（FinishSelection 进 Marking）
    dui::PointerEvent down{}, move{}, up{};
    down.pos = dui::Vec2{ 500.f, 400.f };  down.button = dui::PointerButton::Left;
    move.pos = dui::Vec2{ 1100.f, 800.f };
    up.pos = dui::Vec2{ 1100.f, 800.f };   up.button = dui::PointerButton::Left;
    OnCanvasDown(down);
    OnCanvasMove(move);
    OnCanvasUp(up);
    // 2) 选中"文本"工具（对齐真实点击工具按钮后的状态）
    tool_ = sc::Tool::Text;
    if (toolbar_) toolbar_->SetTool(sc::Tool::Text);
    if (subToolbar_) subToolbar_->SetTool(sc::Tool::Text);
    ClearShapeSelection();
    LayoutToolbar();
    // 3) 选区内点击落文本框（真实路径：OnCanvasDown → StartTextInput）
    dui::PointerEvent drop{};
    drop.pos = dui::Vec2{ 700.f, 500.f };
    drop.button = dui::PointerButton::Left;
    OnCanvasDown(drop);
    // 4) 打字（WM_CHAR 同路径）
    if (typeText && textEditor_)
        for (wchar_t ch : L"编辑ABC123") dui::DispatchChar(textEditor_, ch);
    return textEditor_;
}

// 自动化端到端测试钩子（再编辑路径，见 MainWindow.h 注释）。
dui::Element* MainWindow::DriveReeditTestForAutomation() {
    if (textEditor_ == nullptr) return nullptr;
    CommitTextInput();              // 文字画回画布（文本形状追加到末尾）
    if (doc_.shapes.empty()) return nullptr;
    const int idx = static_cast<int>(doc_.shapes.size()) - 1;
    if (doc_.shapes[idx].tool != sc::Tool::Text) return nullptr;
    StartTextInput({ float(doc_.shapes[idx].x0), float(doc_.shapes[idx].y0) }, idx);
    return textEditor_;
}

// 自动化测试钩子（自由路径端点延伸，见 MainWindow.h 注释）。
// 时序与真实交互一致：框选 → 选线条工具 → 画一条三段自由路径 → 悬停到路径
// 端点（夹点出现）→ 在端点夹点按下 → 拖两段 → 抬起。
// shift = true 时拖拽期间按住 Shift（端点直接跟到鼠标 = 直线）。
// fromHead = true 拖首端（轨迹倒序前插）。
int MainWindow::DrivePathExtendTestForAutomation(bool shift, bool fromHead) {
    const auto downAt = [&](dui::Vec2 p) {
        dui::PointerEvent e{};
        e.pos = p; e.button = dui::PointerButton::Left;
        OnCanvasDown(e);
    };
    const auto moveAt = [&](dui::Vec2 p) {
        dui::PointerEvent e{};
        e.pos = p;
        OnCanvasMove(e);
    };
    const auto upAt = [&](dui::Vec2 p) {
        dui::PointerEvent e{};
        e.pos = p; e.button = dui::PointerButton::Left;
        OnCanvasUp(e);
    };
    // 1) 框选 (500,400) → (1100,800)（抬起即 FinishSelection → 进 Marking）
    downAt({ 500.f, 400.f });
    moveAt({ 1100.f, 800.f });
    upAt({ 1100.f, 800.f });
    // 2) 选"线条"工具（对齐真实点击工具按钮后的状态）
    tool_ = sc::Tool::Line;
    if (toolbar_) toolbar_->SetTool(sc::Tool::Line);
    if (subToolbar_) subToolbar_->SetTool(sc::Tool::Line);
    ClearShapeSelection();
    LayoutToolbar();
    // 3) 画一条自由路径：按下 + 两段移动（尾端落在 (700,600)）
    downAt({ 600.f, 500.f });
    moveAt({ 700.f, 500.f });
    moveAt({ 700.f, 600.f });
    upAt({ 700.f, 600.f });
    // 4) 悬停到要拖的那一端 → 夹点出现
    const dui::Vec2 grip = fromHead ? dui::Vec2{ 600.f, 500.f } : dui::Vec2{ 700.f, 600.f };
    const dui::Vec2 drag1 = fromHead ? dui::Vec2{ 560.f, 450.f } : dui::Vec2{ 760.f, 650.f };
    const dui::Vec2 drag2 = fromHead ? dui::Vec2{ 520.f, 400.f } : dui::Vec2{ 800.f, 700.f };
    moveAt(grip);
    // 5) 在端点夹点按下 → 拖两段 → 抬起
    BYTE kb[256] = {};
    ::GetKeyboardState(kb);
    BYTE saved = kb[VK_SHIFT];
    kb[VK_SHIFT] = shift ? 0x80 : 0x00;
    ::SetKeyboardState(kb);
    downAt(grip);
    moveAt(drag1);
    moveAt(drag2);
    upAt(drag2);
    kb[VK_SHIFT] = saved;
    ::SetKeyboardState(kb);
    // 6) 返回被延伸的形状索引
    for (int i = static_cast<int>(doc_.shapes.size()) - 1; i >= 0; --i)
        if (doc_.shapes[i].tool == sc::Tool::Line) return i;
    return -1;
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

void MainWindow::DoSave() {
    if (doc_.base.empty()) return;
    if (!doc_.ComposeForExport(*this, mark_->TextureId(), shot_->TextureId(),
                               screen_.w, screen_.h, SelOriginPx()))
        return;   // 离屏渲染 → 导出前合成一次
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

void MainWindow::DoCopy() {
    if (!doc_.ComposeForExport(*this, mark_->TextureId(), shot_->TextureId(),
                               screen_.w, screen_.h, SelOriginPx()))
        return;   // 离屏渲染 → 导出前合成一次
    if (doc_.work.CopyToClipboard()) Close();
}

bool MainWindow::OnClosing() {
    if (onExit) onExit();
    return true;
}
