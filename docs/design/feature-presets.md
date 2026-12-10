# 地物预设与编辑属性栏设计

- 日期：2026-12-10
- 状态：v1 已实现（P0 + P1；P2 的搜索增强 / 自定义预设 / 草稿着色留待后续）
- 设计稿：`docs/superpowers/plans/2026-12-10-feature-preset-bar.md`
- 实施计划：`docs/superpowers/plans/2026-12-10-feature-preset-bar-impl.md`
- 相关代码：
  - `src/app/preset/presetcatalog.{h,cpp}` —— 纯数据层（解析、筛选、反查、合并）
  - `resources/presets/features.json` / `presets.qrc` —— 内置 24 条地物 + 3 条兜底
  - `src/app/ui/widgets/presetbar.{h,cpp}` —— 顶部属性栏控件与 `PresetTarget` 接口
  - `src/app/ui/docks/editordock.{h,cpp}` —— `PresetTarget` 实现、标签播种、应用校验
  - `src/app/ui/mainwindow.cpp` —— 工具栏、信号连接、工具与地物的几何约束
- 单元测试：`tests/tst_presetcatalog.cpp`、`tests/tst_presetbar.cpp`、`tests/tst_projectworkflow.cpp`（端到端）

## 1. 要解决的问题

改版前，编辑一条要素只有「点 / 线 / 面 + 手打标签」这一种方式：画完一个湖，
用户得自己知道要写 `natural=water`，还得记住 `water=lake`、`name=…` 这些键名。
`mapscene.cpp` 其实**已经**会按 tags 现算 8 种渲染类别，颜色是白捡的，缺的只是
「把地物这个概念摆到界面上」这一层。

所以这层设计的目标只有三个：

1. 选「水体」就等于写出正确的 OSM 标签，渲染自动跟上；
2. 加地物只改数据，不改代码；
3. 不碰 `editmodel` / `editing.cpp` / `mapscene` / `layerstyle`——换地物本质就是
   一次普通标签编辑，天然落在现有 `EditPatch` 撤销栈里。

## 2. 一条预设是什么

`features.json` 里的一段：

```json
{
  "id": "water", "name": "水体", "group": "水系",
  "geometry": ["area"], "style": "water",
  "tags": { "natural": "water" },
  "fields": [
    { "key": "name", "label": "名称" },
    { "key": "water", "label": "水体类型", "type": "enum",
      "options": ["lake", "pond", "reservoir", "river", "canal", "basin"] }
  ],
  "aliases": ["湖", "水库", "池塘", "pond", "lake"]
}
```

| 字段 | 含义 |
|---|---|
| `id` | 稳定标识，代码里只认它；中文名可以随便改 |
| `geometry` | `point` / `line` / `area` 的数组，可多选（线面皆可的地物） |
| `tags` | **固定标签**，选中地物时无条件写入；换地物时按规则清理 |
| `fields` | 可编辑字段，`type` 为 `text` / `enum` / `number` / `check`；`required`、`default`、`unit`、`placeholder` 可选 |
| `style` | 只用于下拉前的色块预览，取 8 个类别 id；地图真实颜色仍由标签现算 |
| `aliases` | 搜索别名（中文、英文都行） |
| `group` | 下拉分组表头，顺序由 JSON 顶层 `groups` 决定 |

几何用位掩码 `Point=1 / Line=2 / Area=4` 表达，与画布的 `(kind, area)` 二元组
通过 `Preset::supports(int kind, bool area)` 换算，两边互不依赖。关系
（`kind == 2`）不参与预设：成员语义无法靠标签表达。

三条 `generic-*` 兜底预设固定标签为空，既保证「画根临时线也得先编个地物」不会
发生，也因为空标签被 `identify()` 直接排除，不会把任何要素误认成「一般面」。

## 3. 三条核心规则

### 3.1 反查：认得出但不自作主张

