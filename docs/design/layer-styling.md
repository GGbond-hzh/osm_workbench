# 图层样式（符号系统）设计

- 日期：2026-11-15
- 状态：v1 已实现（右键图层 →「属性…」→ 符号系统页；样式随工程文件保存）
- 相关代码：`src/app/layerstyle.{h,cpp}`（样式模型与内置样式集）、`src/app/ui/dialogs/layerpropertiesdialog.{h,cpp}`（属性对话框）、`src/app/maprenderer.cpp` / `src/app/mapoverview.cpp`（绘制）、`src/core/io/format/projectfile.{h,cpp}`（持久化）
- 单元测试：`tests/tst_layerstyle.cpp`

## 1. 为什么要有这一层

改版前，要素样式是 `maprenderer.cpp` 里的四张写死的表：

```cpp
const QColor strokes[] = { "#d8e8cb"..., "#f4bd6b" };
const QColor fills[]   = { ... };
const double widths[]  = { .8, .8, .8, .8, 1.3, .8, 1.6, 2.5 };
```

八种 `MapFeature::Style` 直接当数组下标。好处是快、简单；坏处是**用户无法调整**：
想把自己的道路图层画成红色、把水系关掉、把高亮调粗，只能改代码重新编译。
这一层就是把「样式」从代码里的常量变成数据：可编辑、可保存、可按图层不同。

## 2. 交互：照 ArcGIS/ArcMap 的图层属性对话框

图层面板右键 →「属性…」，打开一个带选项卡的对话框（`LayerPropertiesDialog`）：

| 选项卡 | 内容 |
|--------|------|
| 常规 | 图层名称、数据源类型与路径、几何类型、坐标系、要素数、地理范围、当前显示的要素类型 |
| 数据源 | 范围（上/右/下/左，只读）、数据类型/数据库/要素类型/坐标系、是否有 Z/M（本程序统一按二维处理）、要素数 |
| 显示 | 图层透明度、可见缩放范围（最小/最大）、说明 |
| 符号系统 | **本模块的重点**：绘制口径、样式集、逐类别符号、图例标签与描述，左下角带图层缩略预览 |
| 字段 | OSM 图层列出标签键（按出现次数排序）；数据库图层列出几何列与主键列 |

符号系统页与 ArcGIS 的对应关系：

```
ArcGIS                       本程序
────────────────────────     ────────────────────────────────
Show: Features               「要素」树
  └ Single symbol            ├「单一符号」  → SymbolMode::Single
  └ Categories               └「分类」      → SymbolMode::Categorized
Draw all features using …    右侧顶部提示文字（随口径变化）
Import…                      样式集下拉（内置默认 / OSM Carto / OSM Bright / Positron / Dark Matter）
Symbol 预览框 + Advanced     符号预览块 + 「高级」菜单（填充色/描边色/重置）
Label appearing next to …    图例「符号名称」
Description…                 图例「说明」
左下角图层缩略图               StylePreviewMapWidget（用待应用的样式实时重绘）
```

刻意没做的：ArcGIS 顶部的第二排选项卡（Labels / Joins & Relates / Time / HTML Popup）
以及「Definition Query」。它们分别对应标注、表关联、时间动画、弹出模板与过滤表达式，
每一个都是独立功能，不该用空壳选项卡充数——「字段」「数据源」里如实写明当前支持的范围，
比放一堆点了没反应的按钮更好。

## 3. 样式模型

`app::LayerStyle`（`layerstyle.h`）是纯数据，不含任何 QPainter 对象，因此可以
`shared_ptr<const LayerStyle>` 跨线程共享给渲染线程：

```
LayerStyle
├ mode           单一符号 / 分类
├ single         单一符号用的 StyleSymbol
├ categories[8]  分类模式下八类要素各自的 StyleSymbol
├ point          节点符号（直径、颜色）
├ presetId       样式集 id（空 = 内置默认），未自定义时按主题重新解析
├ customized     用户是否改过具体数值（改过就不再跟随主题）
├ legendLabel / description   图例文字
├ opacity        图层透明度
└ minZoom/maxZoom 可见缩放范围（0 = 不限）
```

`StyleSymbol` 描述「一条线/一个面/一个点怎么画」：描边色、填充色、是否填充、线宽
（屏幕像素，cosmetic）、线型、点直径、透明度、是否绘制。

三条设计约束：

1. **类别口径固定为八类**，下标与 `MapFeature::Style` 一一对应
   （用地/水域/建筑/其他/水道/铁路/道路/主干道）。`tst_layerstyle` 里有
   `static_assert` 守住这条：渲染器直接拿 `int(feature.style)` 当下标，
   两处一旦错位，地图就会按错误的类别取颜色。
2. **未自定义的样式跟随主题**：`resolveLayerStyle(style, dark)` 在
   `customized == false` 时按当前深/浅色重新解析预设颜色。这样切主题不会留下
   一片浅色描边；而用户亲手挑的颜色（`customized == true`）谁也不能改。
3. **宽容解析**：`LayerStyle::fromJson` 遇到坏颜色、越界数值、类型不符的字段
   一律回退默认并夹紧范围，绝不因为样式损坏让工程打不开。

## 4. 内置样式集（开源配色）

