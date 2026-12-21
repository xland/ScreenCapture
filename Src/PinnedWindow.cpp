#include "pch.h"
#include "PinnedWindow.h"
#include "CustomPrograms.h"

namespace {
constexpr wchar_t kGlyphPin = L'\uE6A2';    // 原项目 ToolLong 的钉图字形
constexpr wchar_t kGlyphClose = L'\uE62D';  // 原项目 ToolMain 的关闭字形
constexpr float kIcon = 13.f;
constexpr dui::Color kInk = 0xFF333333;
constexpr dui::Color kBlue = 0xFF1677FF;

const wchar_t* IconFamily() {
    static const wchar_t* family = dui::LoadFontFamilyFromResource(L"IDR_FONT");
    return family != nullptr ? family : L"icon";
}

dui::Style ChromeStyle(float right, float top, float w, float h) {
    return dui::Style()
        .Position(dui::Position::Absolute).Right(right).Top(top)
        .Width(w).Height(h).FlexShrink(0.f)
        .Background(0xFFFFFFFF).BorderWidth(1.f).BorderColor(0xFFA8A8A8)
        .CornerRadius(2.f).AppRegion(dui::AppRegion::NoDrag)
        .JustifyContent(dui::Justify::Center).AlignItems(dui::Align::Center)
        .When(dui::State::Hover, dui::Style().Background(0xFFF2F2F2));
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
          .center = false,
          .resizable = false,
          .doubleClickMaximize = false,
          .topmost = true,
          .toolWindow = true,
          .excludeFromCapture = true,   // 下次抓屏时不把钉窗拍进去
          .corner = dui::WindowCorner::NoRound,   // 本工具所有窗口都不带圆角
      }),
      doc_(std::move(doc)), boundsPx_(boundsPx) {
    if (!doc_.base.empty())
        aspect_ = float(doc_.base.w) / float(doc_.base.h);
}

void PinnedWindow::OnCreate() {
    // 首帧在 AddWindow 内 Show 之前渲染：自定义程序必须提前就绪（底图走 sc.image）。
    {
        dui::String err;
        if (!sc::EnableCustomPrograms(*this, err)) {
            OutputDebugStringW((L"[ScreenCapture] custom programs failed: " + err + L"\n").c_str());
        }
    }
    // 就位：boundsPx_ = 底图在屏幕上的目标矩形（物理像素，即选区原位）。
    // 蓝边加在目标矩形外侧，使窗口内的图像内容恰好盖住原选区；边框宽
    // kBorder DIP → 按目标位置所在显示器的 DPI 换算成物理像素。
    const float targetScale = dui::Screen::FromPoint(boundsPx_.x, boundsPx_.y).dpi / 96.f;
    const float bp = kBorder * targetScale;
    SetBoundsPx(dui::Rect{ boundsPx_.x - bp, boundsPx_.y - bp,
                           boundsPx_.w + bp * 2.f, boundsPx_.h + bp * 2.f });
    dui::Panel* root = Root();
    root->SetStyle(dui::Style().Background(kBlue).AppRegion(dui::AppRegion::NoDrag));

    const dui::Vec2 cs = ClientSizeDip();
    const float iw = std::max(1.f, cs.x - kBorder * 2.f);
    const float ih = std::max(1.f, cs.y - kBorder * 2.f);

    image_ = root->AddChild<BitmapImage>(dui::Style()
        .Position(dui::Position::Absolute).Left(kBorder).Top(kBorder)
        .Width(iw).Height(ih).ZIndex(0).AppRegion(dui::AppRegion::NoDrag));
    image_->Set(doc_.base);       // 只显示原图；标记由形状层画
    // 形状层：与图像完全重合（ZIndex 1，在图像之上、把手层之下）。
    // 矩形只作定位基准，不裁剪：选区外也允许有标记。
    shapeLayer_ = root->AddChild<ShapeLayer>(dui::Style()
        .Position(dui::Position::Absolute).Left(kBorder).Top(kBorder)
        .Width(iw).Height(ih).ZIndex(1));
    shapeLayer_->SetDoc(&doc_);
    shapeLayer_->SetSourceTexture(image_->TextureId(), doc_.base.w, doc_.base.h, dui::Vec2{ 0.f, 0.f });
    // 标记变化 → 刷新马赛克下垫图 + 重绘形状层
    doc_.onChanged = [this] { RefreshShapes(); };
    image_->OnPointerDown(this, &PinnedWindow::OnImageDown);
    image_->OnPointerMove(this, &PinnedWindow::OnImageMove);
    image_->OnPointerUp(this, &PinnedWindow::OnImageUp);
    image_->OnKeyDown([this](dui::KeyEvent& e) { OnKey(e); }, dui::Phase::Tunnel);
    image_->SetFocusable(true);
    dui::SetFocus(image_);

    shapeOverlay_ = root->AddChild<Overlay>(dui::Style()
        .Position(dui::Position::Absolute).Left(kBorder).Top(kBorder)
        .Width(iw).Height(ih).ZIndex(2).Visible(false));
    shapeOverlay_->drawMask = false;
    shapeOverlay_->showLabel = false;
    shapeOverlay_->showHandles = true;

    // 与原项目钉窗一致：工具条默认可见，位置随窗口移动/缩放重排。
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

    // 右上角：置顶切换 + 关闭（图标随置顶状态变色）。
    pinBtn_ = root->AddChild<dui::Panel>(ChromeStyle(38.f, 6.f, 28.f, 24.f));
    pinIcon_ = pinBtn_->AddChild<dui::Icon>(dui::Style()
        .Width(kIcon).Height(kIcon).FontSize(kIcon).Color(kBlue));
    pinIcon_->SetGlyph(kGlyphPin, IconFamily());
    pinBtn_->OnClick([this](dui::PointerEvent&) {
        topmost_ = !topmost_;
        SetTopmost(topmost_);
        pinIcon_->Set(dui::Prop::Color, topmost_ ? kBlue : 0xFF888888);
    });

    closeBtn_ = root->AddChild<dui::Panel>(ChromeStyle(6.f, 6.f, 28.f, 24.f));
    auto* closeIcon = closeBtn_->AddChild<dui::Icon>(dui::Style()
        .Width(kIcon).Height(kIcon).FontSize(kIcon).Color(kInk));
    closeIcon->SetGlyph(kGlyphClose, IconFamily());
    closeBtn_->OnClick([this](dui::PointerEvent&) { Close(); });

    grip_ = root->AddChild<dui::Panel>(dui::Style()
        .Width(14.f).Height(14.f).Background(0xAA9AA0A6).CornerRadius(2.f)
        .AppRegion(dui::AppRegion::NoDrag));
    grip_->OnPointerDown(this, &PinnedWindow::OnGripDown);
    grip_->OnPointerMove(this, &PinnedWindow::OnGripMove);
    grip_->OnPointerUp(this, &PinnedWindow::OnGripUp);

    RepositionChrome();
    RefreshShapes();   // 钉图可能已带马赛克形状（主窗口钉过来的文档）
}

