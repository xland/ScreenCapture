// MainWindow — 全屏覆盖窗口：框选 → 就地工具栏 → 标记/选中编辑/保存/复制/钉住。
#pragma once
#include "pch.h"
#include "Raster.h"
#include "EditorDoc.h"
#include "BitmapImage.h"
#include "ShapeLayer.h"
#include "ShapeEditor.h"
#include "Overlay.h"
#include "Toolbar.h"
#include "Picker.h"

class MainWindow final : public dui::Window {
public:
    MainWindow();

    // 参数 2 = 选区在屏幕上的物理像素矩形（虚拟桌面坐标），钉窗按它就位。
    std::function<void(EditorDoc&&, dui::Rect selScreenPx)> onPin;
    std::function<void()> onExit;

protected:
    void OnCreate() override;
    void OnDpiChanged(const dui::DpiChanged&) override;
    bool OnClosing() override;

private:
    enum class Stage { Selecting, Marking };
    Stage stage_ = Stage::Selecting;

    dui::Rect virtual_{};
    sc::Raster screen_;
    EditorDoc doc_;
    // 当前形状坐标所对应的选区（客户区物理像素）：形状坐标随它一起换算，
    // 保证形状在**屏幕上的绝对位置**不变（选区移动/缩放时不跟着跑）。
    dui::Rect shapeAnchorPx_{};
    // **当前显示中**的底图像素尺寸（拖选区时 mark_ 显示的是预览裁剪图，
    // 尺寸与 doc_.base 不同）。形状层的 contain 适配必须按它算，否则底图被
    // 居中偏移，形状会在拖拽过程中跟着漂移、松手后又跳回。
    int dispBaseW_ = 0, dispBaseH_ = 0;

    dui::Panel* canvas_ = nullptr;
    BitmapImage* shot_ = nullptr;   // 底图层：整屏截图
    BitmapImage* mark_ = nullptr;   // 底图层：选区原图（未标记）
    ShapeLayer* shapeLayer_ = nullptr;   // 形状层：GPU 画所有标记
    Overlay* overlay_ = nullptr;    // 遮罩 / 蓝框 / 选区把手
    Overlay* shapeOverlay_ = nullptr;  // 已选中形状的把手（不画遮罩）
    Picker* picker_ = nullptr;      // 取景放大镜：框选阶段跟随鼠标（窗口内元素，非独立窗口）
    MainToolbar* toolbar_ = nullptr;
    SubToolbar* subToolbar_ = nullptr;
    // 文本/序号编辑状态（按需创建编辑器、用完销毁）：文本 = 多行 TextArea（回车换行，
    // 失焦/Esc 提交），序号 = 单行 TextBox（回车提交）。逻辑在 sc::TextEditState。
    sc::TextEditState text_;

    bool selecting_ = false;
    dui::Vec2 anchorDip{}, curDip{};
    dui::Rect selDip_{};
    // 框选阶段的高亮窗口矩形缓存（屏幕物理像素，Z 序自上而下）：悬停命中哪个窗口
    // 就把它高亮成选区，单击确认该窗口；按住拖动超过 3 DIP 才切换为自由框选。
    std::vector<dui::Rect> winRects_;
    ULONGLONG winRectsTick_ = 0;
    bool winRectsValid_ = false;
    bool dragMoved_ = false;   // 本次按下是否已越过 3 DIP 阈值进入自由框选
    void RefreshWinRects();
    // 按客户区 DIP 位置评估悬停窗口：命中则 selDip_ = 该窗口矩形（DIP），否则清空。
    void UpdateHoverWindow(dui::Vec2 posDip);

    bool movingSel_ = false;
    bool resizingSel_ = false;
    int dragHandle_ = -1;
    dui::Vec2 downLocal{};
    dui::Rect downSelDip{};

    // 已绘制元素：选中 / 拖动 / 缩放 / 悬停（sc::ShapeDragState，两个窗口共用）。
    sc::ShapeDragState drag_;

    sc::Tool tool_ = sc::Tool::None;
    bool drawing_ = false;
    sc::Shape draft_;

