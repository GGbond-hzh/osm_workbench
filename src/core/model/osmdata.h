#pragma once

// 解析结果的容器模型：一次解析得到的全部元素集合。
// 后续的清洗、质检、坐标转换、导出等子系统都以 OsmData 作为输入/输出。

#include "model/element.h"

#include <QHash>

namespace osm {

// 数据覆盖范围（来自 .osm 文件的 <bounds> 元素，可选）。
struct Bounds {
    bool valid = false; // 文件中是否存在 bounds（不存在时其余字段无意义）
    double minLat = 0.0;
    double minLon = 0.0;
    double maxLat = 0.0;
    double maxLon = 0.0;
};

class OsmData
{
public:
    // 清空所有元素与元信息
    void clear();
    // 是否不含任何元素
    bool isEmpty() const;

    // 三容器均以 64 位 id 为键，O(1) 查找；解析时按文件出现顺序插入
    QHash<qint64, Node> nodes;
    QHash<qint64, Way> ways;
    QHash<qint64, Relation> relations;
    Bounds bounds;      // 覆盖范围元信息
    QString sourceFile; // 来源文件路径（由调用方填写）
};

} // namespace osm
