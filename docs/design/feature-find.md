# 画布查找栏设计

- 日期：2026-12-10
- 状态：v1 已实现
- 设计/实施计划：`docs/superpowers/plans/2026-12-10-feature-find-bar.md`
- 相关代码：
  - `src/app/featuresearch.{h,cpp}` —— 检索核心（纯数据 + 纯函数，不依赖 Widgets）
  - `src/app/ui/widgets/searchbar.{h,cpp}` —— 画布右上角的查找栏浮层
  - `src/app/ui/widgets/mapcanvaswidget.{h,cpp}` —— 新增 `focusOnBounds()`、`hasDraft()`
  - `src/app/ui/mainwindow.cpp` —— `edit.find` 处理器、结果集、翻页与定位
- 测试：`tests/tst_featuresearch.cpp`、`tests/tst_searchbar.cpp`、`tests/tst_mapcanvas.cpp`、`tests/tst_projectworkflow.cpp`（端到端）

## 1. 要解决的问题

`edit.find`（「查找要素…」，快捷键 `Ctrl+F`）此前在功能目录里是 `Plan` 阶段、
菜单里也有条目，但 `registerHandlers()` 没有对应处理器——按下去只会打印一条
「未登记」，界面上等于没有这个功能。

用户要的行为很具体：**Ctrl+F 在画布右上角浮出一个小栏，输入名称点「查找」，
视野自动缩放到那条地物上**。所以这次只做「命名定位」，不做属性查询、不做结果
表格、不做过滤选择集。

## 2. 四条规则

| 项 | 决定 | 理由 |
|---|---|---|
| 匹配 | 名称**包含**、不区分大小写；纯数字按 **ID** 精确查；含 `=` 按**标签键值**查 | 一个输入框覆盖「找地名」「按 ID 精确定位」「找某类地物」三种常见用法，不必加模式下拉 |
| 多条结果 | 全部收集，栏里显示 `1/8`，`▲`/`▼` 循环翻 | 同名要素（如多条「人民路」）很常见，只跳第一条会让人以为只有一条 |
| 搜索范围 | 只搜**当前活动图层** | 工作区可同时打开多个文件，跨层结果需要额外说明「这条在哪一层」，收益不抵复杂度 |
| 命中之后 | 选中（`selectFeature`）+ 缩放到要素范围 | 「找到了」应当是看得见、并且可以直接接着改的 |

## 3. 为什么检索跑在 `MapScene` 上

`FileLayer` 同时持有 `data`（权威 `OsmData`）与 `scene`（只读显示数据）。检索走 scene：

- `scene->features` 已含全部 way 与 multipolygon 关系，每条带 `tags`、`bounds`、`layer`、`area`；
- `scene->pointIds` / `points` 含全部有效节点，`pointTags` 只收录**有标签**的节点——正好是
  能被名称命中的那一批，扫它等于免费跳过几百万个未标注节点；
- 命中的 `index` 就是 `MapSelection` 需要的下标，选中与高亮零转换；
- `bounds` 现成，缩放不必再遍历几何。

**已知边界（刻意取舍）**：非 multipolygon 的关系（route、boundary 等）不进 scene，因此搜不到。
搜到了也选不中、画不出，只会让「已定位」变成一句空话。README 与空结果提示里都写明了这一点。

不建倒排索引：这是一次点击才跑一次的动作，扫一遍是毫秒级；真做名称索引要维护与场景同
生命周期的失效逻辑，收益对不上复杂度。

## 4. 匹配规则（`searchModeFor`）

```
trimmed → 去掉一个可选 '#' → 全数字?  → SearchMode::Id
         → 含 '=' 且左侧非空?       → SearchMode::TagExpression
         → 其余                      → SearchMode::Name
```

- **Name**：`contains(..., Qt::CaseInsensitive)` 打在 `name` / `name:zh` / `name:en` / `ref` 上；
- **Id**：`toLongLong` 后与 `feature.id`、`pointIds[i]` 精确比较；编辑中新要素是负数 ID，也照此查；
- **TagExpression**：`key=value` 全等（键值都 trim）；`name=` 这种右侧为空表示「有这个键就行」，
  用来列「所有标了 name 的要素」。

显示名优先级：`name` → `name:zh` → `name:en` → `ref` → 「节点/路径/关系 #id」，
用于定位环上的标签与后续可能的列表。

结果上限 500（`searchFeatures(..., limit)`）：病态查询（如只输一个 `a`）不该把内存打满；
调用方据数量判断要不要在计数后补一句「仅前 500 条」。排序固定为「节点 → 路径 → 关系」，
翻页顺序稳定，不会因为场景内部顺序变化而前后跳。

## 5. 画布：`focusOnBounds()`

原来的 `focusOn(lon, lat, label)` 只能定位单点。线/面要素需要按范围缩放：

