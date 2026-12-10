# 实施计划：画布查找栏（按名称定位地物）

日期：2026-12-10
分支：`feature/feature-find-bar`

## 1. 目标

在画布右上角出现一个小查找栏：`Ctrl+F` 或菜单「编辑 → 查找要素…」唤出，输入名称回车/点查找，
直接缩放到命中的地物并高亮选中。命中多条时用上一个/下一个循环翻，每次翻都重新定位。

现状：`edit.find`（「查找要素…」，`QKeySequence::Find`）在 `featurecatalog.cpp:208` 已经注册成
`Plan` 阶段的条目，菜单里也有（`mainwindow.cpp:363`），但 `registerHandlers()` 里没有处理器，
触发后 `triggerFeature()` 只会 `qWarning` 一条「未登记」。也就是说 Ctrl+F 目前点了没反应。

## 2. 已确认的四条规则（用户选择）

| 项 | 决定 |
|---|---|
| 匹配 | 名称**包含**、不区分大小写；另外输入纯数字按 **ID** 精确查；输入含 `=`（如 `amenity=school`）按**标签键值**查 |
| 多条结果 | **全部收集**，查找栏显示 `1/8`，`▲`/`▼` 循环翻，每次翻都缩放过去 |
| 搜索范围 | **只搜当前活动图层**（`AppController::activeLayerId()` 对应的 `FileLayer`） |
| 命中之后 | **选中**该要素（`MapCanvasWidget::selectFeature`）；正在编辑会话中时右侧「编辑属性」随之打开 |

## 3. 架构决策

### 3.1 搜索在 MapScene 上做，不直接扫 OsmData

`FileLayer` 同时持有 `data`（权威 `OsmData`）与 `scene`（`MapScene`）。查找走 **scene**：

- `scene->features` 已含全部 way + multipolygon 关系，每条带 `tags`、`bounds`、`layer`、`area`；
- `scene->pointIds` / `scene->points` 含全部有效节点，`scene->pointTags` 只收录有标签的节点
  （正好是能被名称命中的那一批，扫它等于免费跳过几百万个未标注节点）；
- 命中的 `index` 就是 `MapSelection` 要的下标，选中与绘制高亮零转换；
- `bounds` 是现成的经纬度矩形，缩放不必再遍历几何。

**已知边界**：非 multipolygon 的关系（route / boundary 等）不进 scene，因而搜不到。这是刻意取舍：
搜到了也选不中、画不出，只会让「已定位」变成一句空话。写进文档与查找栏的空结果提示里。

### 3.2 画布补一个「缩放到矩形」的能力

现有 `focusOn(lon, lat, label)` 只能定位单点，线/面要素需要按范围缩放。新增：

```cpp
void focusOnBounds(const osm::Bounds &bounds, const QString &label);
```

- 目标缩放：让矩形占可用画布的 72%，取横向/纵向所需的较小倍数，`qBound` 到 `[kMinZoom, kMaxZoom]`；
- 平移量解析求值，不靠「先缩放再试」：
  `pan.x = W*(0.5 - kx)`、`pan.y = H*(ky - 0.5)`，其中 `W/H` 是目标倍数下绘制矩形的宽高，
  `kx/ky` 是矩形中心在整幅范围里的归一化位置（推导见实现注释）；
- 退化矩形（单点、全部点重合）走 `focusOn` 的语义：不缩放成天文数字，直接沿用 `kFocusZoom` 下限；
- 复用 `CanvasArea` + 现有的环形高亮（`highlightIssue`）标出位置与名称。

顺带把 `plotRect()` 里的「按 cos(纬度) 做纵横比修正」逻辑抽成私有辅助，`focusOnBounds` 直接用同一份，
避免两处各写一遍日后不一致。

### 3.3 查找逻辑放 app 层，不塞进控件

`src/app/featuresearch.h/.cpp`（纯数据 + 纯函数，不依赖 Qt Widgets）：

```cpp
struct FeatureHit { QString fileId; std::shared_ptr<const MapScene> scene;
                    int layer, index; qint64 id; QVector<osm::Tag> tags;
                    QRectF bounds; QString displayName; };
enum class SearchMode { Name, Id, TagExpression };
SearchMode modeFor(const QString &query);          // 纯数字 → Id；含 '=' → TagExpression
QVector<FeatureHit> searchFeatures(const QString &fileId,
                                   const std::shared_ptr<const MapScene> &scene,
                                   const QString &query, int limit = 500);
```

