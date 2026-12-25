#include "pch.h"
#include "ShapeEditor.h"
#include "Overlay.h"     // ResizeRectByHandle（包围盒夹点缩放）
#include "Raster.h"

#include <objbase.h>

namespace sc {

// ---------------------------------------------------------------------------
// 命中测试
// ---------------------------------------------------------------------------

int HitShapeAt(const std::vector<Shape>& shapes, const ShapeView& view, dui::Vec2 posDip) {
    if (shapes.empty()) return -1;
    const dui::Vec2 p = view.ToShapePx(posDip);
    const int x = int(p.x), y = int(p.y);
    for (int i = static_cast<int>(shapes.size()) - 1; i >= 0; --i) {
        if (shapes[i].HitTest(x, y, 4)) return i;
    }
    return -1;
}

int HitShapePathAt(const std::vector<Shape>& shapes, const ShapeView& view,
                   dui::Vec2 posDip, float scale) {
    if (shapes.empty()) return -1;
    const dui::Vec2 p = view.ToShapePx(posDip);
    const int x = int(p.x), y = int(p.y);
    for (int i = static_cast<int>(shapes.size()) - 1; i >= 0; --i) {
        if (shapes[i].HitPath(x, y, scale)) return i;
    }
    return -1;
}

int HitShapeHoverAt(const std::vector<Shape>& shapes, const ShapeView& view,
                    dui::Vec2 posDip, float scale) {
    if (shapes.empty()) return -1;
    const dui::Vec2 p = view.ToShapePx(posDip);
    const int x = int(p.x), y = int(p.y);
    for (int i = static_cast<int>(shapes.size()) - 1; i >= 0; --i) {
        if (shapes[i].HitPath(x, y, scale)) return i;
        for (const auto& pt : ShapeDraggersDip(shapes[i], view)) {
            if (std::fabs(posDip.x - pt.x) <= 3.f && std::fabs(posDip.y - pt.y) <= 3.f) return i;
        }
    }
    return -1;
}

// 已提交文本命中（原项目 ShapeText::mouseMove 的分区语义，tol/band 换算成图像
// 像素）：先按包围盒外扩 band 判命中，再判是否压在四边边缘带 —— 原项目
// hoverDraggerIndex 8（框边缘 = 拖动移动）与 1（框内部 = 再编辑）的等价物。
int HitTextShapeAt(const std::vector<Shape>& shapes, const ShapeView& view,
                   dui::Vec2 posDip, float scale, bool& onBorder) {
    onBorder = false;
    if (shapes.empty()) return -1;
    const dui::Vec2 p = view.ToShapePx(posDip);
    const float x = p.x, y = p.y;
    const float band = 5.f * scale;   // 边缘带半宽（图像像素），与选区边框带 tol=5 DIP 同量级
    for (int i = static_cast<int>(shapes.size()) - 1; i >= 0; --i) {
        const Shape& sh = shapes[i];
        if (sh.tool != Tool::Text || sh.text.empty()) continue;
        const dui::Rect b = sh.Bounds();
        if (x < b.x - band || x > b.Right() + band ||
            y < b.y - band || y > b.Bottom() + band) continue;
        onBorder = x <= b.x + band || x >= b.Right() - band ||
                   y <= b.y + band || y >= b.Bottom() - band;
        return i;
    }
    return -1;
}

// ---------------------------------------------------------------------------
// 工具样式
// ---------------------------------------------------------------------------

void ApplyToolStyle(Shape& shape, const ToolStyle* st, float scale) {
    if (st == nullptr) return;
    shape.color = st->color;
    shape.width = ToolValuePx(st->width, scale);
    shape.filled = st->toggle;
}

bool StrokeModeFor(Tool tool, const ToolStyle* st) {
    if (!IsStrokeTool(tool)) return false;
    if (st == nullptr) return true;
    return !st->toggle;
}

// ---------------------------------------------------------------------------
// 草稿三段
// ---------------------------------------------------------------------------

void BeginDraft(Shape& draft, Tool tool, const ToolStyle* st, float scale,
                int& numberCounter, dui::Vec2 pPx, bool stroke, bool shift) {
    draft = Shape{};
    draft.tool = tool;
    ApplyToolStyle(draft, st, scale);
    draft.x0 = draft.x1 = int(pPx.x);
    draft.y0 = draft.y1 = int(pPx.y);
    if (tool == Tool::Number) draft.number = ++numberCounter;
    if (tool == Tool::Line) {
        // 线条：默认自由路径 → 先落起点，沿途追加点；按住 Shift 才是直线。
        draft.pts.push_back(pPx);
    } else if (stroke) {
        // 涂抹笔画：按下先落一个点；按住 Shift 时补第二个点
        // （直线模式：末点跟着鼠标走，见目标项目 ShapeMosaic::mouseDown）。
        draft.pts.push_back(pPx);
        if (shift) draft.pts.push_back(pPx);
    }
}

void UpdateDraft(Shape& draft, dui::Vec2 pPx, bool shift, bool stroke) {
    draft.x1 = int(pPx.x);
    draft.y1 = int(pPx.y);
    if (shift && !stroke) {
        if (draft.tool == Tool::Rect || draft.tool == Tool::Ellipse ||
            draft.tool == Tool::Mosaic || draft.tool == Tool::Eraser) {
            const int side = std::max(std::abs(draft.x1 - draft.x0), std::abs(draft.y1 - draft.y0));
            draft.x1 = draft.x0 + (draft.x1 >= draft.x0 ? side : -side);
            draft.y1 = draft.y0 + (draft.y1 >= draft.y0 ? side : -side);
        } else if (draft.tool == Tool::Arrow) {
            // 箭头 + Shift = 水平/垂直（线条的 Shift 改成"画直线"，不再轴对齐）
            if (std::abs(draft.x1 - draft.x0) >= std::abs(draft.y1 - draft.y0))
                draft.y1 = draft.y0;
            else
                draft.x1 = draft.x0;
        }
    }
    if (draft.tool == Tool::Line) {
        // 线条：默认自由路径（沿途追加点）；按住 Shift = 从起点到当前点的一条直线。
        if (draft.pts.empty()) draft.pts.push_back(pPx);
        if (shift) {
            draft.pts = { draft.pts.front(), pPx };
        } else {
            // 路径点按 1 图像像素去重：鼠标事件比像素密，不去重会让 pts 堆满重合点
            PushTrailPoint(draft.pts, pPx, 1.f);
        }
        // 端点字段镜像（夹点、命中、包围盒都按起终点读）
        draft.x0 = int(std::lround(draft.pts.front().x));
        draft.y0 = int(std::lround(draft.pts.front().y));
        draft.x1 = int(std::lround(draft.pts.back().x));
        draft.y1 = int(std::lround(draft.pts.back().y));
    } else if (stroke) {
        // 涂抹笔画：Shift 按住时不追加点，改为拖动末点 → 一条直线；
        // 松开 Shift 就是自由涂抹（原项目 ShapeMosaic::mouseDrag 同款）。
        if (shift) {
            if (!draft.pts.empty()) draft.pts.back() = pPx;
        } else {
            PushTrailPoint(draft.pts, pPx, 1.f);
        }
    }
}

bool DraftIsValid(const Shape& draft) {
    return draft.tool == Tool::Number ||
           (IsStrokeShape(draft) ? draft.pts.size() >= 2
                                 : (std::abs(draft.x1 - draft.x0) +
                                    std::abs(draft.y1 - draft.y0) > 2)) ||
           // 线条：自由路径（可能首尾重合，如画个圈）→ 按点数判有效
           (draft.tool == Tool::Line && draft.pts.size() >= 2);
}

// ---------------------------------------------------------------------------
// 形状拖拽
// ---------------------------------------------------------------------------

void ResetShapeDrag(ShapeDragState& st) {
    st.selected = -1;
    st.hover = -1;
    st.moving = st.resizing = false;
    st.changed = false;
    st.lastDownIdx = -1;
    st.extendTrail.clear();
}

bool RemoveShapeAt(ShapeDragState& st, EditorDoc& doc, int idx) {
    if (idx < 0 || idx >= static_cast<int>(doc.shapes.size())) return false;
    doc.RemoveShape(static_cast<size_t>(idx));   // 内部 Commit + onChanged（形状层重绘）
    // 列表长度变了：把指向被删形状的索引收掉，后面的索引前移。别留过期索引 ——
    // 之后按把手 / 续拖会拿它直接下标访问 doc.shapes。
    if (st.selected == idx) st.selected = -1;
    else if (st.selected > idx) --st.selected;
    if (st.hover == idx) st.hover = -1;
    else if (st.hover > idx) --st.hover;
    if (st.lastDownIdx == idx) st.lastDownIdx = -1;
    else if (st.lastDownIdx > idx) --st.lastDownIdx;
    // 正在拖的正是这条（正常流程到不了：拖拽期间不响应删除）→ 收摊，别让移动/抬起继续下钻。
    st.moving = st.resizing = false;
    st.changed = false;
    st.extendTrail.clear();
    return true;
}

void BeginShapeMove(ShapeDragState& st, int idx, const std::vector<Shape>& shapes,
                    dui::Vec2 downDip) {
    // 索引越界（形状列表刚被删过 / 悬停态已过期）时不进入拖拽：moving 保持 false，
    // 调用方随后的移动 / 抬起分支都不会碰 shapes[idx]。别让过期索引下钻。
    if (idx < 0 || idx >= static_cast<int>(shapes.size())) return;
    st.selected = idx;
    st.moving = true;
    st.changed = false;
    st.downLocal = downDip;
    st.backup = shapes[idx];
    st.downBounds = st.backup.Bounds();
}

void BeginShapeResize(ShapeDragState& st, int idx, int handle,
                      const std::vector<Shape>& shapes, dui::Vec2 downDip) {
    if (idx < 0 || idx >= static_cast<int>(shapes.size())) return;   // 同 BeginShapeMove
    st.selected = idx;
    st.resizing = true;
    st.handle = handle;
    st.extendTrail.clear();   // 新一轮端点拖拽：延伸轨迹从头记
    st.changed = false;
    st.downLocal = downDip;
    st.backup = shapes[idx];
    st.downBounds = st.backup.Bounds();
}

void DragShapeMove(ShapeDragState& st, std::vector<Shape>& shapes, const ShapeView& view,
                   dui::Vec2 posDip) {
    if (st.selected < 0 || st.selected >= static_cast<int>(shapes.size())) return;
    const dui::Vec2 a = view.ToShapePx(posDip);
    const dui::Vec2 b = view.ToShapePx(st.downLocal);
    const int dx = int(std::lround(a.x - b.x));
    const int dy = int(std::lround(a.y - b.y));
    st.changed = st.changed || dx != 0 || dy != 0;
    shapes[st.selected] = st.backup;
    shapes[st.selected].Move(dx, dy);
}

void DragShapeResize(ShapeDragState& st, std::vector<Shape>& shapes, const ShapeView& view,
                     dui::Vec2 posDip, bool shift) {
    if (st.selected < 0 || st.selected >= static_cast<int>(shapes.size())) return;
    if (!BoxResizeShape(st.backup)) {
        // 端点/圆心拖拽：直接改锚点（图像像素）—— 箭头/直线改起终点、涂抹改笔画
        // 首尾、序号挪圆心/转向/改半径，自由路径端点续画（Shift 拉直）。
        shapes[st.selected] = st.backup;
        DragShapeAnchor(shapes[st.selected], st.backup, st.handle,
                        view.ToShapePx(posDip), st.extendTrail, shift);
        st.changed = true;
        return;
    }
    // 包围盒夹点：在 DIP 空间挪边（最小边长 6 DIP），再换算回形状图像像素。
    const dui::Rect r = ResizeRectByHandle(view.ToDip(st.downBounds), st.handle,
                                           posDip.x - st.downLocal.x,
                                           posDip.y - st.downLocal.y, 6.f);
    st.changed = true;
    shapes[st.selected] = st.backup;
    shapes[st.selected].ResizeFromBounds(st.downBounds, view.ToShapePx(r));
}

void EndShapeDrag(ShapeDragState& st, EditorDoc& doc) {
    st.moving = st.resizing = false;
    if (st.changed) doc.Commit();
    st.changed = false;
    st.extendTrail.clear();
}

// ---------------------------------------------------------------------------
// 文本 / 序号编辑
// ---------------------------------------------------------------------------

void StartTextEdit(TextEditState& st, dui::Panel* root, dui::Element* focusTarget,
                   EditorDoc& doc, const ShapeView& view, float scale,
                   const ToolStyle* style, ShapeLayer* layer,
                   dui::Vec2 posImg, int existingShape, dui::Vec2 clickDip,
                   const std::function<void()>& commit,
                   const std::function<bool(dui::PointerEvent&)>& edgeDown) {
    // 已有编辑器开着就先落账（正常流程到不了这）。
    if (st.editor != nullptr) commit();
    st.editing = true;
    st.editingShape = existingShape;
    st.posImg = posImg;
    // 形状坐标 → 客户区 DIP：与 ShapeDraggersDip 等换算同一口径（漏加会让编辑框整体跑偏）。
    const dui::Vec2 pos = view.ToDip(posImg);
    dui::Color color = 0xFFFFFFFF;
    float fsDip = 18.f;             // 编辑框字号是 DIP：图像像素值要除回缩放，别二次放大
    bool isNumber = false;
    dui::String text;
    if (existingShape >= 0 && existingShape < static_cast<int>(doc.shapes.size())) {
        const auto& sh = doc.shapes[existingShape];
        isNumber = sh.tool == Tool::Number;
        color = sh.color;
        fsDip = float(std::max(10, sh.width)) / scale;
        if (isNumber) { wchar_t nb[16]; swprintf_s(nb, L"%d", sh.number); text = nb; }
        else text = sh.text;
    } else if (style != nullptr) {
        color = style->color;
        fsDip = float(style->width);   // 滑块值本来就是逻辑像素
    }
    // 按需创建（对齐原项目 Ling TextBox 的语义，但每次新建+销毁，状态零残留）：
    //   文本 = 多行 TextArea —— 回车换行（原项目 TextBox.cpp VK_RETURN → insertText("\n")），
    //          点框外 / Esc / 窗口失焦提交（失焦 → OnBlur 统一收口）；
    //   序号 = 单行 TextBox —— 回车提交。
    // 提交时序号解析失败保持原值；文本清空提交 = 删形状（原项目"空文本不留痕"）。
    dui::TextBox* box = nullptr;
    if (isNumber) {
        auto* tb = root->AddChild<dui::TextBox>(NumberEditorStyle(pos, fsDip, color));
        tb->SetText(text);
        tb->OnSubmit(commit);
        tb->OnBlur(commit);
        tb->OnKeyDown([focusTarget](dui::KeyEvent& e) {
            if (e.key != VK_ESCAPE || e.ctrl || e.alt) return;
            e.handled = true;
            dui::SetFocus(focusTarget);     // 失焦 → OnBlur → 提交
        });
        st.editor = tb;
        st.reader = [tb] { return tb->GetText(); };
        box = tb;
    } else {
        // 多行编辑框带 Padding(上下3/左右6)：框锚点 = 文字原点 − padding，编辑态
        // 文字仍从 posImg / 形状 (x0,y0) 起画，与提交态 DrawTextRun 一致。
        auto* ta = root->AddChild<dui::TextArea>(
            TextEditorStyle(dui::Vec2{ pos.x - 6.f, pos.y - 3.f }, fsDip, color));
        ta->SetText(text);
        ta->OnBlur(commit);
        ta->OnKeyDown([focusTarget](dui::KeyEvent& e) {
            if (e.key != VK_ESCAPE || e.ctrl || e.alt) return;
            e.handled = true;
            dui::SetFocus(focusTarget);     // 失焦 → OnBlur → 提交
        });
        if (edgeDown) {
            // Tunnel 相位抢在 TextBox 光标定位之前：压在编辑框边缘带 = 提交并转入
            // 拖动移动（原项目 ShapeText::mouseDown hoverDraggerIndex==8）。
            ta->OnPointerDown([edgeDown](dui::PointerEvent& e) { edgeDown(e); },
                              dui::Phase::Tunnel);
        }
        // 边缘带悬停光标 = 可拖动（原项目 ShapeText::setCursor IDC_SIZEALL）；
        // 框内照常文本光标。
        ta->OnPointerMove([ta](dui::PointerEvent& e) {
            const dui::Rect b = ta->Bounds();
            constexpr float kBand = 5.f;
            const bool nearEdge = e.pos.x <= b.x + kBand || e.pos.x >= b.Right() - kBand ||
                                  e.pos.y <= b.y + kBand || e.pos.y >= b.Bottom() - kBand;
            ta->Set(dui::Prop::Cursor, nearEdge ? dui::Cursor::SizeAll : dui::Cursor::IBeam);
        });
        st.editor = ta;
        st.reader = [ta] { return ta->GetText(); };
        box = ta;
    }
    dui::SetFocus(st.editor);
    // 再编辑：光标落在鼠标点击处（点击事件落在画布 / 图像上，新建的编辑器收不到，
    // 不设的话取得焦点时默认落在文末）。排版未就绪时由 TextBox 记下坐标、首帧排版后落位。
    if (existingShape >= 0 && box != nullptr && clickDip.x >= 0.f && clickDip.y >= 0.f) {
        box->SetCaretFromPoint(clickDip);
    }
    // 再编辑期间画布上先"擦掉"该文本，由编辑器呈现（原项目 ShapeText::paint 的
    // isEditing 分支）；序号编辑框叠在圆上，圆要留着。
    if (layer != nullptr) {
        layer->SetEditingIndex(existingShape >= 0 && !isNumber ? existingShape : -1);
    }
}

bool CommitTextEdit(TextEditState& st, dui::Panel* root, dui::Element* focusTarget,
                    EditorDoc& doc, const ToolStyle* style, float scale,
                    ShapeLayer* layer, const std::function<void()>& after) {
    if (st.editor == nullptr) return false;
    dui::Element* ed = st.editor;
    st.editor = nullptr;
    const int idx = st.editingShape;
    st.editing = false;
    st.editingShape = -1;
    st.commitTick = ::GetTickCount64();

    const dui::String text = st.reader ? st.reader() : dui::String();
    st.reader = nullptr;   // 闭包里的编辑器指针马上要延迟销毁，先摘掉防悬空

    // 再编辑：序号按解析结果更新（失败保持原值）；文本空 = 删形状，非空 = 更新。
    if (idx >= 0 && idx < static_cast<int>(doc.shapes.size())) {
        Shape s = doc.shapes[idx];
        if (s.tool == Tool::Number) {
            int n = 0;
            if (swscanf_s(text.c_str(), L"%d", &n) == 1 && n > 0 && n <= 9999) {
                s.number = n;
                doc.ReplaceShape(static_cast<size_t>(idx), std::move(s));
            }
        } else if (!text.empty()) {
            s.text = text;
            doc.ReplaceShape(static_cast<size_t>(idx), std::move(s));
        } else {
            doc.RemoveShape(static_cast<size_t>(idx));   // 空文本不留痕（原项目 ShapeText::finishEdit 同款）
        }
    } else if (!text.empty()) {
        Shape s;
        s.tool = Tool::Text;
        if (style != nullptr) ApplyToolStyle(s, style, scale);
        s.x0 = s.x1 = int(st.posImg.x);
        s.y0 = s.y1 = int(st.posImg.y);
        s.text = text;
        doc.AddShape(std::move(s));
    }

    if (layer != nullptr) layer->SetEditingIndex(-1);   // 编辑器收摊，文本画回画布
    dui::SetFocus(focusTarget);       // 触发编辑器 blur → OnBlur → 重入被闸短路
    if (ed != nullptr && ed->Parent() != nullptr) root->RemoveChild(ed);  // 延迟到帧末销毁
    if (after) after();
    return true;
}

bool TextEditorEdgeDown(TextEditState& st, dui::PointerEvent& e, EditorDoc& doc,
                        const std::function<void()>& commit, ShapeDragState& drag) {
    dui::Element* ed = st.editor;
    if (ed == nullptr) return false;
    const dui::Rect b = ed->Bounds();
    constexpr float kBand = 5.f;   // 边缘带半宽（DIP），与 HitTextShapeAt 同口径
    const bool inBox = e.pos.x >= b.x - kBand && e.pos.x <= b.Right() + kBand &&
                       e.pos.y >= b.y - kBand && e.pos.y <= b.Bottom() + kBand;
    const bool nearEdge = e.pos.x <= b.x + kBand || e.pos.x >= b.Right() - kBand ||
                          e.pos.y <= b.y + kBand || e.pos.y >= b.Bottom() - kBand;
    if (!inBox || !nearEdge) return false;    // 框内 / 框外：照常走文本编辑 / 失焦逻辑
    e.handled = true;
    const dui::Vec2 down = e.pos;             // 先抄坐标：提交会销毁编辑器（延迟到帧末）
    const int editIdx = st.editingShape;
    const int preCount = static_cast<int>(doc.shapes.size());
    commit();
    // 空文本提交 = 删形状（CommitTextEdit 内 RemoveShape）：size 缩小说明发生了删除，
    // 原索引已失效——再编辑非末尾形状时 idx 仍 < size，会指向被删形状后面的那一个，
    // 拖拽就拖错形状（原项目同款陷阱）。删除后没得拖，直接收场。
    if (static_cast<int>(doc.shapes.size()) < preCount) return true;
    // 再编辑 → 原索引；新建 → 提交时追加到末尾。
    int idx = editIdx;
    if (idx < 0 && static_cast<int>(doc.shapes.size()) > preCount)
        idx = static_cast<int>(doc.shapes.size()) - 1;
    if (idx < 0 || idx >= static_cast<int>(doc.shapes.size())) return true;
    BeginShapeMove(drag, idx, doc.shapes, down);
    return true;
}

// ---------------------------------------------------------------------------
// 马赛克下垫采样纹理
// ---------------------------------------------------------------------------

void RebuildMosaicUnderlays(MosaicUnderlayCache& cache, dui::Window& win, ShapeLayer* layer,
                            bool ready, uint32_t defTexId, int defW, int defH,
                            dui::Vec2 defOrigin, const std::vector<Shape>& shapes) {
    if (layer == nullptr) return;
    if (!ready) {
        if (cache.valid) {
            layer->SetMosaicUnderlays(MosaicUnderlaySet{});
            cache.valid = false;
        }
        return;
    }
    const uint64_t key = MosaicUnderlayHash(shapes, defTexId, defW, defH, defOrigin);
    if (cache.valid && key == cache.key) return;
    MosaicUnderlaySet under;
    BuildMosaicUnderlays(win, defTexId, defW, defH, defOrigin, shapes, under);
    layer->SetMosaicUnderlays(std::move(under));
    cache.key = key;
    cache.valid = true;
}

// ---------------------------------------------------------------------------
// 取色 / 鼠标坐标 / 导出
// ---------------------------------------------------------------------------

void CopyColorText(int r, int g, int b, bool hex, bool rgb, bool cmyk) {
    dui::String out;
    if (hex) {
        wchar_t buf[16]; swprintf_s(buf, L"%02X%02X%02X", r, g, b); out = buf;
    } else if (rgb) {
        wchar_t buf[32]; swprintf_s(buf, L"rgb(%d,%d,%d)", r, g, b); out = buf;
    } else if (cmyk) {
        const double rr = r / 255.0, gg = g / 255.0, bb = b / 255.0;
        const double k = 1.0 - std::max({ rr, gg, bb });
        int c = 0, m = 0, y = 0;
        if (k < 1.0) {
            c = int(std::lround((1 - rr - k) / (1 - k) * 100));
            m = int(std::lround((1 - gg - k) / (1 - k) * 100));
            y = int(std::lround((1 - bb - k) / (1 - k) * 100));
        }
        wchar_t buf[48];
        swprintf_s(buf, L"cmyk(%d,%d,%d,%d)", c, m, y, int(std::lround(k * 100)));
        out = buf;
    }
    if (!out.empty()) dui::Clipboard::WriteText(out);
    SetExitCode(hex ? kExitCopyHex : rgb ? kExitCopyRgb : kExitCopyCmyk);
}

void CopyMousePosText() {
    POINT cur{}; ::GetCursorPos(&cur);
    wchar_t buf[32]; swprintf_s(buf, L"%ld,%ld", cur.x, cur.y);
    dui::Clipboard::WriteText(buf);
    SetExitCode(kExitCopyMousePos);
}

namespace {
// 保存对话框的三个过滤器：主窗口 / 钉窗 / 无头截取共用同一份。
const dui::FileTypeFilter kSaveFilters[] = {
    { L"PNG 图片", L"*.png" }, { L"JPEG 图片", L"*.jpg" }, { L"BMP 图片", L"*.bmp" },
};

// 无窗口路径的保存对话框：Common Item Dialog 需要 STA 单元与父窗口，这里现建一个
// 1×1 的隐藏宿主窗口顶一下（主窗口 / 钉窗走自己的 Window::SaveFile，不进这里）。
dui::DialogResult<dui::String> SaveDialogHeadless(const dui::SaveFileOptions& options) {
    const HRESULT comHr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    struct ComGuard {
        HRESULT hr;
        ~ComGuard() { if (hr == S_OK) ::CoUninitialize(); }
    } guard{comHr};
    if (FAILED(comHr) && comHr != RPC_E_CHANGED_MODE) {
        return dui::DialogResult<dui::String>::Failed(L"COM 初始化失败");
    }
    HWND owner = ::CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1,
                                   nullptr, nullptr, nullptr, nullptr);
    if (owner == nullptr) return dui::DialogResult<dui::String>::Failed(L"创建宿主窗口失败");
    const dui::DialogResult<dui::String> r = dui::SaveFile(owner, options);
    ::DestroyWindow(owner);
    return r;
}
}  // namespace

