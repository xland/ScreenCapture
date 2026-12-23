#include "pch.h"
#include "Shape.h"
#include "Overlay.h"   // HandlePoints / 夹点几何（ShapeDraggersDip 复用同一份 8 点顺序）

namespace sc {

namespace {

// 点到线段距离（原项目 ShapeLine::pointToSegmentDistance 同款）。
float PointToSegment(float px, float py, float ax, float ay, float bx, float by) {
    const float abx = bx - ax, aby = by - ay;
    const float ab2 = abx * abx + aby * aby;
    float t = (ab2 == 0.f) ? 0.f : ((px - ax) * abx + (py - ay) * aby) / ab2;
    t = std::max(0.f, std::min(1.f, t));
    const float dx = px - (ax + t * abx), dy = py - (ay + t * aby);
    return std::sqrt(dx * dx + dy * dy);
}

// 射线法点在多边形内（箭头：原项目用 D2D FillContainsPoint，这里对同一六边形判定）。
bool PointInPoly(const float* px, const float* py, int n, float x, float y) {
    bool inside = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        if ((py[i] > y) != (py[j] > y)) {
            const float cx = px[i] + (y - py[i]) * (px[j] - px[i]) / (py[j] - py[i]);
            if (x < cx) inside = !inside;
        }
    }
    return inside;
}

// 矩形边框带：点在外扩 half 的矩形内，且贴着任一条边（±half）才算
//（原项目 ShapeRect / ShapeMosaic::mouseMove 的边缘判定）。
bool InRectBand(float x, float y, float l, float t, float r, float b, float half) {
    if (x < l - half || x > r + half || y < t - half || y > b + half) return false;
    return x <= l + half || x >= r - half || y <= t + half || y >= b - half;
}

// 序号"嘴"三角形（图像像素，屏幕角坐标）：圆在嘴向 ±10° 开口，嘴尖伸出
// r + r/3（对齐目标项目 ShapeNumber::makePath 的 localPoint(10°/350°) 连 tip）。
void NumberBeak(const Shape& s, float r, float* px, float* py) {
    constexpr float kPi = 3.14159265358979323846f;
    const float rad = s.angleDeg * kPi / 180.f;
    const float tr = r + r / 3.f;
    const float cx = float(s.x0), cy = float(s.y0);
    px[0] = cx + r * std::cos(rad + 10.f * kPi / 180.f);
    py[0] = cy + r * std::sin(rad + 10.f * kPi / 180.f);
    px[1] = cx + tr * std::cos(rad);
    py[1] = cy + tr * std::sin(rad);
    px[2] = cx + r * std::cos(rad - 10.f * kPi / 180.f);
    py[2] = cy + r * std::sin(rad - 10.f * kPi / 180.f);
}

}  // namespace

bool Shape::HitTest(int x, int y, int tol) const {
    const auto b = Bounds();
    return x >= b.x - tol && x <= b.Right() + tol &&
           y >= b.y - tol && y <= b.Bottom() + tol;
}

