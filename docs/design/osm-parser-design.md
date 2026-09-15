# OSM 解析器设计文档

- 日期：2026-09-15
- 状态：第一阶段完成（XML 已实现，PBF 预留接口后置）
- 相关代码：`src/core/`

## 1. 概述

第一阶段实现 OSM XML 解析器：流式解析 `.osm` 文件中的 node / way / relation 及标签，结果保存为自定义二进制中间格式 `.osmx`，并提供 JSON 导出用于调试。核心逻辑位于静态库 `osm_core`（仅依赖 QtCore），GUI（`osm_workbench`）与命令行（`osm_cli`）均为薄前端。

## 2. 数据结构

### 2.1 内存模型（src/core/model/）

```cpp
namespace osm {

struct Tag       { QString key; QString value; };
struct Node      { qint64 id; double lat, lon; QVector<Tag> tags; };
struct Way       { qint64 id; QVector<qint64> nodeIds; QVector<Tag> tags; };
struct RelationMember { enum class Type { Node, Way, Relation }; Type type; qint64 ref; QString role; };
struct Relation  { qint64 id; QVector<RelationMember> members; QVector<Tag> tags; };

class OsmData {
    QHash<qint64, Node> nodes;         // O(1) 查找
    QHash<qint64, Way> ways;
    QHash<qint64, Relation> relations;
    Bounds bounds;                     // 文件元信息（minlat/minlon/maxlat/maxlon）
    QString sourceFile;
};
}
```

- ID 采用 qint64（OSM 标准 64 位标识）
- 清洗/质检/坐标转换/导出等后续子系统直接消费此模型

### 2.2 中间格式 .osmx（src/core/io/）

| 偏移 | 内容 |
|------|------|
| 0 | magic 4 字节，固定 `OSMX` |
| 4 | version（quint32，当前 1，LittleEndian） |
| 8 | header：sourceFile（QString）、bounds.valid（bool）、[bounds 4×double] |
| … | nodeCount（quint64）+ 每节点 id(qint64)/lat/lon(double)/tags(QVector\<Tag\>) |
| … | wayCount（quint64）+ 每路径 id/nodeIds(QVector\<qint64\>)/tags |
| … | relationCount（quint64）+ 每关系 id/members(QVector\<RelationMember\>)/tags |

- 序列化基于 QDataStream（Qt_6_5 版本、LittleEndian），保证跨平台与 Qt 版本稳定性
- 读取时校验 magic 与 version，失败即报错；逐元素校验流状态，损坏数据定位到具体元素
- JSON 调试导出（OsmJsonExporter）：全量 QJsonDocument，结构为 `{source_file, nodes[], ways[], relations[]}`，仅用于人工检查与二次处理

## 3. 解析流程（src/core/parser/）

### 3.1 接口与工厂

```cpp
class OsmParser {
public:
    virtual bool parse(QIODevice &in, OsmData &out, QString *error,
                       std::function<void(double)> progress = {},
                       std::atomic_bool *cancel = nullptr) = 0;
    static std::unique_ptr<OsmParser> createForPath(const QString &path);
};
```

- `createForPath` 按扩展名选择实现：`.osm` → `XmlOsmParser`；`.pbf` 暂不支持（返回 nullptr，PBF 解析器后置实现同一接口，调用方零改动）

### 3.2 XmlOsmParser 流式状态机

基于 QXmlStreamReader 单遍扫描，不整读 DOM：

1. 循环 `readNext()`，按 StartElement 切换上下文状态机（None/Node/Way/Relation）
2. `<node>/<way>/<relation>`：解析 id（及 node 的 lat/lon），缺失或非法即报错并带行/列号
3. `<tag>/<nd>/<member>`：按当前上下文归集到对应元素
4. 结束标签：元素入库 QHash，上下文复位
5. `<bounds>` 填充 OsmData 元信息；`<osm>/<meta>` 等其他元素忽略

关键设计点：

- **进度**：`progress` 回调基于 `characterOffset()/文件大小` 节流上报（增量 ≥ 0.1%）；因 characterOffset 按解码后字符计数、含多字节 UTF-8 时达不到字节总数，解析成功结束时显式补报 1.0，保证进度条到达 100%
- **取消**：`cancel` 原子标志每轮循环检查，置位即返回 false 并置错误信息"解析已取消"
- **错误**：所有失败路径返回 false + 带行号/列号的错误信息；GUI 弹窗展示，CLI 输出 stderr 并以非零码退出

### 3.3 数据流

```
.osm(XML) ──XmlOsmParser──▶ OsmData(内存) ──OsmBinaryWriter──▶ .osmx(中间格式)
                                │
                                ├──OsmJsonExporter──▶ .json(调试)
                                └──computeStats()──▶ OsmStats ──▶ GUI展示 / CLI打印
```

## 4. 性能分析

### 4.1 时间复杂度

- 解析 O(n)：单遍流式扫描，每元素常数次属性解析与一次 QHash 插入（均摊 O(1)）
- 统计 O(n)：三容器一次遍历 + 排序 O(k log k)（k = 不同标签键数，通常 ≪ n）
- 中间格式写/读 O(n)：顺序流式

### 4.2 内存估算（OsmData 全内存驻留）

单节点估算：

| 组成 | 大小 |
|------|------|
| QHash 桶/键开销 | ~16-24 B |
| Node 结构（id 8 + lat/lon 16 + QVector 头部 24） | ~48 B |
| 每标签（2×QString 头部 + UTF-16 数据） | ~32 B + 内容 |

典型无标签节点 ≈ 70-90 B；带标签节点 ≈ 150-200 B。按此估算：

| 数据规模 | 节点数 | 内存量级 |
|----------|--------|----------|
| 城市级 | 100 万 | 150-300 MB |
| 省级 | 1000 万 | 1.5-3 GB |

### 4.3 优化方向（后置）

- 紧凑数组存储（SoA：坐标/ID 分离数组），降低 QHash 与对象开销
- 索引延迟构建（解析时先落中间格式，按需加载）
- PBF 增量分块处理超大文件

## 5. 实测数据

见 [docs/reports/parser-test-report.md](../reports/parser-test-report.md)。
