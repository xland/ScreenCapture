// PinnedWindow — 钉住图像浮窗：蓝色细边框、可拖动、
// 默认置顶并可切换；右上角置顶/关闭图标按钮；打开即可标记/选中编辑/保存/复制。
#pragma once
#include "pch.h"
#include "EditorDoc.h"
#include "BitmapImage.h"
#include "ShapeLayer.h"
#include "Overlay.h"
#include "Toolbar.h"

class PinnedWindow final : public dui::Window {
public:
    explicit PinnedWindow(const dui::Rect& boundsPx, EditorDoc&& doc);

    std::function<void()> onCloseRequest;

protected:
    void OnCreate() override;
    bool OnClosing() override;
    void OnStateChanged() override;

private:
    EditorDoc doc_;
    dui::Rect boundsPx_;
    // 钉图（图像内容，不含蓝边）在屏幕上的物理像素矩形：窗口 = 钉图 + 下方工具栏条，
    // 窗口原点 = 钉图左上角 - 蓝边，移动/缩放都只改它，窗口尺寸由 RepositionChrome 重算。
    dui::Rect imagePx_{};
    bool topmost_ = true;
    static constexpr float kBorder = 1.f;       // 钉图蓝边（与工具栏蓝框同为 1 DIP）
    static constexpr float kBarGap = 4.f;       // 钉图下边（含蓝边）到工具栏条的间距（DIP）
    static constexpr float kBarPad = 4.f;       // 工具栏条底部留白（DIP）
    static constexpr float kBarInnerGap = 2.f;  // 主工具栏与子工具栏的间距（DIP）

    dui::Panel* border_ = nullptr;       // 钉图蓝边底板（钉图区域背景，窗口透明）
    BitmapImage* image_ = nullptr;
    ShapeLayer* shapeLayer_ = nullptr;   // 形状层：GPU 画所有标记
    Overlay* shapeOverlay_ = nullptr;
    MainToolbar* toolbar_ = nullptr;
    SubToolbar* subToolbar_ = nullptr;
    dui::Panel* pinBtn_ = nullptr;
    dui::Icon* pinIcon_ = nullptr;
    dui::Panel* closeBtn_ = nullptr;
    // 文本/序号编辑器：按需创建（StartTextInput）、用完销毁（CommitTextInput）。
    // 文本 = 多行 TextArea（回车换行，失焦/Esc 提交）；序号 = 单行 TextBox（回车提交）。
    dui::Element* textEditor_ = nullptr;
    std::function<dui::String()> textReader_;  // 编辑器读文字闭包（提交前摘除防悬空）
    ULONGLONG textCommitTick_ = 0;   // 上次提交时刻：结束编辑的那次点击只收尾，不再触发新交互
    dui::Vec2 textPosImg_{};
    bool editingText_ = false;
    int editingShape_ = -1;

    bool movingWindow_ = false;
    // 拖动窗口用屏幕坐标快照：客户区坐标 e.pos 会随窗口自身移动而反向变化，
    // 拿它算位移会形成正反馈振荡（抖动），必须用与窗口位置无关的屏幕坐标。
    POINT winDownCursor{};         // 按下时的鼠标屏幕坐标（物理像素）
    dui::Rect winDownImage_{};     // 拖动整个窗口时的钉图矩形快照
    bool repositioning_ = false;   // RepositionChrome 重入闸（SetBoundsPx 会同步回调）

    sc::Tool tool_ = sc::Tool::None;
    bool drawing_ = false;
    sc::Shape draft_;

    int selectedShape_ = -1;
    int hoverShape_ = -1;        // 工具激活时悬停命中的已绘元素（对齐 MainWindow::hoverShape_）
    bool movingShape_ = false;
    bool resizingShape_ = false;
    int shapeDragHandle_ = -1;
    bool shapeChanged_ = false;
    dui::Vec2 shapeDownLocal{};
    dui::Rect shapeDownBounds{};
    sc::Shape shapeBackup_;
    ULONGLONG lastShapeDownTick_ = 0;
    int lastShapeDownIdx_ = -1;
    // 空闲态连击判定（双击钉图 = 复制合成图到剪切板）：时间 + 位置双阈值。
    ULONGLONG lastClickTick_ = 0;
    dui::Vec2 lastClickPos_{};
    bool lastClickValid_ = false;
    // 自由路径端点拖拽时累积的鼠标轨迹（图像像素）：与截图窗口共用
    // sc::DragShapeAnchor / sc::ExtendFreePath（默认续画自由路径，Shift 拉直）。
    std::vector<dui::Vec2> extendTrail_;

    // 窗口应取的屏幕矩形（物理像素）：钉图矩形 + 四周蓝边 + 下方工具栏条。
    dui::Rect DesiredBounds(const dui::Vec2& msz, bool showSub, const dui::Vec2& ssz) const;
    void RepositionChrome();
    void ApplyToolStyle(sc::Shape& shape) const;
    // 当前工具是不是"涂抹笔画"（马赛克 / 橡皮擦，且工具栏开关未开矩形模式）
    bool StrokeMode() const;
    void DoSave();
    void DoCopy();
    void ApplyDoc();
    void RefreshShapes();      // 形状 / 底图变了：刷新马赛克下垫图并重绘形状层
    void RebuildMosaicUnderlaysIfNeeded();
    uint64_t mosaicUnderlayKey_ = 0;
    bool mosaicUnderlayKeyValid_ = false;
    void SetTool(sc::Tool tool);
    void ClearShapeSelection();
    void UpdateShapeOverlay();
    void UpdateHover(dui::Vec2 posDip);
    void UpdateCursor(dui::Vec2 posDip);
    int HitShape(dui::Vec2 posDip) const;
    int HitShapePath(dui::Vec2 posDip) const;    // 路径带命中（边框 / 笔画）
    int HitShapeHover(dui::Vec2 posDip) const;   // 悬停命中 = 路径带 ∪ 夹点盒
    void DeleteSelectedShape();
    void CommitShapeEdit();
    void CopyColor(bool hex, bool rgb, bool cmyk);
    void CopyMousePos();

    // 客户区 DIP ↔ 图像物理像素（底图按 contain 适配后居中显示）。
    dui::Rect ImageRectDip() const;      // 底图实际显示矩形（客户区绝对 DIP）
    // 形状图像像素 ↔ 客户区 DIP 换算（origin = 底图显示矩形左上角、比例 = 显示/图像尺寸）。
    sc::ShapeView ShapeXform() const;
    dui::Vec2 ClientToImage(dui::Vec2 pDip) const;
    dui::Rect ImageToClientRect(const dui::Rect& img) const;
    // clickDip：再编辑时鼠标点击的客户区 DIP 位置；有效（>=0）则光标落到点击处。
    // 默认 {-1,-1} = 无点击位置（新建在文首、再编辑在文末）。
    void StartTextInput(dui::Vec2 posImg, int existingShape = -1,
                        dui::Vec2 clickDip = dui::Vec2{ -1.f, -1.f });
    void CommitTextInput();
    void OnTextEditorDown(dui::PointerEvent& e);

    void OnImageDown(dui::PointerEvent&);
    void OnImageMove(dui::PointerEvent&);
    void OnImageUp(dui::PointerEvent&);
    void OnImageWheel(dui::WheelEvent&);
    bool OnKey(dui::KeyEvent&);
};