// 路径带命中：阈值与原项目同口径（half = 线宽/2 + 1 逻辑像素；填充形状没有
// 可见边框，命中带固定 2 逻辑像素；粗笔画内部让出 3 逻辑像素 = draggerSize/2）。
bool Shape::HitPath(int x, int y, float scale) const {
    const float dp = scale > 0.f ? scale : 1.f;   // 1 逻辑像素 = scale 图像像素
    const float fx = float(x), fy = float(y);
    switch (tool) {
    case Tool::Rect: {
        const float l = float(std::min(x0, x1)), t = float(std::min(y0, y1));
        const float r = float(std::max(x0, x1)), b = float(std::max(y0, y1));
        const float half = filled ? 2.f * dp : std::max(1.f, float(width)) * 0.5f + dp;
        return InRectBand(fx, fy, l, t, r, b, half);
    }
    case Tool::Ellipse: {
        const float cx = float(x0 + x1) * 0.5f, cy = float(y0 + y1) * 0.5f;
        const float rx = float(std::abs(x1 - x0)) * 0.5f, ry = float(std::abs(y1 - y0)) * 0.5f;
        if (rx <= 0.f || ry <= 0.f) return false;
        // 环带判定：外椭圆内、内椭圆外（原项目 ShapeEllipse::mouseMove 同款）
        const float half = filled ? 2.f * dp : std::max(1.f, float(width)) * 0.5f + dp;
        const float dx = fx - cx, dy = fy - cy;
        const float ox = dx / (rx + half), oy = dy / (ry + half);
        if (ox * ox + oy * oy > 1.f) return false;
        const float irx = rx - half, iry = ry - half;
        if (irx <= 0.f || iry <= 0.f) return true;
        const float nx = dx / irx, ny = dy / iry;
        return nx * nx + ny * ny > 1.f;
    }
    case Tool::Arrow: {
        // 原项目 path->FillContainsPoint：整支箭头（六边形）内部都可拖。
        const float sx = float(x0), sy = float(y0), ex = float(x1), ey = float(y1);
        const float ddx = ex - sx, ddy = ey - sy;
        const float length = std::sqrt(ddx * ddx + ddy * ddy);
        if (length < 1.f) return false;
        const float ux = ddx / length, uy = ddy / length;
        const float vx = -uy, vy = ux;
        const float arrowSize = 4.f * float(std::max(1, width));
        const float v1 = arrowSize * 0.25f, v2 = arrowSize * (2.f / 3.f);
        const float px[6] = {
            sx, ex - arrowSize * ux - v1 * vx, ex - (arrowSize + v1) * ux - v2 * vx,
            ex, ex - (arrowSize + v1) * ux + v2 * vx, ex - arrowSize * ux + v1 * vx,
        };
        const float py[6] = {
            sy, ey - arrowSize * uy - v1 * vy, ey - (arrowSize + v1) * uy - v2 * vy,
            ey, ey - (arrowSize + v1) * uy + v2 * vy, ey - arrowSize * uy + v1 * vy,
        };
        return PointInPoly(px, py, 6, fx, fy);
    }
    case Tool::Number: {
        // 圆 + 嘴整块命中（目标项目是整块闭合 path，内部任意点可拖）。
        const float r = float(std::max(8, width));
        const float dx = fx - float(x0), dy = fy - float(y0);
        if (dx * dx + dy * dy <= r * r) return true;
        float px[3], py[3];
        NumberBeak(*this, r, px, py);
        return PointInPoly(px, py, 3, fx, fy);
    }
    case Tool::Text:
        return HitTest(x, y, 2);
    case Tool::Line: {
        const float outer = std::max(1.f, float(width)) * 0.5f + dp;
        const float inner = outer - 3.f * dp;
        // 自由路径（pts）按折线带命中；没有路径时退回起终点线段。
        float d = 1e30f;
        if (pts.size() >= 2) {
            for (size_t i = 0; i + 1 < pts.size(); ++i) {
                d = std::min(d, PointToSegment(fx, fy,
                    pts[i].x, pts[i].y, pts[i + 1].x, pts[i + 1].y));
            }
        } else {
            d = PointToSegment(fx, fy, float(x0), float(y0), float(x1), float(y1));
        }
        return d <= outer && (inner <= 0.f || d >= inner);
    }
    case Tool::Curve: {
        if (pts.size() < 2) return false;
        const float outer = std::max(1.f, float(width)) * 0.5f + dp;
        const float inner = outer - 3.f * dp;
        float minDist = 1e30f;
        for (size_t i = 0; i + 1 < pts.size(); ++i) {
            minDist = std::min(minDist, PointToSegment(fx, fy,
                pts[i].x, pts[i].y, pts[i + 1].x, pts[i + 1].y));
        }
        return minDist <= outer && (inner <= 0.f || minDist >= inner);
    }
    case Tool::Mosaic:
    case Tool::Eraser:
        if (filled) {
            // 矩形模式：整块填充、没有可见边框，命中带固定 2 逻辑像素
            const float l = float(std::min(x0, x1)), t = float(std::min(y0, y1));
            const float r = float(std::max(x0, x1)), b = float(std::max(y0, y1));
            return InRectBand(fx, fy, l, t, r, b, 2.f * dp);
        }
        if (pts.size() >= 2) {
            // 涂抹笔画：路径边带命中（width = 笔刷直径）。粗笔画内部让出来，
            // 否则没法在已有笔画上面再画一笔（原项目 ShapeMosaic::hitTest 注释）。
            const float outer = std::max(1.f, float(width)) * 0.5f + dp;
            const float inner = outer - 3.f * dp;
            float minDist = 1e30f;
            for (size_t i = 0; i + 1 < pts.size(); ++i) {
                minDist = std::min(minDist, PointToSegment(fx, fy,
                    pts[i].x, pts[i].y, pts[i + 1].x, pts[i + 1].y));
            }
            return minDist <= outer && (inner <= 0.f || minDist >= inner);
        }
        return false;
    default:
        return false;
    }
}