    void GrabScreen();
    void RefreshBase();        // 底图变了：重新上传原图（拖动标记时不走这里）
    // 形状层采样纹理（整屏截图）：原点 = 形状坐标系原点（SelOriginPx），值没变不重复下发。
    void SyncShapeSourceTexture();
    void RefreshShapes();      // 标记变了：只让形状层重绘（GPU）
    // 马赛克下垫采样纹理（底图 + 该马赛克下方已绘元素）按需重建：形状 / 底图 /
    // 默认采样上下文变化才做离屏合成，其余（如草稿路径移动）跳过。
    sc::MosaicUnderlayCache mosaicUnderlays_;
    // 马赛克/橡皮擦手势中（画草稿 / 拖拽已有元素）：形状层画粉色预览、
    // 下垫图跳过重建，手势结束的第一次 RefreshShapes 一次性重建。
    bool previewShapes_ = false;
    void PreviewSelectionCrop();
    // LayoutLayers 里 overlay_ / shapeOverlay_ 的整客户区样式缓存（只随客户区 DIP
    // 尺寸变；拖选区时不变，跳过每帧 SetStyle）。
    dui::Vec2 layersClientDip_{};
    bool layersStyleValid_ = false;
    // 形状层采样纹理：上次下发的 shot_ 纹理 id 与原点（整屏截图坐标）。
    uint32_t srcTexId_ = 0;
    dui::Vec2 srcTexOriginPx_{};
    bool srcTexOriginValid_ = false;
    void ApplyDoc();
    void LayoutLayers();
    dui::Rect SelPx() const;
    // 选区左上角在**整屏截图纹理**里的像素位置（客户区物理像素；整屏纹理
    // 与客户区同原点）。马赛克/橡皮擦按它把选区图像坐标换算到纹理坐标。
    dui::Vec2 SelOriginPx() const;
    // 形状坐标锚在**屏幕绝对位置**上：形状坐标 = 选区图像坐标，选区一变就把
    // 形状按 (旧选区原点 - 新选区原点) 平移，屏幕位置保持不动（马赛克路径
    // 不会跟着选区跑）。shapeAnchorPx_ = 当前形状坐标所对应的选区（客户区 px）。
    // 拖选区期间不逐帧平移形状，只记累计偏移（ShapeShiftPx），松手一次应用。
    void RebaseShapesToSelection(const dui::Rect& newSelPx);
    // 拖选区期间的累计偏移（客户区物理像素）= shapeAnchorPx_ - SelPx()：
    // 形状坐标尚未平移，显示/命中换算时整体加回它，形状屏幕位置不动。
    dui::Vec2 ShapeShiftPx() const;
    void UpdateSelDip();
    void FinishSelection();
    void ShowToolbar();
    // 拖拽选区开始：隐藏主/子工具栏并复位工具，抬起由 ShowToolbar 只请回主工具栏。
    void HideToolbarForSelDrag();
    // LayoutToolbar 的缓存（拖选区时每帧调用，但输入只随 DPI / 当前工具 / 窗口矩形
    // 变化）：工具栏测量按 (缩放, 当前工具) 缓存，工作区按 (缩放, 窗口物理矩形) 缓存；
    // DPI 变化时由 OnDpiChanged 失效。
    dui::Vec2 tbMsz_{};
    dui::Vec2 tbSsz_{};
    bool tbMeasureValid_ = false;
    float tbMeasureScale_ = 0.f;
    sc::Tool tbMeasureTool_ = sc::Tool::None;
    dui::Rect tbWaDip_{};
    bool tbWaValid_ = false;
    float tbWaScale_ = 0.f;
    dui::Rect tbWaWinPx_{};
    // 上次下发给工具栏的位置：值没变就不重复 SetPlace/SetAnchor（每次都会标脏布局）。
    dui::Vec2 tbPlaceDip_{};
    bool tbPlaceValid_ = false;
    dui::Vec2 subAnchorDip_{};
    bool subAnchorValid_ = false;
    void EnsureToolbarLayoutInputs(float s);
    void LayoutToolbar();
    // 子工具栏当前样式（无子工具栏时 nullptr）。Style() 按值返回，这里落一份缓存
    // 再给指针 —— 公共层（sc::ApplyToolStyle / sc::StartTextEdit）统一收指针。
    const ToolStyle* ToolStyleOrNull() const;
    mutable ToolStyle styleCache_{};

    void ClearShapeSelection();
    void UpdateShapeOverlay();
    // 形状图像像素 ↔ 客户区 DIP 换算（原点 = 选区左上角 selDip_，比例 = 1/scale）。
    sc::ShapeView ShapeXform() const;
    void UpdateCursor(dui::Vec2 posDip);
    int HitSelBorder(dui::Vec2 posDip, float tol) const;
    void UpdateHover(dui::Vec2 posDip);
    void AdjustShapeSize(int idx, int dir);
    void DeleteSelectedShape();
    void CommitShapeEdit();
    void CopyColor(bool hex, bool rgb, bool cmyk);
    void CopyMousePos();
    dui::Vec2 CursorImagePt() const;

    void OnCanvasDown(dui::PointerEvent&);
    void OnCanvasMove(dui::PointerEvent&);
    void OnCanvasUp(dui::PointerEvent&);
    void OnCanvasWheel(dui::WheelEvent&);
    bool OnKey(dui::KeyEvent&);

    void DoPin();
    void DoSave();
    void DoCopy();
    // clickDip：再编辑时鼠标点击的客户区 DIP 位置；有效（>=0）则光标落到点击处
    //（点击事件落在画布 / 图像上，新建的编辑器收不到，靠它把落点传进去）。
    // 默认 {-1,-1} = 无点击位置：新建在文首、再编辑在文末。
    void StartTextInput(dui::Vec2 posImg, int existingShape = -1,
                        dui::Vec2 clickDip = dui::Vec2{ -1.f, -1.f });
    void CommitTextInput();   // 读回文字 → 生成/更新 Text 形状 → 销毁编辑器
    // 编辑中压在多行编辑框边缘带（Tunnel 相位，抢在 TextBox 光标定位之前）：
    // 提交当前编辑（文字画回画布）并转入拖动移动 —— 原项目 ShapeText::mouseDown
    // hoverDraggerIndex==8 的语义。框内按下不进本逻辑，照常编辑文本。
    // 返回 true = 已消费（sc::TextEditorEdgeDown 命中）。
    bool OnTextEditorDown(dui::PointerEvent& e);
};
