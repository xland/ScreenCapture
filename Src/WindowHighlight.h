// 窗口高亮吸附（对齐 ScreenRecorder::SelectionLayer）：枚举桌面上可见的顶层窗口
// 矩形（屏幕物理像素，虚拟桌面坐标）。鼠标悬停命中哪个窗口就把它作为选区高亮
// （遮罩挖空 + 蓝框 + 尺寸标签），单击即把该窗口区域设为选区；按住拖动超过阈值
// 仍走自由框选。
#pragma once
#include "pch.h"

namespace sc {

// 枚举可见顶层窗口的屏幕物理像素矩形，按 Z 序自上而下（首个命中点即最上层窗口）。
// 剔除：excludePid 对应的本进程窗口（0 = 不按进程排除）、不可见、最小化、
// DWM Cloaked、过小窗口；矩形取 DWM 扩展边框（不含阴影）并裁到虚拟桌面内。
std::vector<dui::Rect> EnumVisibleWindowRects(DWORD excludePid);

// 点 (xPx, yPx)（虚拟桌面物理像素）命中的最上层窗口矩形；没有命中返回 false。
bool WindowRectAt(const std::vector<dui::Rect>& rects, float xPx, float yPx, dui::Rect& out);

}   // namespace sc
