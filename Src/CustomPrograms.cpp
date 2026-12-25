// ============================================================================
//  ScreenCapture/Src/CustomPrograms.cpp — 截图工具自己的绘制程序
//
//  三套 HLSL + 顶点发射回调都在这里，DUI 不再夹带截图业务 shader。
//  注册时只交描述结构（顶点属性 / stride / HLSL / emit），D3D11 对象由
//  DUI 按 ProgramId 懒编译、每 Device 缓存一份；业务不接触 d3d11.h。
//
//  Image / Poly 仍由 DUI 内建指令发出（UI 层的 dui::Image 等元素
//  无法从业务侧改写），所以注册后再把它们映射到这两个 op。
//  Mosaic 是纯业务概念，DUI 不再提供：顶点格式 MosaicVertex 自持，
//  指令由 ShapeRenderer 直接 AddProgram(sc::MosaicProgram()) 发出。
// ============================================================================

#include "pch.h"
#include "CustomPrograms.h"

#include <cstring>

namespace sc {
namespace {

using dui::String;
using dui::Vec2;
using namespace dui::graphics;

// ---------------------------------------------------------------------------
// HLSL：UnitClip 公共头由 DUI 按 desc.injectUnitClip 自动前置
// ---------------------------------------------------------------------------

constexpr char kVSImage[] = R"(
struct VSInI {
    float2 pos   : POSITION;
    float2 uv    : TEXCOORD0;
    float2 local : TEXCOORD1;
    float4 cap   : TEXCOORD2;
    float  mr    : TEXCOORD3;
    float4 color : COLOR;
};
struct VSOutI {
    float4 svpos : SV_Position;
    float2 uv    : TEXCOORD0;
    float2 local : TEXCOORD1;
    float4 cap   : TEXCOORD2;
    float  mr    : TEXCOORD3;
    float4 color : COLOR;
};
cbuffer PerFrame : register(b0) {
    float2 g_rtSize;
}
VSOutI VSMain(VSInI i) {
    VSOutI o;
    o.svpos = float4(i.pos.x / g_rtSize.x * 2.0 - 1.0,
                     1.0 - i.pos.y / g_rtSize.y * 2.0, 0.0, 1.0);
    o.uv = i.uv;
    o.local = i.local;
    o.cap = i.cap;
    o.mr = i.mr;
    o.color = i.color;
    return o;
}
)";

constexpr char kPSImage[] = R"(
Texture2D g_tex : register(t0);
SamplerState g_sampler : register(s0);
struct PSInI {
    float4 svpos : SV_Position;
    float2 uv    : TEXCOORD0;
    float2 local : TEXCOORD1;
    float4 cap   : TEXCOORD2;
    float  mr    : TEXCOORD3;
    float4 color : COLOR;
};
float sdSegMask(float2 p, float2 a, float2 b) {
    float2 pa = p - a, ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    return length(pa - ba * h);
}
float4 PSMain(PSInI i) : SV_Target {
    float4 t = g_tex.Sample(g_sampler, i.uv);
    float cov = 1.0;
    if (i.mr > 0.0) {
        cov = 1.0 - smoothstep(-0.5, 0.5, sdSegMask(i.local, i.cap.xy, i.cap.zw) - i.mr);
    }
    float a = t.a * i.color.a * cov * UnitClipCoverage(i.svpos.xy);
    return float4(t.rgb * i.color.rgb * a, a);
}
)";

constexpr char kVSMosaic[] = R"(
struct VSInM {
    float2 pos   : POSITION;
    float2 uv    : TEXCOORD0;
    float2 local : TEXCOORD1;
    float4 srcUv : TEXCOORD2;
    float2 block : TEXCOORD3;
    float4 cap   : TEXCOORD4;
    float  mr    : TEXCOORD5;
    float4 color : COLOR;
};
struct VSOutM {
    float4 svpos : SV_Position;
    float2 uv    : TEXCOORD0;
    float2 local : TEXCOORD1;
    float4 srcUv : TEXCOORD2;
    float2 block : TEXCOORD3;
    float4 cap   : TEXCOORD4;
    float  mr    : TEXCOORD5;
    float4 color : COLOR;
};
cbuffer PerFrame : register(b0) {
    float2 g_rtSize;
}
VSOutM VSMain(VSInM i) {
    VSOutM o;
    o.svpos = float4(i.pos.x / g_rtSize.x * 2.0 - 1.0,
                     1.0 - i.pos.y / g_rtSize.y * 2.0, 0.0, 1.0);
    o.uv = i.uv; o.local = i.local; o.srcUv = i.srcUv; o.block = i.block;
    o.cap = i.cap; o.mr = i.mr; o.color = i.color;
    return o;
}
)";

