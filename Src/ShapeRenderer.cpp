#include "pch.h"
#include "ShapeRenderer.h"
#include "CustomPrograms.h"   // sc::StrokeProgram（自由路径一次混合）

namespace sc {

namespace {

// 覆盖 alpha（半透明直线用：CPU 版 DrawLine 的 alpha=128）。
dui::Color WithAlpha(dui::Color c, uint8_t a) {
    return (c & 0x00FFFFFFu) | (static_cast<uint32_t>(a) << 24);
}

// 发一条马赛克指令（DUI 不再提供 AddMosaicQuad / PaintOp::Mosaic）。
// 指令 p[] 布局与 sc::EmitMosaic 逐字段对应：
//   p[0..3] 目标矩形 DIP x/y/w/h（剔除用）   p[4..7] 源区域 uv x/y/w/h
//   p[8..9] 块尺寸（uv）                     p[10..13] 胶囊遮罩 a/b（绝对 DIP）
//   p[14]   胶囊半径（DIP，<= 0 无遮罩）
// 前提：本工程从不调 Painter::SetOrigin，故遮罩用绝对 DIP（与旧 AddMosaicQuad
// 内部减 originDipX_ 的结果逐像素等价）。若将来设了 origin，遮罩需自行相对化。
void AddMosaicCommand(dui::graphics::Painter& p, uint32_t srcTexId,
                      const dui::Rect& targetDip, const dui::Rect& srcUv,
                      float blockU, float blockV,
                      const dui::graphics::CapsuleMask& mask) {
    dui::graphics::PaintCommand& cmd =
        p.AddProgram(MosaicProgram(), srcTexId, 0xFFFFFFFFu);
    cmd.p[0] = targetDip.x; cmd.p[1] = targetDip.y;
    cmd.p[2] = targetDip.w; cmd.p[3] = targetDip.h;
    cmd.p[4] = srcUv.x; cmd.p[5] = srcUv.y;
    cmd.p[6] = srcUv.w; cmd.p[7] = srcUv.h;
    cmd.p[8] = blockU; cmd.p[9] = blockV;
    cmd.p[10] = mask.a.x; cmd.p[11] = mask.a.y;
    cmd.p[12] = mask.b.x; cmd.p[13] = mask.b.y;
    cmd.p[14] = mask.r;
}

}  // namespace

BaseImageFit FitBaseImage(const dui::Rect& contentDip, int imgW, int imgH, float dpiScale) {
    BaseImageFit f;
    const float s = dpiScale > 0.f ? dpiScale : 1.f;
    if (imgW <= 0 || imgH <= 0) {
        f.dstDip = contentDip;
        return f;
    }
    // 与 DUI/UI/Image.cpp::Image::OnPaint 同算法：自然尺寸（DIP）→ contain 缩放 → 居中。
    const float natW = float(imgW) / s;
    const float natH = float(imgH) / s;
    float w = contentDip.w, h = contentDip.h;
    if (natW > 0.f && natH > 0.f && contentDip.w > 0.f && contentDip.h > 0.f) {
        const float k = std::min(contentDip.w / natW, contentDip.h / natH);
        w = natW * k;
        h = natH * k;
    }
    f.dstDip = dui::Rect{ contentDip.x + (contentDip.w - w) * 0.5f,
                           contentDip.y + (contentDip.h - h) * 0.5f, w, h };
    f.pxPerImagePx = w * s / float(imgW);
    return f;
}

void EmitShapes(dui::graphics::Painter& p, const std::vector<Shape>& shapes,
                const Shape* draft, const ShapeRenderCtx& c) {
    // per：1 图像像素 = 多少物理像素（显示缩放）。
    const float per = c.pxPerImagePx > 0.f ? c.pxPerImagePx : 1.f;
    // ds：1 DIP = 多少物理像素（窗口 DPI 缩放）= 形状类指令的 scale 参数。
    const float ds = c.dpiScale > 0.f ? c.dpiScale : 1.f;

    // 图像像素 → 客户区物理像素（绝对）。
    auto physX = [&](float imgX) { return c.originPx.x + imgX * per; };
    auto physY = [&](float imgY) { return c.originPx.y + imgY * per; };
    // 图像像素 → 客户区绝对 DIP（形状类 / 图像类指令的单位）。
    auto toDipX = [&](float imgX) { return physX(imgX) / ds; };
    auto toDipY = [&](float imgY) { return physY(imgY) / ds; };
    // 图像像素量（线宽 / 半径 / 字号）→ DIP。
    auto toDipLen = [&](float imgLen) { return imgLen * per / ds; };

    // 涂抹笔画：沿鼠标经过的路径画一根圆头粗线。
    // 目标项目（ScreenCapture）用 D2D 的 DrawGeometry(path, brush, strokeWidth,
    // roundStyle) —— 圆头圆角的粗描边。这里逐段发一个四边形（贴底图的同一
    // 区域），再用胶囊遮罩（线段 + 半径）把绘制限制在笔画范围内 → 同款形状。
    // mosaic = true → 贴马赛克（块色取自底图）；false → 贴底图（橡皮擦）。
    auto emitStroke = [&](const Shape& sh, bool mosaic, float blockU, float blockV,
                          const ShapeRenderCtx& sc) {
        if (sh.pts.size() < 2) return;
        const float radius = float(std::max(1, sh.width)) * 0.5f;   // 笔刷半径（图像像素）
        // quad 再外扩 1 物理像素：容下遮罩 SDF 的 1 像素 AA 过渡带
        const float aaPad = std::max(1.f, 1.f / per);
        const float pad = radius + aaPad;
        for (size_t i = 0; i + 1 < sh.pts.size(); ++i) {
            const dui::Vec2& a = sh.pts[i];
            const dui::Vec2& b = sh.pts[i + 1];
            // 该段的包围盒（外扩笔刷半径），再裁到底图范围内
            const float rx0 = std::min(a.x, b.x) - pad;
            const float rx1 = std::max(a.x, b.x) + pad;
            const float ry0 = std::min(a.y, b.y) - pad;
            const float ry1 = std::max(a.y, b.y) + pad;
            // 不裁到底图范围：标记允许画在选区外。源 uv 用**采样纹理**的绝对像素
            // （选区原点 + 选区图像坐标），选区外也落在纹理内 → 块色正常。
            const float x0 = rx0, y0 = ry0;
            const float x1 = rx1, y1 = ry1;
            const float bw = x1 - x0, bh = y1 - y0;
            if (bw <= 0.f || bh <= 0.f) continue;
            const float sx0 = sc.srcOriginPx.x + x0, sy0 = sc.srcOriginPx.y + y0;
            const dui::Rect uv{ sx0 / float(sc.srcTexW), sy0 / float(sc.srcTexH),
                                bw / float(sc.srcTexW), bh / float(sc.srcTexH) };
            const dui::Rect target{ toDipX(x0), toDipY(y0), toDipLen(bw), toDipLen(bh) };
            const dui::graphics::CapsuleMask mask{ { toDipX(a.x), toDipY(a.y) },
                                                  { toDipX(b.x), toDipY(b.y) },
                                                  toDipLen(radius) };
            if (mosaic) {
                AddMosaicCommand(p, sc.srcTexId, target, uv, blockU, blockV, mask);
            } else {
                p.AddImageQuad(sc.srcTexId, target, 0xFFFFFFFFu, ds, uv, mask);
            }
        }
    };

    // 自由路径描边（半透明）：**整条路径一次混合**。
    // 逐段画胶囊时每段各混一次 alpha，重叠处叠成实心 → 半透明看起来没生效；
    // 这里把路径点编码进一张 N×1 纹理，由 sc.stroke 程序逐段算距离求覆盖率，
    // 整条线只混一次 alpha。
    auto emitFreePath = [&](const std::vector<dui::Vec2>& ptsImg, float widthImgPx,
                             dui::Color color) {
        if (ptsImg.size() < 2) return;
        // 图像像素 → 客户区物理像素
        std::vector<dui::Vec2> pts(ptsImg.size());
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        for (size_t i = 0; i < ptsImg.size(); ++i) {
            pts[i] = { physX(ptsImg[i].x), physY(ptsImg[i].y) };
            x0 = std::min(x0, pts[i].x); y0 = std::min(y0, pts[i].y);
            x1 = std::max(x1, pts[i].x); y1 = std::max(y1, pts[i].y);
        }
        const float bw = std::max(1.f, x1 - x0), bh = std::max(1.f, y1 - y0);
        // 抽稀：相邻点距离 < 0.5 物理像素的点丢掉（PS 是逐段循环，点太多会慢）
        std::vector<dui::Vec2> simp;
        simp.reserve(pts.size());
        simp.push_back(pts[0]);
        for (size_t i = 1; i + 1 < pts.size(); ++i) {
            const float dx = pts[i].x - simp.back().x, dy = pts[i].y - simp.back().y;
            if (dx * dx + dy * dy >= 0.25f) simp.push_back(pts[i]);
        }
        simp.push_back(pts.back());
        const uint32_t n = static_cast<uint32_t>(simp.size());
        // 路径点编码：每点 4 字节（R=x 低, G=x 高, B=y 低, A=y 高），相对包围盒归一化
        std::vector<uint8_t> tex(n * 4, 0);
        for (uint32_t i = 0; i < n; ++i) {
            const uint16_t qx = static_cast<uint16_t>(std::lround(
                std::clamp((simp[i].x - x0) / bw, 0.f, 1.f) * 65535.0f));
            const uint16_t qy = static_cast<uint16_t>(std::lround(
                std::clamp((simp[i].y - y0) / bh, 0.f, 1.f) * 65535.0f));
            tex[i * 4 + 0] = static_cast<uint8_t>(qy & 0xFF);
            tex[i * 4 + 1] = static_cast<uint8_t>(qx >> 8);
            tex[i * 4 + 2] = static_cast<uint8_t>(qx & 0xFF);
            tex[i * 4 + 3] = static_cast<uint8_t>(qy >> 8);
        }
        auto texId = dui::graphics::TextureStore::Instance().Register(n, 1, std::move(tex));
        // 指令只记纹理 id；纹理对象必须活到渲染之后 → 挂到 Painter 上（下一帧收集前释放）。
        p.KeepTexture(texId);
        const float radiusPx = widthImgPx * per * 0.5f;      // 描边半径（物理像素）
        // 指令：p[0..3] = DIP 矩形（剔除用）；p[4..7] = 物理像素包围盒；
        //       p[8] = 点数；p[9] = 半径
        dui::graphics::PaintCommand& cmd =
            p.AddProgram(sc::StrokeProgram(), texId->id, color);
        cmd.p[0] = x0 / ds; cmd.p[1] = y0 / ds; cmd.p[2] = bw / ds; cmd.p[3] = bh / ds;
        cmd.p[4] = x0; cmd.p[5] = y0; cmd.p[6] = bw; cmd.p[7] = bh;
        cmd.p[8] = static_cast<float>(n);
        cmd.p[9] = radiusPx;
        cmd.p[10] = static_cast<float>(n);      // 路径纹理宽度（点数）
    };

    // 手势预览（马赛克 / 橡皮擦共用）的粉色与矩形填充：半透明粉一眼可辨，
    // 且不会被误认为任何一种已提交形状的颜色。
    constexpr dui::Color kGestureColor = 0x66FF69B4;   // 粉 40%（alpha 预乘前的 straight 值）

    // 预览态的矩形轮廓：半透明粉填充（圆角 0，与提交态的直角块一致）。
    auto FillGestureRect = [&](const Shape& sh,
                               const auto& physX, const auto& physY,
                               const auto& toDipLen, float ds) {
        const float x0 = float(std::min(sh.x0, sh.x1));
        const float x1 = float(std::max(sh.x0, sh.x1));
        const float y0 = float(std::min(sh.y0, sh.y1));
        const float y1 = float(std::max(sh.y0, sh.y1));
        const float bw = x1 - x0, bh = y1 - y0;
        if (bw <= 0.f || bh <= 0.f) return;
        const dui::Rect r{ physX(x0) / ds, physY(y0) / ds, toDipLen(bw), toDipLen(bh) };
        p.FillRoundedRect(r, 0.f, kGestureColor, 1.f, ds);
    };

    const auto emit = [&](const Shape& sh, const ShapeRenderCtx& sc) {
        switch (sh.tool) {
        case Tool::Rect: {
            const float x0 = float(std::min(sh.x0, sh.x1));
            const float y0 = float(std::min(sh.y0, sh.y1));
            const dui::Rect r{ toDipX(x0), toDipY(y0),
                               toDipLen(float(std::abs(sh.x1 - sh.x0))),
                               toDipLen(float(std::abs(sh.y1 - sh.y0))) };
            if (sh.filled) p.FillRoundedRect(r, 0.f, sh.color, 1.f, ds);
            else p.StrokeRoundRect(r, 0.f, toDipLen(float(sh.width)), sh.color, ds);
            break;
        }
        case Tool::Ellipse: {
            const float cx = float((sh.x0 + sh.x1) / 2);
            const float cy = float((sh.y0 + sh.y1) / 2);
            const float rx = float(std::abs(sh.x1 - sh.x0) / 2);
            const float ry = float(std::abs(sh.y1 - sh.y0) / 2);
            if (sh.filled) p.FillEllipse({ toDipX(cx), toDipY(cy) }, toDipLen(rx), toDipLen(ry), sh.color, ds);
            else p.StrokeEllipse({ toDipX(cx), toDipY(cy) }, toDipLen(rx), toDipLen(ry), sh.color,
                                 toDipLen(float(sh.width)), ds);
            break;
        }
        case Tool::Arrow: {
            // 完全照搬目标项目（ScreenCapture）的 ShapeArrow::makeArrow：
            // 一条六顶点闭合路径 —— 尾尖 → 箭杆左肩 → 箭头左角 → 尖点 →
            // 箭头右角 → 箭杆右肩。原项目的箭头**没有独立的线段**：箭杆就是
            // 这条路径的一段（尾端收成一个尖）。填充 = FillGeometry，
            // 空心 = DrawGeometry(path, brush, win->dpi) → 1 DIP 描边。
            const float x0 = float(sh.x0), y0 = float(sh.y0);
            const float x1 = float(sh.x1), y1 = float(sh.y1);
            const float ddx = x1 - x0, ddy = y1 - y0;
            const float length = std::sqrt(ddx * ddx + ddy * ddy);
            if (length < 1.f) break;      // 原项目：太短时路径退化成单点，不画
            const float ux = ddx / length, uy = ddy / length;
            const float vx = -uy, vy = ux;
            // arrowSize = sh.width × 4。sh.width 是**图像像素**（滑块逻辑值经
            // ToolValuePx 乘 DPI 缩放得到），下面再经 toDipLen 换算成 DIP。
            const float arrowSize = 4.f * float(sh.width);
            const float v1 = arrowSize * 0.25f;       // 箭杆半宽
            const float v2 = arrowSize * 2.f / 3.f;   // 箭头半宽
            const float px[6] = {
                x0,
                x1 - arrowSize * ux - v1 * vx,
                x1 - (arrowSize + v1) * ux - v2 * vx,
                x1,
                x1 - (arrowSize + v1) * ux + v2 * vx,
                x1 - arrowSize * ux + v1 * vx,
            };
            const float py[6] = {
                y0,
                y1 - arrowSize * uy - v1 * vy,
                y1 - (arrowSize + v1) * uy - v2 * vy,
                y1,
                y1 - (arrowSize + v1) * uy + v2 * vy,
                y1 - arrowSize * uy + v1 * vy,
            };
            dui::Vec2 poly[6];
            for (int i = 0; i < 6; ++i)
                poly[i] = { toDipX(px[i]), toDipY(py[i]) };
            if (sh.filled) {
                p.FillPolygon(poly, 6, sh.color, ds);
            } else {
                p.StrokePolygon(poly, 6, sh.color, 1.f, ds);
            }
            break;
        }
        case Tool::Line: {
            // 线条：默认自由路径（pts 里的折线）；按住 Shift 画直线时 pts 只有
            // 两个点，同一条渲染路径即可。线宽/颜色与原直线一致。
            const dui::Color col = sh.filled ? WithAlpha(sh.color, 128) : sh.color;
            if (sh.pts.size() >= 2) {
                if (sh.filled) {
                    // 半透明：整条路径一次混合（逐段画会叠成实心）。
                    emitFreePath(sh.pts, float(sh.width), col);
                } else {
                    for (size_t i = 1; i < sh.pts.size(); ++i) {
                        p.StrokeLine({ toDipX(sh.pts[i - 1].x), toDipY(sh.pts[i - 1].y) },
                                     { toDipX(sh.pts[i].x), toDipY(sh.pts[i].y) }, col,
                                     toDipLen(float(sh.width)), ds);
                    }
                }
            } else {
                p.StrokeLine({ toDipX(float(sh.x0)), toDipY(float(sh.y0)) },
                             { toDipX(float(sh.x1)), toDipY(float(sh.y1)) }, col,
                             toDipLen(float(sh.width)), ds);
            }
            break;
        }
        case Tool::Number: {
            const float cx = float(sh.x0), cy = float(sh.y0);
            const int radius = std::max(8, sh.width);
            // 带嘴的圆（对齐目标项目 ShapeNumber::makePath）：圆在嘴向 ±10° 开口，
            // 缺口两端连到伸出 r+r/3 的嘴尖。DUI 的多边形原语限 8 顶点、无弧原语，
            // 拆成基本图元画：
            //   填充 = 整圆 + 嘴三角（并集 = 目标项目的闭合填充区域）；
            //   描边 = 圆弧折线（10° 一步，胶囊端帽相接无缝）+ 两条嘴边线。
            constexpr float kDeg = kPi / 180.f;
            const float rad = sh.angleDeg * kDeg;
            const float r = float(radius);
            if (sh.filled) {
                const float tr = r + r / 3.f;
                p.FillEllipse({ toDipX(cx), toDipY(cy) }, toDipLen(r), toDipLen(r),
                               sh.color, ds);
                const dui::Vec2 tri[3] = {
                    { toDipX(cx + r * std::cos(rad + 10.f * kDeg)),
                      toDipY(cy + r * std::sin(rad + 10.f * kDeg)) },
                    { toDipX(cx + tr * std::cos(rad)), toDipY(cy + tr * std::sin(rad)) },
                    { toDipX(cx + r * std::cos(rad - 10.f * kDeg)),
                      toDipY(cy + r * std::sin(rad - 10.f * kDeg)) },
                };
                p.FillPolygon(tri, 3, sh.color, ds);
            } else {
                // 折线半径 = r-1、带宽 2：描边带外缘回到 r，与旧圆（StrokeEllipse
                // r-1 / 宽 2）口径一致。
                const float rr = r - 1.f;
                const float tr = rr + rr / 3.f;
                const dui::Vec2 e0{ toDipX(cx + rr * std::cos(rad + 10.f * kDeg)),
                                    toDipY(cy + rr * std::sin(rad + 10.f * kDeg)) };
                const dui::Vec2 e1{ toDipX(cx + rr * std::cos(rad - 10.f * kDeg)),
                                    toDipY(cy + rr * std::sin(rad - 10.f * kDeg)) };
                dui::Vec2 prev = e0;
                for (int i = 1; i <= 34; ++i) {   // 嘴向+10° 走到 +350°，跨过开口对面
                    const float a = rad + (10.f + 10.f * i) * kDeg;
                    const dui::Vec2 cur{ toDipX(cx + rr * std::cos(a)),
                                         toDipY(cy + rr * std::sin(a)) };
                    p.StrokeLine(prev, cur, sh.color, 2.f, ds);
                    prev = cur;
                }
                p.StrokeLine(prev, { toDipX(cx + tr * std::cos(rad)),
                                     toDipY(cy + tr * std::sin(rad)) }, sh.color, 2.f, ds);
                p.StrokeLine({ toDipX(cx + tr * std::cos(rad)),
                               toDipY(cy + tr * std::sin(rad)) }, e0, sh.color, 2.f, ds);
            }
            wchar_t buf[16];
            swprintf_s(buf, L"%d", sh.number);
            const int fs = std::max(10, radius);
            const float fsPhys = float(fs) * per;   // 字号（物理像素）
            // 居中口径照搬目标项目 ShapeNumber：字号 = r，文本排进 2r×2r 的框里
            // 居中（DWrite 的段落居中 = **行盒**居中，行盒高不是字号而是 1.3 倍
            // 行距）。所以纵向用实测行高（MeasureTextRun 返回的高）折半，
            // 而不是拿字号折半 —— 后者会让数字整体下沉约 0.16×行高。
            // 横向按实测字宽折半。
            const dui::Vec2 m = dui::graphics::MeasureTextRun(buf, fsPhys, ds, false);
            const dui::Vec2 origin{ physX(cx) - m.x * 0.5f,
                                    physY(cy) - m.y * 0.5f };
            dui::graphics::DrawTextRun(p, buf, fsPhys, ds, origin,
                                       sh.filled ? 0xFFFFFFFFu : sh.color, false);
            break;
        }
        case Tool::Text: {
            const int fs = std::max(10, sh.width);
            const dui::Vec2 origin{ physX(float(sh.x0)), physY(float(sh.y0)) };
            // CPU 版：filled 即"加粗"
            dui::graphics::DrawTextRun(p, sh.text.c_str(), float(fs) * per, ds, origin,
                                       sh.color, sh.filled);
            break;
        }
        case Tool::Mosaic: {
            // 手势预览（新建草稿 / 拖拽移动缩放）：画半透明粉色轮廓代替真实
            // 马赛克 —— 省掉下垫采样纹理重建（拖拽热路径），轮廓对影响范围
            // 的反馈也更清楚。松手后窗口层清 preview 再渲染真实效果。
            // 注意读参数 sc（逐形状上下文副本），不是外层 c：粉色只作用于
            // 草稿本身 / previewIndex 指定的那条，其余已提交形状保持真实渲染。
            if (sc.preview) {
                if (sc::IsStrokeShape(sh)) {
                    emitFreePath(sh.pts, float(std::max(1, sh.width)), kGestureColor);
                    break;
                }
                FillGestureRect(sh, physX, physY, toDipLen, ds);
                break;
            }
            if (sc.srcTexId == 0 || sc.srcTexW <= 0 || sc.srcTexH <= 0) break;
            // 色块边长：固定 16px（不随笔刷变化）—— 带内能排多列小方块，
            // 块跨过多行文字，避免水平行被平均成横向条纹。
            const int blockPx = sc::kMosaicBlockPx;
            // 块网格对齐到**采样纹理**的像素网格（主窗口 = 整屏），选区内外的
            // 方格是同一套网格，不会出现错位。
            const float blockU = float(blockPx) / float(sc.srcTexW);
            const float blockV = float(blockPx) / float(sc.srcTexH);
            if (sc::IsStrokeShape(sh)) {
                // 涂抹模式：沿鼠标经过的路径画圆头粗线
                emitStroke(sh, true, blockU, blockV, sc);
                break;
            }
            // 矩形模式：不裁到底图范围 —— 选区外也要显示标记（导出时再按选区裁）。
            const float x0 = float(std::min(sh.x0, sh.x1));
            const float x1 = float(std::max(sh.x0, sh.x1));
            const float y0 = float(std::min(sh.y0, sh.y1));
            const float y1 = float(std::max(sh.y0, sh.y1));
            const float bw = x1 - x0, bh = y1 - y0;
            if (bw <= 0.f || bh <= 0.f) break;
            const float sx0 = sc.srcOriginPx.x + x0, sy0 = sc.srcOriginPx.y + y0;
            const dui::Rect uv{ sx0 / float(sc.srcTexW), sy0 / float(sc.srcTexH),
                                bw / float(sc.srcTexW), bh / float(sc.srcTexH) };
            const dui::Rect target{ toDipX(x0), toDipY(y0), toDipLen(bw), toDipLen(bh) };
            AddMosaicCommand(p, sc.srcTexId, target, uv, blockU, blockV, {});
            break;
        }
        case Tool::Eraser: {
            // 手势预览：与马赛克同一份粉色轮廓（涂抹 = 描边、矩形 = 半透明填充）。
            // 同样读参数 sc 而不是外层 c（见 Mosaic 分支注释）。
            if (sc.preview) {
                if (sc::IsStrokeShape(sh)) {
                    emitFreePath(sh.pts, float(std::max(1, sh.width)), kGestureColor);
                    break;
                }
                FillGestureRect(sh, physX, physY, toDipLen, ds);
                break;
            }
            if (sc.srcTexId == 0 || sc.srcTexW <= 0 || sc.srcTexH <= 0) break;
            if (sc::IsStrokeShape(sh)) {
                // 涂抹模式：沿鼠标经过的路径擦（把底图贴回）
                emitStroke(sh, false, 0.f, 0.f, sc);
                break;
            }
            // 矩形模式：把底图的对应区域按同一 UV 贴回 → 擦除处恢复为原图像素。
            // 同样不裁到底图范围：选区外也能画（uv 超界由 Clamp 采样器钳住）。
            const float x0 = float(std::min(sh.x0, sh.x1));
            const float x1 = float(std::max(sh.x0, sh.x1));
            const float y0 = float(std::min(sh.y0, sh.y1));
            const float y1 = float(std::max(sh.y0, sh.y1));
            const float bw = x1 - x0, bh = y1 - y0;
            if (bw <= 0.f || bh <= 0.f) break;
            const float sx0 = sc.srcOriginPx.x + x0, sy0 = sc.srcOriginPx.y + y0;
            const dui::Rect uv{ sx0 / float(sc.srcTexW), sy0 / float(sc.srcTexH),
                                bw / float(sc.srcTexW), bh / float(sc.srcTexH) };
            const dui::Rect target{ toDipX(x0), toDipY(y0), toDipLen(bw), toDipLen(bh) };
            p.AddImageQuad(sc.srcTexId, target, 0xFFFFFFFFu, ds, uv);
            break;
        }
        case Tool::None:
        default:
            break;
        }
    };

    const size_t limit = std::min(shapes.size(), c.shapeCount);
    for (size_t i = 0; i < limit; ++i) {
        if (static_cast<int>(i) == c.skipIndex) continue;   // 编辑中的文本由编辑器呈现
        ShapeRenderCtx sc = c;
        // 粉色手势预览只作用于被拖拽的那一条；其余已提交形状保持真实渲染
        // （画新草稿 / 拖别的形状时，已有马赛克的采样纹理仍然有效）。
        sc.preview = (static_cast<int>(i) == c.previewIndex);
        if (shapes[i].tool == Tool::Mosaic && c.mosaicSamples != nullptr &&
            i < c.mosaicSamples->size() && (*c.mosaicSamples)[i].texId != 0) {
            const MosaicSampleTex& m = (*c.mosaicSamples)[i];
            sc.srcTexId = m.texId;
            sc.srcTexW = m.w;
            sc.srcTexH = m.h;
            sc.srcOriginPx = m.originPx;
        }
        emit(shapes[i], sc);
    }
    if (draft != nullptr) {
        emit(*draft, c);
    }
}

namespace {

struct ShapeHash {
    uint64_t h = 1469598103934665603ull;
    void Bytes(const void* p, size_t n) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    }
    template <class T>
    void Val(const T& v) { Bytes(&v, sizeof(v)); }
};

void HashShape(ShapeHash& hh, const Shape& s) {
    hh.Val(s.tool);
    hh.Val(s.color);
    hh.Val(s.width);
    hh.Val(s.filled);
    hh.Val(s.x0); hh.Val(s.y0); hh.Val(s.x1); hh.Val(s.y1);
    hh.Val(s.angleDeg);
    hh.Val(s.number);
    const size_t tn = s.text.size();
    hh.Val(tn);
    if (tn) hh.Bytes(s.text.data(), tn * sizeof(wchar_t));
    const size_t pn = s.pts.size();
    hh.Val(pn);
    for (const auto& p : s.pts) { hh.Val(p.x); hh.Val(p.y); }
}

}  // namespace