void Shape::Move(int dx, int dy) {
    x0 += dx; y0 += dy; x1 += dx; y1 += dy;
    for (auto& pt : pts) { pt.x += dx; pt.y += dy; }
}

void Shape::ResizeFromBounds(const dui::Rect& from, const dui::Rect& to) {
    if (from.w <= 0.f || from.h <= 0.f || to.w <= 0.f || to.h <= 0.f) return;
    const float sx = to.w / from.w, sy = to.h / from.h;
    const auto mapX = [&](int v) {
        return static_cast<int>(std::lround(to.x + (v - from.x) * sx));
    };
    const auto mapY = [&](int v) {
        return static_cast<int>(std::lround(to.y + (v - from.y) * sy));
    };
    switch (tool) {
    case Tool::Number:
        x0 = mapX(x0); y0 = mapY(y0);
        width = std::max(8, static_cast<int>(std::lround(width * std::min(sx, sy))));
        break;
    case Tool::Text:
        x0 = mapX(x0); y0 = mapY(y0);
        width = std::max(10, static_cast<int>(std::lround(width * std::min(sx, sy))));
        break;
    default:
        x0 = mapX(x0); y0 = mapY(y0); x1 = mapX(x1); y1 = mapY(y1);
        for (auto& pt : pts) {
            pt.x = static_cast<float>(mapX(static_cast<int>(pt.x)));
            pt.y = static_cast<float>(mapY(static_cast<int>(pt.y)));
        }
        break;
    }
}

std::vector<dui::Vec2> ShapeDraggersDip(const Shape& sh, const ShapeView& view) {
    std::vector<dui::Vec2> out;
    const auto pt = [&](float px, float py) {
        out.push_back(view.ToDip(dui::Vec2{ px, py }));
    };
    switch (sh.tool) {
    case Tool::Rect:
    case Tool::Ellipse: {
        // 包围盒 8 夹点（四角 + 四边中点，目标项目 ShapeRect/ShapeEllipse 同款）。
        const auto b = sh.Bounds();
        for (const auto& p : HandlePoints(view.ToDip(b))) out.push_back(p);
        break;
    }
    case Tool::Arrow:
        pt(float(sh.x0), float(sh.y0));   // 起点
        pt(float(sh.x1), float(sh.y1));   // 终点
        break;
    case Tool::Line:
        // 线条：自由路径 → 夹点是路径首/尾；Shift 直线时同样就是起终点。
        if (sh.pts.size() >= 2) {
            pt(sh.pts.front().x, sh.pts.front().y);
            pt(sh.pts.back().x, sh.pts.back().y);
        } else {
            pt(float(sh.x0), float(sh.y0));
            pt(float(sh.x1), float(sh.y1));
        }
        break;
    case Tool::Mosaic:
    case Tool::Eraser:
        if (sh.filled) {
            // 矩形模式：包围盒 8 夹点（与矩形同款）；涂抹模式：起点/终点两角。
            const auto b = sh.Bounds();
            for (const auto& p : HandlePoints(view.ToDip(b))) out.push_back(p);
        } else if (sh.pts.size() >= 2) {  // 涂抹模式：笔画首/尾
            pt(sh.pts.front().x, sh.pts.front().y);
            pt(sh.pts.back().x, sh.pts.back().y);
        }
        break;
    case Tool::Number: {
        // 圆心 / 嘴尖 / 对面中点（目标项目 ShapeNumber 三个 dragger 同款）
        const float r = float(std::max(8, sh.width));
        constexpr float kPi = 3.14159265358979323846f;
        const float rad = sh.angleDeg * kPi / 180.f;
        pt(float(sh.x0), float(sh.y0));
        const float tr = r + r / 3.f;
        pt(float(sh.x0) + tr * std::cos(rad), float(sh.y0) + tr * std::sin(rad));
        pt(float(sh.x0) - r * std::cos(rad), float(sh.y0) - r * std::sin(rad));
        break;
    }
    case Tool::Text:
    case Tool::Curve:
    default:
        break;                            // 无夹点（目标项目文本/画笔同款）
    }
    return out;
}