显示名优先级：`name` → `name:zh` → `name:en` → `ref` → 「节点/路径/关系 #id」。
结果上限 500 条并在查找栏里注明「仅显示前 500 条」，避免病态查询（如输入 `a`）把内存打满。

不建倒排索引：搜索是「点一下才跑一次」的动作，扫一遍 `features` + `pointTags` 是毫秒级；
真做名称索引要维护与场景同生命周期的失效逻辑，收益对不上复杂度。

### 3.4 查找栏是画布的浮层子控件

`src/app/ui/widgets/searchbar.h/.cpp`，`QFrame` 子控件挂在 `m_canvas` 上，右上角内缩 16px。
定位靠对宿主 `installEventFilter` 监听 `QEvent::Resize`（画布满屏、窗口拉伸、停靠面板拖动都会改尺寸）。
画布已有 `m_pickPreview` 这类浮层先例，做法一致，不必改主窗口布局。

查找栏只管输入与翻页，**不持有结果**：结果归主窗口，控件通过 `setResultInfo(index, total)` 显示 `2/8`。
这样「谁拥有数据」只有一处。

## 4. 分阶段实施

### S1 搜索层（`src/app/featuresearch.*`）

- `modeFor()`：`trimmed` 后全数字 → `Id`；含 `=` 且键合法 → `TagExpression`；其余 `Name`。
- `searchFeatures()`：
  - `Name`：`QString::contains(..., Qt::CaseInsensitive)` 打在 `name/name:zh/name:en/ref` 上；
  - `Id`：`toLongLong` 精确比较 `feature.id` / `pointIds[i]`；
  - `TagExpression`：`key=value` 全等匹配（键值都 trim），也支持只给 `key`（`=` 右侧为空 = 只要有这个键）；
  - 顺序：节点 → 路径 → 关系，稳定输出，翻页不会跳。
- `FeatureHit::bounds`：节点取 `QRectF(x, y, 0, 0)`，其余取 `feature.bounds`。
- 单测：`tests/tst_featuresearch.cpp`（构造小场景，覆盖三种模式、大小写、上限、无命中、非 multipolygon 关系缺席）。

### S2 画布：`focusOnBounds()` + `hasDraft()`

- 抽 `basePlotSize()`（纵横比修正），`plotRect()` 改用它；
- `focusOnBounds(bounds, label)`：解析求 `zoom` 与 `pan`，夹紧、发 `zoomChanged`、环形高亮；
- 新增 `bool hasDraft() const { return !m_draft.isEmpty(); }`，供「跳到别处时要不要收掉半张草稿」判断。
- 单测（`tst_mapcanvas`）：矩形缩放后中心落在画布中心 ±2px；范围大时缩小、范围小时放大；单点矩形不发散（`zoom` 有限且在区间内）。

### S3 查找栏控件（`src/app/ui/widgets/searchbar.*`）

- 布局：`QLineEdit`（占位「名称 / ID / key=value」）+ `▲` + `▼` + 计数 `1/8` + `×`；
- 回车 = 查找；`Esc` = 关闭并清高亮；再次 `Ctrl+F` = 已开则聚焦并全选；
- 控件不自动跑查询（用户要求「点击查找」），只在回车/按钮时发 `searchRequested(QString)`；
- `setResultInfo(int index, int total, const QString &note)`：`total <= 1` 时翻页按钮置灰；
- `setMessage(QString)`：无结果/未开始编辑等提示走同一行文字，不弹对话框；
- 单测：`tests/tst_searchbar.cpp`（回车发信号、翻页按钮发 ±1、`setResultInfo` 文案、关闭发 `closed`、贴在右上角）。

### S4 主窗口接线（`mainwindow.*`）

- `registerHandlers()` 增 `edit.find` → `showSearchBar()`；`featurecatalog` 里该条从 `Plan` 升到 `Implemented`；
- `m_searchBar = new SearchBar(m_canvas)`，`closed()` 时清结果与高亮、`m_canvas->setFocus()`；
- `onSearchRequested(query)`：
  1. 表单有未应用内容且 `!canLeave()` → 提示并放弃（不静默丢改动）；
  2. 活动图层不存在 / 场景为空 → 「当前没有可搜索的图层」；
  3. 空查询 → 清结果并提示；
  4. `searchFeatures()` → 0 条提示「未找到「xxx」」；否则记下 `m_findHits` 并 `jumpToHit(0)`；
