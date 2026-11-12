# 坐标转换与投影转换 测试概要

- **测试对象**：OSM Workbench `feature/job3-coord-transform` 分支（第 3 次作业第 1、2 项）
- **测试日期**：2026-11-12（北京时间）
- **测试环境**：Windows 11（10.0.26200）、Qt 6.10.1 MSVC2022_64（debug）、MSVC 14.44.35207、CMake + Ninja（`ninja-debug` 预设）
- **被测功能**
  1. 坐标系统转换：WGS84 ↔ GCJ02 ↔ BD09（GUI 面板、整层转换、`osm_cli`）
  2. 投影转换：经纬度 ↔ Web 墨卡托 EPSG:3857（同上）
  3. 本轮新增：转换结果自动叠加到中心地图、图层源坐标系自动识别
  4. 本轮补充：902 万节点大文件的耗时与峰值内存量化（第三节）

## 一、测试策略

按「由内到外、逐层加码」组织，四层各自独立取证：

| 层 | 手段 | 覆盖对象 |
|---|---|---|
| L1 单元测试 | `tst_coordinate_transform`（QtTest） | 转换公式本身：已知点、往返、边界、截断、距离 |
| L2 接口测试 | `osm_cli` 的 `--coord` / `--project` / `--points` / `--input` + 3 个 CTest 冒烟用例 | 命令行入口、点表与整层两条代码路径、CSV 输出 |
| L3 界面测试 | `tst_projectworkflow`、`tst_layers`（离屏 GUI，真实按钮与保存对话框） | 面板动作、后台任务、进度/结果回填、叠加图层、抽样上限 |
| L4 外部对照 | pyproj 3.7.2、coordTransform_py 官方测试向量 | 「结果是否可信」——用与被测代码无关的实现做基准 |

## 二、用例与结果

### L1 单元测试（12 项，全部通过，10 ms）

| 用例 | 验证内容 | 结果 |
|---|---|---|
| `gcj02KnownPoints` | 北京/上海/广州/武汉 WGS84→GCJ02 与公开参考值一致（容差 1e-6°），偏移 300–800 m | 通过 |
| `outsideChinaIdentity` | 东京、纽约、(0,0) 原值返回 | 通过 |
| `gcj02RoundTrip` | 中国范围 0.5° 网格往返误差 < 1e-7° | 通过 |
| `gcj02BoundaryRoundTrip` | 境外判定矩形边界附近的单调性与往返 | 通过 |
| `bd09RoundTrip` | GCJ02→BD09→GCJ02 误差 < 1e-9° | 通过 |
| `datumComposition` | WGS84→BD09 等价于 WGS84→GCJ02→BD09 | 通过 |
| `webMercatorKnownValues` | (0,0)、(180,0)→20037508.342789244、(0,85.05112878) 边界值 | 通过 |
| `webMercatorClamp` | 纬度 89° 触发截断标志，反解回 85.05112878° | 通过 |
| `webMercatorRoundTrip` | 全球 5° 网格往返 < 1e-9° | 通过 |
| `distanceMeters` | 纬度 1° ≈ 111.2 km（±0.5 km） | 通过 |

### L2 命令行（3 个 CTest 冒烟 + 手工功能用例，全部通过）

| 用例 | 输入 | 实际输出 | 结论 |
|---|---|---|---|
| `cli_coord_smoke` | 天安门 `116.3912757,39.9062170`，WGS84→GCJ02 | `116.39751671,39.90761821`，偏移 `554.668 m` | 与 coordTransform_py 官方向量一致 |
| 反解 | 上面结果 GCJ02→WGS84 | `116.39127570,39.90621700`（回到输入值） | 迭代反解可逆 |
| WGS84→BD09 | 同上 | `116.40389064,39.91396193`，`1378.170 m` | 与公开实现一致 |
| BD09→WGS84 | 回代上一步结果 | `116.39127590,39.90621741` | 残差约 5 cm（BD09 反解为近似式，见报告局限） |
| 境外判定 | 纽约 `-74.006,40.7128` | 原值输出，偏移 `0.000 m` | 符合「境外不偏移」 |
| `cli_projection_smoke` | `116.3912757,39.9062170` → 3857 | `12956617.5437,4852323.3338` | 通过 |
| 反投影 | 上一步结果 → 经纬度 | `116.39127570,39.90621700` | 通过 |
| 经度边界 | `180,0` → 3857 | `20037508.3428,0` | 与 EPSG 定义一致 |
| 纬度截断 | `0,89` → 3857 | `20037508.3430`，备注「纬度超限，已截断到 ±85.05112878°」 | 不静默改值 |
| 批量点表 | `--points data/sample/coord_points.csv --csv …` | 20 点、UTF-8 BOM CSV（1145 B） | 通过 |
| `cli_coord_layer_smoke` | `--input data/sample/sample.osm` WGS84→GCJ02 | 节点 4 个，偏移 `554.9–555.0 m`，CSV 4 行 | 整层路径通过 |
| 整层投影 | 同一文件 → 3857 | 节点 4 个，截断 0 个 | 通过 |
| 整层（拓扑样本） | `topology_sample.osm` WGS84→GCJ02 | 节点 15 个，偏移 `587.6–588.5 m` | 通过 |

