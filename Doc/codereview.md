# ScreenCapture 代码审查报告

- 审查日期：2026-12-24
- 审查范围：`d:\project\ScreenCapture` 全部源码（`Src\*.cpp` / `Src\*.h`）、`ScreenCapture.vcxproj`、`Res\`、`Doc\`；参考只读的 `d:\project\DUI`
- 审查方式：静态阅读 + 逐条回读源码核实（已剔除误报），构建配置用 MSBuild tlog 与 `dumpbin` 实测
- 编译产物现状：`Build\Debug\ScreenCapture.exe` 3.56 MB、`Build\Release\ScreenCapture.exe` 803 KB

---

## 一、总体结论

| 维度 | 结论 |
|---|---|
| 体积 | **已经很健康**。`/GL` + `/LTCG` + `/Gy` + `/Gw` + `/OPT:REF` + `/OPT:ICF` 全部到位，静态 CRT、无 iostream/正则等重型 STL、DUI 未用模块已被成功剥离。本工程 vcxproj 侧几乎没有空间，唯一可挖的是 DUI 侧约 6 KB 死着色器。 |
| 性能 | **有 4 个真问题**，全部在鼠标移动热路径上，量级从「每帧 150 KB 分配」到「每帧 M 次整幅离屏渲染」不等。 |
| 业务逻辑 | **有 12 个真 bug**，其中 4 个会导致越界访问、崩溃或文件数据错误。 |
| 死代码 | 约 25 处零引用项（函数 / 成员 / 常量 / include），外加 18 组 MainWindow ↔ PinnedWindow 重复逻辑（可省约 600 行）。 |

---

## 二、性能优化（按收益排序）

### P0-1 取景窗每次鼠标移动重建整块放大镜

**位置**：`Src/Picker.cpp:69-113`

```cpp
void Picker::Update(const sc::Raster& base, int px, int py, float scale) {
    sc::Raster lens;                                    // 每次新建
    lens.px->resize(static_cast<size_t>(lens.w) * lens.h * 4);   // 250×150×4 = 150 KB
    for (int y = 0; y < lens.h; ++y)
        for (int x = 0; x < lens.w; ++x) {              // 37500 次迭代，每次 GetRGB
    lens_->Clear();   // 作废旧纹理
    lens_->Set(lens); // 新登记一张纹理
```

1000 Hz 鼠标 = 每秒 1000 次 150 KB 分配 + 3750 万次 `GetRGB` + 1000 次纹理创建销毁。

另外 `Src/Picker.cpp:125-131` 的 4 行文本每帧无条件 `SetText`，内容没变也重排版。

**改法**：

1. `lens` 缓冲提为成员，只 `resize` 一次；
2. 内层改为按行 `memcpy` 放大（50→250 像素，每行 5 次重复拷贝），十字着色只处理十字覆盖的行/列；
3. 去掉 `Clear()`，直接 `SetPixelsShared` 同尺寸换指针；
4. 4 个文本串缓存比对，内容相同则跳过 `SetText`（`Toolbar.cpp:496-499` 的 `tipShownValue_` 已是这个模式）。

### P0-2 拖动形状时每帧重建马赛克下垫图

**位置**：`Src/ShapeRenderer.cpp:449-502`

```cpp
    for (size_t i = 0; i < shapes.size(); ++i) {
        if (shapes[i].tool != Tool::Mosaic) continue;
        if (renderPrefix(i, t)) out.samples[i] = t;   // 每条马赛克一次整幅离屏渲染 + GPU 回读
```

`renderPrefix` 内是 `win.RenderToBitmap(选区尺寸)` + `TextureStore::Register`。

缓存键 `MosaicUnderlayHash`（`Src/ShapeRenderer.cpp:398-447`）对「最后一条马赛克之前」的全部形状做**逐字节 FNV 哈希**（每条自由路径的全部点、文本的全部 `wchar_t`）。所以拖动一条位于最后一条马赛克之前的形状时，**每个鼠标事件键都变 → 每帧 M 次整幅离屏渲染 + 回读**。4K 屏大选区下这是灾难级开销。

**改法**（按性价比排序）：

1. 拖拽期间（`movingShape_` / `resizingShape_` / `drawing_`）沿用旧 `underlays_` 不重建，松手 `CommitShapeEdit` 后重建一次 —— 视觉只差当前马赛克块色，改动最小、收益最大；
2. 缓存键改为形状版本号（给 `Shape` 加 `uint64_t rev`，`Move` / `ResizeFromBounds` / 锚点修改时自增），哈希只组合 `rev`，不再逐字节扫点集和文本；
3. 多条马赛克共用同一份下垫图（只有马赛克互相叠加时才需逐条前缀渲染）。

### P0-3 草稿路径点无距离过滤

**位置**：`Src/MainWindow.cpp:1026`、`1034`、`1041`；`Src/PinnedWindow.cpp:936-958`

每个鼠标事件无条件 `draft_.pts.push_back(cur)`。而项目里已经有正确写法在 `Src/Shape.cpp:260-267`：

```cpp
void AppendExtendTrail(std::vector<dui::Vec2>& trail, dui::Vec2 p, dui::Vec2 anchor) {
    const dui::Vec2& ref = trail.empty() ? anchor : trail.back();
    const float dx = p.x - ref.x, dy = p.y - ref.y;
    if (dx * dx + dy * dy < 1.f) return;      // 草稿路径没有这层过滤
```

**后果**：

- 1000 Hz 鼠标画 300 px 的线 → 数千个几乎重合的点；
- 渲染侧 `emitStroke`（`Src/ShapeRenderer.cpp:66-92`）**每段发一个 quad**，段包围盒大量重叠 → 严重 overdraw；
- 命中侧 `Shape::HitPath` 逐点求距离，每次鼠标移动对所有形状跑一遍 → 整体 O(n²)。

**改法**：草稿路径与提交路径统一走 1 图像像素的最小距离过滤（曲线可放宽到 1.5）；提交时对已有多点自由路径做一次 Douglas-Peucker 抽稀。

### P1-4 钉窗拖动每帧重排整棵窗口树

**位置**：`Src/PinnedWindow.cpp:231-310`（`RepositionChrome()`）

每个鼠标事件执行：

- 2 次 `MeasuredSize`（`MeasureElement` 全子树测量，含图标 / 文本）；
- 6 次 `SetStyle`（每次重置 `Visible` 并标脏布局）；
- `UpdateShapeOverlay()`（内部又 `MeasureTextRun` + 夹点向量分配）；
- 尺寸变化时 `SetBoundsPx` 还会同步回调 `OnStateChanged` → 重入 `RepositionChrome`。

**改法**：缓存 `msz` / `ssz`（只在 `SetTool` / `SetPinVisible` 时失效）；拖窗期间只改窗口位置（`SetWindowPos`），尺寸未变时跳过全部 `SetStyle`；用 `lastWant_` 与 `BoundsPx()` 比对，只有尺寸真变才 `SetBoundsPx`。

### P1-5 拖选区每帧的串行开销

**位置**：`Src/MainWindow.cpp:970-994`

每个鼠标事件串行执行：

- `UpdateSelDip()` → `overlay_->UpdateLabel` → DWrite `MeasureTextRun`（`Src/Overlay.cpp:97`）；
- `RebaseShapesToSelection` → 全部形状 `Move`（O(总点数)）；
- `LayoutToolbar()` → 2 次全子树测量 + `dui::Screen::FromWindow`（`MonitorFromWindow` + `GetMonitorInfo` + `GetDpiForMonitor`，`Src/MainWindow.cpp:636`）。

**改法**：`LayoutToolbar` 的 `msz` / `ssz` / `wa` 缓存；标签宽度按最长可能文本预算一次，拖拽期间不再测量；`RebaseShapesToSelection` 改记累计偏移量，松手一次性应用。

### P2 其他（每条已核实，改动小）

| 位置 | 问题 | 改法 |
|---|---|---|
| `Src/MainWindow.cpp:899-906` + `Src/Picker.cpp:130` | 每帧 3 次 `GetCursorPos` + 1 次 `EnumDisplayMonitors`（`dui::Screen::VirtualBounds()`） | `GetCursorPos` 取一次同时喂 `Update` / `Follow`；用成员 `virtual_` 替代 `VirtualBounds()` |
| `Src/MainWindow.cpp:926` → `377-379` | `UpdateCursor` 拖拽中也无条件执行；`HitSelBorder` 同一函数算两遍 | 移到空闲分支；结果存局部变量复用 |
| `Src/MainWindow.cpp:454-468`、`Src/PinnedWindow.cpp:484-498` | 命中测试内层循环逐形状 `ShapeDraggersDip` 分配 `vector` | 先按 `Bounds()` 粗筛；加定长（`std::array<8>`）版本 |
| `Src/MainWindow.cpp:932`、`963`；`Src/PinnedWindow.cpp:881` | 拖形状每帧 `doc_.shapes[i] = shapeBackup_` 全量拷贝（含 `pts` / `text`） | 原地改，`shapeBackup_` 只用于算差值 |
| `Src/EditorDoc.cpp:15-19` | 每次 `Commit` 深拷贝全部形状进历史，且**无上限** | 加历史上限（如 100 步）；或改增量命令模式 |
| `Src/Raster.cpp:85`、`99` | 保存 / 复制各做一次整幅深拷贝（`img.pixels = *px`，整屏 33 MB 级） | 推动 DUI 侧提供 `const uint8_t*` + stride 零拷贝入口 |
| `Src/MainWindow.cpp:1419` | `EditorDoc copy = doc_;` 全量深拷贝（shapes + 全部历史），主窗口随即 `Close()` | 改 `onPin(std::move(doc_), ...)`，钉窗侧 `history.clear()` |
| `Src/ShapeRenderer.cpp:290-303` | 序号形状每帧 `MeasureTextRun`（DWrite） | 按 `number` + 字号缓存测量值 |
| `Src/ShapeRenderer.cpp:99-146` | `emitFreePath` 每帧新建 3 个 `vector` + 新登记一张 N×1 纹理 | 路径纹理缓存在 `Shape` 上，点集变化才重建 |
| `Src/Shape.cpp:360-378` | 文本 `Bounds()` 每次命中都逐字符估算宽度 | 包围盒缓存到 `Shape` |
| `Src/MainWindow.cpp:576-577` | 窗口矩形 500 ms 轮询 `EnumWindows` + 每窗口 2 次 DWM 跨进程查询，在鼠标事件里同步执行 | 改 `SetWinEventHook` 事件驱动增量刷新 |
| `Src/Raster.cpp:31-35` | 抓屏后 800 万次逐字节写 alpha（不可向量化）+ 33 MB `memcpy` | 按行处理让编译器向量化；或让 DIB 直接写进目标缓冲省掉 memcpy |

### P3 着色器（需确认是否接受视觉变化）

**位置**：`Src/CustomPrograms.cpp:148-160`

马赛克片元着色器每像素 **16×16 = 256 次采样**（块固定 16 px，采样间距 1 px）。涂抹模式下 `emitStroke` 为路径每一段发一个覆盖段包围盒的 quad，段间大量重叠 → 同一像素被 256 次采样重复执行几十遍。

注意：这段着色器的注释写「48px 块的采样间距 3px」，但 `Src/Shape.h:120-123` 的 `MosaicBlockSize` 早已改成固定 16 —— **注释是遗留的，与代码不符**。

降低采样数会改变马赛克观感（细笔画是否被计入块平均），属于视觉取舍，**不建议在未确认前改动**。

---

## 三、体积优化

### 现状

| 项 | 数值 |
|---|---|
| Release exe | 802,816 B（784 KB） |
| `.text` | 590,336 B（73.5%） |
| `.rdata` | 154,624 B（19.3%） |
| `.pdata` | 32,256 B（4.0%） |
| `.data` | 10,240 B（1.3%） |
| `.rsrc` | 9,728 B（1.2%，ico 3 KB + ttf 4.6 KB + 版本 + 清单） |
| `.reloc` | 4,096 B（0.5%） |
| 导入 DLL | 13 个（`KERNEL32` / `USER32` / `GDI32` / `SHELL32` / `ole32` / `dwmapi` / `d3d11` / `dxgi` / `D3DCOMPILER_47` / `dcomp` / `DWrite` / `api-ms-win-shcore-scaling-l1-1-1` / `IMM32`） |
| CRT | 静态（`/MT`），无 VC++ Redist 依赖 |

资源侧几乎无冗余：`logo.ico` 只有 1 个 256×256 / 32bpp 帧；`iconfont.ttf` 仅 17 个字形（已是子集化），可安全裁剪的部分约 273 B，不值得动。

### 可改进项

| 优先级 | 事项 | 收益 | 位置 |
|---|---|---|---|
| P1 | **生成 `.map` 做体积归因**（当前无 map，无法定位 590 KB `.text`） | 0（决策前提） | `ScreenCapture.vcxproj` Link |
| P2 | 发布配置改完整 `/LTCG`（当前是 `/LTCG:incremental`，`.iobj` 37.6 MB） | 数个百分点，**性能正向** | `ScreenCapture.vcxproj:74` |
| P3 | **DUI 侧：跳过被业务接管的内建着色器** | ~6 KB `.rdata` + 数千 B `.text` | `DUI/Graphics/Graphics.cpp:1865` |
| P4 | Release 显式 `<LinkIncremental>false</LinkIncremental>`（防回归：一旦误开 `/INCREMENTAL` 会强制关掉 `/OPT:REF` / `/OPT:ICF`） | 0（防御） | `ScreenCapture.vcxproj` |
| P5 | 裁掉 7 个无导入的默认库（`WINSPOOL` / `COMDLG32` / `ADVAPI32` / `OLEAUT32` / `UUID` / `ODBC32` / `ODBCCP32`，`dumpbin /imports` 确认无引用） | 0（仅链接时间） | `ScreenCapture.vcxproj:72` |
| P6 | `logo.ico` 补 16/32/48 帧（当前只有 256×256 单帧，`Src/PinnedWindow.cpp:53-59` 每次建窗都让系统缩放） | **体积 +2~4 KB**，**性能正向** | `Res/logo.ico` |

### P3 细节：DUI 内建着色器是死重量

`DUI/Graphics/Graphics.cpp:1865` 无条件调用 `EnsureBuiltinPrograms()` 注册 `dui.image` / `dui.mosaic` / `dui.poly`（HLSL 源码约 6.3 KB），紧接着 `:1867-1872` 又把它们**全部 `EnablePaintProgram(..., false, ...)` 禁用**；而 `Src/CustomPrograms.cpp:532-534` 已把 `PaintOp::Image` / `Mosaic` / `Poly` 全部重映射到 `sc.*`。

**这 6 套内建着色器在 ScreenCapture 里是 100% 死重量**，LTCG 剥不掉（因为注册函数被无条件调用）。需在 DUI 侧加「已被业务接管则跳过」的判断。

### 明确不要动（会损性能）

`/Os`、`/OPT:WIN98`、`/ALIGN`、关 `/GS`、关 `/Gy` / `/Gw`、把 `/Zi` 换 `/Z7`。

---

## 四、死代码

### 确认零调用，可直接删

| 位置 | 项 |
|---|---|
| `Src/Shape.h:102-105` | `IsTwoPointTool()` |
| `Src/Raster.h:40` + `Src/Raster.cpp:68-72` | `Raster::GetPixel()`（`Src/Picker.cpp:85` 只是注释提到它） |
| `Src/Raster.h:23-25` | `bytes()`、`Pixels()` 两个重载 |
| `Src/CustomPrograms.h:20-22` + `Src/CustomPrograms.cpp:548-550` | `ImageProgram()` / `MosaicProgram()` / `PolyProgram()` |
| `Src/Toolbar.h:44` | `ToolSlider::Value()` |
| `Src/Toolbar.h:78` | `MainToolbar::CurrentTool()` |
| `Src/MainWindow.h:20` | `VirtualBounds() const`（各处用的都是 `dui::Screen::VirtualBounds()`） |
| `Src/Toolbar.h:87` + `Src/Toolbar.cpp:351`、`362`、`372` | `icons_`（只 `push_back`，从不读取） |
| `Src/Toolbar.h:121` + `Src/Toolbar.cpp:516`、`585` | `colorBtns_`（只 clear / push_back，从不读取） |
| `Src/PinnedWindow.h:24` | `boundsPx_`（构造赋值 + 一次读取，`imagePx_` 接管后不再用） |
| `Src/Toolbar.cpp:19`、`Src/Toolbar.h:116` | `kBorder`（两处声明均零引用） |
| `Src/Toolbar.h:115` | `kSliderW`（实际用 `Src/Toolbar.cpp:31` 的 `kTrackW`） |
| `Src/pch.h:11-12` | `#include <optional>` / `<span>`（全项目无使用） |
| `Src/Shape.h:5` | `#include "Raster.h"`（`Shape.h` 全文无 `sc::Raster` 使用） |
| `Src/MainWindow.cpp:3` | `#include "Picker.h"`（`Src/MainWindow.h:10` 已包含） |
| `Src/PinnedWindow.cpp:152` | `toolbar_->onPin = [this] {};`（钉住按钮已被 `SetPinVisible(false)` 隐藏，回调永不触发） |
| `Src/Shape.h:120-123` | `MosaicBlockSize(int brushPx)` 参数无效（`(void)brushPx`），改 `constexpr int kMosaicBlockPx = 16` |
| `Src/Shape.cpp:184-192` | `ResizeFromBounds` 的 `Number` / `Text` 分支不可达（`BoxResizeShape` 对这两类恒 false） |
| `Src/Overlay.cpp:141-145` + `159-164` | 默认 8 夹点分支不可达（两窗口都设 `showHandles = !handles.empty()`，而 `HitHandle` 首行 `if (!showHandles) return -1`） |
| `Src/PinnedWindow.h:77` | `lastClickValid_` 只置 `true`、从不置回 `false`，等价于常量 |
| `Src/Toolbar.h:102` | `SubToolbar::onChanged` 三处调用（`Src/Toolbar.cpp:538`、`547`、`590`）但**两个窗口都没赋值** → 恒空转 |
| `Src/MainWindow.h:27-40` + `Src/MainWindow.cpp:1319-1413` | 自动化测试钩子约 100 行（`DriveTextTestForAutomation` 等），工程内无调用方、无测试工程 |

### 需要决策

**`sc::Tool::Curve` 整个工具不可达**

`Src/Toolbar.cpp:7-16` 的 `kTools` 只有 8 项，没有 Curve，UI 上没有任何入口。但实现链完整存在：

- `Src/MainWindow.cpp:881`、`1034`、`1082`
- `Src/PinnedWindow.cpp:811`、`950`、`978`
- `Src/Shape.cpp:133`、`253`
- `Src/ShapeRenderer.cpp:235`
- `Src/Toolbar.cpp:106`、`432`

**要么加进工具栏（它与 Line 共用字形 `\uE601`，需先确认图标），要么整条链删掉。**

### 重复代码（可省约 600 行）

`MainWindow` 与 `PinnedWindow` 有 18 组几乎逐字相同的逻辑：

- `ApplyToolStyle`
- `StrokeMode`
- `ClearShapeSelection`
- `CommitShapeEdit`
- `HitShape` / `HitShapePath` / `HitShapeHover`
- `StartTextInput` / `OnTextEditorDown` / `CommitTextInput`
- 草稿绘制三段（按下 / 移动 / 抬起）
- 形状拖拽三段（移动 / 锚点 / 包围盒缩放）
- `RebuildMosaicUnderlaysIfNeeded`
- 保存 / 复制导出（`Src/main.cpp:115-144` 是**第三份副本**）
- 取色 + CMYK + 写剪贴板
- 复制鼠标坐标
- 工具栏 Undo / Redo 回调

另外：

- `PinnedWindow::ApplyDoc()`（`Src/PinnedWindow.cpp:315`）是 `RefreshShapes()` 的纯别名；
- `kPi` 在 `Src/Shape.cpp:41`、`Src/Shape.cpp:244`、`Src/ShapeRenderer.cpp:252` 重复定义三次；
- `Src/MainWindow.cpp:12` 的文件级 `ClientToImage` 与 `PinnedWindow::ClientToImage`（`Src/PinnedWindow.cpp:202`）同名不同义。

**建议**：抽 `ShapeEditor.cpp` 自由函数组，两窗口只提供坐标换算（`ShapeView`）。

### 注释与代码不符（已核实）

| 位置 | 问题 |
|---|---|
| `Src/Raster.h:39-40` | 注释写 `0xAABBGGRR 语义同 dui::Color`，实际 `Src/Raster.cpp:68-72` 返回 `0x00RRGGBB`；而 `Src/Picker.cpp:85` 的注释说 `0xRRGGBB` —— 两处自相矛盾 |
| `Src/Picker.cpp:5` vs `11-12`、`43-44` | `kBg = 0xC0000000` 是 75%，但两处注释都写「56% 黑」 |
| `Src/PinnedWindow.cpp:626-627` | 描述 `CommitTextInput` 的注释被贴在 `OnTextEditorDown` 上方 |
| `Src/Toolbar.cpp:478-480`、`Src/Toolbar.h:123-125` | 注释说 tip「挂在根节点」，实际 `Src/Toolbar.cpp:551` 是 `SubToolbar::AddChild` |
| `Src/MainWindow.cpp:1477-1480` | `OnClosing` 注释说「保持未定义，不覆盖已设置的原因」，函数体只有 `if (onExit) onExit();`，无任何退出码逻辑 |
| `Src/MainWindow.cpp:139-140` | `RefreshBase` 注释说含「框选预览」，但它在 `Selecting` 阶段直接 return，预览走的是 `PreviewSelectionCrop` |
| `Src/CustomPrograms.cpp:147-150` | 注释「48px 块的采样间距 3px」，实际块已固定 16 px |
| `Src/Shape.h:29-30` | 「90 = 下」与「原项目 270」并列而未说明坐标系差异 |
| `Src/ShapeRenderer.cpp:183` | 注释「滑块值已是物理像素」，实际 `sh.width` 是图像像素 |
| `Src/PinnedWindow.h:78-80` | 说共用 `sc::ExtendFreePath`，实际窗口层只调 `sc::DragShapeAnchor` |
| `Src/PinnedWindow.cpp:386-391` | 说「滑块显示与是否选中工具无关」，但 `Src/PinnedWindow.cpp:425` 已改为 `tool_ == None` 时不再命中 `hoverShape_` |
| `Doc/version.json` | `2.5.15` 与 `Res/Resource.rc:8-9` 的 `2.6.0.0` 不一致（注：审查时该文件已在工作区被删除） |
| `Lang/` | 只有空的 `.vs` 子目录，无任何文件 |
| `ScreenCapture.vcxproj:117` | `<Font Include="Res\iconfont.ttf" />` 在纯 C++ vcxproj 中不产生任何构建动作（字体实际由 `Res/Resource.rc:5` 的 RCDATA 嵌入），属 no-op |
| `Res/Resource.h` | 只定义 `IDI_APP_ICON`，未定义 `IDR_FONT`（`Resource.rc` 与 `Src/Toolbar.cpp:91` 都按字符串名使用，能工作但有名字漂移风险） |

---

## 五、业务逻辑 bug（按严重程度）

### 必须修（越界访问 / 崩溃 / 数据错误）

#### 1. `.jpeg` 扩展名判断恒假 → 文件格式错（3 处）

`Src/MainWindow.cpp:1455-1460`：

```cpp
    if (path.size() >= 4) {
        dui::String ext = path.substr(path.size() - 4);
        if (ext == L".jpg" || ext == L".jpeg") fmt = sc::ImageFormat::Jpeg;
```

`substr(size-4)` 只取 4 字符，`L".jpeg"` 是 5 字符，永远不匹配。同样代码在 `Src/PinnedWindow.cpp:730-734`、`Src/main.cpp:139-143`。

**保存为 `x.jpeg` 时文件名里装的是 PNG 数据。** `Src/Raster.cpp:198` 的 `find_last_of(L'.')` 写法是对的，可直接照搬。

#### 2. 悬停删除后越界读

`Src/MainWindow.cpp:1128-1134` 删除悬停元素时只清 `hoverShape_`，**没调 `ClearShapeSelection()`**，`selectedShape_` 保持旧值；而 `Src/MainWindow.cpp:737-746` 的选中把手分支只有 `selectedShape_ >= 0` 检查、无上界检查，随后 `doc_.shapes[selectedShape_]`。

**复现**：选中形状 2（共 3 个）→ 悬停形状 0 → Delete → `size() == 2` 而 `selectedShape_ == 2` → 下次按把手即越界读。

对照 `DeleteSelectedShape`（`Src/MainWindow.cpp:552-556`）是会清的 —— 两条删除路径不一致。

#### 3. 空文本再编辑索引漂移 → 拖错形状（2 处）

`Src/MainWindow.cpp:1256-1268`、`Src/PinnedWindow.cpp:644-656` 同款。

`CommitTextInput` 在文本清空时 `RemoveShape(idx)`，`shapes.size() == preCount - 1`，但 `idx = editIdx` 仍可能 `< size` → 指向被删形状后面的那一个，随后进入拖拽移动。

**改法**：记录 `preCount`，若 `shapes.size() < preCount` 说明发生了删除，直接 `return`。

#### 4. 钉窗关闭回调在 `OnClosing` 栈内析构窗口 → use-after-free

`Src/main.cpp:270-273`：

```cpp
    pin->onCloseRequest = [raw] {
        std::erase_if(g_pins, [raw](const std::unique_ptr<PinnedWindow>& p) { return p.get() == raw; });
        if (g_pins.empty() && (!g_main || !g_main->IsVisible())) g_app->Quit(sc::ExitCode());
```

调用链：

1. `PinnedWindow::OnClosing`（`Src/PinnedWindow.cpp:1126`）
2. `DUI/App/NativeWindow.cpp:454` `OnCloseRequest`
3. `erase_if` **当场析构 PinnedWindow**
4. 回到 `DUI/App/NativeWindow.cpp:455` `DestroyWindow` → `WM_DESTROY`
5. `DUI/App/App.cpp:191` `rec->window->native_ = nullptr` —— **写已释放内存**

DUI 自己在 `DUI/App/App.cpp:186-187` 明确警告过这个模式。

**改法**：把 `erase_if` 投递到 UI 队列（`Dispatcher::Post`）。

### 应当修（功能缺失 / 状态卡死）

#### 5. 钉窗再编辑文本重影

`PinnedWindow::StartTextInput`（`Src/PinnedWindow.cpp:552-624`）与 `CommitTextInput`（`:659-699`）**完全没有 `SetEditingIndex` 调用**（全项目只有 `Src/MainWindow.cpp:1236`、`1311` 有）。

钉窗里双击已提交文本进入再编辑时，形状层仍在画原文本，编辑器背景全透明 → 两份文本叠成重影。

**改法**：在 `StartTextInput` 末尾与 `CommitTextInput` 的 `ApplyDoc()` 之前补上 `SetEditingIndex` 两行。

#### 6. 选区边框按下时草稿残影

`Src/MainWindow.cpp:753-763`：`drawing_ = false` 只清标志，没 `SetDraft(nullptr)`；`ShapeLayer::OnPaint`（`Src/ShapeLayer.cpp:19`）不看 `drawing_`，无条件把 `draft_` 交给 `EmitShapes` → 草稿永久留在画布上。

`SetDraft` 全项目只在 `Src/MainWindow.cpp:894`（设）和 `:1092`（清）出现。

#### 7. 主窗口缺指针捕获

`Src/MainWindow.cpp:106-109` 只绑 Down / Move / Up，**全程无 `SetCapture()`**（钉窗有 `Src/PinnedWindow.cpp:755`），也没有 `OnPointerLeave`。

拖拽期间丢失抬起消息（Alt-Tab、系统弹窗）→ `movingShape_` / `drawing_` / `movingSel_` 永久为真，画布锁死。

#### 8. `OnKey` 返回值在主窗口被丢弃

`Src/MainWindow.cpp:110`：`canvas->OnKeyDown([this](dui::KeyEvent& e) { OnKey(e); }, ...)`，而 `OnKey` 在 `:1119`、`1123-1134`、`1138-1148` 全部 `return true`。

钉窗写法是对的（`Src/PinnedWindow.cpp:127`：`if (OnKey(e)) e.handled = true;`）。

#### 9. 椭圆渲染中心用了整数除法

`Src/ShapeRenderer.cpp:161-164`：`float((sh.x0 + sh.x1) / 2)`，而 `Src/Shape.cpp:74-75` 的命中测试用 `float(x0 + x1) * 0.5f`。

奇数跨度时渲染中心与命中中心差 0.5 px → 椭圆把手与实际绘制错位、环带命中有时落在绘制之外。

#### 10. 抓屏失败返回「非空但全黑」

`Src/Raster.cpp:14-40`：`hbm == nullptr` 时什么都不做就 `return r`，而 `r.w` / `r.h` > 0、`px` 非空 → `empty()` 判为 false，`Src/main.cpp:243` 的 `if (shot.empty()) return 1;` 拦不住，用户得到一张全黑图并被保存。

**改法**：`hbm == nullptr || bits == nullptr` 时 `r.w = r.h = 0; r.px->clear();`。

#### 11. `ResizeRectByHandle` 夹最小尺寸不回推坐标

`Src/Overlay.cpp:51-68`：拖左边到极限时 `r.w` 被夹到 `minSize` 但 `r.x` 已移过去 → 矩形整体向拖拽方向滑动。

影响形状（`Src/MainWindow.cpp:958`）、选区（`:985`）、钉窗（`Src/PinnedWindow.cpp:903`）。

#### 12. 序号半径值域不一致

滑块下限 6（`Src/Toolbar.cpp:105`），但形状侧全部 `max(8, ...)`（`Src/Shape.cpp:109`、`243`、`336`、`346`；`Src/ShapeRenderer.cpp:246`）→ 滑块显示 6、实际半径 8，用户看调不动。

### 其他已核实的逻辑问题

| 问题 | 位置 |
|---|---|
| **选区调整污染撤销栈 + Undo 后形状跳位**：`RebaseDoc` 每次选区松手都 `doc.Commit()` 压一份全量快照；而 `EditorDoc::Undo` 只恢复 `shapes` / `numberCounter`，**不恢复 `base` 也不通知 `shapeAnchorPx_`** | `Src/MainWindow.cpp:24-31`、`Src/EditorDoc.cpp:41-49` |
| **`RebaseDoc` 失败不通知调用方**：`if (crop.empty()) return;` 直接返回，`doc.base` 仍是旧选区裁剪图，但调用方无条件 `RefreshBase()` 把旧尺寸底图贴到新选区位置 → 画面错位且导出图与选区不符 | `Src/MainWindow.cpp:27`、`1069-1071` |
| **`--cap:custom` 取消保存后无 UI 可恢复**：跳过了 `ShowToolbar()`，用户取消保存对话框后窗口停在 Marking 阶段，没有任何可交互元素 | `Src/MainWindow.cpp:611-618` |
| **`--path` 保存失败静默返回**：磁盘满 / 权限不足时无任何提示；`main.cpp` 路径下更糟，`return 1` 但 `ExitCode()` 仍是 0 | `Src/MainWindow.cpp:1435`、`Src/PinnedWindow.cpp:708`、`Src/main.cpp:148` |
| **文本编辑期间关窗 → 文本丢失**：两个 `OnClosing` 都没调 `CommitTextInput()` | `Src/MainWindow.cpp:1477`、`Src/PinnedWindow.cpp:1123` |
| **进程级退出码被钉窗关闭按钮覆盖**：`sc::g_exitCode` 是进程级全局，主窗口还在运行时关掉一个钉窗会置为 `kExitCloseButton(1)`，随后主窗口用 `sc::ExitCode()` 退出 → 退出码错 | `Src/PinnedWindow.cpp:1125` |
| **单击桌面空白处卡在 Selecting 阶段**：`selDip_` 变零矩形 → 不满足 4 DIP 阈值 → 遮罩 / 蓝框 / 标签全消失，只能靠 ESC / 右键退出 | `Src/MainWindow.cpp:581-588`、`1050-1058` |
| **窄文本永远无法点击再编辑**：宽度 `< 2*band` 的文本整框都是 border → `onBorder` 恒真 | `Src/MainWindow.cpp:431-432`、`857-866` |
| **新空文本框内无法点击定位光标**：6×6 的框内任意点都满足 `nearEdge` → 一律被当作拖动 | `Src/MainWindow.cpp:1247-1252`、`Src/Toolbar.cpp:139` |
| **`Shape::ResizeFromBounds` 对零高 / 零宽失效**：水平直线（`y0 == y1`）的 `Bounds()` 高为 0 → 拖端点时函数直接 return | `Src/Shape.cpp:175-176` |
| **钉窗 Delete 键基本失效、ESC 无处理、右键只吞事件**：与主窗口（ESC 关闭、右键关闭、悬停删除）不一致 | `Src/PinnedWindow.cpp:752`、`1103-1109` |
| **钉窗松手后不设悬停**：主窗口有「松手即悬停」（`hoverShape_` 立刻指向新元素，滚轮可接着调尺寸），钉窗缺这一段 | `Src/MainWindow.cpp:1085-1091` vs `Src/PinnedWindow.cpp:981-984` |
| **钉窗双击复制后未释放指针捕获**：`SetCapture()` 后走 `DoCopy()` → `Close()`，`OnImageUp` 不会执行 | `Src/PinnedWindow.cpp:755`、`841-850` |
| **`EditorDoc::history` 无上限**：长时间标注（曲线 / 涂抹笔画 `pts` 上千点）会让历史内存线性增长 | `Src/EditorDoc.cpp:15-19` |

---

## 六、建议动手顺序

每一步都可独立验证、独立编译。

### 第一批：只修 bug，不动结构

1. `.jpeg` 判断 ×3
2. 悬停删除越界
3. 空文本索引漂移 ×2
4. 钉窗关闭 UAF
5. 钉窗 `SetEditingIndex`
6. 草稿残影
7. 主窗口 `SetCapture`
8. `OnKey` handled
9. 椭圆整数除法
10. 抓屏失败置空
11. `ResizeRectByHandle` 回推
12. 序号半径值域统一

### 第二批：热路径性能

1. Picker 放大镜缓冲复用
2. 马赛克下垫图拖拽期间不重建
3. 草稿路径 1 px 过滤
4. `RepositionChrome` / `LayoutToolbar` 缓存

### 第三批：清理

1. 删死代码
2. 抽公共函数（`ShapeEditor.cpp`）
3. 统一注释
4. `version.json` 同步
5. 删空 `Lang/`

### 待决策

- Curve 工具取舍（加进工具栏 / 整条链删除）
- 自动化钩子是否用 `#ifdef` 隔离
- 马赛克采样数是否降低（影响观感）
- `logo.ico` 是否补小尺寸帧（+2~4 KB）
- 是否在 DUI 侧改内建着色器注册

---

## 七、审查方法与可复现命令

```powershell
# 编译（Debug / Release）
& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" `
  "d:\project\ScreenCapture\ScreenCapture.vcxproj" `
  -p:Configuration=Release -p:Platform=x64 -m -v:m -nologo

# 体积归因
dumpbin /headers Build\Release\ScreenCapture.exe
dumpbin /imports  Build\Release\ScreenCapture.exe

# 实际编译 / 链接命令行
type Build\Temp\Release\ScreenCapture.tlog\CL.command.1.tlog
type Build\Temp\Release\ScreenCapture.tlog\link.command.1.tlog
```

本报告中所有行号均基于审查当日的工作区状态；`Src/PinnedWindow.cpp` 在审查期间有改动（钉窗无工具时禁止操作已绘元素），行号可能小幅偏移。
