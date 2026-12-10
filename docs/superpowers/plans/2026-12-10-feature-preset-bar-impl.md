# 地物预设与编辑属性栏 —— 实施计划

- 分支：`feature/feature-preset-bar`
- 设计稿：`docs/superpowers/plans/2026-12-10-feature-preset-bar.md`
- 目标：P0 + P1 一次做完（P2 的搜索/自定义/快捷键留待后续）
- 构建：`cmake --preset ninja-release` → `cmake --build --preset ninja-release`；测试 `ctest`

## 设计稿里待拍板项，本计划采用的默认值

| 问题 | 采用 | 理由 |
|---|---|---|
| 属性栏位置 | 顶部工具栏新增 `ToolBar_presets` | 你截图的位置；控件独立，日后可挪 |
| 是否强制选地物 | 不强制，保留「一般点/线/面」三条兜底 | 画根临时线不该先编个地物 |
| 多地物组合 | 一个主地物 + 「原始标签」表可手工加键 | 组合语义（building + amenity）靠手工补 |
| 预设来源 | 内置 `resources/presets/features.json` | 改数据不改代码 |
| 换地物删旧键 | 只删「值仍等于旧预设值」的键，被改过的保留并提示 | 宁可不删，也不能吃掉用户数据 |
| 反查阈值 | 0.6，低于则显示「未识别」 | 实际数据常带 name/source，等值匹配必然失效 |
| 字段类型 | Text / Enum / Number / Check 四种 | 覆盖 90% 场景 |

## 实施步骤

### S0 环境与分支（已完成）
- `git checkout -b feature/feature-preset-bar`
- 验证基线：`ninja-release` 增量构建通过，`tst_editmodel` 可单独编译。

### S1 预设数据层（纯 C++，不依赖 Widgets）
产出：
- `src/app/preset/presetcatalog.h`：`Field` / `Preset` / `Catalog` / `MergeResult` + 纯函数声明；
- `src/app/preset/presetcatalog.cpp`：JSON 解析、几何筛选、搜索、反查打分、标签合并；
- `resources/presets/features.json`：首批 24 条地物；
- `resources/presets/presets.qrc`：编入 `:/presets/features.json`。

关键约定：
- 几何用位掩码 `Point=1 / Line=2 / Area=4`，与 `MapCanvasWidget::Tool` 的 `(type, area)` 二元组互相换算，不互相包含；
- `identify()` 打分：固定标签命中 +2、缺一条 −1，除以 `2×固定标签数`；无固定标签的兜底预设不参与反查；
- `mergePreset(preset, previous, current)` 只做「旧预设键清理 + 新预设键写入」，字段值由调用方先写进 tags。

验收：`tst_presetcatalog` 全绿（见 S2）。

### S2 数据层单元测试
产出：`tests/tst_presetcatalog.cpp` + `tests/CMakeLists.txt` 注册。
用例：
1. 内置 JSON 能解析，且 24 条 id 唯一、无空固定标签；
2. 按 `(kind, area)` 筛选：面工具不出现「河流」；
3. 搜索：`湖` 能命中 `water`（走 aliases）；
4. 反查：`{natural=water, name=东湖}` → `water`，置信 ≥0.6；`{natural=wood}` → `wood` 而非 `water`；
5. 反查拒绝：只有 `{name=x}` 的要素 → nullptr；
6. 合并：新建水体 → `natural=water`；水体改植被 → `natural=water` 消失、`landuse=forest` 写入、`name` 保留；
7. 合并保护：`building=house`（用户改过，旧预设值是 yes）→ 不被删除，`notes` 里有提示；
8. 空值字段不落标签。

验收：`ctest -R tst_presetcatalog` 通过。

### S3 属性栏控件
产出：`src/app/ui/widgets/presetbar.{h,cpp}`。
- `PresetBar : QWidget`，不持状态：通过 `PresetTarget` 接口读写草稿标签；
- 组成：色块 + 可搜索 `QComboBox` + 最多 3 个字段控件 +「更多字段…」弹出 +「应用」「取消」；
- `syncFromTags(tags, kind, area)`：反查 → 设下拉 → 重建字段（`QSignalBlocker` 防回环）；
- `setGeometry(kind, area)`：过滤可选地物、禁用不支持项并给 tooltip；
- 信号：`presetChosen(id)`、`applyRequested()`、`cancelRequested()`。

