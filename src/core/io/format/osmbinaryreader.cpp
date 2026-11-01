// ============================================================================
// osmbinaryreader.cpp —— .osmx 读取实现（含损坏检测与精确定位）
// 所属：src/core/io（osm_core 静态库）
//
// 作用：read() 校验 magic/版本后逐段还原数据；每个元素读取后检查流状态，
//       损坏时报"第 N 个节点/路径/关系"级别的错误；带进度回调与取消标志，
//       且经 add* 入库——summaryOnly 模式下只统计、不保留要素。
// 思路：与 writer 的顺序完全对称；校验通过后先 out.clear() 再读入；
//       进度按 in.pos()/文件大小计算并节流上报，结束补报 1.0
//       （与解析器契约一致）；每 1024 个元素检查一次取消。
// 调用：CLI（.osmx 输入）、ExportWorker（.osmx 源）、ParseWorker（GUI 导入）。
// ============================================================================

#include "io/format/osmbinaryreader.h"
#include "io/format/osmformat.h"
#include "data/osm/osmdata.h"

#include <QDataStream>
#include <QIODevice>

#include <cstring>

namespace osm::io {

static bool fail(QString *error, const QString &msg)
{
    if (error)
        *error = msg;
    return false;
}

bool OsmBinaryReader::read(QIODevice &in, OsmData &out, QString *error,
                           std::function<void(double)> progress,
                           std::atomic_bool *cancel)
{
    char magic[4] = {};
    if (in.read(magic, 4) != 4 || std::memcmp(magic, "OSMX", 4) != 0)
        return fail(error, QStringLiteral("不是有效的 .osmx 文件（magic 校验失败）"));

    QDataStream ds(&in);
    ds.setVersion(QDataStream::Qt_6_5);
    ds.setByteOrder(QDataStream::LittleEndian);

    quint32 version = 0;
    ds >> version;
    if (version != 1 && version != kVersion)
        return fail(error, QStringLiteral("不支持的格式版本: %1").arg(version));

    out.clear();
    ds >> out.sourceFile >> out.bounds.valid;
    if (out.bounds.valid)
        ds >> out.bounds.minLat >> out.bounds.minLon >> out.bounds.maxLat >> out.bounds.maxLon;

    // 进度按"已消费字节 / 文件总字节"计算（QBuffer 与 QFile 均支持），
    // 增量 ≥0.1% 才上报，避免刷爆调用方（GUI 事件循环）
    const qint64 totalSize = in.size();
    double lastReported = 0.0;
    auto reportProgress = [&] {
        if (!progress || totalSize <= 0)
            return;
        const double p = double(in.pos()) / double(totalSize);
        if (p - lastReported >= 0.001) {
            lastReported = p;
            progress(p);
        }
    };
    auto cancelled = [&] { return cancel && cancel->load(std::memory_order_relaxed); };

    // 每 1024 个元素（位掩码 0x3FF）检查一次取消并上报进度；段边界补报
    constexpr quint64 kCheckMask = 0x3FF;

    if (cancelled())
        return fail(error, QStringLiteral("读取已取消"));

    quint64 count = 0;
    ds >> count;
    for (quint64 i = 0; i < count; ++i) {
        Node n;
        ds >> n.id >> n.lat >> n.lon >> n.tags;
        if (version >= 2) ds >> n.timestampMs;
        if (ds.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("节点数据损坏（第 %1 个）").arg(i + 1));
        // 经 add* 入库：summaryOnly 模式下自动降级为"只计数 + 标签频次"
        out.addNode(n);
        if ((i & kCheckMask) == 0) {
            if (cancelled())
                return fail(error, QStringLiteral("读取已取消"));
            reportProgress();
        }
    }
    reportProgress();

    ds >> count;
    for (quint64 i = 0; i < count; ++i) {
        Way w;
        ds >> w.id >> w.nodeIds >> w.tags;
        if (version >= 2) ds >> w.timestampMs;
        if (ds.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("路径数据损坏（第 %1 个）").arg(i + 1));
        out.addWay(w);
        if ((i & kCheckMask) == 0) {
            if (cancelled())
                return fail(error, QStringLiteral("读取已取消"));
            reportProgress();
        }
    }
    reportProgress();

    ds >> count;
    for (quint64 i = 0; i < count; ++i) {
        Relation r;
        ds >> r.id >> r.members >> r.tags;
        if (version >= 2) ds >> r.timestampMs;
        if (ds.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("关系数据损坏（第 %1 个）").arg(i + 1));
        out.addRelation(r);
        if ((i & kCheckMask) == 0) {
            if (cancelled())
                return fail(error, QStringLiteral("读取已取消"));
            reportProgress();
        }
    }

    // 与解析器契约一致：成功结束必报 1.0（字节计数可能因尾部差一点不足 100%）
    if (progress)
        progress(1.0);
    return true;
}

} // namespace osm::io