### L3 界面自动化（2 个用例，全部通过）

**`tst_projectworkflow::coordinateDockConvertsLayerToCsv`（约 15 s）**——离屏窗口 + 真实按钮点击 + 接管保存对话框：

- 面板「源坐标」显示 WGS84，`AppController::detectLayerDatum()` 返回 `Wgs84`；
- 基准面 CSV 表头、行数（= 图层节点数）、首行经纬度与 `core::CoordinateTransform` 一致（1e-7°）；
- 投影页表头、行数、首行 E/N 误差 < 1e-3 m；
- 转换后出现 `derived = true` 的叠加图层：名称含目标坐标系、`crsAuthId` 为 `GCJ02`/`EPSG:3857`、场景点数等于节点数、路径非空；
- `visibleMapLayers()` 由 1 张（源文件）变为 2 张，画布确实收到叠加层；
- 源文件字节前后完全一致（「只出不改」）；
- 留证截图 `build/gui-check/artifacts/coordinate-layer-convert.png`（可见图层列表顶部两张转换结果图层）。

**真实 GUI 大文件实测（2026-11-12，运行中的 `osm_workbench.exe`）**：加载 `hubei-260926.osm.pbf`（9,020,637 个节点）后，在面板上分别发起基准面（WGS84→BD09）与投影（→EPSG:3857）两次整层转换，均在后台上完成：

| 目标 | 输出 | 数据行数 | 与节点数 | 体积 |
|---|---|---|---|---|
| WGS84→BD09 | `data/hubei260926/hubei-260926.osm_wgs84_bd09_nodes.csv` | 9,020,637 | 相等 | 855 MB |
| →EPSG:3857 | `data/hubei260926/hubei-260926.osm_3857_nodes.csv` | 9,020,637 | 相等 | 803 MB |

抽样核对首行、第 30 万行、第 900 万行与倒数第二行：3857 列与 pyproj 最大偏差 0.000046 m；BD09 列与独立参考实现最大偏差 0.0006 m。

**`tst_layers::layerConvertOverlayIsSampledAndCapped`（约 1 s）**——验证大文件抽样口径：

- 15 万节点 + 3 万路径 → 显示快照 75,000 点 / 15,000 条（步长 2），不超过 12 万 / 2 万上限；
- `sampled = true`，图层提示含「抽样」；
- CSV 仍写出全部 150,000 行（表头 + 150,000 行），抽样不裁剪数据。

### L4 外部实现对照

| 对照项 | 样本 | 最大偏差 | 结论 |
|---|---|---|---|
| EPSG:3857 vs pyproj 3.7.2 | 6 个城市点 | **0.000054 m** | 远小于 1 m 要求（实际是浮点打印精度差） |
| GCJ02 往返（WGS84→GCJ02→WGS84） | 0.5° 网格 14,520 点 | 1.0e-8°（**0.0011 m**） | 通过 |
| BD09 往返 | 同上 14,520 点 | 1.96e-6°（**0.2233 m**，均值 0.0577 m） | 满足 1 m，属反解近似式固有误差 |
| EPSG:3857 往返 | 全球 5° 网格 2,555 点 | **0**（浮点可逆） | 通过 |
| EPSG:3857 vs pyproj（大文件抽样行） | 湖北 900 万节点 CSV 的 4 行 | **0.000046 m** | 通过 |
| BD09 vs 独立参考实现（大文件抽样行） | 同上 4 行 | **0.0006 m** | 通过 |
| WGS84→GCJ02 已知点 | coordTransform_py 官方向量 | 1e-6° 内 | 通过 |