constexpr char kPSMosaic[] = R"(
Texture2D g_tex : register(t0);
SamplerState g_sampler : register(s0);
struct PSInM {
    float4 svpos : SV_Position;
    float2 uv    : TEXCOORD0;
    float2 local : TEXCOORD1;
    float4 srcUv : TEXCOORD2;
    float2 block : TEXCOORD3;
    float4 cap   : TEXCOORD4;
    float  mr    : TEXCOORD5;
    float4 color : COLOR;
};
float sdSegMask(float2 p, float2 a, float2 b) {
    float2 pa = p - a, ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    return length(pa - ba * h);
}
float4 PSMain(PSInM i) : SV_Target {
    // srcUv = (u0, v0, du, dv)：xy 是源区域起点，zw 是源区域的**宽高**。
    // 顶点里的 uv 是目标矩形内的归一化位置 → 源坐标 = 起点 + 宽高 × 归一化位置。
    // （曾误用 lerp(srcUv.xy, srcUv.zw, uv)，把宽高当对角点，导致采样到纹理的
    //   左上角附近而不是笔画下方的图像，表现为一片横向细纹。）
    float2 suv = i.srcUv.xy + i.srcUv.zw * i.uv;
    float2 buv = suv / i.block;
    float2 bi  = floor(buv);
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    // 16×16 分层采样，样本点落在块内 (k+0.5)/16 处 —— 色块边长固定 16px
    // （sc::kMosaicBlockPx），即块内每 1px 一个样本，配合线性过滤覆盖约 ±0.5px，
    // 能把 1~2px 的文字笔画计入块平均。采样数太少（如 4×4 → 间距 4px）会漏掉
    // 细笔画，白底上所有块都接近纯白，看不到"不同颜色的方块"。
    [loop]
    for (int j = 0; j < 16; ++j) {
        [loop]
        for (int k = 0; k < 16; ++k) {
            float2 f = (float2(k, j) + 0.5) / 16.0;
            sum += g_tex.Sample(g_sampler, (bi + f) * i.block);
        }
    }
    float4 t = sum / 256.0;
    // 不再人为压暗块边界：白底细文字上，暗边会留下类似文字笔画的黑色痕迹。
    // 方格靠 16px 块平均色本身的差异显示。
    float cov = 1.0;
    if (i.mr > 0.0) {
        cov = 1.0 - smoothstep(-0.5, 0.5, sdSegMask(i.local, i.cap.xy, i.cap.zw) - i.mr);
    }
    float a = t.a * i.color.a * cov * UnitClipCoverage(i.svpos.xy);
    return float4(t.rgb * i.color.rgb * a, a);
}
)";

constexpr char kVSPoly[] = R"(
struct VSInP {
    float2 pos   : POSITION;
    float2 local : TEXCOORD0;
    float4 v0    : TEXCOORD1;
    float4 v1    : TEXCOORD2;
    float4 v2    : TEXCOORD3;
    float4 v3    : TEXCOORD4;
    float2 misc  : TEXCOORD5;
    float4 color : COLOR;
};
struct VSOutP {
    float4 svpos : SV_Position;
    float2 local : TEXCOORD0;
    float4 v0    : TEXCOORD1;
    float4 v1    : TEXCOORD2;
    float4 v2    : TEXCOORD3;
    float4 v3    : TEXCOORD4;
    float2 misc  : TEXCOORD5;
    float4 color : COLOR;
};
cbuffer PerFrame : register(b0) {
    float2 g_rtSize;
}
VSOutP VSMain(VSInP i) {
    VSOutP o;
    o.svpos = float4(i.pos.x / g_rtSize.x * 2.0 - 1.0,
                     1.0 - i.pos.y / g_rtSize.y * 2.0, 0.0, 1.0);
    o.local = i.local; o.v0 = i.v0; o.v1 = i.v1; o.v2 = i.v2; o.v3 = i.v3;
    o.misc = i.misc; o.color = i.color;
    return o;
}
)";