void AppendExtendTrail(std::vector<dui::Vec2>& trail, dui::Vec2 p, dui::Vec2 anchor) {
    // 鼠标事件比像素密：与上一个点（首点则与锚点）距离不足 1 图像像素的抖动
    // 丢掉，否则路径会堆满重合点（SDF 描边每点都要算一遍距离）。
    const dui::Vec2& ref = trail.empty() ? anchor : trail.back();
    const float dx = p.x - ref.x, dy = p.y - ref.y;
    if (dx * dx + dy * dy < 1.f) return;
    trail.push_back(p);
}

void ExtendFreePath(Shape& sh, const Shape& backup, std::vector<dui::Vec2>& trail,
                    bool first, float px, float py, bool shift) {
    if (backup.pts.size() >= 2) {
        if (shift) {
            trail.clear();     // 切到直线：丢掉已累积的自由延伸
            if (first) sh.pts.front() = { px, py };
            else       sh.pts.back()  = { px, py };
        } else {
            // 锚点取拖拽开始时的原端点（backup），避免把延伸轨迹本身当锚点
            const dui::Vec2 anchor = first ? backup.pts.front() : backup.pts.back();
            AppendExtendTrail(trail, { px, py }, anchor);
            std::vector<dui::Vec2> pts;
            pts.reserve(backup.pts.size() + trail.size());
            if (first) {
                // 首端延伸：轨迹是按时间顺序记的，倒序插到路径最前
                for (auto it = trail.rbegin(); it != trail.rend(); ++it) pts.push_back(*it);
            }
            for (const auto& q : backup.pts) pts.push_back(q);
            if (!first) {
                for (const auto& q : trail) pts.push_back(q);
            }
            sh.pts = std::move(pts);
        }
        // 端点字段同步镜像（夹点 / 命中 / 包围盒都按起终点读）
        sh.x0 = int(std::lround(sh.pts.front().x));
        sh.y0 = int(std::lround(sh.pts.front().y));
        sh.x1 = int(std::lround(sh.pts.back().x));
        sh.y1 = int(std::lround(sh.pts.back().y));
    } else {
        if (first) { sh.x0 = int(std::lround(px)); sh.y0 = int(std::lround(py)); }
        else       { sh.x1 = int(std::lround(px)); sh.y1 = int(std::lround(py)); }
    }
}

