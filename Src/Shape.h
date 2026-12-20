// Shape — 标记形状的数据模型与绘制。
// 所有形状坐标都相对"选区图像"左上角（物理像素），与 Raster 像素一一对应。
#pragma once
#include "pch.h"
#include "Raster.h"

namespace sc {

enum class Tool : uint8_t {
    None,        // 无工具：拖拽选区 / 选中已有形状
    Rect,
    Ellipse,
    Arrow,
    Number,
    Curve,
    Line,
    Mosaic,
    Eraser,
    Text,
};

struct Shape {
    Tool tool = Tool::None;
    dui::Color color = 0xFFFF2D2D;   // 默认红
    int width = 2;                   // 线宽/半径/字号/马赛克块（图像像素）
    bool filled = false;             // 填充/半透明/粗体/矩形等开关（随工具而异）

    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;   // 主矩形/线段
    float angleDeg = 90.f;                // 序号嘴的指向（屏幕角：0 = 右，90 = 下；
                                          // 默认向下 = 目标项目 ShapeNumber angle 270）
    std::vector<dui::Vec2> pts;             // 曲线
    int number = 0;                         // 标号
    std::wstring text;                      // 文本

    // 形状的绘制**不在这里**：编辑期由 GPU 画（ShapeRenderer → ShapeLayer），
    // 导出期由离屏渲染画（EditorDoc::ComposeForExport）—— 同一份映射，两处同源。
    // 本文件只负责数据模型：命中测试 / 平移 / 缩放 / 包围盒。

    // 命中测试（图像物理像素坐标），容差 tol。
    bool HitTest(int x, int y, int tol) const;
    // 路径带命中（图像物理像素坐标；scale = DPI 缩放，1 逻辑像素 = scale 图像像素）：
    // 只有鼠标压在元素的边框 / 笔画路径上才算命中，对齐原项目各 Shape::mouseMove
    // / hitTest 的二级判定 —— 矩形/椭圆是边框带、折线/涂抹是路径边带（粗笔画内部
    // 让出 draggerSize/2，好在已有元素上再画新的一笔）、箭头是整支六边形。
    bool HitPath(int x, int y, float scale) const;
    // 平移（拖拽整个形状）。
    void Move(int dx, int dy);
    // 按包围盒等比映射缩放/拉伸（拖拽形状把手）。
    void ResizeFromBounds(const dui::Rect& from, const dui::Rect& to);
    dui::Rect Bounds() const;
};

// 形状列表的绘制 / 命中 / 撤销重做由 EditorDoc 管理（见 EditorDoc.h）。
inline bool IsTwoPointTool(Tool t) {
    return t == Tool::Rect || t == Tool::Ellipse || t == Tool::Arrow ||
           t == Tool::Line || t == Tool::Mosaic || t == Tool::Eraser;
}

// 马赛克 / 橡皮擦有两种形态（与目标项目 ScreenCapture 的 isMosaicRect /
// isEraserRect 同义）：
//   filled = true  → 矩形模式：拖一个矩形，整块处理（x0/y0/x1/y1）。
//   filled = false → 涂抹模式：鼠标经过的路径画成一根圆头粗线（路径在 pts 里）。
inline bool IsStrokeTool(Tool t) { return t == Tool::Mosaic || t == Tool::Eraser; }

// 该形状是不是"涂抹笔画"。
inline bool IsStrokeShape(const Shape& s) { return IsStrokeTool(s.tool) && !s.filled; }

// 马赛克的色块尺寸：固定 16px 方块。
// 早期用 1/3 + 下限 6px，在截图上把水平文字行平均成横向条纹；48px 又太大，
// 一笔涂抹带里只塞得下 1~2 列方块；24px 仍偏大。现在固定 16px：带子里能
// 排下多列小方块，又不会把整行文字平均成看不出颗粒的糊状色。
inline int MosaicBlockSize(int brushPx) {
    (void)brushPx;          // 固定尺寸，不再随笔刷宽度变化
    return 16;
}

}  // namespace sc