constexpr char kPSPoly[] = R"(
struct PSInP {
    float4 svpos : SV_Position;
    float2 local : TEXCOORD0;
    float4 v0    : TEXCOORD1;
    float4 v1    : TEXCOORD2;
    float4 v2    : TEXCOORD3;
    float4 v3    : TEXCOORD4;
    float2 misc  : TEXCOORD5;
    float4 color : COLOR;
};
float sdSegPoly(float2 p, float2 a, float2 b) {
    float2 pa = p - a, ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    return length(pa - ba * h);
}
float4 PSMain(PSInP i) : SV_Target {
    float2 v[8];
    v[0] = i.v0.xy; v[1] = i.v0.zw;
    v[2] = i.v1.xy; v[3] = i.v1.zw;
    v[4] = i.v2.xy; v[5] = i.v2.zw;
    v[6] = i.v3.xy; v[7] = i.v3.zw;
    int n = (int)(i.misc.y + 0.5);
    float d = 1e9;
    [unroll]
    for (int k = 0; k < 8; ++k) {
        if (k >= n) break;
        int j = (k + 1 == n) ? 0 : k + 1;
        d = min(d, sdSegPoly(i.local, v[k], v[j]));
    }
    bool inside = false;
    [unroll]
    for (int k2 = 0; k2 < 8; ++k2) {
        if (k2 >= n) break;
        int j2 = (k2 == 0) ? n - 1 : k2 - 1;
        if (((v[k2].y > i.local.y) != (v[j2].y > i.local.y)) &&
            (i.local.x < (v[j2].x - v[k2].x) * (i.local.y - v[k2].y) / (v[j2].y - v[k2].y) + v[k2].x))
            inside = !inside;
    }
    float sd = inside ? -d : d;
    if (i.misc.x > 0.0) sd = abs(sd) - i.misc.x;
    float cov = 1.0 - smoothstep(-0.5, 0.5, sd);
    float4 c = i.color;
    c.rgb *= c.a;
    float clipCov = UnitClipCoverage(i.svpos.xy);
    return float4(c.rgb * cov * clipCov, c.a * cov * clipCov);
}
)";

constexpr char kVSStroke[] = R"(
struct VSInK {
    float2 pos   : POSITION;
    float2 local : TEXCOORD0;
    float4 bbox  : TEXCOORD1;
    float3 misc  : TEXCOORD2;
    float4 color : COLOR;
};
struct VSOutK {
    float4 svpos : SV_Position;
    float2 local : TEXCOORD0;
    float4 bbox  : TEXCOORD1;
    float3 misc  : TEXCOORD2;
    float4 color : COLOR;
};
cbuffer PerFrame : register(b0) {
    float2 g_rtSize;
}
VSOutK VSMain(VSInK i) {
    VSOutK o;
    o.svpos = float4(i.pos.x / g_rtSize.x * 2.0 - 1.0,
                     1.0 - i.pos.y / g_rtSize.y * 2.0, 0.0, 1.0);
    o.local = i.local; o.bbox = i.bbox; o.misc = i.misc; o.color = i.color;
    return o;
}
)";

