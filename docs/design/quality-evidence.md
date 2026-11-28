# 离线道路参照与提取证据

提供道路参考比较与缺失引用提取证据核对，通过 JSON 清单加载，路径相对清单目录解析。默认 `offline-evidence-1` 独立展示；显式设置 `roadReference.scoreAccuracy: true` 后，使用 `offline-evidence-2-reference`，以道路参照符合率替换准确性维度、重算参考总分。两者均不修改源文件、不访问在线服务。参照评分和全图幅处理见[道路参照评分](reference-road-scoring.md)。

## 使用与样例

质量仪表盘的「导入外部道路参照…」支持现有评分清单和 WGS84 道路线 `.geojson` 文件（最大 32 MiB）。直接导入时输入确认过的西、南、东、北覆盖范围，程序划分为最大 0.5° × 0.5° 的对齐网格并保存配置。选择全部覆盖范围或一个分块，再设置匹配容差后运行检查。同一份道路文件在单次核验中只读取并解析一次，各分块仍按容差查询边界邻域。下次可直接打开生成的清单。直接导入将观测日期与来源独立性标为未核验，报告给出参照符合率。更大的数据可先用准备脚本生成分块清单。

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
| source / observedAt | 非空来源说明；带时区的 ISO 观测时间。确实未知时，显式设 `observedAt: null` 和 `observationDateStatus: "unknown"`，不得以下载或元数据修改日期代替 |
| independent | 布尔值，来源是否独立于 OSM；用户声明，程序不自动审核 |
| crs / coverage | EPSG:4326；[西,南,东,北]，纬度 ±75°，经纬跨度各 ≤1° |
| toleranceMeters | 默认 20，范围 2–100 米；需要根据任务和参考精度校准 |
| sampleStepMeters | 默认 5，范围 1–10 米，且不超过容差的一半 |
| scoreAccuracy | 可选布尔值，默认 false；true 时将道路参照符合率用于准确性维度 |
| osmHighways | 可选 1–64 项无重复非空字符串数组，限制 OSM 道路类型；未填时包含全部非 no 的 highway |
| sourceMetadata | 可选对象，记录比例尺、坐标转换、日期与筛选依据，随报告显示 |
| regions | 可选 1–512 个对齐、不重叠矩形的数组，每项仅允许 id/path/coverage；与顶层 path/coverage 互斥。统一评分参数设置在顶层，每块路径包含容差宽度的邻域参照 |

双方道路按声明矩形使用球面局部等距圆柱近似换算米制坐标，按线段中点等长度加权采样。空间网格筛选容差内候选，要求方向差 ≤30°，反向视为同向。可按 osmHighways 筛选 OSM 类型；缺失相邻节点的线段跳过，不跨空缺连线。分块采用容差宽度的匹配邻域，累计分母时仅计算块内道路，共享边界线只计一次。目前没有车道级一对一匹配、功能等级等价判定或建筑/POI 参照核验。

观测日期默认按已知日期校验，也可显式填写 `observationDateStatus: "known"`。未知状态必须配 null；矛盾的日期/状态、缺失日期却不声明未知、无效时间或其他状态均拒绝。未知日期不影响空间采样，但结果显示“未知（未核验）”，只能作时间未对齐的空间参考比较。坐标转换、参考概括程度和道路类型差异也需写入来源记录，不能由高覆盖率推出同年真实准确率。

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

`current.externalEvidence` 保存算法版本、清单/参考文件 SHA-256、来源时间、声明状态、范围、参数、结果与局限，整体 fingerprint 用于前后比较。HTML/GUI 转义外部来源文本。`accuracyEvidence.referenceVerified` 始终为 false，表示未独立核验实地真值；是否参与总分须查看 `affectsRuleTotal`、`scoreAccuracyRequested` 和 `accuracyEvidence.kind`，不能由 referenceVerified 推断。

未配置时沿用原评分，外部评价显示未配置/未评估；明确配置但读取/坐标/几何错误、取消或超限时整次评分报错，报告失败保留已有文件。清单 ≤1 MiB、道路参考 ≤32 MiB、边界 ≤4 MiB；每侧 ≤100 万拆分线段、200 万采样点、5000 万候选比较，超限需缩小区域。

2026-11-22 已使用用户从天地图下载的 1:25万公众版 LRDL 道路开展武汉局部试验，正式 CLI 三组容差运行成功，见[验收记录](../reports/quality-scoring-validation.md)。参考观测日期未知，坐标变换精度及道路类型匹配尚未校准，因此这只是局部空间参考比较。湖北全省现实准确性验收仍需核验参照的覆盖、时间与精度；提取原因核查还需对应真实边界、策略和上游快照。人工样例不替代实际核验。
