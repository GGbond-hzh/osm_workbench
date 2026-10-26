# Browser 文件浏览与拖放加载设计规格

> 状态：设计已确认，待实现（2026-10-26）
> 日期：2026-10-26
> 关联文档：[GUI Browser 面板设计](2026-10-22-gui-browser-design.md)、
> [数据提供抽象](2026-10-19-data-provider-design.md)
>
> 本规格扩展 2026-10-22 规格中「拖放、加载到地图不在范围」的约定；Browser 的
> 数据库浏览、连接管理、线程模型与布局行为全部保持不变。

## 1. 目标与范围

让 Browser 真正成为文件入口：目录里能看到可加载的 OSM 文件，把文件拖到中央
地图或「图层」面板，经一次确认后开始解析并显示点/线/面。数据库节点保持现有
浏览行为，渲染层不新增过滤能力。

### 1.1 本轮交付

- Browser 目录枚举可加载文件：`.osm`、`.pbf`/`.osm.pbf`、`.osmx`。
- 新增 OSM 文件节点与图标；节点没有子项，不显示要素类别或数量。
- Browser 树支持拖拽 OSM 文件，载荷为文件路径的自定义 MIME。
- 地图画布与图层面板识别该 MIME，交给主窗口统一确认与加载。
- 确认框：每次浏览器拖放都确认；文件大于 200 MiB 时追加「文件较大」提示。
- 主窗口复用现有异步加载流程；确认后不重复弹现有的 10 MB 大文件确认框。
- 单元测试、离屏 UI 测试与手工验收清单。

### 1.2 不在范围

- OSM 文件下的点/线/面子项、按几何类别过滤、类别拖放。
- 把 SQLite/PostgreSQL 表拖到地图。
- OSM 文件的双击打开、右键「添加到图层」等拖放之外的入口。
- 多文件同时拖拽；Browser 树保持单选。
- 「不再提示」选项或确认偏好的持久化。
- 修改地图渲染、场景构建、图层模型与拾取逻辑。
- 修改菜单打开、命令行、资源管理器拖入等现有入口的大文件阈值。

## 2. 已确认的决策

| # | 决策点 | 用户选择 / 结论 |
|---|--------|-----------------|
| 1 | OSM 文件子项 | 不显示点/线/面等要素，直接拖拽文件本身 |
| 2 | 文件枚举范围 | 只显示可加载格式；其他文件不出现在 Browser |
| 3 | 拖放目标 | 中央地图与「图层」面板都接受 |
| 4 | 确认框 | 每次浏览器拖放都弹确认；地图与图层面板行为一致 |
| 5 | 大文件提示 | 仅浏览器拖放生效；大于 200 MiB 时在确认框内提示文件较大 |
| 6 | 显示范围 | 不做几何过滤；确认后显示文件的全部点/线/面 |

## 3. 现状与约束

- `BrowserDock::loadFolder()` 当前只列子目录与 SQLite 文件，其他普通文件被过滤，
  所以目录里看不到 `.osm`。
- 解析器实际支持的格式：`.osm`（OSM XML）、`.pbf`（含 `.osm.pbf`）、`.osmx`
  （本项目二进制中间格式）。`sourceFormat()` 文案里的 `.xml` 并没有对应的解析器，
  因此不列入文件枚举。
- 地图与主窗口已接受资源管理器拖入的本地 URL；这条路径直接加载，只在总量超过
  现有 `kLargeFileConfirmBytes`（10 MB）时弹确认。本轮不改变它。
- `AppController::addFiles()` 异步逐个解析；同一个规范化路径只允许一个
  `FileLayer`；忙碌时拒绝新任务，编辑状态下拒绝添加并发出 `editFailed`。
- BrowserDock 的目录加载在 GUI 线程同步完成，数据库查询在专用 worker 线程；
  本轮不改变线程模型。
- 图标由 `makeIcon()` 代码绘制，随主题刷新；新增图标沿用该机制。
- Browser 树为单选、懒加载；目录顺序为文件夹在前、文件在后。

## 4. 架构与数据流

```
BrowserTree（拖拽源，仅 OsmFile 节点产生 MIME）
    │  QDrag: application/x-osm-workbench-browser-file（UTF-8 路径）
    ├──────────────► MapCanvasWidget::dropEvent
    │                     └ signal browserFileDropped(path)
    └──────────────► LayersDock::dropEvent
                          └ signal browserFileDropped(path)
                                   │
                                   ▼
                     MainWindow::confirmBrowserFileDrop(path)
                       ├ 忙碌 / 编辑 / 路径合法性检查
                       ├ 确认框（>200 MiB 追加提示）
                       └ addFilesInternal(path, confirmLargeFile=false)
                            └ AppController::addFiles()
                            └ fileLayerId(path) + setFileLayerVisible(id, true)
```