// 自由路径描边：路径点编码在 t0（每点 4 字节：R=x 低字节, G=x 高字节,
// B=y 低字节, A=y 高字节，坐标相对包围盒归一化到 16bit）。
// PS 逐段求"到折线的距离"，取最小值 → 覆盖率一次算出 → 只混一次 alpha。
// （逐段画胶囊时每段各混一次 alpha，重叠处叠成实心，半透明就失效了。）
constexpr char kPSStroke[] = R"(
Texture2D g_tex : register(t0);
SamplerState g_sampler : register(s0);
struct PSInK {
    float4 svpos : SV_Position;
    float2 local : TEXCOORD0;
    float4 bbox  : TEXCOORD1;
    float3 misc  : TEXCOORD2;    // 点数 / 半径 / 纹理宽度
    float4 color : COLOR;
};
float2 decodePointK(int idx, float4 bbox, float texW) {
    float2 uv = float2((float(idx) + 0.5) / max(1.0f, texW), 0.5f);
    float4 t = g_tex.SampleLevel(g_sampler, uv, 0.0);   // 0~1 归一化字节
    float x = (t.r * 255.0 + t.g * 255.0 * 256.0) / 65535.0;
    float y = (t.b * 255.0 + t.a * 255.0 * 256.0) / 65535.0;
    return float2(x, y) * bbox.zw;         // 相对包围盒原点（物理像素）
}
float sdSegK(float2 p, float2 a, float2 b) {
    float2 pa = p - a, ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    return length(pa - ba * h);
}
    float4 PSMain(PSInK i) : SV_Target {
    int n = (int)(i.misc.x + 0.5);
    float d = 1e9;
    [loop]
    for (int k = 1; k < n; ++k) {
        d = min(d, sdSegK(i.local, decodePointK(k - 1, i.bbox, i.misc.z),
                                   decodePointK(k, i.bbox, i.misc.z)));
    }
    float cov = (n >= 2) ? 1.0 - smoothstep(-0.5, 0.5, d - i.misc.y) : 0.0;
    float4 c = i.color;
    c.rgb *= c.a;
    float clipCov = UnitClipCoverage(i.svpos.xy);
    return float4(c.rgb * cov * clipCov, c.a * cov * clipCov);
}
)";

// ---------------------------------------------------------------------------
// emit：与 DUI 原内建发射代码逐字段一致（只换成 e.X() 做变换）
// ---------------------------------------------------------------------------

constexpr float kSx[4] = {-1.f, 1.f, 1.f, -1.f};
constexpr float kSy[4] = {-1.f, -1.f, 1.f, 1.f};

// 自由路径描边的顶点（业务自有布局）：位置 + 局部坐标 + 包围盒 + 点数/半径 + 颜色。
struct StrokeVertex {
    float x, y;              // quad 四角（物理像素）
    float lx, ly;            // 相对包围盒原点（物理像素）
    float bx, by, bw, bh;    // 包围盒（物理像素）
    float count, radius, texW;  // 路径点数 / 描边半径 / 纹理宽度
    uint32_t color;          // R8G8B8A8（straight alpha）
};  // 48B

// 马赛克顶点（业务自有布局，原 DUI 内建 MosaicVertex，DUI 已不再提供马赛克概念）：
// 位置 + 目标矩形内归一化位置 + 局部坐标 + 源 uv 矩形 + 块尺寸（uv 单位）
//   + 胶囊遮罩 + 颜色。
// 块网格**全局对齐**：块边界落在源纹理的固定网格上（块尺寸 = ku/kv 个 uv），
// 因此同一笔画的各段（每段一个 quad）之间不会错位出缝。
struct MosaicVertex {
    float    x, y;            // 物理像素
    float    u, v;            // 目标矩形内归一化位置（0..1）
    float    lx, ly;          // 相对中心偏移（物理像素）
    float    s0, s1, s2, s3;  // 源区域 uv 矩形 (u0, v0, u1, v1)
    float    ku, kv;          // 块尺寸（uv 单位）
    float    ax, ay;          // 胶囊线段端点 A（相对中心，物理像素）
    float    bx, by;          // 胶囊线段端点 B
    float    mr;              // 胶囊半径（物理像素）；<= 0 无遮罩
    uint32_t color;           // R8G8B8A8 内存序（straight alpha）
};  // 72B

