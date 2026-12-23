// ShapeRenderer — 矢量形状 → DUI 绘制指令（唯一映射）。
//
// 编辑期（形状层画到屏幕）与导出期（离屏 RT 读回）共用这一份映射，
// 差别只有上下文参数 —— 保证"看到的就是存下来的"。
//
// 坐标口径（三层，勿混）：
//  1. 形状坐标（Shape::x0/y0…）= **选区图像像素**，相对底图左上角。
//  2. 底图在窗口里的实际显示 = object-fit: contain（见 FitBaseImage）。
//     → 图像左上角的客户区物理像素 originPx，1 图像像素 = pxPerImagePx 物理像素。
//  3. DUI 绘制指令的单位：
//     · 形状类（线段 / 椭圆 / 圆角矩形 / 三角形）：**绝对 DIP** + scale = 窗口 DPI 缩放。
//     · 图像类（贴图 / 马赛克）：**绝对 DIP**（发射期再乘 DPI 缩放）。
//     · 文本（DrawTextRun）：**绝对物理像素**。
#pragma once
#include "pch.h"
#include "Shape.h"

namespace sc {

// 底图的显示适配结果：object-fit: contain 后的显示矩形与显示缩放。
struct BaseImageFit {
    dui::Rect dstDip{};        // 显示矩形（客户区绝对 DIP）
    float pxPerImagePx = 1.f;   // 1 图像像素 = 多少物理像素
};

// 按 dui::Image 的 object-fit: contain 算法算底图的显示矩形。
// contentDip = 图像元素的内容盒（客户区绝对 DIP）；imgW/imgH = 底图像素尺寸。
BaseImageFit FitBaseImage(const dui::Rect& contentDip, int imgW, int imgH, float dpiScale);

// 马赛克采样纹理：某条马赛克形状下方的合成图（底图 + 其下已绘元素）。
// texId == 0 表示无覆盖（用 ctx 的默认采样纹理）。
struct MosaicSampleTex {
    uint32_t texId = 0;
    int w = 0, h = 0;
    dui::Vec2 originPx{};   // 选区左上角在该纹理中的像素位置
};

// 渲染上下文：图像像素 → 屏幕绘制坐标的换算参数 + 底图纹理（马赛克 / 橡皮擦采样用）。
struct ShapeRenderCtx {
    // 底图左上角在**客户区物理像素**中的位置（不含窗口屏幕原点）。
    dui::Vec2 originPx{};
    // 1 图像像素 = 多少物理像素。主窗口 ≈ 1（底图 1:1 显示）；钉窗 = 窗口缩放比。
    float pxPerImagePx = 1.f;
    // 1 DIP = 多少物理像素（窗口 DPI 缩放）。形状类指令按它把 DIP 变成物理像素。
    float dpiScale = 1.f;
    // 马赛克 / 橡皮擦的**采样纹理**与坐标系：
    //   srcTexId/W/H = 采样纹理（主窗口 = 整屏截图；钉窗 = 选区图）。
    //   srcOriginPx  = 选区左上角在该纹理里的像素位置（主窗口 = 选区在整屏里的位置）。
    // 形状坐标是**选区图像像素** → 纹理像素 = srcOriginPx + 形状坐标。选区之外的
    // 坐标照样落在纹理内 → 马赛克方块在选区外也是正常的块色（而不是被 Clamp
    // 到边缘像素、糊成一片同色）。
    uint32_t srcTexId = 0;
    int srcTexW = 0;
    int srcTexH = 0;
    dui::Vec2 srcOriginPx{};
    // 跳过不画的形状索引（-1 = 全画）：文本再编辑期间画布上先"擦掉"该文本，
    // 由编辑器呈现，避免重影（原项目 ShapeText::paint 的 isEditing 分支）。
    int skipIndex = -1;
    // 马赛克采样覆盖：某条马赛克下方还有已绘元素（文本 / 矩形 / 椭圆等）时，
    // 用"底图 + 其下元素"的合成纹理代替 srcTexId 参与块平均采样。
    // mosaicSamples 与 shapes 同下标（nullptr = 全部用默认采样纹理）；
    // draftMosaicSample 是草稿马赛克的覆盖（草稿恒在全部已提交形状之上）。
    const std::vector<MosaicSampleTex>* mosaicSamples = nullptr;
    MosaicSampleTex draftMosaicSample{};
    // 只绘制前 shapeCount 个形状（合成马赛克下垫图时取前缀；默认全画）
    size_t shapeCount = static_cast<size_t>(-1);
};

// 把形状翻译成 DUI 绘制指令，画进 p。
// draft = 正在拖拽的草稿形状（可为 nullptr）。
void EmitShapes(dui::graphics::Painter& p, const std::vector<Shape>& shapes,
                const Shape* draft, const ShapeRenderCtx& ctx);

// 马赛克下垫图（采样纹理）：底图 + 该马赛克之前的所有形状，按选区图像像素
// 1:1 离屏合成并登记为纹理。
struct MosaicUnderlaySet {
    std::vector<MosaicSampleTex> samples;   // 与 shapes 同下标；非马赛克项 texId = 0
    MosaicSampleTex draftSample{};          // 草稿马赛克的采样纹理
    std::vector<std::shared_ptr<dui::graphics::ImageTexture>> keepAlive;  // 纹理保活
};

// 为 shapes 中每条马赛克形状、以及可选的草稿马赛克，生成下垫采样纹理。
// baseTexId = 选区底图纹理（baseW×baseH）；def* = 默认采样纹理（主窗口 = 整屏截图，
// 钉窗 = 选区图），供橡皮擦与无覆盖的马赛克使用。
void BuildMosaicUnderlays(dui::Window& win, uint32_t baseTexId, int baseW, int baseH,
                          uint32_t defTexId, int defW, int defH, dui::Vec2 defOrigin,
                          const std::vector<Shape>& shapes, const Shape* draft,
                          MosaicUnderlaySet& out);

// 下垫图缓存键：形状列表 / 底图纹理 / 默认采样上下文 / 草稿是否为马赛克，
// 任一变化都需要重建下垫图。
uint64_t MosaicUnderlayHash(const std::vector<Shape>& shapes,
                            uint32_t baseTexId, int baseW, int baseH,
                            uint32_t defTexId, int defW, int defH, dui::Vec2 defOrigin,
                            bool draftIsMosaic);

}  // namespace sc