职责边界：

- `BrowserDock` 只负责文件枚举、节点展示与产生拖拽载荷，不解析文件、不弹确认。
- `MapCanvasWidget` / `LayersDock` 只负责识别自定义 MIME 并转发路径，不做加载决策。
- `MainWindow` 统一确认、校验与加载；`AppController` 继续负责解析与图层状态。
- `MapScene`、`MapSceneLayer`、渲染器、拾取逻辑和现有图层子项都不修改。

## 5. Browser 文件枚举

### 5.1 共享扩展名判定

新增 `src/app/browser/browserfiletypes.h/.cpp`：

```cpp
namespace app {

bool isOsmMapFile(const QString &path);        // .osm / .pbf / .osmx
bool isSqliteDatabaseFile(const QString &path); // .sqlite / .sqlite3 / .db

} // namespace app
```

- 取 `QFileInfo::suffix().toLower()` 判断，大小写不敏感（`.OSM` 也算）。
- BrowserDock 现有的匿名命名空间 `isSqliteFile()` 删除，改用共享函数。
- MainWindow 在拖放确认前用 `isOsmMapFile()` 做防御性校验。
- `.xml` 不视为可加载格式。

### 5.2 目录加载

`BrowserDock::loadFolder()` 保持「先文件夹、后文件」两轮遍历：

1. 文件夹：原逻辑不变，挂占位子项。
2. 文件：只处理 `isOsmMapFile()` 或 `isSqliteDatabaseFile()` 的文件。
   - OSM 文件：新增 `NodeKind::OsmFile`，图标 `browser-osm`，tooltip 为完整路径，
     不添加占位子项。
   - SQLite 文件：沿用 `NodeKind::SqliteFile` 与现有双击/目录查询逻辑。
   - 其他文件：跳过。

排序沿用 `QDir::Name | QDir::IgnoreCase`，不递归、不读取文件内容。

### 5.3 节点行为

- OSM 文件节点没有子项；展开/双击不触发解析，也没有收起箭头。
- 右键菜单：OSM 文件节点不新增菜单项（`default` 分支保持空）。
- 选中 OSM 文件节点不会改变当前图层或地图。
- SQLite 根节点、数据库节点、PostgreSQL 节点行为完全不变。

### 5.4 图标

在 `src/app/ui/icons.cpp` 增加 `browser-osm` 分支，绘制 16×16 的文件/地图轮廓，
颜色使用传入的主题色；`refreshIcons()` 自动覆盖新节点。

## 6. 拖放通道

### 6.1 MIME 载荷

新增 `src/app/browser/browserdrag.h/.cpp`：

```cpp
namespace app {

inline constexpr char kBrowserFileMimeType[] =
    "application/x-osm-workbench-browser-file";

// 规范化路径（绝对、cleanPath、正斜杠），UTF-8 编码；空路径返回 nullptr。
QMimeData *createBrowserFileMimeData(const QString &path);

// 没有该格式或内容为空时返回空字符串。
QString browserFileFromMimeData(const QMimeData *mime);

} // namespace app
```

- 载荷只有路径，不包含类别、要素数或任何数据库信息。
- 路径规范化统一走
  `QDir::cleanPath(QFileInfo(QDir::fromNativeSeparators(path)).absoluteFilePath())`。
- 接收方必须把路径当作不可信输入：确认前检查存在、是普通文件、扩展名可加载。

### 6.2 拖拽源

在 `browserdock.cpp` 内部定义 `QTreeWidget` 子类 `BrowserTree`，通过回调取得
节点的拖拽数据，覆写：

```cpp
QMimeData *mimeData(const QList<QTreeWidgetItem *> &items) const override;
```

- 仅当 `items.size() == 1` 且该节点 `NodeKind::OsmFile` 时返回
  `createBrowserFileMimeData(path)`；其余节点（盘符、文件夹、SQLite、
  PostgreSQL、占位/错误/信息节点）返回 `nullptr`，拖动不会开始。
- 树设置为：

```cpp
mTree->setDragEnabled(true);
mTree->setDragDropMode(QAbstractItemView::DragOnly);
mTree->setDefaultDropAction(Qt::CopyAction);
```

- 拖拽不读取、不解析文件；解析只在确认后发生。
- 拖拽图像使用 Qt 默认的节点渲染，不额外定制。

### 6.3 地图画布

`MapCanvasWidget` 新增信号：

```cpp
void browserFileDropped(const QString &path);
```

- `dragEnterEvent()`：`browserFileFromMimeData()` 非空或 `hasUrls()` 时接受。
- `dropEvent()`：先尝试 `browserFileFromMimeData()`：
  - 非空：`emit browserFileDropped(path)`，接受事件并返回。
  - 为空：走现有 URL 分支（`filesDropped`），行为不变。
