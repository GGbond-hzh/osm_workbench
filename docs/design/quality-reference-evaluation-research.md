# 四维评分的参考评价方法与项目适配调研

调研日期：2026-11-01。当前实现基线：`9f3245e`。本文记录已核实的方法、数据适用性和后续实现要求；本文中的外部参考评价、历史饱和度和裁剪原因分类尚未实现，不属于现有 36 个测试目标已验证的功能。

## 现有实现的准确表述

当前版本完成了文件内部规则评分、可配置业务属性完整性、时间新鲜度、清洗比较、报告导出和工程参数持久化。它没有验证地物真实位置、现实地物遗漏率或裁剪缺失原因。通过真实 PBF 运行和自动测试，证明的是实现及流程在相应输入下工作，不能替代对现实准确性的验证。

## 已核实的成熟方法

| 方法与来源 | 实际衡量什么 | 对本项目的用法 |
| --- | --- | --- |
| [ohsome RoadComparison 源码](https://github.com/GIScience/ohsome-quality-api/blob/main/ohsome_quality_api/indicators/road_comparison/indicator.py) | 参考道路中被 OSM 覆盖的长度 / 参考道路总长度；检查参考数据的空间覆盖和日期 | 增加有覆盖范围、来源和日期的道路参考完整性指标；不把覆盖比例称为位置精度 |
| [ohsome BuildingComparison 源码](https://github.com/GIScience/ohsome-quality-api/blob/main/ohsome_quality_api/indicators/building_comparison/indicator.py) | 共同覆盖区的 OSM 建筑面积 / 参考建筑面积；比例可超过 1，存在参考数据遗漏的处理 | 面积比例可作宏观对比，不能代替逐建筑匹配或真实遗漏率；不得简单截断到 100 后宣称完整 |
| [ohsome MappingSaturation 源码](https://github.com/GIScience/ohsome-quality-api/blob/main/ohsome_quality_api/indicators/mapping_saturation/indicator.py) | 拟合历史月度聚合序列，选择模型并评估近期变化趋于稳定的程度；源码要求至少 36 个月，无法拟合时不输出有效结果 | 可提供完整性的内部估计，结果标记为模型估计；单份当前 PBF 和最后修改时间不足以重建历史序列 |
| [Osmium 提取策略](https://docs.osmcode.org/osmium/latest/osmium-extract.html)与[引用完整性检查](https://docs.osmcode.org/osmium/latest/osmium-check-refs.html) | simple、complete_ways、smart 对引用保留的保证不同；引用检查验证文件内是否存在目标对象 | 原始引用缺失继续保留；增加提取来源、边界和上游核对证据，按证据解释原因 |

RoadComparison 的 [query.sql](https://github.com/GIScience/ohsome-quality-api/blob/main/ohsome_quality_api/indicators/road_comparison/query.sql) 汇总预处理表中的 covered / length，按道路中点选择分析区域。它并不是一段接入原始 PBF 即可完成任意两份道路匹配的通用 SQL。本项目还需要实现匹配预处理，不能只复制汇总公式。

ohsome 源码里的业务阈值、覆盖门槛不能直接作为湖北任务的通用标准；本项目需要用抽样核验确定匹配容差和分数映射。

## 湖北参考数据的实际可用性

1. **湖北提取边界已找到。** [Geofabrik 湖北页面](https://download.geofabrik.de/asia/china/hubei.html)提供 `.poly`。但当前提供的边界不等于已经核实了本地 `hubei-260926.osm.pbf` 生产时使用的边界，需记录日期或匹配版本。边界邻近只能作为候选线索，缺失对象没有坐标时不能只据此断定其在区域外。
2. **ohsome 默认道路参照不能直接用于湖北。** 已读取其 [datasets.yaml](https://github.com/GIScience/ohsome-quality-api/blob/main/ohsome_quality_api/indicators/road_comparison/datasets.yaml)，使用 Microsoft Roads。Microsoft 项目协作者明确说明其道路挖掘未覆盖中国大陆、日本、韩国，见 [官方仓库 Issue #23](https://github.com/microsoft/RoadDetections/issues/23)。因此该路线不能作为湖北已具备外部道路真值的证据。
3. **Overture 道路需要检查来源独立性。** [官方说明](https://docs.overturemaps.org/guides/transportation/)明确其主要来源为 OSM，并辅以其他来源。直接比较两个同源结果可能只是交叉核对，不能据此声称独立验证真实准确性；需按具体要素来源筛选并记录来源关系。
4. **中国建筑有公开候选参考。** [East Asian Buildings 作者发布页](https://zenodo.org/records/8174931)提供覆盖中国等东亚区域的建筑矢量数据，页面列出的完整压缩包约 23.1 GB。需要先验证湖北局部覆盖、实际观测年份、坐标、来源独立性和抽样质量，再决定是否采用；尚未下载或实际验证，不称为已核实真值。
5. **存在面向中国城市的研究数据，但格式要核实。** [Evolving Cityscape 原始论文](https://www.nature.com/articles/s41597-025-05971-0)讨论武汉等城市，发布的是约 10 m 的建筑预测栅格。它可作区域统计参考，不能直接当逐栋建筑矢量或米级位置真值。
6. **在线服务存在接入条件。** [HeiGIT 2026-10-08 公告](https://heigit.org/ohsome-2-0-has-arrived/)说明 ohsome 2.0 需要 API key，并宣布旧服务退役时间。采用在线服务须针对当前 API 验证，不能依赖旧文档假定匿名调用仍可使用。也可以设计导入本地历史聚合序列的离线入口。

本轮没有下载这些参考数据。需要下载时直接指定 `D:/Codex/Downloads` 下的任务目录，并先评估局部数据是否足够，避免为了验证小区域直接获取全量大包。

## 适配当前 C++ / Qt 项目的实施要求

### A. 裁剪缺失的证据分类

- 当前 `OsmData::bounds` 可来自文件声明或节点极值；PBF 解析跳过 HeaderBlock，未保存真实提取多边形。文件外包矩形和节点极值都不能替代提取边界。
- 保存边界来源、日期、指纹及提取策略；按对象类型和 ID 与同一快照的上游数据核对，必要时递归解析关系成员。更新日期不同的上游只能作为线索，不能无条件定因。
- 保留文件原始缺失引用总数，另列已确认与提取有关、其他已查明原因、未知三类及证据。找到上游对象并不自动证明它因裁剪缺失，还要核对边界、提取规则和时间一致性。
- 对未知原因保持未确定；不因端点接近边界就删除问题或自动恢复满分。即使缺失可由裁剪解释，当前文件的引用仍不完整，应分别报告文件可用性和来源问题归因。
- 新增测试覆盖边界内外、孔洞、多面、缺失对象无法定位、嵌套关系、快照不一致和没有参照时的回退。

### B. 外部准确性与遗漏评估

- 新增 ReferenceDataset 描述：来源、观测日期、覆盖区、CRS、要素类型、来源独立性、质量说明、文件指纹。报告明确实际评价范围。
- 先在参考覆盖区与待评估区的交集中比较；参考中无相应类型、无有效分母或匹配不可靠时返回 N/A，并保留原因。
- 本项目已有 GEOS `intersection` / `buffer` / `distance` / `area` / `length` / GeoJSON 几何解析能力，但没有完整参考图层匹配流程。`CoordinateTransform` 仅有前置声明，`Geometry::transformed` 尚无定义，不能声称已经支持米制距离评估。
- 道路先统一到适用的米制坐标或明确的大地测量方案，再做空间候选筛选、方向/类别约束和匹配；校准容差并输出匹配覆盖、歧义及距离分布。经纬度平面 GEOS 距离不能直接标为米。
- 项目方案：参考道路覆盖率可用共同区域内参考道路落入 OSM 道路容差缓冲并集的长度 / 参考总长度，避免重复计长；另计算反向覆盖。缓冲重合仅提供匹配线索，不能凭一处相交或最近距离为零就断言整条道路位置准确。
- 建筑补全闭合路径与 multipolygon 几何后，用空间重叠和约束匹配评估参考建筑覆盖；处理拆分/合并与重复对象。匹配后的 IoU、位置偏差、属性一致率与未匹配对象分别呈现，未匹配不立即判为 OSM 错误。
- 先输出原始物理指标、覆盖率及抽样核验结果；评分阈值经验证后再引入，并升级规则版本。规则符合率、模型估计、外部参考核验应保留各自证据类型，不能静默改变已有总分含义。

### C. 缺少外部真值时的估计路线

可新增按区域、主题导入历史月度道路长度或建筑数量/面积序列的入口，检验时间覆盖、异常批量导入、删除与真实建设变化，再做饱和度估计。输出模型适用性和失败状态；不得从当前元素的最后编辑时间推算过去每个月实际存在的地物总量。内部估计有助于发现值得人工检查的地区，不能消除所有现实准确性与遗漏的不确定性。

## 交付状态与下一步

已新增[离线道路参照与提取证据](quality-evidence.md)：参考道路覆盖、反向覆盖、匹配距离，以及声明同一快照/simple 策略下的边界外缺失节点引用核对。以局部球面米制近似和方向约束采样实现，区别于本研究中规划的精确投影/缓冲并集流程；尚未实现建筑匹配、歧义分布及嵌套关系空间归因。人工样例用于算法和 GUI 流程验证，湖北实际参照、真实提取来源与抽样精度仍需验收；不将项目描述为已全面验证现实准确性或完整性。
