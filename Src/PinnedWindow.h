// PinnedWindow — 钉住图像浮窗：蓝色细边框、可拖动、右下角等比缩放（有最小尺寸），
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
    bool topmost_ = true;
    float aspect_ = 1.f;
    static constexpr float kBorder = 2.f;
    static constexpr int minW_ = 160, minH_ = 120;

    BitmapImage* image_ = nullptr;
    ShapeLayer* shapeLayer_ = nullptr;   // 形状层：GPU 画所有标记
    Overlay* shapeOverlay_ = nullptr;
    MainToolbar* toolbar_ = nullptr;
    SubToolbar* subToolbar_ = nullptr;
    dui::Panel* pinBtn_ = nullptr;
    dui::Icon* pinIcon_ = nullptr;
    dui::Panel* closeBtn_ = nullptr;
    dui::Panel* grip_ = nullptr;
    // 文本/序号编辑器：按需创建（StartTextInput）、用完销毁（CommitTextInput）。
    // 文本 = 多行 TextArea（回车换行，失焦/Esc 提交）；序号 = 单行 TextBox（回车提交）。
    dui::Element* textEditor_ = nullptr;
    std::function<dui::String()> textReader_;  // 编辑器读文字闭包（提交前摘除防悬空）
    ULONGLONG textCommitTick_ = 0;   // 上次提交时刻：结束编辑的那次点击只收尾，不再触发新交互
    dui::Vec2 textPosImg_{};
    bool editingText_ = false;
    int editingShape_ = -1;

    bool resizing_ = false;
    dui::Vec2 downLocal{};
    dui::Rect downBounds{};
    bool movingWindow_ = false;
    dui::Vec2 winDownLocal{};
    dui::Rect winDownBounds{};

    sc::Tool tool_ = sc::Tool::None;
    bool drawing_ = false;
    sc::Shape draft_;

    int selectedShape_ = -1;
    bool movingShape_ = false;
    bool resizingShape_ = false;
    int shapeDragHandle_ = -1;
    bool shapeChanged_ = false;
    dui::Vec2 shapeDownLocal{};
    dui::Rect shapeDownBounds{};
    sc::Shape shapeBackup_;
    ULONGLONG lastShapeDownTick_ = 0;
    int lastShapeDownIdx_ = -1;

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
    void UpdateCursor(dui::Vec2 posDip);
    int HitShape(dui::Vec2 posDip) const;
    void DeleteSelectedShape();
    void CommitShapeEdit();
    void CopyColor(bool hex, bool rgb, bool cmyk);

    // 客户区 DIP ↔ 图像物理像素（底图按 contain 适配后居中显示）。
    dui::Rect ImageRectDip() const;      // 底图实际显示矩形（客户区绝对 DIP）
    dui::Vec2 ClientToImage(dui::Vec2 pDip) const;
    dui::Rect ImageToClientRect(const dui::Rect& img) const;
    // clickDip：再编辑时鼠标点击的客户区 DIP 位置；有效（>=0）则光标落到点击处。
    // 默认 {-1,-1} = 无点击位置（新建在文首、再编辑在文末）。
    void StartTextInput(dui::Vec2 posImg, int existingShape = -1,
                        dui::Vec2 clickDip = dui::Vec2{ -1.f, -1.f });
    void CommitTextInput();

    void OnGripDown(dui::PointerEvent&);
    void OnGripMove(dui::PointerEvent&);
    void OnGripUp(dui::PointerEvent&);
    void OnImageDown(dui::PointerEvent&);
    void OnImageMove(dui::PointerEvent&);
    void OnImageUp(dui::PointerEvent&);
    bool OnKey(dui::KeyEvent&);
};
