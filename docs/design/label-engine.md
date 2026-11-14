# 地图标注引擎设计（label engine）

> 本文记录地图画布渲染管线中「要素名称标注」子系统的设计：分层、数据契约、
> 抽取规则、锚点几何、放置算法与性能预算。参照 openstreetmap.org（OSM Carto
> 样式）的观感：地名居中大字、道路名称沿线弯曲、POI 图标带名称、全部文字带
> 白色描边。自 2026-11-14 起实现，文档随实现更新。

## 1. 背景与目标

现状：`MapScene` 已能提供不可变显示几何，`renderMapFrame` 在 worker 线程用
`QPainter` 光栅化到 `QImage`，但整条管线**没有任何文字绘制**，地图只能看形状、
读不出要素名称。

目标：

1. 在现有管线内增加标注，不改变几何绘制路径，不引入新线程模型。
2. 观感对齐 OSM Carto：分级字号、白色 halo、道路沿线排字、面内居中。
3. 多图层（`MapRenderRequest::fileLayers`）共用一套放置上下文，图层之间不互相压盖。
4. 单帧放置开销有硬预算，百万要素文件拖动时不掉帧。
5. 放置结果回传主线程，供后续点击拾取复用（本次只回传，不做交互）。

非目标（本阶段明确不做）：标注点击选中、手动拖动标注位置、多语言同时显示、
弯道处逐字变形（只做旋转，不做字形弯曲）。

## 2. 关键决策

| 决策 | 理由 |
|---|---|
| 标注是**所有图层绘制完之后**的独立 pass | 各图层独立放置会互相压盖；全局排序才能保证「重要的标注优先获得空间」 |
| 全程使用**屏幕逻辑像素坐标**，在 `resetTransform()` 之后 | 字号、halo 宽度、避让间距都是像素概念；跟随世界变换会随 zoom 变形 |
| 标注候选在 `prepareMapScene` **一次性建好**，存进 `MapScene` | `MapScene` 不可变且被多图层共享，只算一次；拖动时不重复扫 tags |
| 标注按 `featureIndex` 引用几何，**不复制 QPainterPath** | `MapScene` 可能有百万级路径，复制一份内存翻倍 |
| 缩放阈值按**屏幕尺度换算的等价 OSM z 级别**判断 | 画布的 `zoom` 是「相对全图适配」的倍数，同一倍数额在 3km 城区与 400km 省域意味着完全不同的比例尺，直接比会一打开就满屏 POI |
| 放置用**贪心 + 优先级**，不求全局最优 | 全局最优是 maximum independent set（NP-hard），工业实现（OSM Carto、Mapbox、QGIS）都是贪心 |
| 文字预渲染成**带 halo 的精灵**（ARGB 图）再 `drawImage` | 实测逐帧 `addText + strokePath` 占标注开销七成；精灵把 28 个标注的 pass 从 10ms 压到 1.4ms |

## 3. 分层与文件

```
src/app/
├── labelmodel.h / .cpp     静态层：候选抽取、类别映射、锚点预计算、polylabel
├── labelplacer.h / .cpp    帧层：视口筛选、评分、候选位置、碰撞、输出 PlacedLabel
├── mapscene.h              MapScene 增加 labels / labelCells
├── mapindex.cpp            prepareMapScene 末尾构建标注网格索引
└── maprenderer.cpp         绘制 pass（在 layer 循环之后）

tests/
├── tst_labelengine.cpp     单元测试（11 项：回退链、polylabel、碰撞、沿线排字、LOD）
└── labelpreview.cpp        开发工具：把地图渲染成 PNG 目视检查
scripts/gen_label_demo.py   生成合成城区数据，供 labelpreview 使用
```

依赖方向：`labelmodel` ← `mapscene`（构场景时调用），`labelplacer` ← `maprenderer`。
`labelplacer` 不依赖 `maprenderer`，因此可被单元测试直接驱动。

### 数据流

