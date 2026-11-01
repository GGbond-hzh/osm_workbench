# 离线道路参照与提取证据

`offline-evidence-1` 提供两个可选模块：道路参考覆盖/位置偏差评价、缺失引用的提取证据核对。通过一个 JSON 清单加载，路径相对清单目录解析。结果独立展示，不改变四维规则总分，不修改源文件，不访问在线服务。

## 使用与样例

GUI 导入 OSM 后，在质量仪表盘“评分方案与参数…”的“外部评价证据”选择清单，再重新检查。结果显示在评分依据并进入 HTML/JSON 报告。工程按图层保存清单路径，优先相对工程目录；不复制参考文件、不缓存结果。换参数清除基线，证据文件内容变化通过指纹阻止与旧基线直接比较。

```powershell
osm_cli.exe data/sample/quality-evidence/input.osm --quality-evidence data/sample/quality-evidence/manifest.json --quality-report build/evidence-report.json
```

样例**全部人工合成**：道路两个覆盖率应各 100%，已匹配平均偏差 0 米；缺失引用 5 次、边界外节点引用 2 次、可由声明 simple 提取解释 2 次、未知 3 次。只验证算法和流程，不代表湖北数据的实际质量。

## 清单字段

完整清单见 [manifest.json](../../data/sample/quality-evidence/manifest.json)。`format` 为 `osm-quality-evidence`、`version` 为 1；`roadReference`、`extraction` 至少一项。

| roadReference 字段 | 要求 |
| --- | --- |
| path | GeoJSON FeatureCollection，仅 LineString/MultiLineString，无旧式 crs 字段 |
| source / observedAt | 非空来源说明；带时区的 ISO 观测时间 |
| independent | 布尔值，来源是否独立于 OSM；用户声明，程序不自动审核 |
| crs / coverage | EPSG:4326；[西,南,东,北]，纬度 ±75°，经纬跨度各 ≤1° |
| toleranceMeters | 默认 20，范围 2–100 米；需要根据任务和参考精度校准 |
| sampleStepMeters | 默认 5，范围 1–10 米，且不超过容差的一半 |

双方道路裁剪至声明矩形，使用球面局部等距圆柱近似换算米制坐标，按线段中点等长度加权采样。空间网格筛选容差内候选，要求方向差 ≤30°，反向视为同向。输入非空且非 no 的 highway 路径参与；缺失相邻节点的线段跳过，不跨空缺连线。目前没有道路等级过滤、车道级一对一匹配或建筑/POI 核验。

- `referenceCoveragePercent`：参考长度中，采样位置存在容差内且方向相符 OSM 线段的长度比例 ×100。
- `osmAgreementPercent`：反向匹配长度占输入道路长度的比例 ×100。
- `matchedOsmMeanDistanceMeters`：只在已匹配输入道路部分按长度加权的最近距离均值，需结合匹配覆盖解读。
- 无参考长度时两种比例均 null，状态 not-assessed；有参考而没有输入道路时参考覆盖为 0、反向比例 null；无匹配时平均距离 null。

**距离为近似米值，未做椭球投影精度校准**，高纬或大区误差增加；超范围拒绝执行。长度按输入线段累计，不是并集长度或唯一地物数量；参考重叠/重复须预先清理。统一类型、时间和道路表达后再比较，阈值附近的短片段有采样误差；平行车道、立交和不同精度会影响匹配，未匹配不自动认定 OSM 错误。不提供属性真实性、歧义概率或统计置信区间。

| extraction 字段 | 要求 |
| --- | --- |
| boundaryPath / crs | EPSG:4326 GeoJSON Polygon/MultiPolygon 或单个 Feature，支持孔洞，需 GEOS，不跨日期变更线 |
| upstreamPath / source | 上游 XML/PBF/OSMX 路径；非空来源说明 |
| strategy | simple / complete_ways / smart / unknown |
| inputSnapshotUtc / upstreamSnapshotUtc | 带时区的快照时间，用户声明，不用元素最后编辑时间冒充快照时间 |

按类型和 ID 流式保留目标上游对象，避免整个省级上游常驻内存；读取和解析仍需遍历上游，不承诺瞬时完成。原始缺失数按引用出现次数统计并保留。上游节点与完整提取多边形比较，边界上的点视为内部，孔洞中视为外部。

仅策略为 simple 且声明快照相同时，边界外节点引用计入 `explainableByDeclaredSimpleExtraction`。这表示与声明规则相符，**不是独立审计确认的唯一原因**；边界来源、快照和策略仍需核验。不同时间、其他策略、上游不存在或无法定位的对象保持未知。缺失路径/关系只核对上游存在性，不递归推断空间归因，不自动修复或恢复引用分数。

## 报告与失败处理

`current.externalEvidence` 保存算法版本、清单/参考文件 SHA-256、来源时间、声明状态、范围、参数、结果与局限，整体 fingerprint 用于前后比较。HTML/GUI 转义外部来源文本。`accuracyEvidence.referenceVerified` 继续为 false，表示四维总分仍为规则评分。

未配置时沿用原评分，外部评价显示未配置/未评估；明确配置但读取/坐标/几何错误、取消或超限时整次评分报错，报告失败保留已有文件。清单 ≤1 MiB、道路参考 ≤32 MiB、边界 ≤4 MiB；每侧 ≤100 万拆分线段、200 万采样点、5000 万候选比较，超限需缩小区域。

湖北真实验收仍需取得范围、时间和精度明确的可用参照，以及输入提取时对应的真实边界、策略和上游快照。人工样例不替代实际核验；后续可增加投影转换、大区分块、道路类别约束、建筑匹配和人工抽样校准。