## 三、大文件性能量化（2026-11-12 实测）

**数据**：`data/hubei260926/hubei-260926.osm.pbf`，53.1 MiB，**9,020,637 节点 / 588,625 路径 / 5,190 关系**。
**环境**：Ninja Debug 构建（绝对耗时偏悲观），同一台机器、每次独立进程；峰值内存取 Windows `PROCESS_MEMORY_COUNTERS::PeakWorkingSetSize`，与解析/清洗/拓扑检查的「峰值内存」同一口径。
**口径**：`osm_cli --input` 的「转换耗时」含解析 + 转换 + 写 CSV + 提交。本次 CLI 产出的两份 CSV 与上一轮 GUI 整层转换的产物 **逐字节相同**（`cmp` 通过），因此这些数字就是 GUI 转换路径的工作量；GUI 额外只多一个**有上限**的抽样叠加层（见下）。

### 3.1 端到端（每项 3 次独立运行）

| 目标 | 第 1 次（冷） | 第 2 次 | 第 3 次 | 平均 | 峰值内存（3 次范围 / 均值） | CSV 体积 |
|---|---|---|---|---|---|---|
| WGS84 → BD09 | 80.8 s | 79.5 s | 79.4 s | **79.9 s** | 1513–1571 MB / **1543 MB** | 854 MiB |
| 经纬度 → EPSG:3857 | 68.9 s | 71.8 s | 72.4 s | **71.0 s** | 1495–1569 MB / **1541 MB** | 802 MiB |

吞吐：BD09 约 **11.3 万节点/秒**，3857 约 **12.7 万节点/秒**。冷热缓存差异很小（文件只有 53 MiB），说明瓶颈在计算与写盘，不在读盘。

### 3.2 耗时与内存分解（BD09 方向，单次）

| 阶段 | 耗时 | 峰值内存 |
|---|---|---|
| 只解析（`--stats`） | 15.5 s | 1559 MB |
| 解析 + 转换，不写 CSV | 31.8 s | 1526 MB |
| 解析 + 转换 + 写 CSV + 提交 | 79.9 s | 约 1543 MB |

由此可推：

- **转换本身约 16 s**（31.8 − 15.5），即约 56 万节点/秒（debug）；
- **写 CSV 约 48 s**，占端到端六成：854 MiB / 48 s ≈ 17.8 MiB/s，每行一次 `write`、900 万次调用，debug 构建下开销明显（release 未测，预期显著更快）；
- **峰值内存由「把整份 OSM 数据放在内存里」决定**：只解析就已 1559 MB，转换与写盘几乎不再抬高峰值（输出是流式写的，不在内存里攒）；约合 174 B/节点（含 `QHash` 与标签存储）。

### 3.3 叠加层成本

显示快照上限 12 万节点 / 2 万路径。15 万节点 + 3 万路径的合成数据上，整个 worker（造数据 + 转换 + 写 15 万行 CSV + 建抽样叠加层）实测 **1.1 s**；叠加层成本有上界，不随 900 万节点线性增长。

## 四、边界与异常

| 场景 | 预期 | 实测 |
|---|---|---|
| 境外点（GCJ02） | 原值返回、偏移 0 | 符合 |
| 境外点（BD09） | 仍偏移约 0.8–1.0 km | 符合（BD09 无境外豁免，界面已说明） |
| 纬度 > 85.05112878° | 截断并在输出中标注 | CLI 备注列、GUI「（已截断）」均可见 |
| 源图层范围不是经纬度 | 判为不可转换并显示原因 | 识别逻辑返回 -1、转换按钮禁用 |
| 源坐标系 = 目标坐标系 | 阻止并提示 | 面板自动换目标；手动改回同值时明确拦下 |
| 输出路径不是 `.csv` | 自动补后缀 | 符合 |
| 输出覆盖源文件 | 拒绝 | 符合 |
| 源图层有编辑/清洗结果 | 转工作区数据而非原文件 | 符合（与导出口径一致） |

## 五、回归结果

`ctest` 全量 35 个测试目标：**34 项通过，1 项失败**。