- `jumpToHit(index)`：`selectFeature(hit.selection())` + `focusOnBounds(hit.bounds, displayName)`，
  然后 `setResultInfo`。选中前不碰绘制工具——`selectFeature` 与工具无关，正画到一半的草稿也不该被静默清掉；
- `▲/▼`：取模循环，末尾不卡住。

### S5 测试与文档

- 集成（`tst_projectworkflow`）：加载 `topology_sample.osm` → `edit.find` 触发 → 栏可见 → 输「饮水点」
  → 查找 → 画布选中项是该节点且 `zoom` 变化 → 输「测试环路」→ 选中项变成路径且范围居中。
- `tests/CMakeLists.txt` 注册两个新测试目标。
- 文档：`README.md` 编辑/浏览章节补一段；`docs/design/feature-find.md` 写匹配规则、边界（关系缺席、
  上限、只搜活动图层）与扩展方式；本文件末尾追加执行记录。

## 5. 风险与取舍

| 风险 | 处理 |
|---|---|
| 大文件扫一遍的停顿 | 只在回车/按钮时跑；`limit 500` 早停；不接 `textChanged` 实时搜索 |
| 关系搜不到 | 文档 + 空结果提示里明说是「当前只搜画布上能显示的地物」，不装作全能 |
| 非编辑状态下「在属性面板打开」落空 | 编辑面板只在编辑会话里加载要素（`editordock.cpp:181`）；查找照常选中+定位，属性面板在开始编辑后自然会显示它 |
| 跳到别处时半张草稿 | 不清草稿、不动工具，用户按 `Esc` 自行决定；`hasDraft()` 只用于判断是否需要提示 |
| 缩放算错导致视野空白 | 解析式求解 + 单测锁「中心对齐」「单点不发散」两条 |

## 6. 验收

- [x] `Ctrl+F` 与菜单项都能唤出右上角查找栏，`Esc` 关闭
- [x] 名称包含匹配、大小写无关；纯数字走 ID；`key=value` 走标签
- [x] 命中后自动缩放并选中；多条可 `▲`/`▼` 循环，计数正确
- [x] 只搜活动图层；无结果、未加载图层、编辑未应用三种情况都有明确提示
- [x] 全量 `ctest` 通过（56 项，含新增 4 个测试目标里的新用例）
- [x] `featurecatalog` 该条状态改为 `Implemented`，README / 设计文档已更新

## 7. 执行记录（2026-12-10）

按 S1→S5 顺序落地。与计划的三处偏差，都是实施时才发现必须这么做的：

1. **增加了「查找」按钮。** 计划里只写了「回车 = 查找」，但用户的原话是「输入名称
   **点击**查找」。按钮与回车走同一个 `searchRequested(QString)`，规则只有一份。
   `tst_searchbar::goButtonRequestsSearch` 锁住这条，集成用例也改成点按钮发起第一次
   检索、改用回车发起第二次，两条路径都被覆盖。
2. **`focusOnBounds()` 的平移量改为解析求值。** 原打算「先缩放、看中心偏多少、再平移」，
   但那样要两趟 let-out，且夹紧倍数后第二趟会失准。解析式一步到位（推导见实现注释），
   单测锁「中心落在画布中心 ±1e-3」。
3. **新增 `MapCanvasWidget::hasDraft()` + 场景指针校验代替「数据变更钩子」。** 计划里
   打算给每处数据变更挂清理钩子；实际只需要在 `jumpToFindHit()` 里比对命中携带的场景
   指针与当前活动图层是否同一个 `shared_ptr`，一处判断就够，还顺带覆盖了「切图层」这种
   计划里没列的情况。

顺手修的两处测试环境问题（与功能无关，但不修就红）：

- `tst_mapcanvas::zoomToolsAndSelectDoesNotPan` 原来直接按**逻辑坐标**取样 `grab()` 出来
  的图像，而高 DPI 下该图是设备像素图，取样点落在橡皮筋之外——这条在**改动的基线提交上
  同样失败**（先 stash 改动在 `main` 上复现过）。改为按图像宽度换算比例后扫整条上边框，
  不再依赖单个像素与 DPI 假设。
- 新用例里 `QTest::mouseMove()` 在离屏/无激活窗口时投递不到，改为直接 `sendEvent` 送
  `QMouseEvent`（同文件里既有的做法）。

