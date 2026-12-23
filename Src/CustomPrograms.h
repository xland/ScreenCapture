// ============================================================================
//  CustomPrograms.h — 截图工具自己的三套运行时绘制程序
//
//  Image（底图/胶囊遮罩）、Mosaic（块平均色）、Poly（非凸多边形 SDF）的
//  HLSL 与顶点发射都在主程序里。DUI 只提供注册表、编译缓存和 DrawCall。
// ============================================================================
#pragma once

#include "DUI/DUI.h"

namespace sc {

// 进程级注册一次（幂等）；必须在任何窗口绘制前调用。
bool RegisterCustomPrograms(dui::String& error);

// 给已 AddWindow 的窗口启用三套程序并预热（每个窗口各调一次）。
bool EnableCustomPrograms(dui::Window& window, dui::String& error);

// 单独启用/查询某一套程序（测试用）。
dui::graphics::ProgramId ImageProgram();
dui::graphics::ProgramId MosaicProgram();
dui::graphics::ProgramId PolyProgram();
// 自由路径描边（整条路径一次混合：半透明不会被逐段叠加吃满）。
dui::graphics::ProgramId StrokeProgram();

}  // namespace sc