- 资源管理器拖入仍然直接加载，不经过 Browser 确认框。

### 6.4 图层面板

`LayersDock`：

- `setAcceptDrops(true)`，覆写 `dragEnterEvent()` / `dropEvent()`（必要时含
  `dragMoveEvent()`）。
- 只接受 `kBrowserFileMimeType`；本地 URL 或其他格式调用 `event->ignore()`，
  让事件继续冒泡到 MainWindow，保持现有资源管理器拖入行为。
- 接受时发出新信号并接受事件：

```cpp
void browserFileDropped(const QString &path);
```

- 不弹确认框、不访问 `AppController`；由 MainWindow 统一处理。
- 树/容器子控件保持 `acceptDrops == false`，拖放事件冒泡到 `LayersDock`。
  若实现中冒泡不符合预期，可在树与容器上安装事件过滤器转发到同一处理函数，
  对外信号与行为不变。

### 6.5 主窗口

- MainWindow 自己的 `dragEnterEvent()` / `dropEvent()` 只处理 URL；自定义 MIME
  落在非目标区域时不做任何事。

## 7. 确认与加载

### 7.1 统一入口

`MainWindow` 新增私有方法：

```cpp
void confirmBrowserFileDrop(const QString &path);
```

地图与图层面板的 `browserFileDropped(path)` 都连接到它，因此两个拖放目标行为
完全一致。

处理顺序：

1. `m_ctrl->busy()` 为真：状态栏显示「正在解析，请稍后再拖入文件」，直接返回。
2. `m_ctrl->editing()` 为真：弹出提示「请先停止编辑，再添加其他文件。」，直接返回。
3. 校验 `QFileInfo(path)` 存在且是普通文件、`isOsmMapFile(path)` 为真；失败时
   用警告框说明原因并返回。
4. 组装确认文本：
   - 基础文本：`将「<文件名>」添加到图层并在地图上显示？`
   - 当 `fileSize > 200 * 1024 * 1024`（严格大于 200 MiB）时追加：
     `\n\n文件大小 <formatBytes(size)>，文件较大，解析可能需要较长时间。`
5. 确认框标题「添加图层」，按钮「添加并显示」/「取消」；取消则返回，不写最近
   文件、不写事件日志。
6. 调用 `addFilesInternal({path}, /*confirmLargeFile=*/false)`；返回 false 时结束
   （忙碌与编辑状态已在第 1、2 步拦截）。
7. `const QString id = m_ctrl->fileLayerId(path);` 非空时调用
   `m_ctrl->setFileLayerVisible(id, true)`，保证拖入即显示。

### 7.2 大文件阈值

在 MainWindow 的匿名命名空间新增：

```cpp
constexpr qint64 kBrowserDropLargeFileBytes = 200LL * 1024 * 1024;
```

- 仅 `confirmBrowserFileDrop()` 使用。
- 现有 `kLargeFileConfirmBytes = 10 MB` 保持原值，继续用于菜单打开、命令行与
  资源管理器拖入。
- 浏览器拖放确认后调用 `addFilesInternal(..., confirmLargeFile=false)`，避免
  10 MB 确认框第二次出现。
- 文件大小用现有 `formatBytes()` 格式化后写入确认文本。

### 7.3 加载流程重构

把现有 `MainWindow::loadFiles()` 的校验与加载主体提取为：

```cpp
bool addFilesInternal(const QStringList &paths, bool confirmLargeFile);
```

- 行为与现有 `loadFiles()` 相同：检查存在/普通文件、累计大小、可选 10 MB 确认、
  写最近文件与事件日志、调用 `AppController::addFiles()`。
- 返回值表示 `AppController::addFiles()` 是否接受任务。
- `loadFiles(paths)` 改为 `addFilesInternal(paths, true)` 的薄包装，外部行为不变。
- 浏览器拖放路径使用 `confirmLargeFile=false`，随后再设置图层可见。

`AppController` 新增公开查询：

```cpp
QString fileLayerId(const QString &path) const;
```

- 内部用与 `fileId()` 相同的规范化（canonicalFilePath，失败时 absoluteFilePath，
  `cleanPath`，Windows 下 case-fold）。
- 仅当对应图层存在时返回 id，否则返回空字符串。
- 不新增几何过滤字段，不修改 `FileLayer` / `MapSceneLayer` / 渲染器。

### 7.4 已加载文件

- 同一路径重复拖入：`addFiles()` 不会重复解析，只激活该图层。
- 确认后仍会 `setFileLayerVisible(id, true)`；之前在图层树中被取消勾选的文件
  会重新显示。
- 不创建第二个图层条目。

## 8. 错误与边界