bool SaveRasterFile(const Raster& img, const SaveDialogFn& dialog) {
    if (img.empty()) return false;
    // --path 指定了保存路径：不弹对话框，直接写入（目录自动取名，文件覆盖写）。
    if (HasSavePath()) {
        ImageFormat fmt = ImageFormat::Png;
        const std::wstring path = ResolveSavePath(fmt);
        return !path.empty() && img.Save(path.c_str(), fmt);
    }
    const std::wstring defaultName = TimestampFileName();
    const dui::SaveFileOptions options{
        .title = L"保存图片", .initialPath = defaultName.c_str(), .filters = kSaveFilters,
        .filterIndex = 0, .defaultExtension = L"png",
    };
    const dui::DialogResult<dui::String> r =
        dialog ? dialog(options) : SaveDialogHeadless(options);
    if (!r.IsOk()) return false;
    const dui::String& path = r.Value();
    // 用户在对话框里可能手改成任意扩展名（.jpeg / .JPG / .bmp / 无扩展名）：
    // 统一按扩展名推断格式，认不出来一律 PNG。
    return img.Save(path.c_str(), FormatFromPath(path));
}

bool ComposeAndSave(dui::Window& win, EditorDoc& doc, uint32_t baseTexId,
                    uint32_t srcTexId, int srcW, int srcH, dui::Vec2 srcOrigin,
                    const SaveDialogFn& dialog) {
    if (doc.base.empty()) return false;
    if (!doc.ComposeForExport(win, baseTexId, srcTexId, srcW, srcH, srcOrigin)) return false;
    return SaveRasterFile(doc.work, dialog);
}

bool ComposeAndCopy(dui::Window& win, EditorDoc& doc, uint32_t baseTexId,
                    uint32_t srcTexId, int srcW, int srcH, dui::Vec2 srcOrigin) {
    if (doc.base.empty()) return false;
    if (!doc.ComposeForExport(win, baseTexId, srcTexId, srcW, srcH, srcOrigin)) return false;
    return doc.work.CopyToClipboard();
}

}  // namespace sc
