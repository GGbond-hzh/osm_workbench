# 天地图道路参照评分

采用用户已有天地图 1:25万公众版 LRDL 道路，明确评价“相对于这份参照的道路几何符合程度”。该模式已经接入 `scoreQuality`、GUI 评分表与 HTML/JSON 导出，参与四维参考总分；原来的合法性检查独立保留。

## 评分口径

准确性 = 匹配的 OSM 道路长度 / 可评估 OSM 道路长度 × 100%。容差内且方向差不超过 30°的最近参照线段视为匹配，反向允许。按不超过 5 米的线段中点采样估计匹配长度。20、50、100 米用于参数对比，属于项目规则，不是国家标准要求或数据标称位置精度。容差越大通常越容易匹配，也越可能匹配邻近的其他道路。

多个区域按匹配长度与可评估长度分别求和后相除，**不平均各块百分比**。无参照或无符合筛选条件 OSM 道路时准确性为 N/A，不回退为原来的接近 100 分的合法性分数。无参照块的 OSM 长度单列为未评估，排除出准确性分母。缺失相邻节点的线段跳过并保留诊断。

准确性仅覆盖指定区域的筛选道路；其他三个维度保留原先整份输入的评价范围。因此启用参照评分后，`provisional` 为 true，报告明确为范围受限的参考总分。`availableWeightPercent` 是维度权重覆盖，不能解读成空间覆盖率或统计置信度。

## 配置与接口

在原证据清单 `roadReference` 中设置：

```json
{
  "scoreAccuracy": true,
  "osmHighways": ["motorway", "trunk", "primary", "secondary", "tertiary", "residential"],
  "toleranceMeters": 100,
  "sampleStepMeters": 5
}
```

此片段需与完整清单中的来源、日期、坐标、路径与范围字段一起使用。未知观测日期仍显式设为 `observedAt: null`、`observationDateStatus: "unknown"`。完整筛选规则见 `data/sample/road-review/policy.json`；宽泛机动车道路筛选不等于双方道路功能等级一一对应。

GUI：导入湖北 PBF → 质量仪表盘 → 评分方案与参数 → 外部评价证据 → 选择生成的 manifest-100m.json → 检查并生成评分。程序按图层保存清单路径，改变参数后建立新基线。旧评分不会自动视为新评分。

CLI 沿用 `--quality-evidence`。报告版本为 `osm-quality-5-reference`，默认不启用的既有规则模式仍为 `osm-quality-4`。新字段：

- `accuracyEvidence.kind: reference-road-conformance`，保留范围、筛选、容差和公式。
- `accuracyEvidence.intrinsicRuleChecks` 保存原坐标、路径节点序列与已知线段合法性分数及全量计数。
- `externalEvidence.affectsRuleTotal: true`；`roadComparison.scoreAccuracyRequested: true`。
- `matchedOsmLengthMeters`、`assessedOsmLengthMeters` 是准确性分子、分母。
- `inputRoadCoverage` 用统一逐段球面近似计算图幅对当前输入道路的覆盖，另列范围外长度；不是湖北行政面积覆盖。
- `regions` 保留每块结果和参考文件 SHA-256，整体指纹变化阻止与旧基线直接比较。

## 本地已有文件的处理

`scripts/prepare_tianditu_reference.py` 使用已安装的 GDAL Python 读取用户 ZIP，不下载依赖。校验已有检查记录中的原 ZIP SHA-256，按 GB 代码筛选道路，去除完全相同几何，记录全部代码计数。将自定义 CGCS_2000 按 EPSG:4490 解释后转换到 WGS84；转换是精度未知的近似操作。以合并后的所有参照道路生成各块文件，避免图幅缝两侧缺少候选。

默认每图幅划分 4×4 网格，22 图幅共 352 块，每块 0.375°×0.25°。输出包含 110 米邻域，计算仅按不重叠核心区域累计长度。仅共享一条边的道路由一侧拥有，避免重复累计。程序先建立输入道路包围盒目录，分块时仅遍历相关路径，避免每块扫描全部节点。

`scripts/run_reference_scoring.py` 调用真实 CLI，逐份清单固定同一评价时点，独立复算四维总分与匹配长度比值，核对参照文件 SHA-256，输出 JSON 明细和可浏览 HTML 汇总。处理前后校验输入与程序 SHA-256，不进行任何 Git 或网络操作。输出目录必须不存在，避免覆盖以往结果。

```powershell
python scripts/prepare_tianditu_reference.py --inspection D:/path/inspection.json --sheets D:/path/sheets.csv --policy data/sample/road-review/policy.json --output-dir D:/Codex/Downloads/task/reference
python scripts/run_reference_scoring.py --input data/hubei260926/hubei-260926.osm.pbf --cli build/quality-release/Release/osm_cli.exe --manifest D:/Codex/Downloads/task/reference/manifest-20m.json --manifest D:/Codex/Downloads/task/reference/manifest-50m.json --manifest D:/Codex/Downloads/task/reference/manifest-100m.json --at 2026-11-22T00:00:00Z --output-dir D:/Codex/Downloads/task/validation
```

每块仍执行线段、采样点和候选比较上限，不通过截断或降低结果精度来规避超限。数据错误或超限整次评分失败，不导出看似有效的部分总分。

## 尚不能由该结果推断的内容

参照经过 1:25万地图概括，观测日期未知。2019-12-13 是元数据修改日期，不能代替实地调查时间。OSM 的 2026-09-26 声明快照与其不构成已核实的同期对比。没有独立高精度实测基准，无法将符合率称作绝对真值准确率或米级 RMSE。该版本的参照评分不评价建筑、POI 或名称真实性；这些对象不计入道路准确性分母。双线道路表达、时间变化及邻近道路误匹配仍可能影响结果。

方法参考：[天地图数据目录](https://www.webmap.cn/commres.do?method=result25W)、[基础地理信息代码表 A.2](https://casm.ac.cn/upload/zgch/202311/20231107/pdf_202311071406019_57723.pdf)、[OSM highway 分类](https://wiki.openstreetmap.org/wiki/Key:highway)、[FGDC 位置精度说明](https://www.fgdc.gov/csdgmgraphical/dataq/posaccfq.htm)。上述资料支持区分数据等级、道路类别及独立真值核验；本项目的 20/50/100 米容差是自行制定的对比规则。
