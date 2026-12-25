// ShapeEditor — 形状编辑的公共逻辑（截图窗口与钉图窗口共用）。
//
// 两个窗口的形状编辑流程（命中测试 / 草稿三段 / 拖拽三段 / 文本编辑 / 马赛克下垫 /
// 导出）原本各存一份逐字相同的副本。这里抽成自由函数组：窗口只提供**坐标换算**
// （一个 sc::ShapeView）与各自的界面元素（画布 / 形状层 / 工具栏），不再重复实现。
//
//   · 截图窗口：形状坐标原点 = 形状坐标系原点（拖选区期间带累计偏移），比例 = 1/scale；
//   · 钉图窗口：形状坐标原点 = 底图显示矩形左上角，比例 = 显示尺寸 / 图像尺寸。
//
// 编辑过程的状态（拖拽 / 文本编辑 / 马赛克下垫缓存）收进下面几个 struct，窗口各持
// 一份 —— 窗口仍负责自己的刷新（RefreshShapes / UpdateShapeOverlay）与事件门禁
// （如"选区阶段不响应"），本层不碰 DUI 元素树，只做形状数据与编辑器控件的增删。
#pragma once
#include "pch.h"
#include "EditorDoc.h"
#include "ShapeLayer.h"
#include "Toolbar.h"