```
OSM 数据
  └─ buildMapScene ──── prepareMapScene
                          ├─ 几何网格索引（已有）
                          └─ buildLabels ──→ MapScene::labels + labelCells
                                                 │
每帧：renderMapFrame                              │
  ├─ 逐图层绘制几何（已有）                        │
  └─ LabelPlacer ◄───────────────────────────────┘
       ├─ addScene：视口查询 → 逐候选算屏幕框与评分
       ├─ solve：按 score 降序贪心放置 + 网格碰撞
       └─ draw：屏幕空间绘制（halo / 沿线逐字）
            └─ MapRenderFrame::placed（供主线程 hit-test）
```

## 4. 数据模型

```cpp
// labelmodel.h
enum class LabelClass : quint8 {
    City, Town, Suburb, MajorRoad, MinorRoad, Water, Waterway, Land, Building, Poi,
    Count
};

struct LabelCandidate {
    enum Kind : quint8 { Point, Line, Area };
    qint64 featureId = 0;
    quint8 layer = 0;        // 0=节点 1=way 2=relation
    Kind kind = Point;
    LabelClass cls = LabelClass::Poi;
    quint8 minZoom = 0;
    qint16 rank = 0;
    int source = -1;         // 指向 MapScene::features 或 points 的下标
    QPointF anchor;          // 面：pole of inaccessibility；点：坐标；线：预留
    QRectF bounds;           // lon/lat 包围盒，用于粗筛
    QString text;
};
```

`MapScene` 新增：

```cpp
QVector<LabelCandidate> labels;
QVector<QVector<int>> labelCells;   // 与 featureCells 同尺寸（GridSize²）
```

`labelCells` 的单元内容是该格内的候选下标；超出 64 格的大型要素与其他大要素一样
走 `largeFeatures` 式的共享列表（本次实现用 `labelLarge`）。

## 5. 名称抽取规则

回退链：`name:zh` → `name` → `name:en` → `ref`。

- `name` 在 OSM 惯例中是本地语言，中文数据里通常已是中文；`name:zh` 优先是为了
  兼容「`name` 是藏文/英文、另有中文名」的数据。
- `ref` 只用于道路（`highway=*`）且 `name` 缺失时（如 `G318`），避免建筑/POI
  把编号当名称显示。
- 空串、纯空白、只有一个数字的名称一律丢弃。

## 6. 类别与样式

| 类别 | 判定 | 锚点 | 字号@1x | minZoom | rank |
|---|---|---|---|---|---|
| City | `place=city` | 点 / 面心 | 20 | 3 | 1000 |
| Town | `place=town/county/district` | 点 / 面心 | 16 | 8 | 900 |
| Suburb | `place=suburb/quarter/neighbourhood/village` | 面心 | 13 | 11 | 820 |
| MajorRoad | `highway=motorway/trunk/primary/secondary/_link` | 沿线 | 13 | 11 | 700 |
| Water | `natural=water`、`water=*`、`waterway=riverbank` | 面心，斜体蓝 | 12 | 12 | 720 |
| Waterway | `waterway=river/canal/stream` | 沿线，斜体蓝 | 12 | 12 | 700 |
| MinorRoad | 其余 `highway=*` | 沿线 | 12 | 14 | 500 |
| Land | `landuse` / `leisure` / `natural=wood…` | 面心 | 12 | 13 | 450 |
| Building | `building=*` | 面内点 | 11 | 16 | 350 |
| Poi | `amenity` / `shop` / `tourism` / `office` / 车站 | 点 8 向 | 11 | 16 | 300 |

`minZoom` 是**等价 OSM z 级别**，不是画布的 `zoom` 倍数。换算写在
`labelLevelOfDetail()`：`z = log2(360 / (256 × 每像素经度度数))`，其中每像素度数
取自 `transform.m11()`。这样同一套阈值在城区文件和省域文件上表现一致——画布
`zoom=1` 在 3km 城区约等于 z16（显示 POI 合理），在 400km 省域约等于 z9
（只显示城市名）。

帧级评分（在 rank 基础上修正，`QFontMetrics` 已知时计算）：

```
score = rank * (1 + log10(max(1, pixelExtent))) / (1 + textLen / 12.0)
```

面积要素用像素面积开方、线要素用像素长度、点要素用 1，统一成「尺度」。
名称越长越吃亏，避免长名字挤掉相邻的短名字。

## 7. 锚点几何

### 7.1 点要素