void EmitImage(const EmitContext& e) {
    const PaintCommand& c = e.cmd;
    const PaintState& st = e.state;
    // 与 DUI 内建图像发射同口径：四边对齐到整数物理像素，避免小数像素落点
    // 被线性重采发糊、边缘向一侧溢出把相邻边框挤窄。
    const float x0 = std::round((c.p[0] + st.originDipX) * e.scale);
    const float y0 = std::round((c.p[1] + st.originDipY) * e.scale);
    const float x1 = std::round((c.p[0] + st.originDipX + c.p[2]) * e.scale);
    const float y1 = std::round((c.p[1] + st.originDipY + c.p[3]) * e.scale);
    const float w = x1 - x0, h = y1 - y0;
    if (w <= 0.f || h <= 0.f) {
        // 退化 quad（零面积，不产生片元）：不能直接 return，否则 VB 里这段
        // 4 个顶点仍是未初始化内存，可能被画成乱码。
        ImageVertex* v = reinterpret_cast<ImageVertex*>(e.out);
        for (int i = 0; i < 4; ++i) v[i] = ImageVertex{};
        return;
    }
    const float hw = w * 0.5f, hh = h * 0.5f;
    const float u0 = c.p[4], v0 = c.p[5], du = c.p[6], dv = c.p[7];
    const float cxPx = (x0 + x1) * 0.5f, cyPx = (y0 + y1) * 0.5f;
    const float cax = (c.p[8] + st.originDipX) * e.scale - cxPx;
    const float cay = (c.p[9] + st.originDipY) * e.scale - cyPx;
    const float cbx = (c.p[10] + st.originDipX) * e.scale - cxPx;
    const float cby = (c.p[11] + st.originDipY) * e.scale - cyPx;
    const float mr = c.p[12] * e.scale;
    ImageVertex* v = reinterpret_cast<ImageVertex*>(e.out);
    for (int i = 0; i < 4; ++i) {
        const Vec2 q = e.X(x0 + (kSx[i] < 0.f ? 0.f : w), y0 + (kSy[i] < 0.f ? 0.f : h));
        v[i] = ImageVertex{q.x, q.y,
                           kSx[i] < 0.f ? u0 : u0 + du,
                           kSy[i] < 0.f ? v0 : v0 + dv,
                           kSx[i] * hw, kSy[i] * hh,
                           cax, cay, cbx, cby, mr, c.color};
    }
}

void EmitMosaic(const EmitContext& e) {
    const PaintCommand& c = e.cmd;
    const PaintState& st = e.state;
    const float x = (c.p[0] + st.originDipX) * e.scale;
    const float y = (c.p[1] + st.originDipY) * e.scale;
    const float w = c.p[2] * e.scale, h = c.p[3] * e.scale;
    const float hw = w * 0.5f, hh = h * 0.5f;
    const float cxDip = c.p[0] + c.p[2] * 0.5f;
    const float cyDip = c.p[1] + c.p[3] * 0.5f;
    const float cax = (c.p[10] - cxDip) * e.scale, cay = (c.p[11] - cyDip) * e.scale;
    const float cbx = (c.p[12] - cxDip) * e.scale, cby = (c.p[13] - cyDip) * e.scale;
    const float mr = c.p[14] * e.scale;
    MosaicVertex* v = reinterpret_cast<MosaicVertex*>(e.out);
    for (int i = 0; i < 4; ++i) {
        const Vec2 q = e.X(x + (kSx[i] < 0.f ? 0.f : w), y + (kSy[i] < 0.f ? 0.f : h));
        v[i] = MosaicVertex{q.x, q.y,
                            kSx[i] < 0.f ? 0.f : 1.f,
                            kSy[i] < 0.f ? 0.f : 1.f,
                            kSx[i] * hw, kSy[i] * hh,
                            c.p[4], c.p[5], c.p[6], c.p[7],
                            c.p[8], c.p[9],
                            cax, cay, cbx, cby, mr, c.color};
    }
}

