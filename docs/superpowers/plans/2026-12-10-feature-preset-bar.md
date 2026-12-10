# 地物预设与编辑属性栏 —— 设计方案（待评审）

- 状态：**草案，等需求确认**
- 日期：2026-12-10
- 范围：`src/app`（编辑链路 + 顶部工具栏 + 编辑面板）、`resources`（预设数据）、`tests`
- 一句话：把「画完再手打 OSM 标签」改成「先选地物（水体/建筑/植被…），程序按预设补标签、给字段、定几何」。

---

## 0. 结论先行（我的建议）

1. 引入 **地物预设（Preset）** 作为编辑的第一等概念。一条预设 = 一种地物，包含「允许的几何类型 + 固定标签 + 可编辑字段 + 渲染类别 + 中文名」。
2. 属性栏做成一个**独立可复用控件**（`PresetBar`），先摆在顶部工具栏（你截图里「3 一般线」的位置），同时它也能塞进右侧「编辑属性」面板——A/B 只是布局参数，不锁定架构。
3. 预设数据走**内置 JSON**（`resources/presets/features.json`，编入 qrc），不解析 JOSM XML、不联网。想加地物就改 JSON，不动代码。
4. **标签合并规则**是这个功能最容易出事的地方（换地物时删错用户数据），本期单独立规则 + 用例，宁可保守也不覆盖已人工改过的值。
5. 不动 `EditRequest` / `applyEdit` / `applyPatch`：标签本来就能装下预设，撤销天然可用，一次应用仍是一个 patch。**这是本方案能落地的关键前提。**

---

## 1. 现状（代码事实，不是印象）

| 环节 | 位置 | 现在怎么做 |
|---|---|---|
| 进入绘制 | `mainwindow.cpp:980-984` | 三个工具 `tool.node / tool.road / tool.area` 直接调 `EditorDock::newFeature(0 / 1 / 1)` + `canvas->setTool(...)` |
| 画布收点 | `mapcanvaswidget.cpp:1276-1281` | Node 工具单击即发 `drawingFinished(0,false,{pt})`；Road/Area 追加到 `m_draft` |
| 画布完成 | `mapcanvaswidget.cpp:303-308` | 线≥2 点、面≥3 点时 `emit drawingFinished(1, area, points)` |
| 交给面板 | `mainwindow.cpp:755` | `drawingFinished → EditorDock::setDraftGeometry` |
| 生成草稿 | `editordock.cpp:249-261` | `newFeature` 里 `setTags({})` —— **标签表是空的，全靠用户手打** |
| 标签录入 | `editordock.cpp:66-73` | 一个裸的 `QTableWidget(key,value)`，无双击校验、无候选值 |
| 应用 | `editordock.cpp:264-320` | 拼 `EditRequest{type,id,area,lon,lat,tags,nodeIds,coordinates}` → `AppController::submitEdit` |
| 落库 | `editing.cpp` | 后台 `applyEdit` 产生新快照 + `EditPatch`，进撤销栈（上限 64） |
| 类别判定 | `mapscene.cpp:25-47` | 画的时候**按 tags 现算** `MapFeature::Style`（Land/Water/Building/…8 类，`layerstyle.h:35`） |
| 预设 | 全仓 grep | **零命中**：没有 preset / 地物 概念，`layerstyle` 里的 preset 是「样式集」不是「地物」 |

由此得到的四个真实痛点：

- 用户不知道 OSM 规范键值（水体到底是 `natural=water` 还是 `waterway=riverbank`），写错了地图上还是灰线；
- 几何类型和地物不匹配（水面画成 `highway=residential` 也能提交，只有拓扑/属性检查事后报错）；
- 同一地物每画一次就重打一遍标签，效率低；
- 质检、样式、绘制三者各说各话：绘制产出的标签质量决定后面检测结果，但绘制端没有任何约束。

---

## 2. 目标 / 非目标

**目标**

