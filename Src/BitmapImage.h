// BitmapImage — 派生 dui::Image 暴露 SetPixels，把外部 BGRA8 像素灌进图像控件显示。
#pragma once
#include "pch.h"
#include "Raster.h"

class BitmapImage final : public dui::Image {
public:
    using dui::Element::Set;   // 恢复 Element::Set(Prop,V)，否则被下面的 Set(Raster) 隐藏

    void Set(const sc::Raster& r) {
        if (r.empty()) { Clear(); return; }
        // 像素缓冲与 Raster 共享（不复制整块位图）；纹理与 Raster 各自持有
        // 同一 shared_ptr，任一方释放都不会丢失数据。
        SetPixelsShared(static_cast<uint32_t>(r.w), static_cast<uint32_t>(r.h), r.px);
        // Image::SetPixels 在尺寸不变时只更新纹理像素、不标脏（见 Image.cpp），
        // 必须显式请求重绘，否则放大镜内容更新了却永远停在首帧。
        InvalidatePaint();
    }
};
