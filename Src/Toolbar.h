// Toolbar — 对齐原项目 ToolMain + ToolSub 的两个工具栏。
// 主工具栏：单行浅色条，选工具/动作；子工具栏：独立浅色浮层，带箭头、
// 工具开关、滑块和九色按钮。图标来自 Res\iconfont.ttf（族名 "icon"）。
#pragma once
#include "pch.h"
#include "Shape.h"

struct ToolStyle {
    dui::Color color = 0xFFCF1322;   // 红（原项目 0xCF1322FF，RGBA→ARGB）
    int width = 2;                   // 逻辑像素：线宽/半径/字号/马赛克块
    bool toggle = false;             // 各工具的填充/半透明/粗体等开关
};

// 目标项目的滑块值按逻辑像素保存，绘制时乘窗口 DPI（ToolSub::getSliderVal）。
int ToolValuePx(int logical, float scale);

// 文本编辑器（多行 TextArea，**按需创建 / 用完销毁**，对齐原项目 Ling TextBox）：
//   anchor = 文字落点（客户区 DIP）。不写 Width/Height —— 框架按排版内容自动定界、
//   随输入长大；NoWrap 禁软折行（行只按显式 \n 分，与提交态渲染同一口径）；
//   LineHeight(1.f) 对齐提交态 DrawTextRun 的行距 → 编辑态与提交态严格同位
//   （多行文本顶对齐，行盒顶 = 框左上 = 落点）。
dui::Style TextEditorStyle(dui::Vec2 anchor, float fsDip, dui::Color color);

// 序号编辑器（单行 TextBox，回车提交）：定位与字号口径同上；不写尺寸时
// 单行框按字号定界，行盒顶同样 = 框左上 = 落点。
dui::Style NumberEditorStyle(dui::Vec2 anchor, float fsDip, dui::Color color);

// 指定工具的滑块值域（原项目 ToolSub::sliderCfgs）：滚轮调整已绘元素时用来夹值。
bool SliderRangeFor(sc::Tool tool, float& lo, float& hi);

// 子工具栏里的极简滑块（DUI 无 Slider 控件，按原项目外观自绘）。
class ToolSlider final : public dui::Panel {
public:
    using ValueChanged = std::function<void(float)>;
    // 悬停/拖动提示回调：localX = 指针在滑轨内的本地 x（0..kTrackW），
    // value = 该处的逻辑值，show = 是否显示提示（离开/拖出后为 false）。
    using TipHandler = std::function<void(float localX, float value, bool show)>;
    ValueChanged onValueChanged;
    TipHandler onTip;

    ToolSlider();
    void Configure(float min, float max, float value);
    void SetValue(float value);
    float Value() const noexcept { return value_; }

private:
    dui::Panel* fill_ = nullptr;
    dui::Panel* thumb_ = nullptr;
    float min_ = 1.f, max_ = 20.f, value_ = 2.f;
    bool dragging_ = false;
    float ValueAt(float localX) const;
    void NotifyTip(float clientX, float value, bool show);
    void Apply();
    void DragTo(float clientX);
    void OnEnter(dui::PointerEvent& e);
    void OnLeave(dui::PointerEvent& e);
    void OnDown(dui::PointerEvent& e);
    void OnMove(dui::PointerEvent& e);
    void OnUp(dui::PointerEvent& e);
    void OnWheelEvent(dui::WheelEvent& e);
};

// 主工具栏：原项目 ToolMain 的九工具 + 撤销/重做 + 钉住/保存/复制。
class MainToolbar final : public dui::Panel {
public:
    using ToolHandler = std::function<void(sc::Tool)>;
    using Action = std::function<void()>;

    ToolHandler onTool;
    Action onPin, onSave, onCopy, onUndo, onRedo;

    MainToolbar();

    void SetTool(sc::Tool tool);
    void SetShown(bool on);
    void SetPlace(float leftDip, float topDip);
    void SetPinVisible(bool on);   // 钉窗里隐藏"钉住"按钮（只留撤销/重做/保存/复制）
    sc::Tool CurrentTool() const noexcept { return current_; }
    // scale：边框宽按整物理像素量化，测量必须与布局用同一缩放，否则尺寸差半像素。
    dui::Vec2 MeasuredSize(float scale);
    // 指定工具按钮**中心相对主工具条左边**的偏移（DIP）——对齐原项目
    // ToolMain::getBtnCenterX() 的口径（相对量，不是窗口绝对坐标）。
    float ToolCenterOffsetDip(sc::Tool tool, float scale);

private:
    std::vector<dui::Panel*> btns_;
    std::vector<dui::Icon*> icons_;
    std::vector<sc::Tool> toolOrder_;
    dui::Panel* pinBtn_ = nullptr;
    sc::Tool current_ = sc::Tool::None;
    void ApplyRootStyle();
    void RefreshHighlight();
    dui::Panel* AddIconBtn(wchar_t glyph);
    dui::Panel* AddIconBtn(dui::IconName name);
    dui::Panel* AddSeparator();
};

// 子工具栏：原项目 ToolSub 的浅色浮层（开关 + 滑块 + 九色，无箭头）。
class SubToolbar final : public dui::Panel {
public:
    using Changed = std::function<void()>;
    Changed onChanged;

    SubToolbar();

    void SetTool(sc::Tool tool);
    void SetAnchor(float leftDip, float topDip);
    ToolStyle Style() const;
    dui::Vec2 MeasuredSize(float scale);
    // 滚轮调整已绘元素后同步（原项目 ToolSub::setShapeSliderVal）：更新该工具的
    // 记忆值（下次绘制沿用）；当前工具正好是它时，滑块跟着走到新值。
    void SyncSliderValue(sc::Tool tool, int logicalValue);

private:
    static constexpr float kBtn = 32.f, kSliderW = 80.f;
    static constexpr dui::Color kBg = 0xFFFFFFFF, kBorder = 0xFFA8A8A8;

    dui::Panel* content_ = nullptr;
    dui::Panel* toggleBtn_ = nullptr;
    ToolSlider* slider_ = nullptr;
    std::vector<dui::Panel*> colorBtns_;
    std::vector<dui::Icon*> checkIcons_;
    // 滑块悬停提示：绝对定位的小标签，悬浮在子工具条正上方（属根节点，
    // 画在内容之后，不被后续兄弟节点盖住）。
    dui::Panel* tip_ = nullptr;
    dui::Text* tipText_ = nullptr;
    dui::String tipShownValue_;   // 提示当前显示的文字（值未变不重设，避免重复重排）
    std::array<ToolStyle, 16> styles_{};
    sc::Tool tool_ = sc::Tool::None;

    void InitStyles();
    void Rebuild();
    void RefreshToggle();
    void RefreshColors();
    void UpdateTip(float sliderLocalX, float value, bool show);
    void ApplyRootStyle();
};
