// ============================================================================
// io/format/navreader.h —— 标准化导航数据 .osmnav 读取器
// 所属：src/core/io/format（osm_core 静态库）
//
// 作用：提供三种读取路径：
//   1. readFileInfo：只读定长头与元数据；
//   2. readIndex + readRoadById/readPoiById：加载索引后按源 OSM ID 随机定位；
//   3. read：一次读回完整 NavDataset（并可选返回索引）。
// 思路：所有记录都带长度和记录幻数，读取端按记录边界校验，不依赖文件尾位置
//       猜测；损坏、越界、记录类型不符都通过 error 报告。
// 调用：osm_cli --nav 验证、后续导航后端与 tst_navformat。
// ============================================================================

#pragma once

#include "io/format/navdata.h"

#include <QString>

#include <atomic>
#include <functional>

class QIODevice;

namespace osm::nav {

class NavReader
{
public:
    bool readFileInfo(QIODevice &in, NavFileInfo &info, QString *error = nullptr);
    bool readIndex(QIODevice &in, const NavFileInfo &info, NavIndex &index,
                   QString *error = nullptr);

    bool readRoadAt(QIODevice &in, const NavFileInfo &info,
                    const NavIdIndexEntry &entry, NavRoad &out,
                    QString *error = nullptr);
    bool readPoiAt(QIODevice &in, const NavFileInfo &info,
                   const NavIdIndexEntry &entry, NavPoi &out,
                   QString *error = nullptr);

    bool readRoadById(QIODevice &in, const NavFileInfo &info, const NavIndex &index,
                      qint64 sourceWayId, NavRoad &out, QString *error = nullptr);
    bool readPoiById(QIODevice &in, const NavFileInfo &info, const NavIndex &index,
                     qint64 sourceNodeId, NavPoi &out, QString *error = nullptr);

    bool read(QIODevice &in, NavDataset &out, NavIndex *index = nullptr,
              QString *error = nullptr,
              std::function<void(double)> progress = {},
              std::atomic_bool *cancel = nullptr);
};

} // namespace osm::nav