`PresetTarget`（定义在 presetbar.h）：
```cpp
class PresetTarget {
public:
    virtual ~PresetTarget() = default;
    virtual QVector<osm::Tag> tags() const = 0;
    virtual void setTags(const QVector<osm::Tag> &tags) = 0;
    virtual void setTagValue(const QString &key, const QString &value) = 0;
};
```

验收：`tst_presetbar` 用假 Target 离屏跑通「换预设 → tags 变」「改字段 → tags 变」「syncFromTags → 下拉定位」。

### S4 主窗口接入
- `buildToolBars()` 增第三条 `ToolBar_presets`，装 `PresetBar`；`m_toolbars.insert("presets", ...)` 并纳入布局记忆；
- 工具与预设互相约束：选地物后 `tool.node/road/area` 按几何置灰；点工具时若当前预设不支持该几何，自动切到对应兜底预设并提示；
- `drawingFinished` → `EditorDock::setDraftGeometry`（沿用）→ 之后 `m_presetBar->syncFromTags(...)`；
- `EditorDock::featureLoaded` → 属性栏同步（选中已有要素时反查）；
- `editingChanged` / `activeLayerChanged` / `busyChanged` → 属性栏启用态；
- 属性栏「应用」→ 直接调 `EditorDock::apply()`（与面板按钮同一动作、同一个撤销步）。

验收：手工冒烟（离屏截图）+ 既有 `tst_layers` / `tst_mapcanvas` 不回归。

### S5 编辑面板接入
- `EditorDock` 实现 `PresetTarget`；新增 `setActivePreset(const Preset*)`、`activePreset()`、`tags()`；
- `newFeature()` 用当前预设播种标签（现在是无条件 `setTags({})`）；
- 标签表从「标签属性」改标题为「原始标签（高级）」，仍可编辑；与属性栏字段双向一致（字段写表、表改动后属性栏刷新值）；
- `apply()` 补三道校验：非法键、预设几何不匹配、必填字段为空 → 红字提示并拒绝。

验收：面板新增的水体草稿直接带 `natural=water`；改字段后标签表同步。

### S6 全量验证与提交
- `ctest` 全量（含新增 2 个测试）；
- README 编辑章节 + `docs/design/feature-presets.md`；
- 分 3 个提交：数据层+测试 / 控件+测试 / 接入+文档。

## 风险与对策

| 风险 | 对策 |
|---|---|
| 属性栏与面板标签表双写回环 | 单向：控件改动一律走 `PresetTarget`，同步时 `QSignalBlocker` + `m_loading` 旗标（沿用 `EditorDock` 现有写法） |
| 工具栏被字段撑高 | 固定 32px，只平铺 3 个字段 |
| 反查误判 | 阈值 + 显示置信 + 用户可改下拉，不自动改写 |
| 换预设吃数据 | 只删值未变的键 + 单测锁死 |

## 不动的部分
`editmodel.*`、`editing.cpp`、`mapscene.*`、`layerstyle.*`、`osmdata.h`、`mapcanvaswidget`（P2 才碰）。

## 执行记录（2026-12-10）

- S1–S5 全部落地；S6 全量 `ctest` 54 项通过，分 3 个提交。
- 端到端测试抓到两处**只在真机链路**暴露的缺陷（单测的假 Target 覆盖不到）：
  1. `MainWindow::connectController()` 漏了 `m_presetBar->setTarget(m_editorDock)`，
     属性栏换地物 / 填字段只改下拉、不写标签。已补；由
     `tst_projectworkflow::presetBarSeedsNewFeatureTags` 锁住。
  2. `EditorDock::tagsEdited` 回声会让 `syncFromTags` 重建字段控件（打字丢焦点、
     吞字符），并清掉换地物的「保留」提示。改为 `m_selfWrite` 抑制自写回声 +
     同地物增量回灌（`QSignalBlocker`，跳过有焦点的输入框）。
