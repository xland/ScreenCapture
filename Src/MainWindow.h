// MainWindow — 全屏覆盖窗口：框选 → 就地工具栏 → 标记/选中编辑/保存/复制/钉住。
#pragma once
#include "pch.h"
#include "Raster.h"
#include "EditorDoc.h"
#include "BitmapImage.h"
#include "ShapeLayer.h"
#include "Overlay.h"
#include "Toolbar.h"
#include "Picker.h"

class MainWindow final : public dui::Window {
public:
    MainWindow();

    // 参数 2 = 选区在屏幕上的物理像素矩形（虚拟桌面坐标），钉窗按它就位。
    std::function<void(EditorDoc&&, dui::Rect selScreenPx)> onPin;
    std::function<void()> onExit;

    dui::Rect VirtualBounds() const noexcept { return virtual_; }

    // 自动化端到端测试钩子（无头复现用）：按真实交互时序把窗口推进到"文本编辑中"
    // —— 框选 → 完成选区（进 Marking、出工具栏）→ 选文本工具 → 选区内点击落框
    // → typeText=true 时再打字（WM_CHAR 同路径）。返回编辑器；nullptr = 未能创建。
    // typeText=false 停在"空框已落"——调用方先渲染真实帧再打字（复刻真实时序：
    // 落框与首字符之间必然隔了若干帧）。
    dui::Element* DriveTextTestForAutomation(bool typeText = true);
    // 自动化测试钩子（再编辑路径）：提交当前编辑器里的文字（画布重新画出文本），
    // 再对刚提交的文本形状以"再编辑"模式重开编辑器（StartTextInput(existing)），
    // 验证编辑期间画布文本被擦除（skipIndex）。返回编辑器；nullptr = 未能创建。
    dui::Element* DriveReeditTestForAutomation();
    // 自动化测试钩子（自由路径端点延伸）：按真实交互时序走一遍 ——
    // 框选 → 选线条工具 → 画一条自由路径 → 悬停到路径端点 → 在端点夹点按下
    // → 拖两段 → 抬起。shift = true 时拖拽期间按住 Shift；fromHead = true 拖首端。
    // 返回被延伸的形状索引；-1 = 流程没走到。
    int DrivePathExtendTestForAutomation(bool shift, bool fromHead = false);
    // 自动化配套：当前形状列表（断言用）。
    std::vector<sc::Shape> DebugShapesForAutomation() const { return doc_.shapes; }
    // 自动化配套：当前文本编辑器（编辑期非空）
    dui::Element* DebugEditorForAutomation() const noexcept { return textEditor_; }

protected:
    void OnCreate() override;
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
    // 文本/序号编辑器：按需创建（StartTextInput）、用完销毁（CommitTextInput）。
    // 文本 = 多行 TextArea（回车换行，失焦/Esc 提交）；序号 = 单行 TextBox（回车提交）。
    // 平时为空 —— 不再像旧版那样常驻复用，规避显隐通道与旧状态残留问题。
    dui::Element* textEditor_ = nullptr;
    std::function<dui::String()> textReader_;  // 编辑器读文字闭包（提交前摘除防悬空）
    ULONGLONG textCommitTick_ = 0;   // 上次提交时刻：结束编辑的那次点击只收尾，不再触发新交互
    dui::Vec2 textPosImg_{};
    bool editingText_ = false;
    int editingShape_ = -1;         // >=0 表示文本/标号再编辑，而非新建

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

    // 已绘制元素：选中 / 拖动 / 缩放。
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
    // 自由路径端点拖拽时累积的鼠标轨迹（图像像素）：默认把轨迹接在路径的一端
    // 继续长（等于在这条路径的一端接着画自由路径）；按住 Shift 则端点直接跟到
    // 鼠标（那一段是直线），此时轨迹丢弃。
    std::vector<dui::Vec2> extendTrail_;

    sc::Tool tool_ = sc::Tool::None;
    bool drawing_ = false;
    sc::Shape draft_;
    int hoverShape_ = -1;   // 工具激活时悬停命中的已绘元素（路径带判定，原项目 shapeHover）