- G1 绘制前可从一个下拉里选地物（水体 / 建筑 / 植被 / 道路 / 铁路 / 一般点线面…），带分组与搜索。
- G2 选完地物后，固定标签自动带上，只让用户填「这条地物真正需要人填的字段」（名称、等级、层数、树种…）。
- G3 几何类型受预设约束：选了「水体（面）」就只能画面，`area` 按钮亮、`线` 灰。
- G4 选中已有要素时，属性栏能**反查**出它是什么地物，并能改成另一种地物（旧标签按规则清理，可撤销）。
- G5 与现有质检/样式天然一致：预设产出的标签就是 `mapscene.cpp` 类别判定与 `attributecheck` 认识的键。
- G6 标签仍可手工精修（原始标签表保留，作为「高级」视图），不削弱现有能力。

**非目标（本期不做，写清楚防止范围膨胀）**

- 多面关系（multipolygon / relation 型水域、建筑群）自动生成：涉及 relation 成员拆分，单独一期；
- 在线同步 OSM wiki / iD presets，或解析 JOSM XML 预设；
- 模板批量套用（框选一批要素统一换地物）——放 P2 之后；
- 坐标系、投影相关：预设只产标签，不碰坐标。

---

## 3. 数据模型

新增 `src/app/preset/`（纯数据 + 纯函数，不依赖 Qt Widgets，便于单测）：

```cpp
namespace app::preset {

// 位掩码，和 MapCanvasWidget::Tool 的语义对齐，但不直接依赖 UI 类型
enum Geometry : quint8 { Point = 1, Line = 2, Area = 4, LineOrArea = Line | Area };

enum class FieldType { Text, Enum, Number, Check };

struct Field {
    QString key;            // OSM 标签键，如 "height"
    QString label;          // 界面显示名，如 "建筑高度"
    FieldType type = FieldType::Text;
    QStringList options;    // Enum 的候选值；空的可编辑
    bool required = false;  // 必填：空则禁用「应用」并给出提示
    QString placeholder;
    QString unit;           // 仅用于提示，如 "m"
};

struct Preset {
    QString id;             // 稳定 id："water"、"building"、"forest"
    QString name;           // "水体"
    QString group;          // 分组名："水系 / 建筑 / 植被 / 交通 / 其他"
    quint8 geometry = Area;
    QVector<osm::Tag> tags; // 固定标签：natural=water 等
    QVector<Field> fields;  // 可编辑字段
    int styleCategory = 3;  // 对应 MapFeature::Style / layerstyle 的 8 类下标
    QString icon;           // 资源名（P2 用）
    QStringList aliases;    // 搜索别名："湖"、"pond"、"水面"
};

struct Catalog {
    QVector<Preset> all;
    QVector<const Preset *> forGeometry(quint8 g) const;
    const Preset *byId(const QString &id) const;
    QVector<const Preset *> search(const QString &text) const;   // name/aliases/id 子串
    // 反查：给一组标签猜它属于哪条预设，置信度 0..1
    const Preset *identify(const QVector<osm::Tag> &tags, double *score = nullptr) const;
};

Catalog loadBuiltinCatalog(bool *ok = nullptr);   // 读 :/presets/features.json
QStringList validateCatalog(const Catalog &catalog); // 重复 id、空固定标签、几何未知等
}
```

**匹配打分规则**（`identify`）：固定标签逐条比对——命中 +2，缺一条 −1，要素里有但预设没有的键 −0.5；得出分数后除以 `2 * 固定标签数` 归一化。阈值建议 **≥0.6** 才认定「这是水体」，否则显示为「未识别地物」。这条阈值要写进测试，不能埋魔法数。

> 为什么不用「标签完全相等」：实际数据里水体常带 `name`、`source`、`intermittent`，等值匹配会全部识别失败。

**JSON 形态**（每条 6~10 行，人工可维护）：

```json
{
  "version": 1,
  "groups": ["水系", "建筑与设施", "植被与土地", "交通", "其他"],
  "presets": [
    {
      "id": "water", "name": "水体", "group": "水系",
      "geometry": ["area"], "style": "water", "icon": "water.svg",
      "tags": { "natural": "water" },
      "fields": [
        { "key": "name", "label": "名称" },
        { "key": "water", "label": "水体类型", "type": "enum",
          "options": ["lake", "pond", "reservoir", "river", "canal"] }
      ],
      "aliases": ["湖", "水库", "池塘", "水面"]
    }
  ]
}
```

