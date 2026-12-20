// BitmapImage — 派生 dui::Image 暴露 SetPixels，把外部 BGRA8 像素灌进图像控件显示。
#pragma once
#include "pch.h"
#include "Raster.h"

class BitmapImage final : public dui::Image {
public:
    using dui::Element::Set;   // 恢复 Element::Set(Prop,V)，否则被下面的 Set(Raster) 隐藏

    void Set(const sc::Raster& r) {
        if (r.empty()) { Clear(); return; }
        // dui::Image::SetPixels 接管 vector 所有权；复制一份，源 Raster 保持独立。
        std::vector<uint8_t> copy = r.px;
        SetPixels(static_cast<uint32_t>(r.w), static_cast<uint32_t>(r.h), std::move(copy));
        // Image::SetPixels 在尺寸不变时只更新纹理像素、不标脏（见 Image.cpp），
        // 必须显式请求重绘，否则放大镜内容更新了却永远停在首帧。
        InvalidatePaint();
    }
};