// 底图在客户区里的实际显示矩形（DIP）：与 dui::Image 的 object-fit: contain
// 同一算法（见 ShapeRenderer.cpp::FitBaseImage），保证标记与底图严丝合缝。
dui::Rect PinnedWindow::ImageRectDip() const {
    const dui::Vec2 cs = ClientSizeDip();
    const float iw = std::max(1.f, cs.x - kBorder * 2.f);
    const float ih = std::max(1.f, cs.y - kBorder * 2.f);
    const dui::Rect content{ kBorder, kBorder, iw, ih };
    return sc::FitBaseImage(content, doc_.base.w, doc_.base.h, Scale()).dstDip;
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

void PinnedWindow::RepositionChrome() {
    const dui::Vec2 cs = ClientSizeDip();
    const float iw = std::max(1.f, cs.x - kBorder * 2.f);
    const float ih = std::max(1.f, cs.y - kBorder * 2.f);
    if (image_) image_->SetStyle(dui::Style()
        .Position(dui::Position::Absolute).Left(kBorder).Top(kBorder)
        .Width(iw).Height(ih).ZIndex(0).AppRegion(dui::AppRegion::NoDrag));
    if (shapeLayer_) {
        // 形状层与底图的**实际显示矩形**重合，但不裁剪：选区外也可绘制。
        const dui::Rect dst = ImageRectDip();
        shapeLayer_->SetStyle(dui::Style()
            .Position(dui::Position::Absolute).Left(dst.x).Top(dst.y)
            .Width(dst.w).Height(dst.h).ZIndex(1));
        // 图像左上角（客户区物理像素）与显示缩放：钉窗里图像按窗口大小缩放显示，
        // 故 1 图像像素 = (显示宽物理像素) / 图像宽。
        const float s = Scale();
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
    if (closeBtn_) closeBtn_->SetStyle(ChromeStyle(6.f, 6.f, 28.f, 24.f));
    if (pinBtn_) pinBtn_->SetStyle(ChromeStyle(38.f, 6.f, 28.f, 24.f));
    if (grip_) grip_->SetStyle(dui::Style()
        .Position(dui::Position::Absolute).Right(3.f).Bottom(3.f)
        .Width(14.f).Height(14.f).Background(0xAA9AA0A6).CornerRadius(2.f)
        .AppRegion(dui::AppRegion::NoDrag));

    if (toolbar_) {
        const float s = Scale();
        const auto msz = toolbar_->MeasuredSize(s);
        const bool showSub = subToolbar_ && tool_ != sc::Tool::None;
        const auto ssz = showSub ? subToolbar_->MeasuredSize(s) : dui::Vec2{ 0.f, 0.f };
        const float gap = 2.f, outside = 6.f;
        const float groupH = msz.y + (showSub ? gap + ssz.y : 0.f);
        const float x = std::max(0.f, cs.x - msz.x - outside);
        const float y = std::max(0.f, cs.y - groupH - outside);
        toolbar_->SetPlace(x, y);
        if (showSub) {
            float subX = x;
            if (tool_ == sc::Tool::Mosaic || tool_ == sc::Tool::Eraser)
                subX = x + toolbar_->ToolCenterOffsetDip(tool_, s) - ssz.x / 2.f;
            subX = std::clamp(subX, 0.f, std::max(0.f, cs.x - ssz.x));
            subToolbar_->SetAnchor(subX, y + msz.y + gap);
        }
    }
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
    movingShape_ = resizingShape_ = false;
    shapeChanged_ = false;
    lastShapeDownIdx_ = -1;
    UpdateShapeOverlay();
}

void PinnedWindow::UpdateShapeOverlay() {
    if (!shapeOverlay_) return;
    const bool show = tool_ == sc::Tool::None && !editingText_ &&
                      selectedShape_ >= 0 && selectedShape_ < static_cast<int>(doc_.shapes.size());
    if (!show) {
        shapeOverlay_->Set(dui::Prop::Visible, false);
        return;
    }
    shapeOverlay_->selDip = ImageToClientRect(doc_.shapes[selectedShape_].Bounds());
    shapeOverlay_->Set(dui::Prop::Visible, true);
    shapeOverlay_->UpdateLabel(Scale());
    shapeOverlay_->InvalidatePaint();
}

void PinnedWindow::UpdateCursor(dui::Vec2 posDip) {
    if (!image_) return;
    dui::Cursor c = dui::Cursor::Arrow;
    if (movingShape_) c = dui::Cursor::SizeAll;
    else if (resizingShape_) c = HandleCursor(shapeDragHandle_);
    else if (tool_ == sc::Tool::Text) c = dui::Cursor::IBeam;
    else if (tool_ != sc::Tool::None) c = dui::Cursor::Crosshair;
    else if (HitShape(posDip) >= 0) c = dui::Cursor::SizeAll;
    image_->Set(dui::Prop::Cursor, c);
}

int PinnedWindow::HitShape(dui::Vec2 posDip) const {
    if (doc_.shapes.empty()) return -1;
    const auto ip = ClientToImage(posDip);
    for (int i = static_cast<int>(doc_.shapes.size()) - 1; i >= 0; --i) {
        if (doc_.shapes[i].HitTest(int(ip.x), int(ip.y), 4)) return i;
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
    winDownLocal = e.pos;
    winDownBounds = BoundsPx();
    e.handled = true;
}

void PinnedWindow::OnImageMove(dui::PointerEvent& e) {
    UpdateCursor(e.pos);
    if (movingWindow_) {
        const float s = Scale();
        SetBoundsPx({ winDownBounds.x + (e.pos.x - winDownLocal.x) * s,
                      winDownBounds.y + (e.pos.y - winDownLocal.y) * s,
                      winDownBounds.w, winDownBounds.h });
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

void PinnedWindow::OnGripDown(dui::PointerEvent& e) {
    resizing_ = true;
    downLocal = e.pos;
    downBounds = BoundsPx();
    grip_->SetCapture();
    e.handled = true;
}

void PinnedWindow::OnGripMove(dui::PointerEvent& e) {
    if (!resizing_) return;
    const float s = Scale();
    const float dxPx = (e.pos.x - downLocal.x) * s;
    const float dyPx = (e.pos.y - downLocal.y) * s;
    const float dw = std::max(dxPx, dyPx * aspect_);
    int nw = std::max(minW_, static_cast<int>(downBounds.w + dw));
    int nh = static_cast<int>(std::lround(nw / aspect_));
    if (nh < minH_) { nh = minH_; nw = static_cast<int>(std::lround(nh * aspect_)); }
    SetBoundsPx(dui::Rect{ downBounds.x, downBounds.y, float(nw), float(nh) });
    e.handled = true;
}

void PinnedWindow::OnGripUp(dui::PointerEvent& e) {
    resizing_ = false;
    if (grip_->HasCapture()) grip_->ReleaseCapture();
    e.handled = true;
}

bool PinnedWindow::OnClosing() {
    if (onCloseRequest) onCloseRequest();
    return true;
}