---

## 4. 交互设计：属性栏

### 4.1 三个落点方案

| 方案 | 位置 | 优点 | 代价 |
|---|---|---|---|
| **A 顶部工具栏条（推荐）** | 「组件」工具栏下方新增一条 `ToolBar_presets` | 与你截图一致；绘制时视线不用离开地图；随手可切 | 字段多时会把工具栏撑高；横向空间紧张 |
| B 编辑面板顶部 | 右侧「编辑属性」面板第一行 | 字段与标签表天然同处，不占顶部 | 选完地物要往右看，绘制节奏被打断 |
| C 混合 | 工具栏只放「地物下拉」，字段全在面板 | 顶部干净 | 两个地方都要看，认知成本反而高 |

**建议 A**，但控件写成独立 `PresetBar`，A/B 只是把它 add 到哪儿的区别。若后面你觉得顶栏挤，一行代码挪到面板即可。

### 4.2 属性栏的组成（一行高，约 32px）

```
[地物 ▾ 水体 (natural=water)]  [名称 ______]  [水体类型 ▾ lake]  [更多字段…]  [✓ 应用]  [✕ 取消]
```

- **下拉**：`QComboBox` + 分组分隔线 + 可搜索（`setEditable(true)` + completer），条目显示「水体 · natural=water」，右侧灰色小字标几何（▫点 / ╱线 / ▨面）。
- **字段区**：按当前预设动态生成，最多平铺 3 个，其余收进「更多字段…」弹出小面板（`QMenu` 里放 `QFormLayout`）。理由：顶部工具栏高度固定，不能随字段数抖动。
- **应用 / 取消**：与编辑面板的「应用到工作区」是同一个动作、同一个撤销步。属性栏不另开事务。
- **状态行**：下拉左边一个 16px 的色块，用当前预设的 `styleCategory` 取样式主色——选「水体」时色块是蓝的，选「建筑」是暖灰的，**画之前就知道会画成什么颜色**。
- **识别态**：选中已有要素时，下拉自动定位到识别出的预设，并在右侧显示 `✓ 识别为 水体（置信 0.92）` 或 `? 未识别地物`。

### 4.3 与绘制工具的联动

- 选了「水体（面）」→ `tool.area` 可用，`tool.road / tool.node` 置灰（tooltip 说明「水体是面地物」）。
- 选了「一般线」（兜底预设）→ 三个工具全可用。
- 切换预设时若画布有未完成草稿 → 提示并取消草稿（草稿不属于任何地物）。
- 反向：点 `tool.area` 时若当前预设不支持面 → 属性栏自动切到「一般面」并提示，不静默改地物。

---

## 5. 编辑流程（时序）

```
选预设 ──► 几何约束生效 ──► 绘制（画布草稿预览）
                             │
                             ▼
                 drawingFinished → PresetBar 接管
                             │  固定标签写入 + 字段控件填充
                             ▼
                     用户填字段 / 改下拉换地物
                             │
                             ▼
                   应用 → 合并标签 → submitEdit → 一次 EditPatch
```

- 拖动中的草稿在画布上按预设类别着色（**P2**，需要 `MapCanvasWidget` 记住当前预设类别，改动很小）。
- 已有要素：`selectionChanged`（`editordock.cpp:146` 已有这条连接）→ 识别 → 属性栏显示；改下拉 = 换地物；应用 = 一次标签编辑。

---

## 6. 标签合并规则（核心，必须逐条落测试）