选中已有要素时，属性栏要反推它是哪种地物。等值匹配在真实 OSM 数据上必然失效
（要素几乎总带 `name` / `source`），所以用固定标签命中率打分：

| 情况 | 得分 |
|---|---|
| 键命中且值相同 | 1.0 |
| 键命中、值是该预设自己列过的 enum 候选（如 `building=house` 之于 `building=yes`） | 0.8 |
| 键命中但值不认识 | 0.15 |
| 缺键 | 0 |

总分除以固定标签数，`≥ 0.6` 才算识别；同分偏向固定标签更多的预设（更具体），
避免「树丛」抢走「林地」。低于阈值显示「未识别，可用原始标签手工补」，
**不自动改写任何标签**，用户随时可以自己改下拉。

### 3.2 合并：宁可不删，也不能吃掉用户数据

`mergePreset(preset, previous, current)` 只做两件事：

1. 清理 `previous` 的固定键，**仅当该键的值仍等于旧预设默认值**；
   用户改过的（如 `building=house`）保留，并写进 `notes` 让界面提示；
2. 写入 `preset` 的固定键（同键覆盖）。

字段默认值只在 `isNewFeature()` 为真时套用——给已有要素补 `oneway=yes`
等于凭空改数据。空值字段不落标签，半行空键在 `apply()` 里被跳过。

### 3.3 单一状态源：标签表是唯一真相

属性栏**不持有草稿状态**。它只通过 `PresetTarget` 这四个方法读写 `EditorDock`
的「原始标签」表：

```cpp
class PresetTarget {
    virtual QVector<osm::Tag> tags() const = 0;
    virtual void setTags(const QVector<osm::Tag> &tags) = 0;
    virtual void setTagValue(const QString &key, const QString &value) = 0;
    virtual bool isNewFeature() const = 0;
};
```

`MainWindow::connectController()` 里的 `m_presetBar->setTarget(m_editorDock)` 是
唯一的接线点。属性栏「应用」直接调 `EditorDock::applyChanges()`，与面板按钮是
同一个动作、同一个撤销步。

## 4. 状态流与两个容易踩的坑

```
选地物 / 改字段
   → PresetTarget::setTags / setTagValue（写标签表）
   → EditorDock::tagsEdited
   → MainWindow::refreshPresetBar
   → PresetBar::syncFromTags
```

这条回声链路上有两个坑，都由实现和回归测试固定住：

**坑一：打字时控件被销毁。** `syncFromTags` 若每次都重建字段控件，用户在
「名称」框敲第一个字时控件就被 `delete`，后面的字全丢，焦点也没了。对策：

- 属性栏自己写标签时置 `m_selfWrite`，回声在 `syncFromTags` 开头即返回，
  只刷新状态行（`applyPresetToTarget` / `writeField` 里成对设置）；
- 外部改动（用户在标签表里手工改键值）走**增量同步**：反查出的地物没变就
  只回灌已有控件的值（`QSignalBlocker`，且跳过当前有焦点的输入框），不重建；
- 只有换了地物或换了几何才 `rebuildFields()`。

**坑二：提示被回声抹掉。** 换地物生成的「保留了手工修改的 building=house」
提示，会被紧随其后的 `setTags` 回声清掉。现在 `m_notes` 只在「预设变化或几何
变化」时清空。

`tests/tst_presetbar.cpp` 的 `FakeTarget` 会主动发回声，模拟真机链路；
`tests/tst_projectworkflow.cpp::presetBarSeedsNewFeatureTags` 则在真实
`MainWindow` 上跑「选水体 → 新建 → 打字 → 换地物 → 应用 → 撤销」全流程。

## 5. 主窗口接入点

