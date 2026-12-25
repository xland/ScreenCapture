// ShapeLayer — 形状层：盖在底图之上，用 GPU 画矢量标记。
//
// 底图元素只显示未标记的原图；本层负责所有标记（矩形 / 椭圆 / 直线 / 箭头 /
// 标号 / 文本 / 马赛克 / 橡皮擦），草稿形状（正在拖拽的）也由本层画。
#pragma once
#include "pch.h"
#include "EditorDoc.h"
#include "ShapeRenderer.h"

class ShapeLayer final : public dui::Element {
public:
    // 数据源（只读）
    void SetDoc(EditorDoc* doc) { doc_ = doc; }
    // 草稿形状（正在拖拽的）；nullptr = 无
    void SetDraft(const sc::Shape* draft) { draft_ = draft; InvalidatePaint(); }
    // 编辑中的形状索引（-1 = 无）：画布渲染时跳过，由编辑器呈现该文本
    void SetEditingIndex(int idx) { editingIndex_ = idx; InvalidatePaint(); }
    // 马赛克 / 橡皮擦的采样纹理：主窗口 = 整屏截图，钉窗 = 选区图。
    // originInTex = 选区左上角在该纹理里的像素位置（钉窗为 (0,0)）。
    void SetSourceTexture(uint32_t texId, int w, int h, dui::Vec2 originInTex) {
        texId_ = texId; texW_ = w; texH_ = h; srcOriginPx_ = originInTex;
        InvalidatePaint();
    }
    // 底图左上角（**客户区**物理像素）与显示缩放（1 图像像素 = 多少物理像素）
    void SetMapping(dui::Vec2 originPx, float pxPerImagePx) {
        originPx_ = originPx; pxPerImagePx_ = pxPerImagePx > 0.f ? pxPerImagePx : 1.f;
        InvalidatePaint();
    }
    // 马赛克下垫采样纹理（底图 + 该马赛克之前的形状）：让下方元素参与块平均色
    void SetMosaicUnderlays(sc::MosaicUnderlaySet under) {
        underlays_ = std::move(under);
        InvalidatePaint();
    }
    // 手势预览：马赛克 / 橡皮擦画半透明粉色轮廓，不画真实效果。
    //   preview = 草稿（正在画的）粉色；previewIndex = 被拖拽的已提交形状粉色。
    // 两者互不影响其余形状的真实渲染。
    void SetPreview(bool on) { preview_ = on; InvalidatePaint(); }
    void SetPreviewIndex(int idx) { previewIndex_ = idx; InvalidatePaint(); }

protected:
    void OnPaint(dui::graphics::Painter& p, const dui::StyleContext& ctx, float scale) override;

private:
    EditorDoc* doc_ = nullptr;
    const sc::Shape* draft_ = nullptr;
    int editingIndex_ = -1;
    uint32_t texId_ = 0;
    int texW_ = 0, texH_ = 0;
    dui::Vec2 srcOriginPx_{};      // 选区左上角在 texId_ 里的像素位置
    dui::Vec2 originPx_{};
    float pxPerImagePx_ = 1.f;
    bool preview_ = false;         // 手势预览：草稿马赛克 / 橡皮擦画粉色轮廓
    int previewIndex_ = -1;        // 手势预览：被拖拽形状的下标（-1 = 无）
    sc::MosaicUnderlaySet underlays_;
};