    void GrabScreen();
    void RefreshBase();        // 底图变了：重新上传原图（拖动标记时不走这里）
    void RefreshShapes();      // 标记变了：只让形状层重绘（GPU）
    // 马赛克下垫采样纹理（底图 + 该马赛克下方已绘元素）按需重建：
    // 形状 / 底图 / 默认采样上下文变化才做离屏合成，其余（如草稿路径移动）跳过。
    void RebuildMosaicUnderlaysIfNeeded();
    uint64_t mosaicUnderlayKey_ = 0;
    bool mosaicUnderlayKeyValid_ = false;
    void PreviewSelectionCrop();
    void ApplyDoc();
    void LayoutLayers();
    dui::Rect SelPx() const;
    // 选区左上角在**整屏截图纹理**里的像素位置（客户区物理像素；整屏纹理
    // 与客户区同原点）。马赛克/橡皮擦按它把选区图像坐标换算到纹理坐标。
    dui::Vec2 SelOriginPx() const;
    // 形状坐标锚在**屏幕绝对位置**上：形状坐标 = 选区图像坐标，选区一变就把
    // 形状按 (旧选区原点 - 新选区原点) 平移，屏幕位置保持不动（马赛克路径
    // 不会跟着选区跑）。shapeAnchorPx_ = 当前形状坐标所对应的选区（客户区 px）。
    void RebaseShapesToSelection(const dui::Rect& newSelPx);
    void UpdateSelDip();
    void FinishSelection();
    void ShowToolbar();
    void LayoutToolbar();
    void ApplyToolStyle(sc::Shape& shape) const;
    // 当前工具是不是"涂抹笔画"（马赛克 / 橡皮擦，且工具栏开关未开矩形模式）
    bool StrokeMode() const;

    void ClearShapeSelection();
    void UpdateShapeOverlay();
    // 形状夹点（客户区 DIP）：数量/位置对齐目标项目各 Shape::draggers ——
    // 矩形/椭圆 8（包围盒）、箭头/直线/马赛克/橡皮 2（起点/终点）、序号 1（圆心）、
    // 文本/画笔 0（无，只能拖动）。
    std::vector<dui::Vec2> ShapeDraggersDip(const sc::Shape& sh, float scale) const;
    // 是不是走"包围盒 8 夹点等比缩放"的形状（其余形状按锚点直接拖拽）。
    bool BoxResizeShape(const sc::Shape& sh) const;
    void UpdateCursor(dui::Vec2 posDip);
    int HitShape(dui::Vec2 posDip) const;
    int HitShapePath(dui::Vec2 posDip) const;
    int HitShapeHover(dui::Vec2 posDip) const;
    int HitSelBorder(dui::Vec2 posDip, float tol) const;
    // 已提交文本命中（文本工具激活时用，原项目 ShapeText::mouseMove 分区语义）：
    // 返回形状索引，-1 = 未命中；onBorder = 压在包围盒边缘带（拖动移动）而非框内（再编辑）。
    int HitTextShape(dui::Vec2 posDip, bool& onBorder) const;
    void UpdateHover(dui::Vec2 posDip);
    void AdjustShapeSize(int idx, int dir);
    void DeleteSelectedShape();
    void CommitShapeEdit();
    // 往"端点延伸轨迹"里追加一点：与上一个点（首个点与锚点）距离不足 1 图像
    // 像素的抖动丢掉 —— 鼠标事件比像素密，不滤会让路径堆满重合点。
    void AppendExtendTrail(dui::Vec2 p, dui::Vec2 anchor);
    // 自由路径端点拖拽（线条 / 涂抹笔画共用）：
    //   默认 → 把鼠标轨迹接在路径的一端（尾端后接 / 首端前插），等于在这条
    //     自由路径的一端继续画自由路径；
    //   按住 Shift → 端点直接跟到鼠标（那一段是直线）。
    // px/py 为鼠标的图像坐标（相对选区左上角）；同时同步 x0/y0/x1/y1 端点字段。
    void ExtendFreePath(sc::Shape& sh, bool first, float px, float py);

    void CopyColor(bool hex, bool rgb, bool cmyk);
    dui::Vec2 CursorImagePt() const;
    // 取景窗显示/隐藏时切换主窗口的"防截屏"亲和性：显示期间允许屏幕捕获
    // （PrintScreen 等能拍到取景窗），隐藏或结束框选后恢复排除。
    void SetPickerCaptureVisible(bool visible);
    bool pickerCaptureVisible_ = false;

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
    void OnTextEditorDown(dui::PointerEvent& e);
};