void EmitPoly(const EmitContext& e) {
    const PaintCommand& c = e.cmd;
    const int n = static_cast<int>(c.p[0] + 0.5f);
    const uint32_t base = c.resource;
    const std::vector<Vec2>* pool = e.polyVerts;
    if (pool == nullptr || n < 3 || n > kMaxPolyVerts ||
        base + static_cast<uint32_t>(n) > pool->size()) {
        std::memset(e.out, 0, e.stride * 4u);
        return;
    }
    const float cx = c.p[6], cy = c.p[7];
    const float qhw = (c.p[4] - c.p[2]) * 0.5f + 1.f;
    const float qhh = (c.p[5] - c.p[3]) * 0.5f + 1.f;
    float vv[16] = {};
    for (int k = 0; k < n; ++k) {
        vv[k * 2]     = (*pool)[base + k].x - cx;
        vv[k * 2 + 1] = (*pool)[base + k].y - cy;
    }
    PolyVertex* v = reinterpret_cast<PolyVertex*>(e.out);
    for (int i = 0; i < 4; ++i) {
        const Vec2 q = e.X(cx + kSx[i] * qhw, cy + kSy[i] * qhh);
        PolyVertex pv{};
        pv.x = q.x; pv.y = q.y;
        pv.lx = kSx[i] * qhw; pv.ly = kSy[i] * qhh;
        pv.v0x = vv[0];  pv.v0y = vv[1];  pv.v0z = vv[2];  pv.v0w = vv[3];
        pv.v1x = vv[4];  pv.v1y = vv[5];  pv.v1z = vv[6];  pv.v1w = vv[7];
        pv.v2x = vv[8];  pv.v2y = vv[9];  pv.v2z = vv[10]; pv.v2w = vv[11];
        pv.v3x = vv[12]; pv.v3y = vv[13]; pv.v3z = vv[14]; pv.v3w = vv[15];
        pv.halfStroke = c.p[1];
        pv.count = static_cast<float>(n);
        pv.color = c.color;
        v[i] = pv;
    }
}

// 自由路径描边：命令参数 = p[0..3] DIP 矩形（剔除用）、p[4..7] 物理像素包围盒、
// p[8] 点数、p[9] 半径。路径点本身在 t0（cmd.resource）那张 N×1 纹理里。
void EmitStroke(const EmitContext& e) {
    const PaintCommand& c = e.cmd;
    const float bx = c.p[4], by = c.p[5], bw = c.p[6], bh = c.p[7];
    const float count = c.p[8], radius = c.p[9];
    const float pad = radius + 1.f;               // 容下 SDF 的 1 像素 AA 过渡带
    const float x0 = bx - pad, y0 = by - pad;
    const float x1 = bx + bw + pad, y1 = by + bh + pad;
    const float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    const float hw = (x1 - x0) * 0.5f, hh = (y1 - y0) * 0.5f;
    StrokeVertex* v = reinterpret_cast<StrokeVertex*>(e.out);
    for (int i = 0; i < 4; ++i) {
        const Vec2 q = e.X(cx + kSx[i] * hw, cy + kSy[i] * hh);
        v[i] = StrokeVertex{ q.x, q.y,
                             (cx - bx) + kSx[i] * hw, (cy - by) + kSy[i] * hh,
                             bx, by, bw, bh,
                             count, radius, c.p[10],
                             c.color };
    }
}

// ---------------------------------------------------------------------------
// 注册
// ---------------------------------------------------------------------------

ProgramId g_image = kInvalidProgram;
ProgramId g_mosaic = kInvalidProgram;
ProgramId g_poly = kInvalidProgram;
ProgramId g_stroke = kInvalidProgram;
bool g_registered = false;

bool RegisterOne(ProgramId& out, const char* name, const char* vs, const char* ps,
                 uint32_t stride, std::vector<VertexAttrib> attribs,
                 EmitQuadFn emit, bool usesTexture, ProgramSampler sampler, String& error) {
    PaintProgramDesc desc{};
    desc.name = name;
    desc.attribs = std::move(attribs);
    desc.stride = stride;
    desc.vs = vs;
    desc.ps = ps;
    desc.injectUnitClip = true;
    desc.blend = ProgramBlend::Premultiplied;
    desc.sampler = sampler;
    desc.usesTexture = usesTexture;
    desc.emit = emit;
    out = RegisterPaintProgram(desc, error);
    return out != kInvalidProgram;
}

}  // namespace