| 位置 | 作用 |
|---|---|
| `buildToolBars()` | 新增 `ToolBar_presets`，装 `PresetBar`，纳入 `m_toolbars` 布局记忆 |
| `connectController()` | `setTarget(m_editorDock)`；连接 `presetChosen` / `applyRequested` / `cancelRequested` / `createRequested` / `featureLoaded` / `tagsEdited` / `editingChanged` / `busyChanged` / `activeLayerChanged`，以及画布的 `blankClicked` |
| `presetChosen` | 记住「下次新建用什么」；无草稿时把绘制工具切到该地物支持的几何，并刷新动作勾选态 |
| `preparePresetForTool()` | 点工具时若当前地物不支持该几何，属性栏自动切到对应兜底地物，再把结果交给面板做播种模板 |
| `startNewFeature()` | 「新建地物」的落点：按属性栏当前地物算出几何，再交给 `startNewFeatureFor()` |
| `startNewFeatureFor(kind, area)` | 显式几何入口（按钮小箭头 / 主按钮在「无」时弹的菜单）：`setGeometry` → `setPreset` → `newFeature` → 切绘制工具。地物与几何不符时由 `setGeometry` 回落兜底地物 |
| `createRequestedFor()` | `EditorDock` 的信号：按钮菜单里点了点/线/区域，绕过「地物→几何」推断 |
| `drawingFinished` | 草稿填入面板（`setDraftGeometry`）后，再把同一份坐标推给画布做**未应用预览**，最后 `refreshPresetBar()` 反查同步 |
| `blankClicked` | 左键点画布空白：没有未应用的表单内容时 `finishSession()` + `clearPreset()`，把地物清回「无」 |
| `editApplied` | 清掉画布上的草稿预览，并把 Node/Road/Area 工具退回 Select——否则下一次点地图又被当成加点 |
| `EditorDock::newFeature()` | 用 `m_preset` 播种固定标签 + 新建字段默认值；先把画布上一条预览撤掉 |
| `EditorDock::apply()` | 必填字段、标签键合法性、坐标解析三道校验；非法键（含空格或 `=`）拒绝应用 |

渲染层完全没改：`mapscene.cpp` 按 `natural` / `landuse` / `building` / `highway`
等键现算类别，预设只要写对标签，颜色就对。

## 6. 三个交互决策

这三个改动都在「用户到底在改哪条要素」这一层，和预设数据本身无关，但都是预设
属性栏上线后才暴露出来的问题。

**草稿要立刻看得见。** 原来右键完成草稿后 `m_draft.clear()`，画布上什么都不剩，
只有右侧表单有坐标——用户以为没画上，转头又点一次绘制工具。现在 `MapCanvasWidget`
多一份 `m_pendingGeometry`（`setDraftGeometry()` / `clearDraftGeometry()`），
`paintDraft()` 分两种状态画：

| 状态 | 线型 | 提示 |
|---|---|---|
| 正在画（`m_draft` 非空） | 虚线 + 末点连到光标 | 草稿 N 点 · Enter/右键完成 · Backspace 撤回 · Esc 取消 |
| 已画完未应用（`m_pendingGeometry`） | 实线 + 淡填充 | 已绘制 N 点 · 尚未应用 · 点「应用」写入工作区 |

画布**不参与提交**：它只负责在应用之前把这条要素摆在那里。清除点有三处——
`editApplied`（换成工作区里的真要素）、`EditorDock::finishSession()` / `newFeature()`
（取消、开下一条）、`setEditingEnabled(false)`（停止编辑）。`projectworkflow`
的集成测试从真实鼠标点击一路验到「右键后有预览、应用后没预览」。

**一个「新建地物」代替三个按钮。** 原来的新增节点 / 路线 / 区域三连逼用户先想
几何，而且画完一条想画下一条时得先点「取消」，很容易误以为必须先取消。现在几何
由属性栏里选的地物决定（水体→面、河流→线、泉→点），按钮只发 `createRequested()`；
`MainWindow::startNewFeature()` 是唯一的「地物→几何」判定处，`presetChosen` 里
那段同样规则也收敛到这里。