样式集的配色取自公开的开源地图样式，数值是「接近该风格」的近似值，不逐层复刻
原样式表（原样式表是 Mapbox GL / CartoCSS 图层栈，本程序只有八类符号，无法一一对应）。

| id | 名称 | 出处与许可 |
|----|------|-----------|
| （空） | 内置默认 | 本程序原有配色，随主题切换 |
| `osm-carto` | OSM Carto 风格 | [openstreetmap-carto](https://github.com/gravitystorm/openstreetmap-carto)，GPL-2.0 |
| `osm-bright` | OSM Bright 风格 | [openmaptiles/osm-bright-gl-style](https://github.com/openmaptiles/osm-bright-gl-style)，代码 BSD-3、设计 CC BY 4.0 |
| `positron` | Positron 风格（浅灰） | [openmaptiles/positron-gl-style](https://github.com/openmaptiles/positron-gl-style)（源自 CARTO Positron），CC BY 4.0 |
| `dark-matter` | Dark Matter 风格（深色） | [openmaptiles/dark-matter-gl-style](https://github.com/openmaptiles/dark-matter-gl-style)（源自 CARTO Dark Matter），CC BY 4.0 |

出处写在对话框的样式集下方（`LayerStyleAttribution`），换样式集时同步更新——
CC BY 要求署名，界面上必须看得见，不能只写在文档里。

## 5. 渲染接入

`MapSceneLayer` 增加一个 `LayerStylePtr style`（可为空 = 内置默认）。渲染线程每层
解析一次样式，构造 8 组 `QPen`/`QBrush`，与改版前一样复用，不进入逐要素路径：

```cpp
const LayerStyle style = resolveLayerStyle(file.style ? *file.style : LayerStyle{}, dark);
if (style.opacity <= 0.001) continue;                       // 全透明直接跳过整层
if (style.minZoom > 0 && request.zoom < style.minZoom) continue;
for (int i = 0; i < kStyleCategoryCount; ++i) { /* pens[i] / brushes[i] / hidden[i] */ }
```

- 线要素仍按线型分批（`lineBatch`），`batchStyle` 换成样式下标即可，性能不变；
- 面要素用 `brushes[style]`，未填充时是 `Qt::NoBrush`；
- 点要素按 `style.point` 的直径与颜色画，`hidden` 的类别直接跳过；
- 粗粒度概览（`mapoverview.cpp`）也用同一套颜色，只是丢弃线型与宽度：放大时
  不会出现「概览一套色、细节另一套色」的割裂。

标注（`labelplacer.cpp`）不受影响：标注字号、避让与配色仍由标注引擎统一决定，
符号系统只管几何。

## 6. 持久化

`.osmwp` 的每个图层条目多了一个可选的 `style` 对象，内容就是
`LayerStyle::toJson()` 的结果，core 层不认识它的语义，只负责原样搬运：

```json
"style": {
    "version": 1,
    "mode": "categorized",
    "preset": "osm-carto",
    "customized": true,
    "opacity": 1,
    "minZoom": 0,
    "maxZoom": 0,
    "single": { "stroke": "#a4a6a7", "filled": false, "width": 0.8, ... },
    "point":  { "stroke": "#5b7f96", "fill": "#5b7f96", "filled": true, "pointSize": 2 },
    "categories": [ { ... }, ... 共 8 项 ]
}
```

- 从未改过样式的图层不写这个字段，工程文件保持简短，旧版本程序读到的也还是老样子；
- 字段类型不合法时整块忽略并记一条 warning，其余图层照常打开；
- 密码照旧不落盘，样式与数据库连接参数互不影响。

## 7. 已知边界

- 分类模式只有固定的八类，不能按标签值自定义分类（如 `highway=primary` 单独一色）；
  这需要「表达式 + 类别表」两级模型，属于下一步；
- 没有线符号的「描边套描边」（casing）。因此浅色底图上的浅色道路用近似的中灰代替，
  而不是像 OSM Carto 那样白线配灰边；
- 符号只有几何，没有图标/图案填充（pattern fill）；
- 标注样式、图层混合模式、要素级覆盖（per-feature override）都不在本层范围内。

## 8. 测试

`tests/tst_layerstyle.cpp`：

| 用例 | 守住的东西 |
|------|-----------|
| `defaultsMatchLegacyPalette` | 默认样式与改版前写死的颜色/线宽逐项一致（老用户不该看到地图变色） |
| `jsonRoundTrip` | 样式 JSON 往返完全相等（工程保存/打开不丢配置） |
| `jsonToleratesGarbage` | 坏颜色、越界数值、类型不符、非对象元素都回退默认并夹紧 |
| `presetsAreStable` | 预设 id 唯一、名称与出处非空、未知 id 明确返回「没找到」 |
| `resolveFollowsThemeUntilCustomized` | 未自定义跟随主题、自定义后不跟随、预设解析保留口径与图例 |
| `withSymbolOnlyTouchesOneCategory` | 只改一个类别，其余类别不受影响 |
| `dialogBuildsAndPreviews` | 对话框能离屏构建：5 个选项卡、8 行类别表、样式集数量正确、切换口径与样式集行为正确、能抓出非空截图 |

`tst_mapcanvas` 仍覆盖渲染路径（含样式为空时的默认行为），属于本改动的回归网。
