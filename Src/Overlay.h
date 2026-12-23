// Overlay — 透明自绘层：选区外半透明遮罩 + 蓝框 + 四边/四角把手 + 尺寸标签。
// 只画"界面装饰"，不进最终导出图。坐标统一为窗口客户区 DIP。
#pragma once
#include "pch.h"

struct Overlay : dui::Panel {
    Overlay();

    bool showHandles = false;   // true = 画四边+四角把手
    bool drawMask = true;       // false = 只画把手（钉窗里标记选中的形状）
    bool showLabel = true;      // false = 不画尺寸标签
    dui::Rect selDip{};         // 选区/形状包围盒（客户区 DIP）
    // 形状专属夹点（客户区 DIP，MainWindow::ShapeDraggersDip 生成）：非空时
    // OnPaint/HitHandle 用这组点压过默认 8 夹点（对齐目标项目各 Shape::draggers
    // 的数量与位置）；空 = 默认 8 个包围盒夹点。
    std::vector<dui::Vec2> handles;

    void OnPaint(dui::graphics::Painter& p, const dui::StyleContext& ctx, float scale) override;

    // 命中把手：0/1/2/3 = 左/上/右/下边，4..7 = 左上/右上/右下/左下角，-1 = 无。
    // tol 为客户区 DIP 容差。
    int HitHandle(dui::Vec2 ptDip, float tol) const;

    // 选区变化后同步尺寸标签的文本与位置。
    void UpdateLabel(float scale);

private:
    dui::Panel* label_ = nullptr;    // 信息框盒（背景/圆角/flex 居中容器）
    dui::Text* labelText_ = nullptr; // 盒内文本
};

// 选区8个把手的 DIP 中心点（顺序同 Overlay::HitHandle）。
std::array<dui::Vec2, 8> HandlePoints(const dui::Rect& sel);

// 夹点下标 → 方向光标：0/1/2/3 = 左/上/右/下边，4..7 = 左上/右上/右下/左下角。
dui::Cursor HandleCursor(int handle);

// 按把手（0..7 同上）拖拽把矩形 from 的对应边/角移动 (dx, dy)（DIP），
// 宽高不小于 minSize。选区缩放与矩形/椭圆形状缩放共用同一份几何逻辑。
dui::Rect ResizeRectByHandle(const dui::Rect& from, int handle, float dx, float dy,
                             float minSize);
