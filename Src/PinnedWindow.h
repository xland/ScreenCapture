// PinnedWindow — 钉住图像浮窗：蓝色细边框、可拖动、
// 默认置顶并可切换；右上角置顶/关闭图标按钮；打开即可标记/选中编辑/保存/复制。
#pragma once
#include "pch.h"
#include "EditorDoc.h"
#include "BitmapImage.h"
#include "ShapeLayer.h"
#include "ShapeEditor.h"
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
    // 文本/序号编辑状态（按需创建编辑器、用完销毁）：文本 = 多行 TextArea（回车换行，
    // 失焦/Esc 提交），序号 = 单行 TextBox（回车提交）。逻辑在 sc::TextEditState。
    sc::TextEditState text_;

    bool movingWindow_ = false;
    // 拖动窗口用屏幕坐标快照：客户区坐标 e.pos 会随窗口自身移动而反向变化，
    // 拿它算位移会形成正反馈振荡（抖动），必须用与窗口位置无关的屏幕坐标。
    POINT winDownCursor{};         // 按下时的鼠标屏幕坐标（物理像素）
    dui::Rect winDownImage_{};     // 拖动整个窗口时的钉图矩形快照
    bool repositioning_ = false;   // RepositionChrome 重入闸（SetBoundsPx 会同步回调）
    // 工具栏测量缓存：主/子工具栏的 MeasuredSize 只随 DPI 缩放与当前工具变化
    // （子工具栏换工具会 Rebuild 重建内容），拖动/滚轮缩放窗口时复用缓存，不再
    // 每次递归 MeasureElement 整棵工具栏子树。
    dui::Vec2 msz_{};              // 主工具栏测量尺寸（DIP）
    dui::Vec2 ssz_{};              // 子工具栏测量尺寸（DIP，无工具时 {0,0}）
    bool measureValid_ = false;
    float measureScale_ = 0.f;
    sc::Tool measureTool_ = sc::Tool::None;
    // 子元素布局缓存键：蓝边 / 图像 / 形状层 / 把手层 / 右上角按钮 / 工具栏的位置
    // 只由 (缩放、钉图尺寸、当前工具、两工具栏尺寸) 决定，与窗口屏幕坐标无关。
    // 键未变时（典型：拖动窗口）跳过全部 SetStyle / SetMapping / UpdateShapeOverlay。
    bool layoutValid_ = false;
    float layoutScale_ = 0.f;
    dui::Vec2 layoutImgSize_{};
    sc::Tool layoutTool_ = sc::Tool::None;
    bool layoutShowSub_ = false;
    dui::Vec2 layoutMsz_{};
    dui::Vec2 layoutSsz_{};

    sc::Tool tool_ = sc::Tool::None;
    bool drawing_ = false;
    sc::Shape draft_;

    // 已绘制元素：选中 / 拖动 / 缩放 / 悬停（sc::ShapeDragState，与截图窗口共用）。
    sc::ShapeDragState drag_;
    // 空闲态连击判定（双击钉图 = 复制合成图到剪切板）：时间 + 位置双阈值。
    ULONGLONG lastClickTick_ = 0;
    dui::Vec2 lastClickPos_{};

    // 窗口应取的屏幕矩形（物理像素）：钉图矩形 + 四周蓝边 + 下方工具栏条。
    dui::Rect DesiredBounds(const dui::Vec2& msz, bool showSub, const dui::Vec2& ssz) const;
    // 按 (缩放, 当前工具) 刷新 msz_/ssz_ 缓存（命中则直接复用）。
    void EnsureToolbarSizes(float s);
    void RepositionChrome();
    // 子工具栏当前样式（无子工具栏时 nullptr）。Style() 按值返回，这里落一份缓存
    // 再给指针 —— 公共层（sc::ApplyToolStyle / sc::StartTextEdit）统一收指针。
    const ToolStyle* ToolStyleOrNull() const;
    mutable ToolStyle styleCache_{};
    void DoSave();
    void DoCopy();
    void ApplyDoc();
    void RefreshShapes();      // 形状 / 底图变了：刷新马赛克下垫图并重绘形状层
    // 马赛克下垫采样纹理的缓存键（形状 / 底图 / 草稿任一变化都要重建）。
    sc::MosaicUnderlayCache mosaicUnderlays_;
    // 马赛克/橡皮擦手势中（画草稿 / 拖拽已有元素）：形状层画粉色预览、
    // 下垫图跳过重建，手势结束的第一次 RefreshShapes 一次性重建。
    bool previewShapes_ = false;
    void SetTool(sc::Tool tool);
    void ClearShapeSelection();
    void UpdateShapeOverlay();
    void UpdateHover(dui::Vec2 posDip);
    void UpdateCursor(dui::Vec2 posDip);
    void DeleteSelectedShape();
    void CommitShapeEdit();
    void CopyColor(bool hex, bool rgb, bool cmyk);
    void CopyMousePos();

    // 客户区 DIP ↔ 图像物理像素（底图按 contain 适配后居中显示）。
    dui::Rect ImageRectDip() const;      // 底图实际显示矩形（客户区绝对 DIP）
    // 形状图像像素 ↔ 客户区 DIP 换算（origin = 底图显示矩形左上角、比例 = 显示/图像尺寸）。
    sc::ShapeView ShapeXform() const;
    // clickDip：再编辑时鼠标点击的客户区 DIP 位置；有效（>=0）则光标落到点击处。
    // 默认 {-1,-1} = 无点击位置（新建在文首、再编辑在文末）。
    void StartTextInput(dui::Vec2 posImg, int existingShape = -1,
                        dui::Vec2 clickDip = dui::Vec2{ -1.f, -1.f });
    void CommitTextInput();
    // 编辑中压在多行编辑框边缘带：提交并转入拖动移动。返回 true = 已消费。
    bool OnTextEditorDown(dui::PointerEvent& e);

    void OnImageDown(dui::PointerEvent&);
    void OnImageMove(dui::PointerEvent&);
    void OnImageUp(dui::PointerEvent&);
    void OnImageWheel(dui::WheelEvent&);
    bool OnKey(dui::KeyEvent&);
};
