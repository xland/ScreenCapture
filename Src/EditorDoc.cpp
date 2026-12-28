#include "pch.h"
#include "EditorDoc.h"
#include "ShapeRenderer.h"     // sc::EmitShapes / ShapeRenderCtx（导出与屏幕同一份映射）

namespace {
// 撤销历史最多保留 68 步；history[0] 是初始空文档，另占一格。
// 超出时丢弃最旧快照，避免长笔画自由路径使内存无上限增长。
constexpr size_t kMaxUndoSteps = 68;
}  // namespace

void EditorDoc::SetBase(sc::Raster&& img) {
    base.Assign(img);
    shapes.clear();
    numberCounter = 0;
    history.clear();
    history.push_back({});
    historyIndex = 0;
    if (onChanged) onChanged();
}

void EditorDoc::Commit() {
    history.resize(historyIndex + 1);
    history.push_back({ shapes, numberCounter });
    const size_t maxSnapshots = kMaxUndoSteps + 1;
    if (history.size() > maxSnapshots) {
        history.erase(history.begin(),
                      history.begin() + static_cast<std::ptrdiff_t>(history.size() - maxSnapshots));
    }
    historyIndex = history.size() - 1;
}

void EditorDoc::AddShape(sc::Shape s) {
    shapes.push_back(std::move(s));
    Commit();
    if (onChanged) onChanged();
}

void EditorDoc::ReplaceShape(size_t idx, sc::Shape s) {
    if (idx >= shapes.size()) return;
    shapes[idx] = std::move(s);
    Commit();
    if (onChanged) onChanged();
}

void EditorDoc::RemoveShape(size_t idx) {
    if (idx >= shapes.size()) return;
    shapes.erase(shapes.begin() + static_cast<std::ptrdiff_t>(idx));
    Commit();
    if (onChanged) onChanged();
}

bool EditorDoc::Undo() {
    if (!CanUndo()) return false;
    --historyIndex;
    const Snapshot& snap = history[historyIndex];
    shapes = snap.shapes;
    numberCounter = snap.numberCounter;
    if (onChanged) onChanged();
    return true;
}

bool EditorDoc::Redo() {
    if (!CanRedo()) return false;
    ++historyIndex;
    const Snapshot& snap = history[historyIndex];
    shapes = snap.shapes;
    numberCounter = snap.numberCounter;
    if (onChanged) onChanged();
    return true;
}

// 导出合成：底图 + 全部形状 → 离屏渲染（GPU）→ 读回到 work。
// 与屏幕共用同一份 ShapeRenderer 映射，故导出与屏幕同源（逐像素一致）——
// 不再有"CPU 再实现一遍几何"的第二套代码。
bool EditorDoc::ComposeForExport(dui::Window& win, uint32_t baseTexId,
                                 uint32_t srcTexId, int srcTexW, int srcTexH,
                                 dui::Vec2 srcOriginPx) {
    if (base.empty()) return false;
    const uint32_t w = static_cast<uint32_t>(base.w);
    const uint32_t h = static_cast<uint32_t>(base.h);
    if (w == 0 || h == 0) return false;
    // 马赛克下垫图：底图 + 该马赛克之前的形状（文本 / 矩形 / 椭圆等）合成后
    // 作为采样纹理，让下方元素参与块平均色 —— 与屏幕同源。
    sc::MosaicUnderlaySet underlays;
    sc::BuildMosaicUnderlays(win, srcTexId, srcTexW, srcTexH, srcOriginPx,
                             shapes, underlays);
    dui::Bitmap bmp;
    const bool ok = win.RenderToBitmap(w, h, [&](dui::graphics::Painter& p) {
        // 底图：整幅贴上（导出恒为选区图像像素 1:1）
        p.AddImageQuad(baseTexId, dui::Rect{ 0.f, 0.f, float(w), float(h) },
                       0xFFFFFFFFu, 1.f, dui::Rect{ 0.f, 0.f, 1.f, 1.f });
        // 形状：同一份映射。导出上下文 = 原点 (0,0)、1:1、DPI 无关
        // （形状坐标本来就是图像像素；dpiScale 取 1 时 DIP 换算与图像像素 1:1）。
        sc::ShapeRenderCtx ctx{};
        ctx.originPx = { 0.f, 0.f };
        ctx.pxPerImagePx = 1.f;
        ctx.dpiScale = 1.f;
        ctx.srcTexId = srcTexId;
        ctx.srcTexW = srcTexW;
        ctx.srcTexH = srcTexH;
        ctx.srcOriginPx = srcOriginPx;
        if (!underlays.samples.empty()) ctx.mosaicSamples = &underlays.samples;
        sc::EmitShapes(p, shapes, nullptr, ctx);
    }, bmp);
    if (!ok) return false;
    work.w = base.w;
    work.h = base.h;
    work.px = std::make_shared<std::vector<uint8_t>>(std::move(bmp.pixels));
    return true;
}