唯一失败为 `tst_browser::sqliteTableContextMenuAndPayload`，原因是本机未启用 SQLite 支持（`core::createTable` 报「本次构建未启用 SQLite 支持，未找到 sqlite3 库文件」）。该用例不涉及坐标转换，属既有环境问题，改动前后表现一致。

与坐标相关且全部通过的测试：`tst_coordinate_transform`、`tst_crs`、`cli_coord_smoke`、`cli_projection_smoke`、`cli_coord_layer_smoke`、`tst_layers`、`tst_projectworkflow`。

## 六、未覆盖项与风险

1. **性能数字来自 debug 构建与 CLI 路径**：端到端耗时与峰值内存已量化（见第三节），但都是 Debug 构建的保守数字，release 耗时未测；GUI 进程的峰值内存没有单独读数（面板报告的「峰值内存」是进程历史峰值，含界面自身开销，与解析/清洗的口径一致），大文件转换后的抽样叠加层也未做目视核对。
2. **取消路径无自动化**：`CoordConvertWorker::cancel()` 与界面的取消入口为手写检查，CLI 无取消概念，本轮未构造自动化用例。
3. **叠加层的视觉位置未做像素级校验**：只断言场景数据（点数、范围、可见性）。Web 墨卡托模式的叠加层按经纬度绘制，与源图层重合属预期设计，未做差异图比对。
4. **源坐标系识别是格式判定**：WGS84/GCJ02/BD09 数值上只差几百米，无法从数值推断；识别结论依赖「OSM 文件恒为 WGS84」这一规范前提，详见验证报告的局限性一节。

## 七、结论

坐标系统转换与投影转换在公式层（单元测试）、接口层（CLI）、界面层（离屏 GUI）三个层面均通过验证；与 pyproj 的投影偏差为 0.000054 m，GCJ02 往返误差 0.0011 m，BD09 往返误差 0.2233 m，均满足「误差 < 1 米」的作业要求。真实 GUI 上对 902 万节点的湖北数据完成了 BD09 与 EPSG:3857 两次整层转换，输出行数与图层节点数一致、抽样核对与外部实现相符。本轮新增的「结果叠加到中心地图」与「源坐标系自动识别」有专门的自动化断言与截图留证。性能上，Debug 构建对 902 万节点的端到端整层转换约 80 s（BD09）/ 71 s（3857），峰值内存约 1.5 GB，其中峰值由内存中的 OSM 数据决定、几乎不随转换与写盘增长；CLI 与 GUI 两路产物逐字节相同。全量回归无新增失败。

## 八、复现命令

```bat
:: 构建与全量回归
set OSM_QT_ROOT=C:\Qt\6.10.1\msvc2022_64
scripts\build.bat
scripts\test.bat

:: 单点与整层
build\ninja-debug\osm_cli.exe --coord wgs84:gcj02 --point 116.3912757,39.9062170
build\ninja-debug\osm_cli.exe --project to3857 --point 116.3912757,39.9062170
build\ninja-debug\osm_cli.exe --input data\sample\sample.osm --coord wgs84:gcj02 --csv build\gui-check\layer.csv

:: 大文件性能（末两行即「转换耗时」「峰值内存」）
mkdir build\perf
build\ninja-debug\osm_cli.exe --input data\hubei260926\hubei-260926.osm.pbf --coord wgs84:bd09 --csv build\perf\bd09.csv
build\ninja-debug\osm_cli.exe --input data\hubei260926\hubei-260926.osm.pbf --project to3857 --csv build\perf\mercator.csv
:: 分解对照：只解析 / 解析+转换不写 CSV
build\ninja-debug\osm_cli.exe data\hubei260926\hubei-260926.osm.pbf --stats
build\ninja-debug\osm_cli.exe --input data\hubei260926\hubei-260926.osm.pbf --coord wgs84:bd09

:: 外部对照（需本机 pyproj）
python -I build\gui-check\verify_coord.py

:: GUI 自动化（离屏，留截图与 CSV）
set OSM_WB_TEST_ARTIFACT_DIR=%CD%\build\gui-check\artifacts
build\ninja-debug\tst_projectworkflow.exe -platform offscreen -o build\gui-check\workflow.txt,txt
build\ninja-debug\tst_layers.exe -platform offscreen layerConvertOverlayIsSampledAndCapped
```
