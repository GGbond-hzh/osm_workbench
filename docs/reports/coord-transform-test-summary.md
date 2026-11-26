# 坐标转换与投影转换 测试概要

- **测试对象**：OSM Workbench `feature/job3-coord-transform` 分支（第 3 次作业第 1、2 项）
- **测试日期**：2026-11-12 / 11-26（北京时间）
- **测试环境**：Windows 11（10.0.26200）、Qt 6.10.1 MSVC2022_64（debug）、MSVC 14.44.35207、CMake + Ninja（`ninja-debug` 预设）
- **被测功能**
  1. 坐标系统转换：WGS84 ↔ CGCS2000 ↔ GCJ02 ↔ BD09（GUI 整层重投影、`osm_cli`）
  2. 投影转换：经纬度 ↔ Web 墨卡托 EPSG:3857、World Mercator EPSG:3395、WGS84 UTM 1–60 带、CGCS2000 3° 高斯-克吕格 CM 75E–135E（GUI 整层重投影）
  3. 本轮新增：两个独立坐标工具（基准面 / 投影）各只列本类目标；图层右键属性里的坐标参考系统一栏（当前 CRS、目标预览、一键重投影）；QGIS 式「完整只读内存图层 + 单独导出」
  4. 本轮补充：902 万节点大文件的耗时与峰值内存量化（第三节）

## 一、测试策略

按「由内到外、逐层加码」组织，四层各自独立取证：

| 层 | 手段 | 覆盖对象 |
|---|---|---|
| L1 单元测试 | `tst_coordinate_transform`（QtTest） | 基准面公式、Web 墨卡托、UTM/高斯-克吕格/World Mercator 与往返 |
| L2 接口测试 | `osm_cli` 的 `--coord` / `--project` / `--points` / `--input` + 3 个 CTest 冒烟用例 | 命令行入口、点表与整层两条代码路径、CSV 输出 |
| L3 界面测试 | `tst_projectworkflow`、`tst_layers`、`tst_layerstyle`（离屏 GUI） | 工具目标列表分离、重投影对话框、完整内存图层、单独导出、图层属性 CRS 一栏 |
| L4 外部对照 | pyproj 3.7.2、coordTransform_py 官方测试向量 | 「结果是否可信」——用与被测代码无关的实现做基准 |

## 二、用例与结果

### L1 单元测试（14 项，全部通过，17 ms）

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
| `crsCatalogProjectionsMatchProj` | UTM 50N/50S、CGCS2000 3° GK CM 114E、World Mercator、Web Mercator 对 pyproj 参考值 < 0.001 m | 通过 |
| `crsCatalogRoundTrip` | 上述投影坐标系中国范围 1° 网格正反算 < 1e-9° | 通过 |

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

### L3 界面自动化（全部通过）

**`tst_projectworkflow::reprojectLayerFromDialogAndExport`（约 11 s）**——离屏窗口 + 真实按钮点击 + 接管自定义对话框：

- 点面板底部「重投影图层…」弹出 `ReprojectDialog`，源坐标显示 WGS84，`detectLayerDatum()` 返回 `Wgs84`；
- 选 GCJ02 确认后出现 `derived = true` 的**完整**内存图层：`crsAuthId` 为 `GCJ02`、场景点数等于节点数、路径非空、范围有效；
- `visibleMapLayers()` 由 1 张（源文件）变为 2 张，画布确实收到新图层；
- 选中该图层后，左侧图层工具栏的「导出」才可用；点它并接管保存对话框才产生文件：CSV 表头 `节点ID,经度,纬度`，行数 = 节点数，首行坐标与图层数据一致（1e-7°）；
- 再选 EPSG:3857 重投影一次：数据存米制值，场景范围仍是经纬度；导出表头 `节点ID,EPSG3857_E,EPSG3857_N`；
- 源文件字节前后完全一致（「只出不改」）；
- 留证截图 `build/gui-check/artifacts/coordinate-reproject-layer.png`。

**`tst_projectworkflow::reprojectDialogFiltersTargetsByTool`**：基准面工具的列表中只有地理坐标系（WGS84/CGCS2000/GCJ02/BD09），投影工具只有投影坐标系（EPSG:3857/3395、UTM、CGCS2000 GK），两者不混用。

**`tst_layerstyle::dialogBuildsAndPreviews`**：图层属性「坐标参考系统」显示当前 CRS 与图层中心经纬度；换选 EPSG:3857 后预览给出 E/N，换选 GCJ02 后给出经纬度；点「重投影为新图层…」会带着所选 authId 请求重投影，当前已是 WGS84 时按钮禁用。

**`tst_layers::reprojectLayerBuildsFullSceneAndExports` / `mercatorLayerKeepsTargetValuesAndDisplaysInLonLat` / `utmLayerKeepsMetersAndDisplaysInLonLat`（约 1 s）**：