uint64_t MosaicUnderlayHash(const std::vector<Shape>& shapes,
                            uint32_t defTexId, int defW, int defH, dui::Vec2 defOrigin) {
    ShapeHash hh;
    hh.Val(defTexId); hh.Val(defW); hh.Val(defH);
    hh.Val(defOrigin.x); hh.Val(defOrigin.y);
    // 下垫画布 = 马赛克 bbox 外扩后的区域：马赛克自身的几何参与画布定位，
    // 拖动马赛克必须触发重建 → 哈希全部形状。重建只发生在手势结束 / 撤销等
    // 单次场景（手势期间 preview 跳过），逐形状哈希不再有热路径代价。
    hh.Val(shapes.size());
    for (const auto& s : shapes) HashShape(hh, s);
    return hh.h;
}

void BuildMosaicUnderlays(dui::Window& win,
                          uint32_t defTexId, int defW, int defH, dui::Vec2 defOrigin,
                          const std::vector<Shape>& shapes,
                          MosaicUnderlaySet& out) {
    out.samples.assign(shapes.size(), MosaicSampleTex{});
    out.keepAlive.clear();
    if (defTexId == 0 || defW <= 0 || defH <= 0) return;

    // 每条马赛克的下垫画布 = 该马赛克的采样需求区域（bbox 外扩），裁到默认
    // 采样纹理（整屏截图 / 选区图）的坐标域内。画布以默认纹理为底图内容：
    // 选区之外也有真实图像，马赛克拖出选区后块平均色依然正确（旧实现画布
    // 只有选区尺寸，选区外被钳到边缘/空像素，块色与背后图像不符）。
    const auto renderUnderlay = [&](size_t prefixCount, const Shape& mosaic,
                                    MosaicSampleTex& dst) -> bool {
        // 采样需求 bbox（选区图像坐标）：矩形模式 = 对角矩形；涂抹模式 = 路径点包围盒。
        float bx0, by0, bx1, by1;
        if (IsStrokeShape(mosaic)) {
            bx0 = by0 = 1e30f; bx1 = by1 = -1e30f;
            for (const auto& pt : mosaic.pts) {
                bx0 = std::min(bx0, pt.x); by0 = std::min(by0, pt.y);
                bx1 = std::max(bx1, pt.x); by1 = std::max(by1, pt.y);
            }
        } else {
            bx0 = float(std::min(mosaic.x0, mosaic.x1));
            bx1 = float(std::max(mosaic.x0, mosaic.x1));
            by0 = float(std::min(mosaic.y0, mosaic.y1));
            by1 = float(std::max(mosaic.y0, mosaic.y1));
        }
        if (bx1 < bx0 || by1 < by0) return false;
        // 外扩：块平均会读到片元所在 16px 块内的邻居像素，涂抹 quad 还外扩
        // 笔刷半径 + AA 过渡带。
        const float margin = float(std::max(1, mosaic.width)) * 0.5f +
                             float(kMosaicBlockPx) + 4.f;
        // 选区图像坐标 → 默认纹理坐标，裁到纹理域内（域外采样本来就被钳边，
        // 画布不必覆盖）。
        float cx0 = std::clamp(defOrigin.x + bx0 - margin, 0.f, float(defW));
        float cy0 = std::clamp(defOrigin.y + by0 - margin, 0.f, float(defH));
        float cx1 = std::clamp(defOrigin.x + bx1 + margin, 0.f, float(defW));
        float cy1 = std::clamp(defOrigin.y + by1 + margin, 0.f, float(defH));
        if (cx1 - cx0 < 1.f || cy1 - cy0 < 1.f) return false;
        // 画布原点对齐块网格：下垫图的块相位与默认采样纹理完全一致。
        cx0 = std::floor(cx0 / kMosaicBlockPx) * kMosaicBlockPx;
        cy0 = std::floor(cy0 / kMosaicBlockPx) * kMosaicBlockPx;
        const int cw = static_cast<int>(std::ceil(cx1 - cx0));
        const int ch = static_cast<int>(std::ceil(cy1 - cy0));
        dui::Bitmap bmp;
        const bool ok = win.RenderToBitmap(static_cast<uint32_t>(cw), static_cast<uint32_t>(ch),
                                           [&](dui::graphics::Painter& p) {
            // 底 = 默认采样纹理在画布域内的部分（选区底图是它的裁剪，内容一致）。
            p.AddImageQuad(defTexId, dui::Rect{ 0.f, 0.f, float(cw), float(ch) },
                           0xFFFFFFFFu, 1.f,
                           dui::Rect{ cx0 / float(defW), cy0 / float(defH),
                                      float(cw) / float(defW), float(ch) / float(defH) });
            ShapeRenderCtx ctx{};
            // 选区原点在画布里的位置：形状坐标（选区图像像素）→ 画布像素的偏移。
            ctx.originPx = { defOrigin.x - cx0, defOrigin.y - cy0 };
            ctx.pxPerImagePx = 1.f;
            ctx.dpiScale = 1.f;
            ctx.srcTexId = defTexId;
            ctx.srcTexW = defW;
            ctx.srcTexH = defH;
            ctx.srcOriginPx = defOrigin;
            ctx.mosaicSamples = &out.samples;
            ctx.shapeCount = prefixCount;
            EmitShapes(p, shapes, nullptr, ctx);
        }, bmp);
        if (!ok || bmp.width == 0 || bmp.height == 0 || bmp.pixels.empty()) return false;
        auto tex = dui::graphics::TextureStore::Instance().Register(
            bmp.width, bmp.height, std::move(bmp.pixels));
        if (!tex) return false;
        dst.texId = tex->id;
        dst.w = static_cast<int>(bmp.width);
        dst.h = static_cast<int>(bmp.height);
        dst.originPx = { defOrigin.x - cx0, defOrigin.y - cy0 };
        out.keepAlive.push_back(std::move(tex));
        return true;
    };

    // 顺序处理：第 i 条马赛克的下垫图可能用到更早的马赛克的下垫图。
    for (size_t i = 0; i < shapes.size(); ++i) {
        if (shapes[i].tool != Tool::Mosaic) continue;
        MosaicSampleTex t{};
        if (renderUnderlay(i, shapes[i], t)) out.samples[i] = t;
    }
}

}  // namespace sc