锚点即节点坐标。候选位置 8 向（右、左、上、下、右上、右下、左上、左下），
偏移量为 `图标半径 + 间隙`。POI 无图标时按 4 向处理。候选顺序固定，
保证同一帧多次渲染结果一致。

### 7.2 线要素（观感的核心）

世界坐标路径先经 `transform` 映射到屏幕，然后：

1. 沿折线按 **4 逻辑像素** 步长采样，记录累计弧长与切线角。
2. 滑窗搜索：从每个采样点起，向后累加字符宽度直到文字宽度；窗口内切线角
   最大变化 ≤ 30° 且窗口长度足够 → 该窗口可用。
3. 起点从采样点里按等间隔取，最多试 24 个起点，取「评分最高」的窗口（评分 =
   居中程度 - 角度变化惩罚）。找不到就退化为「不旋转的短段」，再不行就丢弃。
4. 绘制时逐字 `drawText`：每个字的基线点由窗口内的弧长插值得到，角度取该处
   切线角；转角超过阈值的相邻两字之间断开（更接近 OSM 的断词效果）。

长度超过 250 逻辑像素的道路，在视口内**重复标注**：每 250px 再放一个，但只有在
首个标注成功且后续位置不冲突时才放。

### 7.3 面要素

优先用 **pole of inaccessibility**（Mapbox polylabel）：四叉细分 + 优先队列，
找多边形内「离边界最远」的点。质心对凹多边形会跑到外面——这是截图里细长地物
（如「西藏军区机关」那种院落）最容易出的问题。

快速路径：先测 `path.contains(boundingRect.center())`，命中即用（矩形建筑、规整
行政区的命中率很高）；未命中才跑 polylabel，迭代上限 32 次或精度达到
`max(width, height) * 0.01`。

放置判定额外要求：**文字框中心必须落在多边形内**，否则这个候选位置作废。

## 8. 放置算法

### 8.1 碰撞网格

屏幕空间 uniform grid，cell 32 逻辑像素；每帧清空。格子内容是被占用的
`QRect`（已放置的标注框、POI 图标框）。查询一个候选框只需遍历它覆盖的格子。
用扁平 `QVector<QRect>` 存矩形、`QVector<QVector<int>>` 存格子→矩形下标，
避免每个 `QRect` 单独分配。

### 8.2 贪心流程

```
candidates := 视口内、zoom 达标的候选
对每个候选：算屏幕锚点、文字度量、候选位置列表、score
按 score 降序排列
for each candidate:
    for each 候选位置:
        if 完全在视口内 and 不与已占矩形相交 and (面：中心在多边形内):
            占用、记入结果、break
    都不行 → 丢弃
```

允许标注压在道路线/面填充之上（OSM 也如此，靠 halo 保证可读），但**不允许压在
其他标注或 POI 图标上**。

### 8.3 稳定性

拖动画布时标注跳动比不显示更难受。两个约束：

1. 候选顺序按 `(score, featureId)` 全序排列，不依赖空间查询返回顺序（网格查询
   的顺序随视口平移变化）。**已实现**。
2. `MapRenderFrame::placed` 回传上一帧结果，下一次放置时对同一 `featureId`
   优先尝试上一帧的位置（偏差 > 4px 则重新搜索）。该逻辑需要跨帧状态，
   `renderMapFrame` 是纯函数，状态需由 `MapRenderWorker` 持有。**尚未实现**，
   见 §13。

## 9. 绘制

- 坐标系：所有图层绘制完成后 `painter.setWorldTransform(QTransform())`，之后全部
  按逻辑像素绘制。
- 文字以**精灵**形式绘制：每个 `(style, pixelSize, dark, text)` 组合预渲染成一张
  带 halo 的 ARGB 图，缓存于 `thread_local QCache`（上限 2048 条）。绘制时只
  `drawImage(baseline + sprite.offset, sprite.image)`。
  不用逐帧 `addText + strokePath` 的原因见 §12 实测：那是标注开销的大头。
- 沿线：逐字 `translate / rotate / drawImage`。精灵自带 halo，因此不存在
  「后一个字的白边压掉前一个字笔画」的问题。