namespace sc {

// ---------------------------------------------------------------------------
// 命中测试（posDip = 客户区 DIP；坐标换算走 view）
// ---------------------------------------------------------------------------

// 包围盒命中（自上而下，返回形状索引，-1 = 未命中）。tol = 4 图像像素。
int HitShapeAt(const std::vector<Shape>& shapes, const ShapeView& view, dui::Vec2 posDip);

// 路径带命中：鼠标压在元素的边框 / 笔画路径上才算（区别于包围盒命中）。
int HitShapePathAt(const std::vector<Shape>& shapes, const ShapeView& view,
                   dui::Vec2 posDip, float scale);

// 悬停命中 = 路径带 ∪ 夹点盒（6 DIP 方块，与 Overlay 画的同位同尺寸）：
// 椭圆的角部夹点在路径带之外，只判路径带的话一靠近夹点悬停就丢。
int HitShapeHoverAt(const std::vector<Shape>& shapes, const ShapeView& view,
                    dui::Vec2 posDip, float scale);

// 已提交文本命中（原项目 ShapeText::mouseMove 的分区语义）：onBorder = 压在包围盒
// 边缘带（拖动移动）而非框内（再编辑）。
int HitTextShapeAt(const std::vector<Shape>& shapes, const ShapeView& view,
                   dui::Vec2 posDip, float scale, bool& onBorder);

// ---------------------------------------------------------------------------
// 工具样式
// ---------------------------------------------------------------------------

// 按子工具栏的当前样式（颜色 / 线宽 / 开关）填一个形状。st == nullptr（无子工具栏）
// 时什么都不做，形状保持默认值。
void ApplyToolStyle(Shape& shape, const ToolStyle* st, float scale);

// 当前工具是不是"涂抹笔画"（马赛克 / 橡皮擦，且工具栏开关未开矩形模式）：
// 开关开着 = 矩形，关着 = 涂抹（默认）。st == nullptr（无子工具栏）时按涂抹算。
bool StrokeModeFor(Tool tool, const ToolStyle* st);

// ---------------------------------------------------------------------------
// 草稿（正在拖拽的那一笔）三段
// ---------------------------------------------------------------------------

// 按下：建草稿、落起点（线条 / 涂抹先落路径首点；Shift 涂抹补第二个点 = 直线模式）。
// st == nullptr（无子工具栏）时不套样式。
void BeginDraft(Shape& draft, Tool tool, const ToolStyle* st, float scale,
                int& numberCounter, dui::Vec2 pPx, bool stroke, bool shift);

// 移动：末点跟到鼠标。Shift 对矩形 / 椭圆 / 矩形模式马赛克橡皮 = 正方形、箭头 =
// 水平/垂直、线条 = 拉成一条直线、涂抹 = 拖动末点（松开恢复自由涂抹）。
void UpdateDraft(Shape& draft, dui::Vec2 pPx, bool shift, bool stroke);

// 抬起：这一笔算不算数（序号只要落了就算；涂抹 / 线条按路径点数；其余按位移）。
bool DraftIsValid(const Shape& draft);

// ---------------------------------------------------------------------------
// 形状拖拽（移动 / 锚点夹点 / 包围盒缩放）
// ---------------------------------------------------------------------------

// 拖拽过程的状态：两个窗口原本各有一组逐字相同的成员，收在这里。
struct ShapeDragState {
    int selected = -1;        // 拖拽 / 选中的形状索引
    int hover = -1;           // 工具激活时悬停命中的已绘元素
    bool moving = false;
    bool resizing = false;
    int handle = -1;          // 夹点下标（ShapeDraggersDip 的下标）
    bool changed = false;     // 本次拖拽是否真的动过（决定要不要记一步撤销）
    dui::Vec2 downLocal{};    // 按下时的客户区 DIP
    dui::Rect downBounds{};   // 按下时的形状包围盒（图像像素）
    Shape backup;             // 按下时的形状快照（每帧从它重算，避免累积误差）
    ULONGLONG lastDownTick = 0;   // 连击判定（双击文本 / 序号进入再编辑）
    int lastDownIdx = -1;
    // 自由路径端点拖拽时累积的鼠标轨迹（图像像素）：默认把轨迹接在路径的一端继续
    // 长；按住 Shift 则端点直接跟到鼠标（那一段是直线），此时轨迹丢弃。
    std::vector<dui::Vec2> extendTrail;
};

// 清掉选中 / 悬停 / 拖拽状态（窗口随后刷新把手层）。
void ResetShapeDrag(ShapeDragState& st);

// 删掉 idx 这条形状，并把指向它的索引一起收掉（两个窗口的删除路径共用）。
// selected / hover / lastDownIdx 只要等于 idx 就置 -1，大于 idx 的减 1 —— 列表长度
// 变了，不收掉就会留下过期索引，之后按把手 / 续拖就是越界读。窗口随后刷新形状层
// 与把手层。
// 返回 false = 索引越界，什么都没删。
bool RemoveShapeAt(ShapeDragState& st, EditorDoc& doc, int idx);

// 按下：开始整体移动 idx 这条形状。idx 越界（形状列表刚被删过）时不进入拖拽。
void BeginShapeMove(ShapeDragState& st, int idx, const std::vector<Shape>& shapes,
                    dui::Vec2 downDip);

// 按下：开始拖 idx 这条形状的第 handle 个夹点（新一轮端点拖拽，延伸轨迹从头记）。
// idx 越界时不进入拖拽。
void BeginShapeResize(ShapeDragState& st, int idx, int handle,
                      const std::vector<Shape>& shapes, dui::Vec2 downDip);

// 移动：整体平移到鼠标位置（从快照重算，位移按形状图像像素取整）。
// st.selected 越界（拖拽中途形状被删）时直接返回。
void DragShapeMove(ShapeDragState& st, std::vector<Shape>& shapes, const ShapeView& view,
                   dui::Vec2 posDip);

// 移动：夹点跟到鼠标。包围盒夹点 = 等比拉伸；其余（箭头起终点 / 自由路径端点 /
// 序号圆心嘴尖）= 直接改锚点（sc::DragShapeAnchor，Shift 拉直自由路径）。
// st.selected 越界时直接返回。
void DragShapeResize(ShapeDragState& st, std::vector<Shape>& shapes, const ShapeView& view,
                     dui::Vec2 posDip, bool shift);

// 抬起：动过就记一步撤销，收尾拖拽状态（窗口随后刷新形状层与把手层）。
void EndShapeDrag(ShapeDragState& st, EditorDoc& doc);

// ---------------------------------------------------------------------------
// 文本 / 序号编辑（按需创建编辑器、用完销毁）
// ---------------------------------------------------------------------------

struct TextEditState {
    dui::Element* editor = nullptr;
    std::function<dui::String()> reader;   // 编辑器读文字闭包（提交前摘除防悬空）
    ULONGLONG commitTick = 0;              // 上次提交时刻：结束编辑的那次点击只收尾
    dui::Vec2 posImg{};                    // 文字落点（形状图像像素）
    bool editing = false;
    int editingShape = -1;                 // >=0 表示再编辑，而非新建
};

// 已有编辑器开着就先落账（正常流程到不了这），然后按 existingShape 建编辑器并落焦：
//   文本 = 多行 TextArea（回车换行，失焦 / Esc 提交）；序号 = 单行 TextBox（回车提交）。
// focusTarget = 提交 / Esc 时把焦点还给谁（截图窗口的画布、钉窗的图像）。
// style == nullptr（无子工具栏）时新建文本用默认颜色 / 字号。
// commit = 提交回调（编辑器失焦 / 回车 / Esc 时调），窗口把它接到自己的 CommitTextInput。
// edgeDown = 编辑中压在编辑框边缘带时的回调（Tunnel 相位抢在 TextBox 光标定位之前）：
//   返回 true = 已消费（提交并转入拖动移动），窗口把 sc::TextEditorEdgeDown 接给它。
// layer != nullptr 时再编辑期间画布上先"擦掉"该文本，由编辑器呈现（序号编辑框叠在圆上，
// 圆留着）。
void StartTextEdit(TextEditState& st, dui::Panel* root, dui::Element* focusTarget,
                   EditorDoc& doc, const ShapeView& view, float scale,
                   const ToolStyle* style, ShapeLayer* layer,
                   dui::Vec2 posImg, int existingShape, dui::Vec2 clickDip,
                   const std::function<void()>& commit,
                   const std::function<bool(dui::PointerEvent&)>& edgeDown);

// 提交：读回文字 → 生成 / 更新形状 → 失焦 + 销毁编辑器。返回 false = 本来就没有编辑器
// （重入闸：SetFocus 触发的 blur 会再次进来，此时直接短路）。after = 窗口的收尾刷新。
bool CommitTextEdit(TextEditState& st, dui::Panel* root, dui::Element* focusTarget,
                    EditorDoc& doc, const ToolStyle* style, float scale,
                    ShapeLayer* layer, const std::function<void()>& after);

// 编辑中压在多行编辑框边缘带（Tunnel 相位，抢在 TextBox 光标定位之前）：提交当前编辑
// 并转入拖动移动（原项目 ShapeText::mouseDown hoverDraggerIndex==8）。框内 / 框外按下
// 不进本逻辑（返回 false），照常走文本编辑 / 失焦。
// 命中时返回 true，drag 已填好移动状态，窗口随后刷新把手层。
bool TextEditorEdgeDown(TextEditState& st, dui::PointerEvent& e, EditorDoc& doc,
                        const std::function<void()>& commit, ShapeDragState& drag);

// ---------------------------------------------------------------------------
// 马赛克下垫采样纹理
// ---------------------------------------------------------------------------

// 下垫图缓存键：形状列表 / 底图纹理 / 默认采样上下文 / 草稿是否为马赛克，任一变化
// 都要重建（重建要离屏合成整张底图，不能每帧做）。
struct MosaicUnderlayCache {
    uint64_t key = 0;
    bool valid = false;
};

// 按缓存键判断是否需要重建；需要时离屏渲染"底图 + 该马赛克之前的形状"作采样纹理，
// 下发给形状层。ready = 底图纹理 / 采样纹理是否都已就绪（未就绪时清空下垫图）。
//   defTexId/defW/defH/defOrigin = 默认采样纹理（截图窗口 = 整屏截图 + 选区在整屏
//   里的位置；钉窗 = 选区图 + (0,0)）。
void RebuildMosaicUnderlays(MosaicUnderlayCache& cache, dui::Window& win, ShapeLayer* layer,
                            bool ready, uint32_t defTexId, int defW, int defH,
                            dui::Vec2 defOrigin, const std::vector<Shape>& shapes);

// ---------------------------------------------------------------------------
// 取色 / 鼠标坐标 / 导出
// ---------------------------------------------------------------------------

// 按 hex / rgb / cmyk 之一格式化颜色写剪贴板，并设好对应退出码。
void CopyColorText(int r, int g, int b, bool hex, bool rgb, bool cmyk);

// 当前鼠标位置（屏幕物理像素）写剪贴板，并设好退出码。
void CopyMousePosText();

// 保存对话框提供者：窗口传自己的 Window::SaveFile（带对话框深度计数：弹窗期间宿主
// 失活不清编辑控件焦点）；nullptr = 无窗口路径（无头截取），内部建临时宿主窗口顶一下。
using SaveDialogFn =
    std::function<dui::DialogResult<dui::String>(const dui::SaveFileOptions&)>;

// 保存图像：--path 优先直接写入（目录自动取名、文件覆盖写）；未指定则弹保存对话框
// （预填时间戳文件名）。返回是否真的写出了文件。
bool SaveRasterFile(const Raster& img, const SaveDialogFn& dialog);

// 离屏合成导出图（底图 + 全部形状）后保存；成功返回 true（调用方设退出码并关窗）。
bool ComposeAndSave(dui::Window& win, EditorDoc& doc, uint32_t baseTexId,
                    uint32_t srcTexId, int srcW, int srcH, dui::Vec2 srcOrigin,
                    const SaveDialogFn& dialog);

// 离屏合成导出图后复制到剪贴板；成功返回 true（调用方设退出码并关窗）。
bool ComposeAndCopy(dui::Window& win, EditorDoc& doc, uint32_t baseTexId,
                    uint32_t srcTexId, int srcW, int srcH, dui::Vec2 srcOrigin);

}  // namespace sc