| 场景 | 规则 |
|---|---|
| 新建 | `tags = preset.tags ∪ fields(非空值)`；空值字段**不写**标签（绝不产生 `highway=`） |
| 新建面要素 | 不写 `area=yes`——沿用 `areaWay()` 的语义（`editmodel.h` 末尾），面由几何表达 |
| 换预设（已有要素） | ① 保留所有**不属于旧预设**的键（`name`、`source`、`ref`…一概不动）；② 删除旧预设的固定键，**但仅当它的值仍等于旧预设值**（用户改过就不删，改为提示「`building=house` 是你改的值，是否保留？」）；③ 写入新预设的固定键；④ 字段值按新预设重新生成，键相同则沿用当前值 |
| 字段值等于固定值 | 不重复写（`water=lake` 与 `natural=water` 是不同键，都会写；同键冲突以字段为准） |
| 键重复 | 合并时按 key 去重，后者覆盖前者，进日志 |
| 非法键 | 含空格、`=`、空 key 的标签在应用前拦下（现在 `apply()` 会默默提交） |
| 撤销 | 换预设 = 改 tags = 一个 `EditPatch`，`Ctrl+Z` 回到换之前的标签，已有机制足够，不改 `editmodel` |

---

## 7. 校验与提示

| 检查 | 时机 | 表现 |
|---|---|---|
| 几何不匹配（把面要素套点预设） | 切换预设时 | 禁止切换，提示「当前要素是多边形，水体（点）不适用」 |
| 必填字段为空 | 实时 | 「应用」禁用 + 红字 `名称不能为空` |
| 枚举值不在候选 | 应用前 | 允许但标黄（OSM 允许自由值，强拦会挡住真实数据） |
| 数值字段非数字 | 实时 | 红字，不写该标签 |
| 标签键非法 | 应用前 | 红字指出第几行 |
| 与质检对齐 | 应用后 | 不阻断。道路预设里 `highway` 必填、`name` 强烈建议，`attributecheck` 照旧会报缺名——两条腿，互不替代 |

---

## 8. 与渲染 / 样式的关系

- **不需要改渲染**：`mapscene.cpp:25-47` 已经是「按 tags 算类别」，预设写对了标签，颜色自然对。这是现有架构的红利，别多写一层映射。
- 预设里的 `styleCategory` 只用于**选之前**的色块预览、属性栏色块、以及 P2 的草稿着色。
- 预设图标（P2）：16×16 SVG 进 `resources/icons`，与现有 `icons.cpp` 的取法一致；没有图标的预设用一个通用几何符号。

---

## 9. 持久化

- 预设选择**不进工程文件**（`.osmwp` 不因它变化）。
- 「上次使用的预设 id」写 `QSettings`，下次开程序沿用——这是唯一的状态。
- 自定义预设（P2）：`QStandardPaths::AppConfigLocation/presets.json`，与内置目录合并，同 id 覆盖内置。

---

## 10. 落地改动清单

| 文件 | 改动 | 规模 |
|---|---|---|
| **新增** `src/app/preset/presetcatalog.h/.cpp` | 数据结构、JSON 解析、几何筛选、搜索、反查、合并规则纯函数 | ~320 行 |
| **新增** `resources/presets/features.json` + `.qrc` 条目 | 首批 20~24 条地物 | ~250 行数据 |
| **新增** `src/app/ui/widgets/presetbar.h/.cpp` | 下拉 + 动态字段 + 状态 + 应用/取消；发 `presetChanged / applyRequested` | ~420 行 |
| `src/app/ui/mainwindow.h/.cpp` | `buildToolBars()` 加第三条工具栏（:517 附近）；连 `drawingFinished`、`selectionChanged`、`editingChanged`；工具置灰联动 | ~120 行 |
| `src/app/ui/docks/editordock.h/.cpp` | 接 `setPreset()` / `currentPresetId()`；`apply()` 里改成「合成 tags」；标签表标为「原始标签（高级）」；`setDraftGeometry` 后通知属性栏 | ~90 行 |
| `src/app/ui/widgets/mapcanvaswidget.*` | 仅 P2：草稿按预设类别着色 | ~30 行 |
| `src/app/ui/featurecatalog.cpp` | 「编辑」菜单加「地物」子菜单或快捷键说明（可选，P1） | ~20 行 |
| `CMakeLists.txt` / `src/app/CMakeLists.txt` | 新文件、qrc 资源 | ~5 行 |
| `tests/tst_presetcatalog.cpp` | 解析、几何筛选、识别打分、合并规则（重点） | ~200 行 |
| `tests/tst_presetbar.cpp` | 离屏：下拉切换 → 字段重建 → 应用请求携带正确 tags | ~120 行 |
| `tests/tst_editmodel.cpp` | 补「换预设后撤销」用例 | ~40 行 |
| `README.md` + `docs/design/feature-presets.md` | 编辑章节改写 + 设计文档 | — |