- Halo 宽度：字号 11–13 用 2.2–2.6px，16+ 用 3.0–3.4px；夜间主题 halo 用深色
  （不是白色），否则深色底上一圈白边发光刺眼。
- 子像素对齐：`std::floor(v) + 0.5`，否则 11px 中文发虚。
- 字体：`setPixelSize(px * dpr)` 而非 `setPointSize`——后者会再乘一次 DPI，
  125% 缩放下字号失控。字体族队列 `"Microsoft YaHei UI", "Noto Sans CJK SC", sans-serif`。

## 10. 性能预算

| 项 | 预算 | 实现取值 |
|---|---|---|
| 视口候选 | ≤ 3000 | 网格查询（超出按 `labelLarge` 兜底） |
| 参与排序 | top 600 | `std::sort` 全量排序（候选已被 LOD 过滤到千级以内） |
| 实际放置 | ≤ 200 / 帧 | `LabelPlacementOptions::maxLabels` |
| 放置 + 绘制 | ≤ 3ms | 1.4ms / 28 个标注（Release，见 §12） |
| 精灵缓存命中 | > 95% | `thread_local QCache<QString, TextSprite>` |

首帧字体加载会造成明显卡顿，`main` 启动时预热一次度量。标注 pass 放在最后，
中途检查 `obsolete(request)` 直接放弃，不阻塞下一帧。

## 11. 接口改动

| 位置 | 改动 |
|---|---|
| `MapScene` | `+ QVector<LabelCandidate> labels`、`+ QVector<QVector<int>> labelCells`、`+ QVector<int> labelLarge`、`+ queryLabels()`、`+ static cellsFor()` |
| `MapRenderRequest` | `+ LabelPlacementOptions labelOptions` |
| `MapRenderFrame` | `+ QVector<PlacedLabel> placed`、`+ qsizetype labelCandidates` |
| `prepareMapScene` | 末尾调用 `buildLabels(scene, cancel)`，其返回值即取消信号 |
| `renderMapFrame` | 末尾新增绘制 pass（跨图层共用一个 `LabelPlacer`） |

`LabelPlacer::addScene(scene, layers)` 不再接收 zoom 参数：LOD 由构造函数从
`transform` 算出，避免调用方把「画布放大倍数」误当缩放级别传进来。

`PlacedLabel` 只带屏幕几何与文字（`rect`、`anchor`、`angle`、`glyphs`、
`glyphAngles`），不带 `QPainterPath`，保证跨线程回传廉价。

## 12. 实测记录

测试数据 `build/demo_city.osm`（`scripts/gen_label_demo.py` 生成：27 条带名道路、
约 15 栋带名建筑、16 个 POI、2 个水面），视口 1400×900。

| 场景 | 候选 | 放置 | 几何耗时 | 标注耗时 | 整帧 |
|---|---|---|---|---|---|
| 全图（z≈15.5） | 29 | 28 | 8.1ms | 1.4ms | 9.5ms |
| 放大 1.6×（z≈16.2） | 44 | 43 | 11.9ms | 3.2ms | 15.1ms |

优化前同一场景的标注耗时为 9.2–10.3ms（逐帧 `addText + strokePath`），改成精灵
缓存后降到 1.4–3.2ms，占整帧比例从 50% 降到 15% 左右。Debug 构建下整体约为
Release 的 5–6 倍，调试时不要拿它判断性能。

## 13. 已知限制

- 不支持标注框的多边形（pitch/rotation 下的地图）——当前视图始终正北朝上。
- 沿线标注只做旋转不做字形弯曲，急弯处与 OSM 观感略有差别。
- 长道路**不重复标注**（OSM 会每隔一段再放一个同名标注），整条路只出现一次。
- 跨帧位置复用（hysteresis）未实现，快速拖动时标注可能小幅重排。
- `place` 类面要素的标注不随多边形形状排布（只取内部点）。
- 同一要素只显示一个名称（不支持 `name` + `ref` 并排，如「江苏路 G318」）。
- 不绘制 POI 图标，点标注只有文字；为图标预留的间隙（`gap = 4`）已经留好。
- 南北向道路的竖排字序取决于路径绘制方向，同一批数据中可能出现「从下往上」与
  「从上往下」两种朝向。
- 语言回退链固定，未接入界面语言设置。
