# OSM 数据工作台（osm_workbench）

OSM 数据导入与处理工具。第一阶段：OSM XML 解析器，支持解析 node/way/relation，保存为自定义中间格式（.osmx），提供 GUI 与命令行两个可运行程序。

技术栈：Qt 6.5+ / C++17 / CMake / Qt Test，GUI 基于 Qt Quick (QML)，目标平台 Windows 桌面。

## 目录结构

```
osm_workbench/
├── CMakeLists.txt              # 顶层构建配置
├── docs/
│   ├── design/                 # 设计文档
│   ├── reports/                # 解析测试报告
│   └── superpowers/            # 开发流程文档（规范与实现计划）
├── src/
│   ├── core/                   # 核心静态库 osm_core（仅依赖 QtCore）
│   │   ├── model/              # 数据模型：Node/Way/Relation/OsmData
│   │   ├── parser/             # 解析器接口 + XML 实现（pbf/ 为后续约定位置）
│   │   ├── io/                 # 中间格式：.osmx 二进制读写 + JSON 导出
│   │   └── stats/              # 统计：元素计数、标签分布
│   ├── app/                    # GUI 程序 osm_workbench
│   └── cli/                    # 命令行程序 osm_cli
├── tests/                      # Qt Test 单元测试 + CLI 集成测试
├── data/
│   └── sample/                 # 小型样例 .osm（随仓库提交）
└── resources/                  # 翻译文件
```

后续子系统约定位置（暂未创建）：

| 子系统 | 位置 |
|--------|------|
| 数据清洗 | `src/core/cleaner/` |
| 质检 | `src/core/qa/` |
| 坐标转换/几何 | `src/core/geo/` |
| 标准化导出 | `src/core/exporter/` |
| PBF 解析 | `src/core/parser/pbf/` |
| 质量可视化仪表盘 | `src/app/` 内独立 view 类 |

## 构建

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

或用 Qt Creator 直接打开 `CMakeLists.txt`。

## 命令行工具

```
osm_cli <input.osm|input.pbf|input.osmx> [-o out.osmx] [--json out.json] [--stats]
```

- `<input>`：输入文件（.osm XML、.pbf 二进制或 .osmx 中间格式）
- `-o/--output <file>`：输出 .osmx 中间格式
- `--json <file>`：导出 JSON 调试文件
- `--stats`：打印统计（节点/路径/关系数、标签分布 Top20、耗时、峰值内存）
- 退出码：0 成功 / 1 处理错误 / 2 参数错误

示例：

```bash
osm_cli data/sample/sample.osm -o out.osmx --json out.json --stats
```

## GUI

启动 `osm_workbench.exe`：浏览选择 .osm/.pbf/.osmx 文件 → 解析（后台线程，可取消）→ 概览统计 + 标签分布表。解析完成后可在「文件」功能区点击"导出…"，经保存对话框选择格式（OSMX 中间格式 / JSON 调试文件），导出在后台线程重新全量解析数据并写出（大文件会先弹确认提示；JSON 导出为流式写入，内存占用常量级）。界面由 QML 实现（`src/app/qml/`），C++ 侧通过 `AppController` 暴露状态与操作。

## 中间格式 .osmx

自定义二进制格式：magic "OSMX"(4B) + version(quint32, LittleEndian) + 分段存储（header → nodes → ways → relations）。详见 [docs/design/osm-parser-design.md](docs/design/osm-parser-design.md)。

## 测试数据

- `data/sample/sample.osm`：手工构造的小型样例，覆盖 node/way/relation/标签
- 城市级测试数据从 [Geofabrik](https://download.geofabrik.de/asia/china.html) 下载，不入 git，测试结果记录于 `docs/reports/`