**几何永远要有入口。** 第一版合并按钮时埋了个洞：`PresetBar` 的 `m_kind` 默认是
`1`（线），构造末尾又 `selectPreset(fallbackFor(...))`，于是属性栏一出生就挂着
「一般线」；`startNewFeature()` 在没地物时又默默退回 `kind=1/area=false`。两条
合起来的结果就是「点新建地物只能画点或线」，面连按钮都没有。现在：

- `m_kind` 默认 `-1`（还没开始画、几何未定），构造函数不再预选地物，属性栏初始
  就是「无」；`setGeometry(kind, area)` 的「没变就不做」也加了前提——只有当前
  地物确实支持该几何才跳过，否则「无」会一直卡住，画完草稿补不上兜底地物；
- 「新建地物」是 `QToolButton`（`MenuButtonPopup`），右侧小箭头常驻
  「新建点… / 新建线… / 新建区域…」，发 `createRequestedFor(kind, area)` →
  `MainWindow::startNewFeatureFor()`，绕过地物推断直接定几何；
- 属性栏是「无」时点主按钮不猜几何，直接 `showMenu()`：让用户一次选清楚，而不是
  给他一条没打算画的线。

**点空白 = 清成「无」。** `PresetBar` 原来没有「无」这个状态，兜底是不带标签的
「一般点/线/面」，于是应用完之后下拉还挂着上一条的地物，下一次「应用」就把它的
标签又写一遍。现在：

- `PresetBar::clearPreset()`：下拉清空（占位「选择地物…」）、字段重建为空、色块
  画成空心（`bg0` + `text3`），**不写任何标签**——清空不是一次编辑；
- `MapCanvasWidget::blankClicked()`：选择工具下左键点空处时发。必须单独发信号：
  `pickElement()` 的 `clearSelection()` 在「本来就没选中」时不发 `selectionChanged`，
  靠那个信号根本收不到这次点击；
- 主窗口收到后：有未应用的表单内容就什么都不做（那是它自己的内容），否则
  `finishSession()` + `clearPreset()`。

## 7. 加一条地物

只需在 `features.json` 的 `presets` 里加一段，重启程序即可，不用改 C++：

1. 取一个不与现有 `id` 重复的英文 id；
2. 填 `geometry`（决定它出现在点 / 线 / 面哪个工具下）；
3. 填 `tags`（至少一个固定标签，否则 `identify()` 认不出它）；
4. 按需填 `fields`、`aliases`、`group`；`style` 只影响色块预览。

`Catalog::problems()` 会检查重复 id、空名称、未知几何、空固定标签；解析失败时
主窗口在事件日志里给警告，界面退回空列表而不是崩溃。若新增了带多个固定标签的
地物，注意第 3.1 节的打分是按固定标签数归一化的，缺一个键就少一分。

## 8. 已知边界 / P2 待办

- 一条要素只认一个主地物；`building=yes` + `amenity=school` 这类组合语义仍靠
  「原始标签」表手工补键。
- 预设来自内置 JSON，未兼容 JOSM XML 预设；自定义预设、导入导出尚未实现。
- 搜索目前是 `QComboBox` 可编辑 + `QCompleter` 子串匹配，没有拼音 / 模糊排序。
- 下拉的 `icon` 字段预留未用；草稿绘制时未按当前地物实时着色（预览一律用强调色）。
- 关系（`kind == 2`）不套预设，标签表仍可手工编辑。
- 「无」状态只在下拉里表现为空，没有单独一行「无」菜单项；要清空只能点画布空白
  或点「取消」。若以后要支持「手动清空但保留表单」，得给 `clearPreset()` 加一个
  「只清选择、不结束会话」的变体。
- 点空白的清理依赖选择工具：正在 Area/Road 工具下点空白是加点，不是清空。应用
  完成后会自动退回 Select，所以常规路径上不会撞到，但手动切回绘制工具时仍要
  自己注意。