- 新增回归用例：`tst_presetbar` 3 个回声用例、`tst_projectworkflow` 1 个端到端用例。
- 文档：`README.md` 编辑章节、`docs/design/feature-presets.md`。
- 与 S4 原计划的偏差：「工具按几何置灰」改为「下拉按几何过滤 + 选地物自动切换
  绘制工具 + 切工具自动回落到兜底地物」。置灰会让用户点了没反应且难解释，
  当前做法语义仍由 `Preset::supports()` 保证，且不会锁死工具。

## 追加轮次（2026-12-10 下午）：三处交互修正

用户上手后的三条反馈，都不动数据层：

| 反馈 | 落点 | 做法 |
|---|---|---|
| 不点「应用」就看不到画完的要素 | `MapCanvasWidget` | 新增 `m_pendingGeometry` + `setDraftGeometry/clearDraftGeometry`；`paintDraft` 分「正在画（虚线）」与「已画完未应用（实线 + 提示）」；清除点＝应用 / 取消 / 新建 / 停止编辑 |
| 三个新建按钮 + 必须先点「取消」 | `EditorDock` / `MainWindow` | 合成单个 `CreateFeature`「新建地物」按钮，发 `createRequested()`；`MainWindow::startNewFeature()` 按属性栏地物算几何并切工具 |
| 应用后点画布空白，地物还是之前那个 | `PresetBar` / `MapCanvasWidget` / `MainWindow` | 新增 `PresetBar::clearPreset()`（「无」状态）与 `MapCanvasWidget::blankClicked()`；点空白时若无未应用内容则 `finishSession()` + `clearPreset()` |

顺手修掉的两个连带问题：

- 应用完成后把 Node/Road/Area 工具退回 `Select` —— 否则下一次点地图又被当成加点，
  也是「点空白没反应」的原因之一；
- `clearPreset()` 不写任何标签（清空不是一次编辑），色块改画空心，避免看起来像
  「已经选了某个地物」。

测试：`tst_mapcanvas` 2 个（草稿预览持久性、空白点击信号）、`tst_presetbar` 1 个
（清空后不写标签且能重新选）、`tst_projectworkflow` 1 个端到端（真实鼠标点在
地图上画三角形 → 右键 → 有预览 → 应用 → 预览消失 → 点空白 → 地物变「无」）。
全量 `ctest` 仍是 54 项通过。

## 追加轮次二：合并后的「面」入口丢失

用户反馈「点新建地物后只有点或者是线」。这不是按钮本身的问题，是两个默认值叠在
一起把面堵死了：

1. `PresetBar::m_kind` 默认 `1`，构造函数末尾又无条件
   `selectPreset(fallbackFor(m_kind, m_area))` —— 属性栏一出生就挂着「一般线」；
2. `MainWindow::startNewFeature()` 在 `preset == nullptr` 时走
   `kind = 1, area = false`，也就是没地物就按线。

于是任何状态下点「新建地物」拿到的都是线（上次画点则是点），面没有任何入口。

修法：

| 改动 | 说明 |
|---|---|
| `PresetBar::m_kind` 默认 `-1`，构造不再预选 | 属性栏初始为「无」；`forGeometry(-1, …)` 本来就不按几何过滤，正好用来先挑地物 |
| `setGeometry()` 的早返回加前提 | 只有当前地物确实支持该几何才「没变就不做」；否则「无」会卡住，画完草稿补不上兜底地物 |
| `CreateFeature` 改 `QToolButton(MenuButtonPopup)` | 小箭头常驻「新建点… / 新建线… / 新建区域…」→ `createRequestedFor(kind, area)` |
| 新增 `MainWindow::startNewFeatureFor(kind, area)` | 显式几何入口；`startNewFeature()` 保留「按地物推断」并调用它 |
| 属性栏为「无」时主按钮 `showMenu()` | 推不出几何就别猜，让用户一次选清楚 |
| `refreshPresetBar()` / `blankClicked` / `cancelRequested` | 把面板的播种模板（`m_preset`）与属性栏同步清空，否则主按钮会按上一条地物的几何新建 |

测试：`tst_presetbar::startsOnFallbackPreset` 改为「初始为无 + 定了几何后自动补
兜底地物」；`tst_projectworkflow::createFeatureMenuCanDrawAreaWithoutPreset` 从
「属性栏无 → 菜单选新建区域 → 一般面 + 区域工具」一路画三角形、应用到撤销链路。
全量 `ctest` 54/54 通过。
