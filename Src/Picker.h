// Picker — 取景放大镜（原项目 WinCap::paintPix 风格），主窗口内的**绝对定位元素**：
// 50×30 区域放大 5 倍 + 四行数值文本；黑 56% 底 + 不透明文本区、蓝框、四段半透明蓝十字。
// 不再是独立窗口：同一帧渲染跟手零延迟，没有 SetWindowPos 滞后 / 置顶竞争 /
// 独立 DPI 处理，也不需要 excludeFromCapture（元素天然不进抓屏底图——底图是
// 建窗时抓的，取景镜出现之前就完成了）。
#pragma once
#include "pch.h"
#include "Raster.h"
#include "BitmapImage.h"

class Picker final : public dui::Panel {
public:
    Picker();

    // imgX/imgY 是底图物理坐标；scale = 主窗口 DPI 缩放（重绘十字半宽与布局）。
    void Update(const sc::Raster& base, int imgX, int imgY, float scale);

    // 跟随鼠标（屏幕物理像素；主窗口客户区与虚拟桌面原点对齐），
    // 靠近虚拟桌面边缘时翻到另一侧（偏移 10×dpi + 1×dpi）。
    void Follow(int cursorScreenX, int cursorScreenY, const dui::Rect& desktopPx, float scale);

    void Hide() { Set(dui::Prop::Visible, false); shown_ = false; }
    bool IsShown() const noexcept { return shown_; }

private:
    void Relayout(float scale);
    static dui::Vec2 DipSize(float scale);
    dui::Canvas* bg_ = nullptr;      // 黑 56% 半透明底
    dui::Canvas* border_ = nullptr;  // 最上层蓝色边框（盖住放大图上沿）
    BitmapImage* lens_ = nullptr;
    dui::Text* texts_[4] = {};
    float laidScale_ = 0.f;          // Relayout 只在缩放真正变化时重排
    bool shown_ = false;
    static constexpr int kSrcW = 50, kSrcH = 30, kZoom = 5;
    static constexpr float kCrossHalf = 4.f;  // 十字半宽，DIP（原项目 4×dpi 物理）
    static constexpr float kPad = 7.f, kFont = 10.f, kTextExtra = 84.f;
    static constexpr float kGap = 9.f;   // 文本行间距（相邻两行顶部差值 = kFont + kGap）
    static constexpr float kLensPxW = static_cast<float>(kSrcW * kZoom);
    static constexpr float kLensPxH = static_cast<float>(kSrcH * kZoom);
};