**明确不改**：`editmodel.h/.cpp`、`editing.cpp`、`mapscene.*`、`layerstyle.*`、`osmdata.h`。

---

## 11. 分阶段

### P0 最小可用（先验证交互）
- `PresetCatalog` + 首批 20 条 JSON；
- 顶部属性栏：下拉 + 固定标签自动带入 + 应用；
- 绘制前选地物、几何约束置灰；
- 已有要素反查显示（只读，不改）。
- **验收**：选「水体」画面 → 应用 → 地图上立刻是蓝色水塘、`attributecheck` 不报该要素标签非法；撤销一次回到画之前。

### P1 字段与换地物
- 动态字段（Text/Enum/Number/Check）+ 必填校验；
- 换预设 + 标签合并规则全套 + 冲突提示；
- 属性栏状态行、色块、识别置信度；
- 编辑面板标签表折叠为「原始标签」。
- **验收**：一个带 `name=东湖` 的水体改成「植被」→ `name` 保留、`natural=water` 移除、`landuse=forest` 写入，撤销后完全回到原样。

### P2 打磨
- 搜索/分组/最近使用、快捷键 `1..9` 快选、自定义预设、图标、草稿着色、与检查结果「一键补地物」。

---

## 12. 风险

| 风险 | 影响 | 对策 |
|---|---|---|
| 顶部工具栏被字段撑高 | 布局抖动 | 最多平铺 3 个字段，其余进「更多」弹出面板；高度固定 32px |
| 换地物删掉用户数据 | 数据丢失 | 只删「值仍等于旧预设值」的键 + 撤销兜底 + 单测覆盖 |
| 预设表与 OSM 规范漂移 | 写出过时标签 | JSON 外置，改文件即可；`validateCatalog()` 在测试里跑 |
| 反查误判（水体被认成湿地） | 用户困惑 | 阈值 0.6 + 显示置信度 + 允许手动改；不自动改写标签 |
| 与编辑面板双份状态不同步 | 出现「属性栏写 A、面板写 B」 | 单一数据源：`EditorDock` 持有草稿，`PresetBar` 只发信号不持状态；或用 `PresetDraft` 结构体两边共享 |

---

## 13. 需要你拍板的问题

1. **属性栏位置**：A 顶部工具栏 / B 编辑面板 / C 混合？我默认 A。
2. **是否强制先选地物才能画**？还是保留「一般点/线/面」无预设兜底（我倾向保留兜底）。
3. **首批地物清单**要不要按我给的方向定：水体、河流、池塘、建筑、住宅/商业/工业用地、林地、草地、农田、果园、道路（等级 6 档）、铁路、人行道、围墙、停车场、运动场、一般点/线/面 —— 共约 24 条。
4. **一条要素允许多地物组合吗**（`building=yes` + `amenity=school` 这种）？本期我按「一个主地物 + 允许手工加原始标签」设计。
5. **换地物时用户改过的旧固定键**：自动删、还是弹窗问？我倾向弹窗问一次，选项「保留 / 替换 / 记住我的选择」。
6. **字段类型范围**：P1 只做文本 + 枚举 + 数值 + 复选框够用吗？要不要量测字段（长、面积，只读）？
7. **预设数据格式**：内置 JSON（我的建议）还是兼容 JOSM XML 预设文件？后者能白拿上千条，但要写 XML 解析 + 图标资源。
8. **要不要「自定义/收藏地物」**（P2）：用户能不能自己往预设表里加一条并持久化？
9. **绘制时**：草稿要不要立刻按地物配色（P2），还是先保持现在的强调色？
