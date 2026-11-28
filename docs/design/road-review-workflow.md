# 道路匹配、抽样核验与审核统计

这一流程是 `osm_workbench` 的本地核验辅助工具，位于 `scripts/`；不替换四维规则评分，不自动填入人工结论。普通步骤只需 Python 3.10+ 标准库，PBF 预处理另需本机已有 `ogr2ogr`。没有联网、下载或 Git 操作。GUI 质量仪表盘的规则含义不变，核验结果以独立 JSON/HTML 报告交付。

## 分类依据及筛选含义

默认策略见 [`policy.json`](../../data/sample/road-review/policy.json)。参考代码查对了中国测绘科学研究院公开的[基础地理实体技术文件表 A.2（第175页）](https://casm.ac.cn/upload/zgch/202311/20231107/pdf_202311071406019_57723.pdf)：420101/420201/420301 分别为建成国道/省道/县道，420400 为乡道；430200 为快速路，430501/430502 为城市主、次干道。其他参与代码和原始 GB、NAME、RN 字段均保留。

OSM [`highway`](https://wiki.openstreetmap.org/wiki/Key:highway) 按路网功能和重要性分类，与行政等级不一一对应。因此默认仅定义“可比较的公路/城市机动车道路记录”这一宽泛范围，包含 motorway/trunk/primary/secondary/tertiary/unclassified/residential/living_street 及相应连接道路。步道、自行车道、施工道路、track、service 等排除并单列计数；参考中施工、乡村小路、农用路、内部道路等不在清单的代码同样单列。

这只是可编辑的筛选方案，不证明所有入选记录具有相同道路等级，也不把被排除记录判错。尤其 service 和 residential 在不同数据中的表达并不完全相同；扩大任务范围前需审查方案。GB 与 OSM highway 不一致不直接形成属性错误。

## 候选与抽样

输入是同一局部范围内、已裁剪的 WGS84 GeoJSON。仅接受 LineString/MultiLineString；拒绝重复 ID、非法坐标、超出范围的几何和过大的任务。范围经纬跨度分别不超过1°。PBF 预处理只对输出几何裁剪，不对源节点做空间过滤，避免丢失构成道路所需的节点。

匹配用局部球面近似米制坐标、网格索引、等距中点采样和30°方向约束。每条 OSM 路径最多保留3个参考候选，按 OSM 采样支持长度比例、编号提示、已支持部分平均距离等排序。候选半径默认100米，步长20米；**100米仅是搜索半径，不是位置合格阈值**。距离均值只涵盖有支持的部分，不是 RMSE。

名称提示只做 Unicode NFKC、大小写和空白规范化；不删除“路/街/大道”等名称组成部分，不自动认定别名。名称相同和编号重合都只是提示。主辅路、平行车道、立交、道路分段与一对多候选须审核。

抽样层为 `OSM highway / 无候选、单候选、多候选`，默认每层最多5条。按固定种子和 OSM ID 的哈希排序作层内不放回抽样，样本不足时全取。保存每层总体数、抽样数和所有候选。样本单位是**裁剪后的 OSM way 记录**，不是独立实体道路；同一条命名道路可能有多个 way。

## 操作流程

所有输出使用新目录/新文件，禁止覆盖旧结果。以下 `D:/...` 是本轮数据位置示例，可自行换到新的任务目录。`python` 应指向本机可用 Python。

1. **从 PBF 准备局部道路**，保留来源、命令和 SHA-256。GDAL/PROJ 路径来自本机安装，不能混用其他软件的 PROJ 数据库。

```powershell
python scripts/prepare_review_osm.py --input data/hubei260926/hubei-260926.osm.pbf --ogr2ogr D:/QGIS/bin/ogr2ogr.exe --policy data/sample/road-review/policy.json --provenance D:/Codex/Downloads/hubei-reference-20261113/wuhan-pilot-20261122/provenance.json --output-dir D:/review-new/inputs --proj-data D:/QGIS/share/proj --gdal-data D:/QGIS/apps/gdal/share/gdal
```

2. **生成候选和抽样包**。参考文件仍采用前一轮裁剪出的95条真实参考记录。

```powershell
python scripts/road_review.py prepare --osm D:/review-new/inputs/osm-roads.geojson --reference D:/Codex/Downloads/hubei-reference-20261113/wuhan-pilot-20261122/roads.geojson --policy data/sample/road-review/policy.json --provenance D:/review-new/inputs/provenance.json --output-dir D:/review-new/bundle
python scripts/road_review.py page --bundle D:/review-new/bundle/bundle.json --output D:/review-new/bundle/review.html
```

3. **进行审核**。打开离线 `review.html`，逐条查看红色 OSM 路段、蓝色参考候选及其名称/编号。也可把 `review-map.geojson` 加载到 QGIS，通过记录 ID 核对。确认对应参考后填写审核人、证据来源、日期与理由；日期不知道就留空，不用文件修改日期替代。可导出 CSV，关闭页面前须保存；建议保存到本轮 D 盘目录。已有 CSV 可导入页面继续填写。页面无需网络或外部脚本。

也可直接编辑 `review.csv`。只改下面7列，其余列保持原值：

| 列 | 填写方式 |
| --- | --- |
| matched_reference_id | 确认对应的 `reference:ID`；不限于前三名，但必须在该包的参考数据中。不能确认时可留空 |
| position_status | pending / correct / incorrect / unknown，分别为待审核、符合要求、不符合要求、无法判断 |
| name_status | 同上；无法确认别名、改名时间或对应道路时填 unknown |
| reviewer | 审核人；仅待审核行可留空 |
| evidence_source | 可追查的具体资料/图层/影像/调查记录，不能只写“程序判断” |
| evidence_date | YYYY-MM-DD；确实未知可留空 |
| reason | 判断依据或无法判断原因 |

默认 `positionAcceptanceMeters=null`，`positionRule` 为空，因为当前1:25万参考观测日期和位置精度尚未确认。程序禁止在没有预先说明的达标阈值/规则时导入位置 correct/incorrect，离线页面也禁用这两项。名称和无法判断记录仍可审核。位置验收需要先确定参考精度与业务要求，再填写策略并生成新的核验批次，不能为得到高分而随意采用100米。已有审核结果不能套入改变了来源或规则的批次。

4. **导入并统计**：

```powershell
python scripts/road_review.py summarize --bundle D:/review-new/bundle/bundle.json --reviews D:/review-new/bundle/review-completed.csv --output-dir D:/review-new/results-01
```

导入核对包的内容指纹、来源/规则绑定的 batch_id、样本 ID、不可编辑列、重复/漏行、状态枚举、有效参考 ID、日期和审核依据。旧批次或不同判定规则的 CSV 不可混用。拒绝请求不会写出成功结果。CSV 导出对可能成为电子表格公式的文本作转义；HTML 使用安全文本输出。

## 指标的解读

位置、名称分别统计 correct/incorrect/unknown/pending。

- 可判定样本通过比例 = correct / (correct + incorrect) × 100%。
- 可判定样本占比 = (correct + incorrect) / 全部抽样记录 × 100%。
- 无可判定样本时通过比例是 null / N/A，不是0%。unknown 和 pending 不算正确，也不算错误。

样本中各层抽样比例可能不同，报告的原始样本比例**不是总体加权估计**；未计算湖北全省准确率或总体置信区间。程序不把手工填写等同于独立审计，输出 `provinceInferenceSupported=false` 和 `independentlyAuditedTruth=false`。待有完整审核结果、抽样设计和独立证据后再扩展总体推断。

## 本轮实际产物与验证

`D:/Codex/Downloads/hubei-reference-20261113/road-review-20261122` 下保留 `inputs/`、正式 `bundle-v2/` 和 `pending-report-v2/`。入口为 `bundle-v2/开始核验.html`，CSV 为 `bundle-v2/review.csv`。较早的 `bundle/` 是中间产物，本轮交付使用 `bundle-v2/`，其中 CSV 含 batch_id。

局部 PBF 导出8214条道路记录；按策略保留3599条 OSM 和95条参考。排除记录按 highway 分类保存，其中 service 2289、footway 1764。候选分布：无候选2327、单候选836、多候选436。共31个抽样层、151条样本，全部初始为 pending。

新增 `tests/test_road_review.py` 的19项测试通过，既有 `test_quality_validation.py` 的10项回归通过；真实 PBF→GeoJSON→候选→抽样→空审核结果导入流程成功。页面脚本通过 Node 语法检查；CSV 导出/解析通过包含中文、引号和多行文本的往返检查。尚未进行原生浏览器逐项点击验收，也未把合成测试标签写入真实样本。此轮未改变 C++ 评分核心，因此未重复上一轮已通过的37目标 CTest。

## 已执行的资料审查（2026-11-22）

随后已对151条样本填写资料审查结论并通过正式导入工具统计，不再全为 pending。审核人为 `Codex资料审查（非外业/实地测量）`；不冒称人工外业核验。对同名候选和存在名称边界歧义的记录生成并逐张检查了3张叠加图；其余按缺名、无对应参考、参考缺名或对应关系不确定等证据缺口填写具体理由，没有把程序候选直接当成通过。

独立文字证据包括武汉交管部门[2026-01-15严管路段名称及起止点](https://gaj.wuhan.gov.cn/zwgk_12/zcfg/tzgg/202601/t20260115_2712143.html)和武汉交通局[2026-11-18公交567/587线路公告](https://jtj.wuhan.gov.cn/jtzx/gjxldz/202611/t20261118_2881409.shtml)。原始网页直接保存于 D 盘 `evidence-review/`，记录 SHA-256；官方发布日期与实地观测日期分开处理，没有把发布日期填成观测时间。

最终 `evidence-review/review-completed.csv` 含151条记录：名称资料核对通过12条（涉及8个不同名称），无法判定139条；位置151条均无法判定；pending为0。名称可判定子集通过比例12/12=100%，但可判定样本仅占12/151=7.95%。**这不代表151条样本、武汉或湖北准确率100%。** 原始分层样本中的可判定子集有明显选择限制，不作总体加权估计或置信区间。

`osm:127025407` 位于武珞路/旧参考“珞瑜路”的名称边界附近，同名候选支持仅约50%，保留 unknown。官方资料使用“珞喻路”，证明不能直接把旧参考中的“珞瑜路”当成正确拼写去扣 OSM 分；当前证据不足以对交界处的具体命名范围下结论。

12条已核对名称记录对旧参考的支持部分平均距离范围约1.71–81.35米，样本中位数约63.43米。这些只是与概括过的旧参考之间的几何差异，不是 OSM 对实地真值的位置误差或 RMSE。观测日期、位置处理和坐标近似的不确定性未消除，因此没有填写位置 correct/incorrect，也没有为了生成百分比而补设100米阈值。

最终报告为 `evidence-reviewed-results-v2/review-results.html` / `.json`，保存每条记录的结论、审核人、证据和理由。已再次运行19项核验测试并通过，真实审核 CSV 导入成功。旧的 `pending-report-v2/` 保留作中间记录；查看已执行结果应使用 `evidence-reviewed-results-v2/`。