- 15 万节点 + 3 万路径 → 场景 **150,000 点 / 30,000 条**，没有任何抽样上限；
- 目标坐标保留在 `OsmData` 中，导出 CSV 写出全部 150,000 行；
- 3857 模式下数据是米制值（与 `toWebMercator` 一致），场景仍落在经纬度范围（显示反算）；
- UTM 50N 模式下节点坐标为 pyproj 参考值（误差 < 1 mm），场景仍回到 114°/30° 附近的经纬度。

**真数据验收 `tst_layers.reprojectRealPbfAcceptance`（需设 `OSM_REPROJECT_PBF`，约 59 s）**：对湖北 9,020,637 节点做一次完整重投影——场景点 9,020,637 / 路径 588,624，重投影 32.0 s、峰值 3.26 GB；随后导出 CSV（313 MB）26.0 s、峰值 3.32 GB。数据行数与图层节点数一致；此前对同一份数据抽样核对 pyproj / 独立参考实现的精度结论（0.000046 m / 0.0006 m）仍然成立。

### L4 外部实现对照

| 对照项 | 样本 | 最大偏差 | 结论 |
|---|---|---|---|
| EPSG:3857 vs pyproj 3.7.2 | 6 个城市点 | **0.000054 m** | 远小于 1 m 要求（实际是浮点打印精度差） |
| GCJ02 往返（WGS84→GCJ02→WGS84） | 0.5° 网格 14,520 点 | 1.0e-8°（**0.0011 m**） | 通过 |
| BD09 往返 | 同上 14,520 点 | 1.96e-6°（**0.2233 m**，均值 0.0577 m） | 满足 1 m，属反解近似式固有误差 |
| EPSG:3857 往返 | 全球 5° 网格 2,555 点 | **0**（浮点可逆） | 通过 |
| EPSG:32650/32750 vs pyproj | UTM 50N/50S 两个点 | **< 0.001 m** | 通过 |
| EPSG:4547 vs pyproj | CGCS2000 3° GK CM 114E 两个点 | **< 0.001 m** | 通过 |
| EPSG:3395 vs pyproj | World Mercator 一个点 | **< 0.001 m** | 通过 |
| EPSG:3857 vs pyproj（大文件抽样行） | 湖北 900 万节点 CSV 的 4 行 | **0.000046 m** | 通过 |
| BD09 vs 独立参考实现（大文件抽样行） | 同上 4 行 | **0.0006 m** | 通过 |
| WGS84→GCJ02 已知点 | coordTransform_py 官方向量 | 1e-6° 内 | 通过 |

## 三、大文件性能量化（2026-11-12 / 11-26 实测）

**数据**：`data/hubei260926/hubei-260926.osm.pbf`，53.1 MiB，**9,020,637 节点 / 588,625 路径 / 5,190 关系**。
**环境**：Ninja Debug 构建（绝对耗时偏悲观），同一台机器、独立进程；峰值内存取 Windows `PROCESS_MEMORY_COUNTERS::PeakWorkingSetSize`，与解析/清洗/拓扑检查的「峰值内存」同一口径。

### 3.1 GUI 重投影（内存图层 + 单独导出）

| 阶段 | 耗时 | 峰值内存 | 说明 |
|---|---|---|---|
| 重投影成完整内存图层 | **32.0 s** | **3261 MB** | 解析（若缓存未命中）+ 逐节点换算 + 复制路径/关系 + 建完整场景 |
| 从该图层导出 CSV | **26.0 s** | 3319 MB | 313 MB CSV，9,020,637 行 |

场景规模与源数据一致：**9,020,637 点 / 588,624 条路径**，没有 12 万 / 2 万上限。峰值内存的主要构成是「源数据（约 1.5 GB）+ 目标坐标数据 + 完整场景」；GUI 进程还会另外持有源图层自己的场景与界面开销，所以实际界面进程峰值会高于上表的 worker 读数。

### 3.2 CLI 整层 CSV（保留作接口对照）

| 目标 | 3 次耗时 | 平均 | 峰值内存（范围 / 均值） | CSV |
|---|---|---|---|---|
| WGS84 → BD09 | 80.8 / 79.5 / 79.4 s | **79.9 s** | 1513–1571 MB / **1543 MB** | 854 MiB |
| 经纬度 → EPSG:3857 | 68.9 / 71.8 / 72.4 s | **71.0 s** | 1495–1569 MB / **1541 MB** | 802 MiB |

分解（BD09）：只解析 15.5 s；解析 + 转换不写 CSV 31.8 s；写 CSV 约 48 s（854 MiB，约 17.8 MiB/s，每行一次 `write`）。CLI 路径不保留目标坐标数据与场景，所以峰值（约 1.54 GB）明显低于 GUI 重投影。

## 四、边界与异常