bool DragShapeAnchor(Shape& sh, const Shape& backup, int handle, dui::Vec2 pPx,
                     std::vector<dui::Vec2>& trail, bool shift) {
    const float px = pPx.x, py = pPx.y;
    const bool first = (handle == 0);
    switch (backup.tool) {
    case Tool::Arrow:
        if (first) { sh.x0 = int(std::lround(px)); sh.y0 = int(std::lround(py)); }
        else       { sh.x1 = int(std::lround(px)); sh.y1 = int(std::lround(py)); }
        return true;
    case Tool::Line:
        // 自由路径的端点拖拽：继续画自由路径 / Shift 直线
        ExtendFreePath(sh, backup, trail, first, px, py, shift);
        return true;
    case Tool::Mosaic:
    case Tool::Eraser:
        if (backup.filled) {
            if (first) { sh.x0 = int(std::lround(px)); sh.y0 = int(std::lround(py)); }
            else       { sh.x1 = int(std::lround(px)); sh.y1 = int(std::lround(py)); }
        } else {
            // 涂抹模式：端点拖拽与自由路径线条同一语义 —— 继续画自由路径（Shift 直线）
            ExtendFreePath(sh, backup, trail, first, px, py, shift);
        }
        return true;
    case Tool::Number:
        if (first) {   // 圆心 = 整体移动
            sh.x0 = int(std::lround(px));
            sh.y0 = int(std::lround(py));
        } else if (handle == 1) {   // 嘴尖 = 转向
            constexpr float kPi = 3.14159265358979323846f;
            sh.angleDeg = std::atan2(py - float(backup.y0),
                                     px - float(backup.x0)) * 180.f / kPi;
        } else {                    // 对面中点 = 改半径（8..86 = 滑块值域）
            const float d = std::hypot(px - float(backup.x0), py - float(backup.y0));
            sh.width = int(std::clamp(std::lround(d), 8L, 86L));
        }
        return true;
    default:
        return false;
    }
}

dui::Rect Shape::Bounds() const {
    if (tool == Tool::Number) {
        const float r = float(std::max(8, width));
        // 包围盒要含嘴尖（嘴伸出圆外，包围盒不对称）
        float px[3], py[3];
        NumberBeak(*this, r, px, py);
        float minX = float(x0) - r, minY = float(y0) - r;
        float maxX = float(x0) + r, maxY = float(y0) + r;
        for (int i = 0; i < 3; ++i) {
            minX = std::min(minX, px[i]);
            maxX = std::max(maxX, px[i]);
            minY = std::min(minY, py[i]);
            maxY = std::max(maxY, py[i]);
        }
        return { minX, minY, maxX - minX, maxY - minY };
    }
    if (tool == Tool::Text) {
        const float fs = float(std::max(10, width));
        // 多行（显式 \n 分行，提交态渲染同口径）：逐行估宽取最大，高 = 行数 × 行距。
        // 中文按一个全角、ASCII 按半角估宽；仅用于命中与把手显示。
        float maxUnits = 0.f, units = 0.f;
        int lines = 1;
        for (wchar_t c : text) {
            if (c == L'\n') {
                maxUnits = std::max(maxUnits, units);
                units = 0.f;
                ++lines;
            } else {
                units += (c < 0x80) ? 0.6f : 1.f;
            }
        }
        maxUnits = std::max(maxUnits, units);
        return { float(x0), float(y0), std::max(fs, maxUnits * fs),
                 std::max(fs, float(lines) * fs * 1.3f) };
    }
    int minX = x0, minY = y0, maxX = x1, maxY = y1;
    for (const auto& pt : pts) {
        minX = std::min(minX, static_cast<int>(pt.x));
        minY = std::min(minY, static_cast<int>(pt.y));
        maxX = std::max(maxX, static_cast<int>(pt.x));
        maxY = std::max(maxY, static_cast<int>(pt.y));
    }
    // 涂抹笔画：笔画本身有宽度（笔刷半径），命中区要把它算进去
    const float pad = IsStrokeShape(*this) ? std::max(1, width) * 0.5f : 0.f;
    return dui::Rect{float(std::min(minX, maxX)) - pad, float(std::min(minY, maxY)) - pad,
                     float(std::abs(maxX - minX)) + pad * 2.f,
                     float(std::abs(maxY - minY)) + pad * 2.f};
}

}  // namespace sc
