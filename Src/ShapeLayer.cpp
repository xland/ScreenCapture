#include "pch.h"
#include "ShapeLayer.h"

void ShapeLayer::OnPaint(dui::graphics::Painter& p, const dui::StyleContext& ctx, float scale) {
    (void)ctx;
    if (doc_ == nullptr) return;
    sc::ShapeRenderCtx c;
    c.pxPerImagePx = pxPerImagePx_;
    c.dpiScale = scale;          // 框架给的 DPI 缩放 = 形状类指令的换算比例
    c.originPx = originPx_;
    c.srcTexId = texId_;
    c.srcTexW = texW_;
    c.srcTexH = texH_;
    c.srcOriginPx = srcOriginPx_;
    c.skipIndex = editingIndex_;
    if (!underlays_.samples.empty()) c.mosaicSamples = &underlays_.samples;
    c.draftMosaicSample = underlays_.draftSample;
    sc::EmitShapes(p, doc_->shapes, draft_, c);
}
