// EditorDoc — 一张选区图的标记文档：底图 + 形状列表 + 快照历史 + 合成。
// 主窗口与钉窗共用；合成结果直接是可导出/显示的 Raster，所见即所存。
#pragma once
#include "pch.h"
#include "Raster.h"
#include "Shape.h"

struct EditorDoc {
    struct Snapshot {
        std::vector<sc::Shape> shapes;
        int numberCounter = 0;
    };

    sc::Raster base;                 // 选区底图（未标记）
    sc::Raster work;                 // 合成图（底图 + 当前形状）—— 仅导出时生成
    std::vector<sc::Shape> shapes;   // 当前形状（可增删改）
    int numberCounter = 0;           // 标号自增
    std::vector<Snapshot> history;   // 快照历史：history[0] 为空文档
    size_t historyIndex = 0;         // 当前处于 history 的第几步

    // 变更通知：改动 shapes / base 后触发（窗口注入 → 形状层重绘）。
    // 编辑期不再逐像素合成，标记的刷新完全靠它。
    std::function<void()> onChanged;

    void SetBase(sc::Raster&& img);
    void Commit();                   // 把当前 shapes 记为一步新历史（截断 redo 分支）
    void AddShape(sc::Shape s);
    void ReplaceShape(size_t idx, sc::Shape s);
    void RemoveShape(size_t idx);
    bool Undo();
    bool Redo();
    bool CanUndo() const noexcept { return historyIndex > 0; }
    bool CanRedo() const noexcept { return historyIndex + 1 < history.size(); }

    // 由 base + shapes（可选地叠加一个草稿形状）重建 work —— **仅导出前调用**。
    // 编辑期不需要合成图：标记由 GPU 画在底图之上。
    //
    // 走**离屏渲染**（GPU）：底图 + 形状用与屏幕完全相同的 ShapeRenderer 映射
    // 画进离屏 RT 再读回 → 导出与屏幕同源（逐像素一致），没有第二套实现。
    // win = 提供 Device 的窗口；baseTexId = 底图纹理 id（导出时贴的选区图像）。
    // srcTexId/W/H + srcOriginPx = 马赛克/橡皮擦的**采样纹理**及其坐标系
    // （主窗口 = 整屏截图 + 选区在整屏里的位置；钉窗 = 选区图 + (0,0)），
    // 与屏幕完全一致 → 导出与屏幕同源。导出恒为选区图像像素 1:1。
    bool ComposeForExport(dui::Window& win, uint32_t baseTexId,
                           uint32_t srcTexId, int srcTexW, int srcTexH,
                           dui::Vec2 srcOriginPx,
                           const sc::Shape* draft = nullptr);
};
