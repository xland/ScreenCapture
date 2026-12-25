// Shape — 标记形状的数据模型与绘制。
// 所有形状坐标都相对"选区图像"左上角（物理像素），与 Raster 像素一一对应。
#pragma once
#include "pch.h"

namespace sc {

// 圆周率（序号嘴的三角函数、嘴尖方位角换算共用）。
inline constexpr float kPi = 3.14159265358979323846f;

enum class Tool : uint8_t {
    None,        // 无工具：拖拽选区 / 选中已有形状
    Rect,
    Ellipse,
    Arrow,
    Number,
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
    float angleDeg = 90.f;                // 序号嘴的指向，角度制。本项目 y 轴向下
                                          // （图像像素坐标），故 0 = 右、90 = 下、180 = 左、
                                          // 270 = 上；默认 90 = 嘴朝下。目标项目 ShapeNumber
                                          // 用 y 轴向上的角度，同一朝向记作 270。
    std::vector<dui::Vec2> pts;             // 自由路径（线条 / 涂抹笔画）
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

// 形状图像像素坐标 ↔ 客户区 DIP 的换算：形状坐标原点 = 底图显示矩形左上角。
// 截图窗口：originDip = 选区左上角、pxToDip = 1/scale；钉图窗口：originDip = 底图
// 显示矩形左上角、pxToDip = 显示尺寸 / 图像尺寸。两个窗口共用同一套夹点与拖拽逻辑。
struct ShapeView {
    dui::Vec2 originDip{};          // 形状图像像素 (0,0) 的客户区 DIP
    dui::Vec2 pxToDip{ 1.f, 1.f };  // 图像像素 → DIP 比例
    dui::Vec2 ToShapePx(dui::Vec2 pDip) const {
        return { (pDip.x - originDip.x) / pxToDip.x, (pDip.y - originDip.y) / pxToDip.y };
    }
    dui::Vec2 ToDip(dui::Vec2 pPx) const {
        return { originDip.x + pPx.x * pxToDip.x, originDip.y + pPx.y * pxToDip.y };
    }
    dui::Rect ToDip(const dui::Rect& rPx) const {
        return { originDip.x + rPx.x * pxToDip.x, originDip.y + rPx.y * pxToDip.y,
                 rPx.w * pxToDip.x, rPx.h * pxToDip.y };
    }
    // 客户区 DIP 矩形 → 形状图像像素矩形（包围盒夹点缩放在 DIP 空间挪边后换算回来）。
    dui::Rect ToShapePx(const dui::Rect& rDip) const {
        return { (rDip.x - originDip.x) / pxToDip.x, (rDip.y - originDip.y) / pxToDip.y,
                 rDip.w / pxToDip.x, rDip.h / pxToDip.y };
    }
};

// 形状夹点（客户区 DIP）：数量/位置对齐目标项目各 Shape::draggers ——
// 矩形/椭圆/矩形模式马赛克/矩形模式橡皮擦 8（包围盒）、箭头/直线/涂抹模式马赛克/
// 涂抹模式橡皮擦 2（起点/终点）、序号 3（圆心/嘴尖/对面中点）、文本 0（无，
// 只能整体拖动）。截图窗口与钉图窗口共用。
std::vector<dui::Vec2> ShapeDraggersDip(const Shape& sh, const ShapeView& view);

// 是不是走"包围盒 8 夹点缩放"的形状（其余形状按锚点直接拖拽）。
// 马赛克/橡皮擦的矩形模式（filled = true）与矩形同款：8 夹点缩放；
// 涂抹模式（filled = false）走 2 个笔画端点夹点。
inline bool BoxResizeShape(const Shape& sh) {
    return sh.tool == Tool::Rect || sh.tool == Tool::Ellipse ||
           ((sh.tool == Tool::Mosaic || sh.tool == Tool::Eraser) && sh.filled);
}

// 自由路径端点拖拽（线条 / 涂抹笔画共用）：
//   默认 → 把鼠标轨迹接在路径的一端（尾端后接 / 首端前插），等于在这条自由路径
//     的一端继续画自由路径；
//   按住 Shift → 端点直接跟到鼠标（那一段是直线），丢弃已累积轨迹。
// backup = 按下时的形状快照（路径/端点都从它起算）；trail = 跨移动事件累积的轨迹；
// px/py = 鼠标图像坐标（相对底图左上角）。同时同步 x0/y0/x1/y1 端点字段。
void AppendExtendTrail(std::vector<dui::Vec2>& trail, dui::Vec2 p, dui::Vec2 anchor);
// 追一个路径点（首次落笔 / 拖拽途中）：与上一个点距离不足 minDist 图像像素的
// 抖动丢掉。鼠标事件比像素密（高回报率鼠标 / 同一像素内抖动），不过滤会让 pts
// 堆满重合点：SDF 描边每段发一个 quad、命中测试逐段求距离，都会被点数放大。
// 返回是否真的追加了。
inline bool PushTrailPoint(std::vector<dui::Vec2>& pts, dui::Vec2 p, float minDist = 1.f) {
    if (!pts.empty()) {
        const float dx = p.x - pts.back().x, dy = p.y - pts.back().y;
        if (dx * dx + dy * dy < minDist * minDist) return false;
    }
    pts.push_back(p);
    return true;
}
void ExtendFreePath(Shape& sh, const Shape& backup, std::vector<dui::Vec2>& trail,
                    bool first, float px, float py, bool shift);

// 拖拽非包围盒形状的锚点夹点（handle = ShapeDraggersDip 的下标 0/1/2）：
// 按形状类型把夹点拖到鼠标位置 pPx（形状图像像素）—— 箭头改起/终点、自由路径
// 续画、序号挪圆心/转向/改半径。返回 true 表示形状已更新。截图窗口与钉图窗口共用。
bool DragShapeAnchor(Shape& sh, const Shape& backup, int handle, dui::Vec2 pPx,
                     std::vector<dui::Vec2>& trail, bool shift);

// 马赛克 / 橡皮擦有两种形态（与目标项目 ScreenCapture 的 isMosaicRect /
// isEraserRect 同义）：
//   filled = true  → 矩形模式：拖一个矩形，整块处理（x0/y0/x1/y1）。
//   filled = false → 涂抹模式：鼠标经过的路径画成一根圆头粗线（路径在 pts 里）。
inline bool IsStrokeTool(Tool t) { return t == Tool::Mosaic || t == Tool::Eraser; }

// 该形状是不是"涂抹笔画"。
inline bool IsStrokeShape(const Shape& s) { return IsStrokeTool(s.tool) && !s.filled; }

// 马赛克的色块尺寸：固定 16px 方块。
constexpr int kMosaicBlockPx = 16;

}  // namespace sc