1. 目标倍数让要素矩形占可用画布的 **72%**（`kFocusFill`），横向、纵向各算一个「刚好装下」
   所需的倍数，取较小者——两个方向就都装得下；留 28% 余量是为了能一眼看出要素周围还有什么，
   以及细长的道路不会顶满两边而看不出走向；
2. 平移量**解析求值**，不靠「先缩放再试」：设目标倍数下绘制矩形宽高为 `W/H`，要素中心在整幅
   范围里的归一化位置为 `kx/ky`，则 `pan.x = W*(0.5-kx)`、`pan.y = H*(ky-0.5)`
   （`toPixel` 里 x 向右增、y 向上增，所以两式符号相反）；
3. 退化矩形（节点、水平/垂直的线、全部点重合）走 `focusOn` 的点定位语义（含 `kFocusZoom`
   下限），否则会算出一个天文倍数，画面直接变空白；
4. 倍数夹紧到 `[kMinZoom, kMaxZoom]`，发 `zoomChanged`，并复用 `highlightIssue()` 画定位环。

顺带把 `plotRect()` 里的「按 cos(纬度) 做纵横比修正」抽成 `basePlotSize()`，让 `plotRect()`
与 `focusOnBounds()` 共用同一份——两处各写一遍迟早会不一致。

## 6. 查找栏是画布上的浮层

`SearchBar` 是 `QFrame` 子控件，挂在 `m_canvas` 上，右上角内缩 16px。定位靠对宿主
`installEventFilter()` 监听 `QEvent::Resize`（画布满屏、窗口拉伸、面板拖动都会改尺寸）。
画布已有 `MapPickPreview` 这类浮层先例，做法一致，**不改主窗口布局**——它是按需出现的浮层，
占布局会挤地图。

布局：输入框（占位「名称 / ID / 键=值」）+「查找」+ `▲` + `▼` + 计数 + `×`。

- 回车与「查找」按钮走**同一个信号** `searchRequested(QString)`，避免两条发起路径日后规则不一致；
- **不做输入即搜**：每敲一个字符就跳一次视野，反而不好用；
- `Esc` 与 `×` 都走 `dismiss()` → 发 `closed()`；`Esc` 用一个事件过滤器收口，因为焦点在
  `QLineEdit` 上时它自己不处理 `Esc`（否则「输入框里按 Esc 没反应」会像卡住了）；
- 再次 `Ctrl+F` 时 `showBar()` 会聚焦并**全选**已有内容，直接打字就是替换。

**控件不持有结果**：结果集与当前下标都在主窗口，控件只显示 `2/8`。这样「谁拥有数据」只有一处，
菜单动作、按钮、快捷键不会各自算一份命中列表。

## 7. 主窗口的流程

```
edit.find → showFindBar()（已开则聚焦全选）
searchRequested → runFind(query)
    ├ 空查询                → 清结果，提示「名称 / ID / 键=值，回车查找」
    ├ 表单有未应用内容       → 提示「先应用或取消」，**不弹对话框**
    ├ 活动图层无场景         → 提示「当前图层没有可搜索的数据」
    ├ 0 条命中               → 提示「未找到「xxx」」
    └ 有命中                 → 记 m_findHits，jumpToFindHit(0)
navigateRequested(±1) → jumpToFindHit(m_findIndex + delta)（取模循环）
```

`jumpToFindHit()` 里先做一次**有效性检查**：命中的元素带着场景指针，若当前活动图层的场景已
不是它（应用编辑、重投影、切换图层都会重建场景），旧下标就对不上新场景，此时清结果并提示
「图层已更新，请重新查找」。放在这里而不是给每处数据变更挂钩子，是因为这是唯一会用到下标的
地方。

表单有未应用内容时**只提示、不弹「是否放弃」**：查找不该逼人做一个破坏性决定。同理，跳转时
不碰绘制工具、不清画到一半的草稿——`selectFeature()` 与工具无关，用户按 `Esc` 自己决定。

## 8. 加一条匹配维度

1. 在 `SearchMode` 加枚举值，并在 `searchModeFor()` 里给出**唯一**的判定规则（界面层不自己判断）；
2. 在 `searchFeatures()` 加一个分支，只读 scene 上已有的字段；
3. `tst_featuresearch.cpp` 补一条用例，说明该规则的边界（大小写、空白、上限早停）。

若将来要搜「非 multipolygon 关系」，得先让它们进 `MapScene`——否则命中之后既选不中也画不出。

## 9. 已知边界

- 只搜当前活动图层，跨图层需先切换；数据库/矢量图层没有 `OsmData`，提示「没有可搜索的数据」；
- 结果上限 500，超出时计数后标「仅前 500 条」；
- 非 multipolygon 关系缺席（见 §3）；
- 相近地名之间的歧义不做消歧，只按「节点 → 路径 → 关系」的稳定顺序翻页。
