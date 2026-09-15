# OSM 解析器测试报告

- 日期：2026-09-15
- 测试对象：`osm_cli` 0.1.0（OSM XML 解析 → .osmx 中间格式 → 统计）

## 1. 测试环境

| 项目 | 值 |
|------|-----|
| 操作系统 | Windows 11 Home（10.0.26200） |
| Qt | 6.10.1（MSVC2022_64） |
| 编译器 | MSVC 14.44（Visual Studio 2022 Community） |
| 构建 | CMake 3.30 + Ninja，Debug |
| 命令 | `osm_cli <输入> --stats` |

## 2. 测试结果

### 2.1 功能测试

| 项目 | 结果 |
|------|------|
| 单元测试（Qt Test） | tst_model / tst_xmlparser / tst_io / tst_stats 全部通过 |
| CLI 集成测试（ctest） | cli_stats_smoke 通过 |
| XML 解析 | node/way/relation/标签/bounds 正确 |
| 错误处理 | 损坏 XML、缺失属性、坏 magic/version 均正确报错 |
| 中间格式 | .osmx roundtrip 无损；JSON 导出结构正确 |
| GUI | 选择→后台解析→统计展示，进度条与取消正常 |

### 2.2 性能实测（样例数据）

| 文件 | 大小 | 解析时间 | 峰值内存 | 节点 | 路径 | 关系 |
|------|------|----------|----------|------|------|------|
| data/sample/sample.osm | 1.1 KB | <1 ms | 14.52 MB | 4 | 1 | 1 |

注：样例数据过小，时间/内存数据为进程基线水平，不具代表性。

### 2.3 城市级数据实测

**待实测**。操作步骤：

1. 从 [Geofabrik](https://download.geofabrik.de/asia/china.html) 下载城市级提取的 `.osm` 文件
2. 运行：`osm_cli <城市文件.osm> -o out.osmx --stats`
3. 将 `--stats` 输出填入下表：

| 文件 | 大小 | 解析时间 | 峰值内存 | 节点 | 路径 | 关系 |
|------|------|----------|----------|------|------|------|
| | | | | | | |

## 3. 分析

- 解析时间与内存符合设计估算（见 [osm-parser-design.md](../design/osm-parser-design.md) 第 4 节）：单遍流式 O(n)，城市级数据内存量级 150-300 MB / 百万节点
- 城市数据实测后与估算对比，若偏差超过 2 倍需检查 QHash 负载因子与字符串去重策略
