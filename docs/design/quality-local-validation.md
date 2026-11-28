# 四维评分的本地复核与未完成项

这份流程以现有本地源码和数据为基础；脚本不联网、不执行 Git、不修改输入。验证通过证明相应用例和数据上的程序行为，不能承诺所有输入均无缺陷，也不能替代现实真值核验。

## 可复现的评分与参数敏感性

CLI 新增 `--quality-at`，接受带时区、精确到秒或毫秒的 ISO 时间。时区等价的时间归一为同一 UTC 时点；非法日期、缺少时区或无效偏移返回 2，并保留已有报告。不指定时继续使用检查完成时的当前时间。此选项只固定评价时点，不改变 OSM 元素最后修改时间或外部资料的观测日期。

```powershell
osm_cli.exe data/hubei260926/hubei-260926.osm.pbf --quality-profile roads --quality-at 2026-11-13T00:00:00Z --quality-report build/hubei-fixed.json
```

`scripts/quality_validation.py` 使用 Python 3.10+ 标准库，无需另装 Python 包。请把下列 `python` 替换成本机可用的 Python，并保证 CLI 的 Qt/GEOS 运行库可找到。

```powershell
python scripts/quality_validation.py pbf-header data/hubei260926/hubei-260926.osm.pbf --output build/hubei-header.json
python scripts/quality_validation.py sensitivity data/hubei260926/hubei-260926.osm.pbf --cli build/quality-release/Release/osm_cli.exe --at 2026-11-13T00:00:00Z --output-dir build/hubei-sensitivity-new-run
python -m unittest discover -s tests -p test_quality_validation.py -v
```

输出目录须是新的目录，头部报告也不得覆盖既有文件；失败时不会生成表示成功的 `sensitivity.json`。已生成的中间日志保留供定位失败。每轮半衰期调用正式 CLI，不从时间分段粗略估算时效分数。默认运行 180、365、730 天，可用 `--half-lives` 指定 1–12 个不同正数；每次 CLI 默认超时 600 秒。

每个半衰期包含 10 种权重情景：当前配置、四维等权、逐个维度的权重乘 0.8 / 1.2，再按可评估维度归一化。脚本用 JSON 原始精度重算总分，核对比例子指标与分母、维度均值、时间分布之和、可评估维度数量，以及新报告的引用分类计数；还要求改变半衰期时非时间检查保持一致。记录命令、源数据/CLI/报告 SHA-256，运行前后核对源数据与可执行文件指纹。

`testedTotalRange` 只是这 10 种权重情景的取值范围，不是置信区间，也不是所有可能参数的极值。`parameterCalibrationCompleted=false`、`externalTruthVerified=false` 明确保持未校准、未完成真值核验。规则分数较高不能用来自动选出“最佳”权重或半衰期。可执行文件指纹也不替代完整的依赖版本和机器环境记录。

## 缺失引用的下一步证据

评分核心增加 `current.referenceDiagnostics`，每类保存完整检查次数、缺失次数和最多 20 条缺失引用样例：

| 父对象 → 目标对象 | 意义 |
| --- | --- |
| way → node | 道路/其他路径引用的节点不在当前文件 |
| relation → node | 关系的节点成员不在当前文件 |
| relation → way | 关系的路径成员不在当前文件 |
| relation → relation | 关系的子关系不在当前文件 |

四类检查数/缺失数之和必须分别等于原引用子指标的检查数/失败数；同一目标被多次引用仍按出现次数计数。样例按父 ID、目标 ID 的字典顺序保留最小的 20 次引用，避免哈希表遍历顺序改变样例。样例中的 `parentId` / `targetId` 使用十进制字符串，避免查看器把 64 位 ID 转为浮点数后丢失精度。`samplesTruncated` 标记样例截断，计数不截断。这些是诊断样例，不是随机抽样或统计代表性样本。

GUI/HTML/CLI 的评分依据显示四类缺失次数，JSON 附对象 ID。分类不改变四维公式，不给缺失引用恢复分数，`causeVerified=false`。找到上游同 ID 也不直接证明裁剪导致缺失。

头部核查根据 [OSM-binary HeaderBlock](https://github.com/openstreetmap/OSM-binary/blob/master/osmpbf/osmformat.proto) 与 [Blob 定义](https://github.com/openstreetmap/OSM-binary/blob/master/osmpbf/fileformat.proto) 读取声明快照、复制序号/URL、生成程序和外包框。只支持 raw/zlib 头部，设置长度和解压限额；不把文件名或外包框当作快照证据或完整多边形。它只检查首块，不代替现有全文件解析器；元数据也不是来源真实性的独立证明。

[Geofabrik 官方技术说明](https://download.geofabrik.de/technical.html)说明跨边界的路径和 multipolygon 会保持完整。因此不能把湖北的全部缺失引用套用 `simple` 裁剪解释。需要先根据分类定位具体父对象，再核对**同快照上游、当时的提取多边形、真实提取策略和关系类型**；拿不到证据就保留未知。当前日期的边界或最新上游文件不能无条件解释旧快照。既有离线清单仍按[提取证据规则](quality-evidence.md)保守处理。

## 三项现实目标的验收门槛

| 目标 | 已具备的程序能力 | 当前仍缺的证据与下一步 |
| --- | --- | --- |
| 湖北现实准确性 | 规则符合率；局部道路外部参考覆盖/匹配偏差模块 | 尚未取得并核验独立、许可可用、坐标/时间/覆盖明确的真实参考。先在可用局部资料的交集中核验道路，不把局部结果外推全省。名称表可支持名称候选核查，不能替代道路几何真值；影像训练切片若无地理配准也不能直接比较。 |
| 真实缺失引用原因 | 四类完整计数、对象 ID 样例、PBF 头部核查；既有边界与上游核对模块 | 继续核对具体 ID 和同快照提取证据，保留无法查明的原因。文件内部不完整与原始 OSM 是否错误是不同判断。 |
| 参数是否适合任务 | 固定评价时点；真实 CLI 半衰期实验；权重扰动与算术交叉检查 | 仍缺按业务目标审核的样本和参数取舍依据。先定义任务关心的错误及误报/漏报成本，覆盖城区/乡村及道路类别审核样本，再比较容差、半衰期和权重；不能通过把参数调到高分来声称完成校准。 |

参考资料获取与程序实现分别验收。资料链接能访问、来源写着“独立”、自动测试通过，都不足以单独证明全省现实准确率。未闭合项保持“未核验”，不报告估造的真实百分比。
