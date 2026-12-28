这是一次全量审查，先看文件清单和规模，再逐文件细读。
逐文件细读全部约 7000 行代码。先读核心渲染与编辑层：
核心文件已读完。还需确认几个疑点：DUI 的键盘事件派发模型（文本编辑期间主窗口会不会抢按键）、几个疑似死代码的引用情况、编译配置：
继续审查收尾，先核实几个存疑点再写报告。
`kBorder` 死常量与快照历史无上限均确认。再核实 `WindowHighlight` 使用完整性与键盘派发两处存疑点。
补查最后两个点：撤销后马赛克下垫缓存的失效路径、`ComposeForExport` 的 draft 参数实际使用情况。
存疑点全部核实完毕，审查报告如下。

## 全量代码审查报告

已通读全部 27 个源文件（约 7000 行）并核实了存疑点。整体结论：无阻断性 Bug，手势期早退、下垫缓存、导出同源等热点已就位；发现 2 处确认问题 + 3 处可选优化。

### 确认问题（建议修）

**1. 死代码：`SubToolbar::kBorder`** — `Src/Toolbar.h:113`
`static constexpr dui::Color kBorder = 0xFFA8A8A8;` 在 `Toolbar.cpp` 中零引用（子工具栏实际边框色用匿名空间的 `kToolbarBorder`）。Picker/PinnedWindow 里同名常量是各自独立定义的，不相干。直接删除该行即可，还能从编译产物里去掉一个常量。

**2. 撤销历史无上限且每步全量深拷贝** — `Src/EditorDoc.cpp:15-19`
`Commit()` 每次把整个 `vector<Shape>` 拷进 `history`，且永不截断。马赛克/橡皮擦自由路径的 `pts` 随笔画长度线性增长，用户长时间标记时内存无上限增长（一次长笔画被 Undo/Redo 反复引用时尚共享，但每次 `AddShape` 后的快照都独立持有全量 pts）。修复建议二选一：
- 简单版：`history` 超过上限（如 50 步）时从头部弹出，同步修正 `historyIndex`；
- 彻底版：`Shape` 的 pts 改 `shared_ptr` / 增删改走命令式 diff，只存增量。长截图场景建议至少做简单版。

### 可选优化（不改也安全）

**3. `ComposeForExport` 的 `draft` 参数已无调用方** — `Src/EditorDoc.h:47`、`Src/ShapeEditor.cpp:540/547`
两处调用（保存/复制）都不传 `draft`，该参数恒为 `nullptr`。屏幕渲染侧的 draft 发射（`ShapeRenderer.cpp:442`）仍在用，属保留能力；若确认导出永远不需要草稿，可把参数删掉收敛签名。影响极小。

**4. 导出路径每次全量重建马赛克下垫图** — `Src/EditorDoc.cpp:74-76`
每次保存/复制都重新 `BuildMosaicUnderlays`（离屏渲染一次）。导出是一次性动作，可接受；若将来支持连续保存可考虑复用主窗口的 `mosaicUnderlays_`。

**5. 编译体积** — Release 已启用 WPO、`/Gw`、`/OPT:REF`、`/OPT:ICF`、FunctionLevelLinking、IntrinsicFunctions，能做的都做了。剩余可挤的空间只有上面 #1/#3 这类死代码精简，收益在 KB 级，不值得为此动结构。

### 核实过、无问题的点

- **撤销/重做后下垫缓存失效**：`Undo/Redo → ApplyDoc → RefreshShapes` 非手势路径走 `RebuildMosaicUnderlays`，hash 含全部形状，撤销马赛克能正确触发重建（`MainWindow.cpp:187-189`）。
- **`WindowHighlight` 接口完整**：两个函数各有唯一调用方（`MainWindow.cpp:532/548`），无悬空接口。
- **手势 preview 状态机**：`SetPreview`/`SetPreviewIndex` 在手势分支设置、松手首次 `RefreshShapes` 清除并失效下垫缓存，路径闭合。

建议先修 #1（一行删除）和 #2（加上限），#3 看你态度。要我直接动手吗？