| 场景 | 行为 |
|------|------|
| 路径为空/解析失败/拖拽格式损坏 | 地图与图层面板忽略，不加载 |
| 文件不存在或不是普通文件 | 确认前校验，警告框提示，不加载 |
| 扩展名不可加载（防御） | 警告框提示，不加载 |
| 正在解析其他文件 | 状态栏提示「正在解析，请稍后再拖入文件」，不弹确认 |
| 编辑状态 | 提示「请先停止编辑，再添加其他文件。」，不弹确认、不加载 |
| 用户取消确认 | 不加载、不写最近文件、不写事件日志 |
| 文件 > 200 MiB | 同一确认框内提示文件较大；不弹第二个大文件确认 |
| 文件 ≤ 200 MiB | 确认框不显示大小提示 |
| 拖拽文件夹/SQLite/数据库节点 | 拖拽不开始（`mimeData()` 返回 `nullptr`） |
| 拖拽多个节点 | 树为单选，不产生 MIME |
| 文件在确认后消失 | `addFilesInternal()` 按现有逻辑提示文件不存在 |
| 解析失败 | 沿用现有 `parseFailed` 流程与提示 |

确认框内打开期间不做任何文件读取；确认后由解析线程按现有流程读取。

## 9. 测试

### 9.1 单元测试

- 扩展名判定：`.osm`、`.OSM`、`.pbf`、`.osm.pbf`、`.osmx` 为真；
  `.xml`、`.txt`、`.json`、无扩展名为假；`.sqlite`、`.sqlite3`、`.db` 为真。
- MIME 编解码：中文路径、空格路径往返一致；规范化结果；无该格式、空载荷、
  非 UTF-8 垃圾数据返回空字符串。

### 9.2 离屏 UI 测试

- Browser 目录：临时目录放 `a.osm`、`b.pbf`、`c.osmx`、`d.sqlite`、`e.txt` 与一个
  子目录；展开到该目录后，树中只出现文件夹、前四个文件，不出现 `e.txt`。
- OSM 文件节点：展开后 `childCount() == 0`，tooltip 为完整路径。
- SQLite 节点：现有测试继续通过，行为不变。
- 地图拖放：向 `MapCanvasWidget` 发送带自定义 MIME 的 `QDropEvent`，
  `browserFileDropped` 发出规范化路径；发送 URL 拖放仍走 `filesDropped`。
- 图层面板拖放：向 `LayersDock` 发送带自定义 MIME 的 `QDropEvent`，
  `browserFileDropped` 发出路径；URL 拖放不触发该信号。
- `AppController::fileLayerId()`：添加临时 `.osm` 后返回非空 id，未知路径返回空。

### 9.3 手工验收

确认框是模态窗口，自动化测试不覆盖，按以下清单人工验收：

1. Browser 目录显示 `.osm`/`.pbf`/`.osmx` 与 SQLite 文件，不显示 `.txt` 等无关文件。
2. OSM 文件节点没有子项，图标随主题切换刷新。
3. 拖 OSM 文件到地图 → 弹确认 → 「添加并显示」→ 地图显示全部点/线/面。
4. 拖 OSM 文件到图层面板 → 同样确认与显示；两处文案一致。
5. 确认框点「取消」→ 不新增图层、不写最近文件与事件日志。
6. 大于 200 MiB 的文件：确认框显示格式化大小与「文件较大」提示，且不再弹
   10 MB 确认框。
7. 小于 200 MiB 的文件：确认框不显示大小提示。
8. 已在图层中的文件再次拖入：不重复解析、不新增条目，被隐藏的图层重新显示。
9. 解析进行中拖入：状态栏提示稍后再拖，不弹确认。
10. 编辑状态下拖入：提示先停止编辑，不弹确认。
11. 资源管理器直接拖入地图/主窗口：行为与原来一致（10 MB 阈值不变）。
12. 拖文件夹、SQLite 文件、PostgreSQL 节点：拖拽不启动。

## 10. 约束与安全

- 拖放与解析只读源文件；不写、不删除、不移动用户文件。
- 不访问数据库；不涉及密码、连接配置或网络。
- 自定义 MIME 的路径视为不可信输入，加载前必须校验存在性、文件类型与扩展名。
- 不在仓库中写入机器相关的绝对路径；测试使用临时目录。
- 不修改 `scripts/*.bat`（保持 GBK + CRLF）。
- 不新增第三方依赖；测试保持 offscreen 可运行。
- 不修改 `core`、数据 Provider、`MapScene`、`MapSceneLayer`、渲染器与拾取逻辑。

## 11. 已知限制

- 拖放确认无法在自动化测试中覆盖，只能手工验收。
- 确认前不解析文件，无法提前得知要素数量或内容是否合法；解析失败沿用现有提示。
- 只支持单文件拖拽（Browser 树为单选）。
- 没有「不再提示」选项；每次浏览器拖放都会确认。
- OSM 文件在 Browser 中不支持双击打开或右键加载，入口只有拖放。