| 场景 | 预期 | 实测 |
|---|---|---|
| 境外点（GCJ02） | 原值返回、偏移 0 | 符合 |
| 境外点（BD09） | 仍偏移约 0.8–1.0 km | 符合（BD09 无境外豁免，界面已说明） |
| 纬度 > 85.05112878° | 截断并在输出中标注 | CLI 备注列、GUI「（已截断）」均可见 |
| 源图层范围不是经纬度 | 判为不可转换并显示原因 | 识别逻辑返回 -1、对话框「确定」禁用 |
| 源坐标系 = 目标坐标系 | 阻止并提示 | 切换图层时自动换目标；手动选回同值时「确定」禁用 |
| 导出路径没有后缀 | 按所选格式补 `.csv` / `.osmx` / `.json` | 符合 |
| 导出覆盖源文件 | 拒绝 | 符合（`LayerExportWorker` 校验源路径） |
| 源图层有编辑/清洗结果 | 转工作区数据而非原文件 | 符合（与导出口径一致） |

## 五、回归结果

`ctest` 全量 35 个测试目标：**34 项通过，1 项失败**。

唯一失败为 `tst_browser::sqliteTableContextMenuAndPayload`，原因是本机未启用 SQLite 支持（`core::createTable` 报「本次构建未启用 SQLite 支持，未找到 sqlite3 库文件」）。该用例不涉及坐标转换，属既有环境问题，改动前后表现一致。

与坐标相关且全部通过的测试：`tst_coordinate_transform`、`tst_crs`、`cli_coord_smoke`、`cli_projection_smoke`、`cli_coord_layer_smoke`、`tst_layers`、`tst_projectworkflow`。

## 六、未覆盖项与风险

1. **性能数字来自 debug 构建**：重投影与导出的耗时、峰值内存已量化（见第三节），但都是 Debug 构建的保守数字，release 耗时未测；GUI 进程的峰值内存没有单独读数（面板报告的「峰值内存」是进程历史峰值，含源图层场景与界面开销）。
2. **取消路径无自动化**：`ReprojectWorker::cancel()`、`LayerExportWorker::cancel()` 与界面的取消入口为手写检查，CLI 无取消概念，本轮未构造自动化用例。
3. **重投影图层（尤其是 3857）的视觉位置未做像素级校验**：只断言场景数据（点数、范围、可见性）。Web 墨卡托模式按经纬度绘制，与源图层重合属预期设计，未做差异图比对。
4. **源坐标系识别是格式判定**：WGS84/GCJ02/BD09 数值上只差几百米，无法从数值推断；识别结论依赖「OSM 文件恒为 WGS84」这一规范前提，详见验证报告的局限性一节。
5. **投影支持的是内建目录，不是任意 EPSG/WKT**：扩展了 UTM、CGCS2000 3° 高斯-克吕格、World Mercator，但任意 EPSG 代码或 WKT 仍需 PROJ；CGCS2000 与 WGS84 按同一坐标处理（差异 0.1 mm 量级）。
6. **图层属性里的坐标预览只算中心点**：它用于确认「这个坐标系长什么样」，不是全量换算；真正的转换由「重投影为新图层…」完成。

## 七、结论

坐标系统转换与投影转换在公式层（单元测试）、接口层（CLI）、界面层（离屏 GUI）三个层面均通过验证；与 pyproj 的投影偏差为 0.000054 m，GCJ02 往返误差 0.0011 m，BD09 往返误差 0.2233 m，均满足「误差 < 1 米」的作业要求。GUI 采用两个独立坐标工具：基准面工具只列 WGS84/CGCS2000/GCJ02/BD09，投影工具只列 EPSG:3857/3395、UTM 1–60 带与 CGCS2000 3° 高斯-克吕格；扩展投影与 pyproj 的差在毫米级，反算往返 < 1e-9°。重投影先生成一张**完整、不抽样**的内存图层（902 万节点实测 32.0 s / 峰值 3.26 GB），再按需导出写盘；投影坐标存米制值、画布按经纬度显示。图层属性里的坐标参考系统一栏可查看当前 CRS、预览目标坐标并一键重投影。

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

:: GUI 自动化（离屏，留截图与导出 CSV）
set OSM_WB_TEST_ARTIFACT_DIR=%CD%\build\gui-check\artifacts
build\ninja-debug\tst_projectworkflow.exe -platform offscreen -o build\gui-check\workflow.txt,txt
build\ninja-debug\tst_layers.exe -platform offscreen reprojectLayerBuildsFullSceneAndExports
build\ninja-debug\tst_layers.exe -platform offscreen mercatorLayerKeepsTargetValuesAndDisplaysInLonLat

:: 大文件重投影验收（需指定省级 pbf）
set OSM_REPROJECT_PBF=%CD%\data\hubei260926\hubei-260926.osm.pbf
build\ninja-debug\tst_layers.exe -platform offscreen reprojectRealPbfAcceptance -o build\reproject_real.txt,txt
```
