// ============================================================================
// io/format/navwriter.h —— 标准化导航数据 .osmnav 写出器
// 所属：src/core/io/format（osm_core 静态库）
//
// 作用：把 NavDataset 写成定长头 + 元数据 + 路网/POI 记录 + ID/名称索引。
// 思路：调用方提供空的可写 QIODevice；GUI/CLI 应使用 QSaveFile 获得原子保存。
//       路网与 POI 在写盘前按源 ID 排序，名称索引按规范化名称排序，因此相同
//       输入得到逐字节一致的文件。
// 调用：osm_cli --nav、后续标准化导出后端与 tst_navformat。
// ============================================================================

#pragma once

#include "io/format/navdata.h"

#include <QString>

#include <atomic>
#include <functional>

class QIODevice;

namespace osm::nav {

class NavWriter
{
public:
    /**
     * @param out 空输出设备，必须可写且支持 seek（QSaveFile / QFile / QBuffer）
     * @param data 待写数据集；写入器不修改它
     * @param error 失败原因（可空）
     * @param progress 进度 [0,1]，成功结束必达 1.0
     * @param cancel 原子取消标志，逐条记录检查
     */
    bool write(QIODevice &out, const NavDataset &data, QString *error = nullptr,
               std::function<void(double)> progress = {},
               std::atomic_bool *cancel = nullptr);
};

} // namespace osm::nav