bool RegisterCustomPrograms(String& error) {
    if (g_registered) return true;

    if (!RegisterOne(g_image, "sc.image", kVSImage, kPSImage, sizeof(ImageVertex), {
            {"POSITION", 0, AttribFormat::Float2,     0},
            {"TEXCOORD", 0, AttribFormat::Float2,     8},
            {"TEXCOORD", 1, AttribFormat::Float2,    16},
            {"TEXCOORD", 2, AttribFormat::Float4,    24},
            {"TEXCOORD", 3, AttribFormat::Float,     40},
            {"COLOR",    0, AttribFormat::UByte4Norm, 44},
        }, &EmitImage, true, ProgramSampler::LinearClamp, error)) return false;

    if (!RegisterOne(g_mosaic, "sc.mosaic", kVSMosaic, kPSMosaic, sizeof(MosaicVertex), {
            {"POSITION", 0, AttribFormat::Float2,      0},
            {"TEXCOORD", 0, AttribFormat::Float2,      8},
            {"TEXCOORD", 1, AttribFormat::Float2,     16},
            {"TEXCOORD", 2, AttribFormat::Float4,     24},
            {"TEXCOORD", 3, AttribFormat::Float2,     40},
            {"TEXCOORD", 4, AttribFormat::Float4,     48},
            {"TEXCOORD", 5, AttribFormat::Float,      64},
            {"COLOR",    0, AttribFormat::UByte4Norm, 68},
        }, &EmitMosaic, true, ProgramSampler::LinearClamp, error)) return false;

    if (!RegisterOne(g_poly, "sc.poly", kVSPoly, kPSPoly, sizeof(PolyVertex), {
            {"POSITION", 0, AttribFormat::Float2,      0},
            {"TEXCOORD", 0, AttribFormat::Float2,      8},
            {"TEXCOORD", 1, AttribFormat::Float4,     16},
            {"TEXCOORD", 2, AttribFormat::Float4,     32},
            {"TEXCOORD", 3, AttribFormat::Float4,     48},
            {"TEXCOORD", 4, AttribFormat::Float4,     64},
            {"TEXCOORD", 5, AttribFormat::Float2,     80},
            {"COLOR",    0, AttribFormat::UByte4Norm, 88},
        }, &EmitPoly, false, ProgramSampler::None, error)) return false;

    // 自由路径描边：路径点走 t0 纹理（Load 取原始 texel，不用采样器过滤）。
    if (!RegisterOne(g_stroke, "sc.stroke", kVSStroke, kPSStroke, sizeof(StrokeVertex), {
            {"POSITION", 0, AttribFormat::Float2,     0},
            {"TEXCOORD", 0, AttribFormat::Float2,     8},
            {"TEXCOORD", 1, AttribFormat::Float4,    16},
            {"TEXCOORD", 2, AttribFormat::Float3,    32},
            {"COLOR",    0, AttribFormat::UByte4Norm, 44},
        }, &EmitStroke, true, ProgramSampler::LinearClamp, error)) return false;

    // UI 层的 dui::Image 等仍在发内建 op；映射到业务程序即可逐像素复刻旧行为。
    // 马赛克不走映射：DUI 已不提供 Mosaic op，由 ShapeRenderer 直接 AddProgram。
    if (!MapPaintOpToProgram(PaintOp::Image, g_image, error) ||
        !MapPaintOpToProgram(PaintOp::Poly, g_poly, error)) return false;

    g_registered = true;
    return true;
}

bool EnableCustomPrograms(dui::Window& window, String& error) {
    if (!RegisterCustomPrograms(error)) return false;
    return window.EnablePaintProgram(g_image, true, error) &&
           window.EnablePaintProgram(g_mosaic, true, error) &&
           window.EnablePaintProgram(g_poly, true, error) &&
           window.EnablePaintProgram(g_stroke, true, error);
}

ProgramId MosaicProgram() { return g_mosaic; }
ProgramId StrokeProgram() { return g_stroke; }

}  // namespace sc
