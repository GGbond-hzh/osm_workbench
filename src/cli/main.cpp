// ============================================================================
// main.cpp（CLI）—— 命令行程序 osm_cli 的入口
// 所属：src/cli（osm_cli 可执行目标）
//
// 作用：解析命令行参数（-o 写 .osmx、--json 写 JSON、--nav 写 .osmnav、
//       --stats 打印统计、--topology 跑拓扑检查、--topology-csv 导出问题清单、
//       --clean 自动清洗、
//       --coord/--project 做坐标与投影转换（点表模式，或 --input 图层批量模式））；
//       读取 .osm/.pbf（经解析器）或 .osmx（经读取器）；QSaveFile 原子写产物；
//       打印元素计数、标签分布 Top20、拓扑问题清单、清洗统计、处理耗时与峰值内存；
//       退出码 0/1/2。
// 思路：Windows 下先 SetConsoleOutputCP(CP_UTF8) 防中文乱码；计时在解析/
//       读取结束后立即取样（写文件不计入"处理耗时"）；统计与拓扑检查复用
//       osm_core，与图形界面走的是同一份实现，两边的判定口径不会跑偏。
// 调用：程序启动入口；与 GUI 共用 osm_core，也是回归测试与性能压测载体。
// ============================================================================

#include "io/format/osmbinaryreader.h"
#include "io/format/osmbinarywriter.h"
#include "io/format/osmjsonexporter.h"
#include "io/format/navdata.h"
#include "io/format/navwriter.h"
#include "io/format/spatialexport.h"
#include "data/osm/osmdata.h"
#include "io/parser/osmparser.h"
#include "algo/qa/topologycheck.h"
#include "algo/qa/qualityscore.h"
#include "algo/qa/qualityreport.h"
#include "algo/qa/qualityevidence.h"
#include "algo/cleaner/topologyclean.h"
#include "algo/stats/osmstats.h"
#include "data/geometry/CoordinateTransform.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QDir>
#include <QSet>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringList>
#include <QTextStream>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>

#ifdef Q_OS_WIN
#include <windows.h> // 必须先于 psapi.h（后者依赖 WINAPI/BOOL 定义）
#include <psapi.h>
#endif

using QL1S = QLatin1String;

static qint64 peakMemoryBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<qint64>(pmc.PeakWorkingSetSize);
#endif
    return -1;
}

static void printStats(QTextStream &out, const osm::OsmStats &stats, qint64 elapsedMs)
{
    out << "节点数: " << stats.nodeCount << '\n'
        << "路径数: " << stats.wayCount << '\n'
        << "关系数: " << stats.relationCount << '\n'
        << "标签分布 (Top 20):\n";
    for (int i = 0; i < stats.tagKeyCounts.size() && i < 20; ++i)
        out << "  " << stats.tagKeyCounts[i].key << ": " << stats.tagKeyCounts[i].count << '\n';
    out << "处理耗时: " << elapsedMs << " ms\n";
    const qint64 peak = peakMemoryBytes();
    if (peak >= 0)
        out << "峰值内存: " << QString::number(peak / 1048576.0, 'f', 2) << " MB\n";
    else
        out << "峰值内存: 不可用\n";
}

// 每类问题在终端里最多列几条明细。命令行是给人看的，几十万条真刷出来也读不
// 了；完整清单走 --topology-csv（CSV 里带的是报告保存的全部明细）
static constexpr int kMaxPrintedPerType = 30;

// 图层批量转换时终端预览的行数；完整结果在 --csv 里，这里只够看出量级和口径
static constexpr int kLayerPreviewRows = 5;

static QString issuePositionText(const osm::qa::TopologyIssue &issue)
{
    return QStringLiteral("%1,%2")
        .arg(issue.lon, 0, 'f', 7)
        .arg(issue.lat, 0, 'f', 7);
}

static QString issueIdList(const QVector<qint64> &ids)
{
    QStringList parts;
    parts.reserve(ids.size());
    for (qint64 id : ids)
        parts << QString::number(id);
    return parts.join(QLatin1Char(','));
}

// 重复节点组的完整成员 id；组代表（组内最小 id）排在最前
static QString groupIdList(const osm::qa::TopologyIssue &issue)
{
    if (issue.relatedIds.isEmpty())
        return QString::number(issue.id);
    return QString::number(issue.id) + QLatin1Char(',') + issueIdList(issue.relatedIds);
}

static void printIssueList(QTextStream &out, const QVector<osm::qa::TopologyIssue> &issues,
                           qint64 total, const std::function<QString(const osm::qa::TopologyIssue &)> &format)
{
    const int shown = std::min<int>(issues.size(), kMaxPrintedPerType);
    for (int i = 0; i < shown; ++i)
        out << "  " << format(issues.at(i)) << '\n';
    if (total > shown)
        out << "  ... 另有 " << (total - shown) << " 条未列出（完整清单请用 --topology-csv）\n";
}

static void printTopology(QTextStream &out, const osm::qa::TopologyReport &report, qint64 totalMs)
{
    if (!report.ok()) {
        QTextStream(stderr) << "拓扑检查失败: " << report.error << '\n';
        return;
    }

    // 「确认断链」的条数取自报告的计数，而不是遍历明细列表去数——明细可能已被
    // 上限截断，数出来的只会是保存下来的那一部分的数
    const qint64 confirmed = report.danglingConfirmedCount;

    out << "拓扑检查: 共 " << report.issueCount() << " 处问题（悬挂边 " << report.danglingCount
        << "、孤立节点 " << report.isolatedCount << "、重复节点组 " << report.duplicateGroupCount
        << "）\n";

    out << "悬挂边 (" << report.danglingCount << " 处，其中确认断链 " << confirmed << "、待确认 "
        << (report.danglingCount - confirmed) << "):\n";
    printIssueList(out, report.dangling, report.danglingCount,
                   [](const osm::qa::TopologyIssue &issue) {
                       return QStringLiteral("路径 %1  端点 %2  %3  %4")
                           .arg(issue.id)
                           .arg(issueIdList(issue.relatedIds))
                           .arg(issuePositionText(issue))
                           .arg(issue.confirmed ? QStringLiteral("[确认]") : QStringLiteral("[待确认]"));
                   });

    out << "孤立节点 (" << report.isolatedCount << " 个):\n";
    printIssueList(out, report.isolated, report.isolatedCount,
                   [](const osm::qa::TopologyIssue &issue) {
                       return QStringLiteral("节点 %1  %2").arg(issue.id).arg(issuePositionText(issue));
                   });

    out << "重复节点 (" << report.duplicateGroupCount << " 组，涉及 " << report.duplicateNodeCount
        << " 个节点):\n";
    printIssueList(out, report.duplicates, report.duplicateGroupCount,
                   [](const osm::qa::TopologyIssue &issue) {
                       return QStringLiteral("组 %1  %2 个节点: %3  %4")
                           .arg(issue.id)
                           .arg(issue.relatedIds.size() + 1)
                           .arg(groupIdList(issue))
                           .arg(issuePositionText(issue));
                   });

    out << "扫描要素: 节点 " << report.scannedNodes << "、路径 " << report.scannedWays
        << "、关系 " << report.scannedRelations << '\n'
        << "检查耗时: " << QString::number(report.elapsedMs, 'f', 0) << " ms\n"
        << "总耗时: " << totalMs << " ms\n";
    if (report.truncated)
        out << "提示: 问题明细已超过上限被截断，上面的计数仍是全量真实值\n";
    const qint64 peak = peakMemoryBytes();
    if (peak >= 0)
        out << "峰值内存: " << QString::number(peak / 1048576.0, 'f', 2) << " MB\n";
    else
        out << "峰值内存: 不可用\n";
}

// 清洗结果一行一条：修复量与跳过量分开打印。跳过不是失败——待确认的尽头路、
// 非道路路径、立交端点都是「按策略有意不动」，把它们和失败混在一起会让使用者
// 误以为清洗没做完
static void printClean(QTextStream &out, const osm::cleaner::CleanReport &report, qint64 totalMs)
{
    out << "自动清洗: 孤立节点 -" << report.removedIsolatedNodes
        << "、重复节点 -" << report.mergedDuplicateNodes
        << "（" << report.mergedDuplicateGroups << " 组）、悬挂端点接上 " << report.snappedEndpoints
        << "（并入既有节点 " << report.joinedToExistingNodes << "）、删除退化路径 "
        << report.removedWays << '\n'
        << "按策略跳过: 合法尽头路 " << report.skippedUnconfirmed
        << "、非道路路径 " << report.skippedNonRoad
        << "、立交（桥/隧道）" << report.skippedStructured
        << "、报告过期端点 " << report.skippedStale
        << "、半径内无道路 " << report.unresolvedEndpoints << '\n'
        << "清洗耗时: " << QString::number(report.elapsedMs, 'f', 0) << " ms"
        << "，总耗时: " << totalMs << " ms\n";
    if (report.truncated)
        out << "提示: 问题明细超过上限被截断，本次只处理了清单内的部分，再运行一次可继续\n";
}

// ============================================================================
// 坐标 / 投影转换模式
//
// 点表模式：输入是 --point（可重复）与 --points 文本文件里的坐标。
// 图层模式（--input）另见本节末尾 runLayerConversion。
// 复用 core::CoordinateTransform，与图形界面的「坐标转换」面板是同一份实现。
// ============================================================================

namespace {

using core::GeoDatum;
using core::LonLat;

bool parseDatum(const QString &text, GeoDatum *datum)
{
    const QString key = text.trimmed().toLower();
    if (key == QLatin1String("wgs84") || key == QLatin1String("4326")) {
        *datum = GeoDatum::Wgs84;
        return true;
    }
    if (key == QLatin1String("gcj02")) {
        *datum = GeoDatum::Gcj02;
        return true;
    }
    if (key == QLatin1String("bd09")) {
        *datum = GeoDatum::Bd09;
        return true;
    }
    return false;
}

bool parsePointPair(const QString &text, LonLat *point)
{
    const QStringList parts =
        text.split(QRegularExpression(QStringLiteral("[,\\s;]+")), Qt::SkipEmptyParts);
    if (parts.size() != 2)
        return false;
    bool okLon = false;
    bool okLat = false;
    const double lon = parts.at(0).toDouble(&okLon);
    const double lat = parts.at(1).toDouble(&okLat);
    if (!okLon || !okLat || !std::isfinite(lon) || !std::isfinite(lat))
        return false;
    point->lon = lon;
    point->lat = lat;
    return true;
}

bool collectPoints(const QCommandLineParser &parser,
                   const QCommandLineOption &pointOpt,
                   const QCommandLineOption &pointsOpt,
                   QVector<LonLat> *points, QString *error)
{
    const QStringList inlinePoints = parser.values(pointOpt);
    for (const QString &value : inlinePoints) {
        LonLat point;
        if (!parsePointPair(value, &point)) {
            *error = QStringLiteral("--point 的坐标格式无效: %1（应为 a,b）").arg(value);
            return false;
        }
        points->append(point);
    }

    if (parser.isSet(pointsOpt)) {
        const QString path = parser.value(pointsOpt);
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            *error = QStringLiteral("无法打开坐标文件: %1").arg(path);
            return false;
        }
        QTextStream in(&file);
        int lineNumber = 0;
        while (!in.atEnd()) {
            ++lineNumber;
            const QString line = in.readLine().trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
                continue;
            LonLat point;
            if (!parsePointPair(line, &point)) {
                *error = QStringLiteral("%1 第 %2 行的坐标格式无效: %3")
                             .arg(path)
                             .arg(lineNumber)
                             .arg(line);
                return false;
            }
            points->append(point);
        }
    }

    if (points->isEmpty()) {
        *error = QStringLiteral("没有可转换的坐标：请给出 --point 或 --points");
        return false;
    }
    return true;
}

bool writeConversionCsv(const QString &path, const QString &header,
                        const QStringList &rows, QString *error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = QStringLiteral("无法写入 CSV 文件: %1").arg(path);
        return false;
    }
    QByteArray payload("\xEF\xBB\xBF", 3);   // UTF-8 BOM，Excel 打开中文不乱码
    payload += header.toUtf8();
    payload += '\n';
    for (const QString &row : rows) {
        payload += row.toUtf8();
        payload += '\n';
    }
    if (file.write(payload) != payload.size() || !file.commit()) {
        *error = QStringLiteral("写出 CSV 文件失败: %1").arg(path);
        return false;
    }
    return true;
}

int runCoordinateConversion(const QCommandLineParser &parser,
                            const QCommandLineOption &coordOpt,
                            const QCommandLineOption &projectOpt,
                            const QCommandLineOption &pointOpt,
                            const QCommandLineOption &pointsOpt,
                            const QCommandLineOption &csvOpt)
{
    if (parser.isSet(coordOpt) && parser.isSet(projectOpt)) {
        QTextStream(stderr) << "不能同时使用 --coord 与 --project\n";
        return 2;
    }

    QVector<LonLat> points;
    QString error;
    if (!collectPoints(parser, pointOpt, pointsOpt, &points, &error)) {
        QTextStream(stderr) << error << '\n';
        return 2;
    }

    QTextStream out(stdout);
    QStringList csvRows;

    if (parser.isSet(coordOpt)) {
        const QStringList spec = parser.value(coordOpt).split(QLatin1Char(':'));
        GeoDatum from = GeoDatum::Wgs84;
        GeoDatum to = GeoDatum::Gcj02;
        if (spec.size() != 2 || !parseDatum(spec.at(0), &from) || !parseDatum(spec.at(1), &to)) {
            QTextStream(stderr)
                << "无效的 --coord: " << parser.value(coordOpt)
                << "（用法：wgs84:gcj02，取值 wgs84/gcj02/bd09）\n";
            return 2;
        }

        out << "坐标转换 " << core::CoordinateTransform::datumName(from) << " → "
            << core::CoordinateTransform::datumName(to) << "，共 " << points.size()
            << " 个点\n";
        out << "序号\t输入(经度,纬度)\t输出(经度,纬度)\t偏移(m)\n";

        for (int i = 0; i < points.size(); ++i) {
            const LonLat source = points.at(i);
            const LonLat target =
                core::CoordinateTransform::convert(source, from, to);
            const double offset = core::CoordinateTransform::distanceMeters(source, target);
            out << i + 1 << '\t'
                << QStringLiteral("%1,%2").arg(source.lon, 0, 'f', 8).arg(source.lat, 0, 'f', 8)
                << '\t'
                << QStringLiteral("%1,%2").arg(target.lon, 0, 'f', 8).arg(target.lat, 0, 'f', 8)
                << '\t' << QString::number(offset, 'f', 3) << '\n';
            csvRows << QStringLiteral("%1,%2,%3,%4,%5,%6")
                           .arg(i + 1)
                           .arg(source.lon, 0, 'f', 8)
                           .arg(source.lat, 0, 'f', 8)
                           .arg(target.lon, 0, 'f', 8)
                           .arg(target.lat, 0, 'f', 8)
                           .arg(offset, 0, 'f', 3);
        }
        if (parser.isSet(csvOpt)) {
            const QString header = QStringLiteral("序号,输入%1经度,输入%1纬度,输出%2经度,输出%2纬度,偏移米")
                                       .arg(core::CoordinateTransform::datumName(from),
                                            core::CoordinateTransform::datumName(to));
            if (!writeConversionCsv(parser.value(csvOpt), header, csvRows, &error)) {
                QTextStream(stderr) << error << '\n';
                return 1;
            }
            out << "结果已写入: " << parser.value(csvOpt) << '\n';
        }
        return 0;
    }

    const QString direction = parser.value(projectOpt).trimmed().toLower();
    const bool toMercator = direction == QLatin1String("to3857")
                            || direction == QLatin1String("3857");
    const bool toGeographic = direction == QLatin1String("to4326")
                              || direction == QLatin1String("4326");
    if (!toMercator && !toGeographic) {
        QTextStream(stderr) << "无效的 --project: " << parser.value(projectOpt)
                            << "（用法：to3857 或 to4326）\n";
        return 2;
    }

    out << "投影转换 " << (toMercator ? QStringLiteral("经纬度 → EPSG:3857")
                                     : QStringLiteral("EPSG:3857 → 经纬度"))
        << "，共 " << points.size() << " 个点\n";
    out << "序号\t输入\t输出\t备注\n";

    for (int i = 0; i < points.size(); ++i) {
        const LonLat source = points.at(i);
        QString inputText;
        QString outputText;
        QString note;
        QString csvRow;
        if (toMercator) {
            bool clamped = false;
            const core::WebMercatorPoint target =
                core::CoordinateTransform::toWebMercator(source, &clamped);
            inputText = QStringLiteral("%1,%2").arg(source.lon, 0, 'f', 8).arg(source.lat, 0, 'f', 8);
            outputText = QStringLiteral("%1,%2").arg(target.x, 0, 'f', 4).arg(target.y, 0, 'f', 4);
            if (clamped)
                note = QStringLiteral("纬度超限，已截断到 ±85.05112878°");
            // CSV 按表头拆成六列，终端表格仍用 a,b 组合形式
            csvRow = QStringLiteral("%1,%2,%3,%4,%5,%6")
                         .arg(i + 1)
                         .arg(source.lon, 0, 'f', 8)
                         .arg(source.lat, 0, 'f', 8)
                         .arg(target.x, 0, 'f', 4)
                         .arg(target.y, 0, 'f', 4)
                         .arg(note);
        } else {
            const core::WebMercatorPoint sourceMercator{ source.lon, source.lat };
            const LonLat target =
                core::CoordinateTransform::fromWebMercator(sourceMercator);
            inputText = QStringLiteral("%1,%2").arg(source.lon, 0, 'f', 4).arg(source.lat, 0, 'f', 4);
            outputText = QStringLiteral("%1,%2").arg(target.lon, 0, 'f', 8).arg(target.lat, 0, 'f', 8);
            csvRow = QStringLiteral("%1,%2,%3,%4,%5,%6")
                         .arg(i + 1)
                         .arg(source.lon, 0, 'f', 4)
                         .arg(source.lat, 0, 'f', 4)
                         .arg(target.lon, 0, 'f', 8)
                         .arg(target.lat, 0, 'f', 8)
                         .arg(note);
        }
        out << i + 1 << '\t' << inputText << '\t' << outputText << '\t' << note << '\n';
        csvRows << csvRow;
    }

    if (parser.isSet(csvOpt)) {
        const QString header = toMercator
            ? QStringLiteral("序号,输入经度,输入纬度,输出E,输出N,备注")
            : QStringLiteral("序号,输入E,输入N,输出经度,输出纬度,备注");
        if (!writeConversionCsv(parser.value(csvOpt), header, csvRows, &error)) {
            QTextStream(stderr) << error << '\n';
            return 1;
        }
        out << "结果已写入: " << parser.value(csvOpt) << '\n';
    }
    return 0;
}

// CSV 字段转义：文件路径里可能有逗号；含逗号/引号/换行时按 RFC 4180 加引号。
QString csvField(const QString &text)
{
    if (!text.contains(QLatin1Char(',')) && !text.contains(QLatin1Char('"'))
        && !text.contains(QLatin1Char('\n'))) {
        return text;
    }
    QString escaped = text;
    escaped.replace(QLatin1Char('"'), QLatin1String("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

// ============================================================================
// 图层级批量转换（--input）
//
// 输入是完整的 .osm/.pbf/.osmx，遍历全部节点做转换，边算边写 CSV——省级文件
// 动辄百万节点，先攒成 QStringList 再写会把内存翻倍，也和 CLI 其余部分「大文件
// 不炸内存」的取向相悖。终端只打印前几行预览与汇总，完整结果看 --csv。
//
// 口径：
//   · 节点坐标按 OSM 语义一律是 WGS84 经纬度，所以 --project to4326 在图层模式
//     下没有可反算的输入，直接拒绝，不把经纬度当米读；
//   · 只产出新的点表文件，不改写源数据——OSM 的 lat/lon 语义固定是 WGS84，把
//     GCJ02 灌回去会让下游静默用错坐标；
//   · 节点按 id 升序输出，保证同一输入多次运行得到逐字节相同的 CSV。
// ============================================================================
int runLayerConversion(const QCommandLineParser &parser,
                       const QCommandLineOption &inputOpt,
                       const QCommandLineOption &coordOpt,
                       const QCommandLineOption &projectOpt,
                       const QCommandLineOption &csvOpt)
{
    if (parser.isSet(coordOpt) && parser.isSet(projectOpt)) {
        QTextStream(stderr) << "不能同时使用 --coord 与 --project\n";
        return 2;
    }

    GeoDatum from = GeoDatum::Wgs84;
    GeoDatum to = GeoDatum::Gcj02;
    bool toMercator = false;
    QString directionText;

    if (parser.isSet(coordOpt)) {
        const QStringList spec = parser.value(coordOpt).split(QLatin1Char(':'));
        if (spec.size() != 2 || !parseDatum(spec.at(0), &from) || !parseDatum(spec.at(1), &to)) {
            QTextStream(stderr)
                << "无效的 --coord: " << parser.value(coordOpt)
                << "（用法：wgs84:gcj02，取值 wgs84/gcj02/bd09）\n";
            return 2;
        }
        directionText = QStringLiteral("%1 → %2").arg(core::CoordinateTransform::datumName(from),
                                                      core::CoordinateTransform::datumName(to));
    } else {
        const QString direction = parser.value(projectOpt).trimmed().toLower();
        if (direction == QLatin1String("to4326") || direction == QLatin1String("4326")) {
            QTextStream(stderr)
                << "图层模式不支持 --project to4326：OSM 文件里的坐标本身就是 WGS84 经纬度，"
                   "没有 EPSG:3857 坐标可反算。反算请用 --points 给出 E,N 点表\n";
            return 2;
        }
        if (direction != QLatin1String("to3857") && direction != QLatin1String("3857")) {
            QTextStream(stderr) << "无效的 --project: " << parser.value(projectOpt)
                                << "（用法：to3857）\n";
            return 2;
        }
        toMercator = true;
        directionText = QStringLiteral("经纬度 → EPSG:3857");
    }

    QSaveFile csvFile;
    const bool csvWanted = parser.isSet(csvOpt);
    if (csvWanted) {
        csvFile.setFileName(parser.value(csvOpt));
        if (!csvFile.open(QIODevice::WriteOnly)) {
            QTextStream(stderr) << "无法写入 CSV 文件: " << parser.value(csvOpt) << '\n';
            return 1;
        }
        QByteArray head("\xEF\xBB\xBF", 3);   // UTF-8 BOM，Excel 打开中文不乱码
        head += (toMercator
                     ? QStringLiteral("文件,序号,节点ID,原经度,原纬度,输出E,输出N,备注")
                     : QStringLiteral("文件,序号,节点ID,原经度,原纬度,新经度,新纬度,偏移(m)"))
                    .toUtf8();
        head += '\n';
        if (csvFile.write(head) != head.size()) {
            QTextStream(stderr) << "写出 CSV 文件失败: " << parser.value(csvOpt) << '\n';
            return 1;
        }
    }

    // 计时口径与 GUI 面板一致：从「拿到数据」开始，包含解析/读取、转换与写 CSV；
    // 不含参数校验与建文件。峰值内存取进程历史峰值（含解析器与 Qt 开销）
    QElapsedTimer layerTimer;
    layerTimer.start();

    QTextStream out(stdout);
    const QStringList inputs = parser.values(inputOpt);
    out << "图层批量转换 " << directionText << "，输入 " << inputs.size() << " 个文件\n";
    out << "前 " << kLayerPreviewRows << " 行预览（节点ID\t原坐标\t转换后\t偏移）：\n";

    qint64 totalNodes = 0;
    qint64 totalClamped = 0;
    // 用 inf 而不是 numeric_limits<double>::max()：后者会被 windows.h 的 max 宏吃掉
    double minOffset = std::numeric_limits<double>::infinity();
    double maxOffset = 0.0;
    double sumOffset = 0.0;
    int printedRows = 0;
    QString error;

    // 逐行写盘；中途失败时 QSaveFile 不会提交，目标文件保持原样。
    // 拼行用 snprintf 而不是 QString::arg：省级文件上千万节点，arg 每次都要新建
    // 并整串拷贝，实测调试构建下光拼字符串就能把 13 s 的解析拖成 8 min
    const auto writeRow = [&](const char *data, int size) {
        return size > 0 && csvFile.write(data, size) == size;
    };

    for (const QString &path : inputs) {
        QFile in(path);
        if (!in.open(QIODevice::ReadOnly)) {
            QTextStream(stderr) << "无法打开输入文件: " << path << '\n';
            return 1;
        }
        osm::OsmData data;
        if (QFileInfo(path).suffix().compare(QL1S("osmx"), Qt::CaseInsensitive) == 0) {
            osm::io::OsmBinaryReader reader;
            if (!reader.read(in, data, &error)) {
                QTextStream(stderr) << "读取中间格式失败: " << path << "：" << error << '\n';
                return 1;
            }
        } else {
            auto osmParser = osm::OsmParser::createForPath(path);
            if (!osmParser) {
                QTextStream(stderr) << "不支持的文件格式: " << path
                                    << "（支持 .osm、.pbf 与 .osmx）\n";
                return 1;
            }
            if (!osmParser->parse(in, data, &error)) {
                QTextStream(stderr) << "解析失败: " << path << "：" << error << '\n';
                return 1;
            }
        }

        // QHash 的遍历顺序不稳定，先按 id 排序再输出，CSV 才能逐字节复现
        QVector<qint64> ids;
        ids.reserve(data.nodes.size());
        for (auto it = data.nodes.cbegin(); it != data.nodes.cend(); ++it)
            ids.append(it.key());
        std::sort(ids.begin(), ids.end());

        const QByteArray fileName = csvField(QFileInfo(path).fileName()).toUtf8();
        qint64 fileNodes = 0;
        char line[512];
        for (qint64 id : ids) {
            const auto found = data.nodes.constFind(id);
            if (found == data.nodes.cend())
                continue;
            const osm::Node &node = found.value();   // 取引用，不拷贝 Node
            const LonLat source{ node.lon, node.lat };
            ++fileNodes;
            ++totalNodes;

            if (toMercator) {
                bool clamped = false;
                const core::WebMercatorPoint target =
                    core::CoordinateTransform::toWebMercator(source, &clamped);
                if (clamped)
                    ++totalClamped;
                if (printedRows < kLayerPreviewRows) {
                    const int n = std::snprintf(
                        line, sizeof(line), "%lld\t%.8f,%.8f\t%.4f,%.4f\t%s",
                        static_cast<long long>(id), source.lon, source.lat,
                        target.x, target.y, clamped ? "已截断" : "");
                    out << "  " << QString::fromUtf8(line, n) << '\n';
                    ++printedRows;
                }
                if (csvWanted) {
                    const int n = std::snprintf(
                        line, sizeof(line), "%s,%lld,%lld,%.8f,%.8f,%.4f,%.4f,%s\n",
                        fileName.constData(), static_cast<long long>(totalNodes),
                        static_cast<long long>(id), source.lon, source.lat,
                        target.x, target.y,
                        clamped ? "纬度超限，已截断到 ±85.05112878°" : "");
                    if (!writeRow(line, n)) {
                        QTextStream(stderr) << "写出 CSV 文件失败: " << parser.value(csvOpt) << '\n';
                        return 1;
                    }
                }
            } else {
                const LonLat target = core::CoordinateTransform::convert(source, from, to);
                const double offset = core::CoordinateTransform::distanceMeters(source, target);
                // windows.h 把 min/max 定义成宏，这里必须写不带函数调用语法的形式
                minOffset = (std::min)(minOffset, offset);
                maxOffset = (std::max)(maxOffset, offset);
                sumOffset += offset;
                if (printedRows < kLayerPreviewRows) {
                    const int n = std::snprintf(
                        line, sizeof(line), "%lld\t%.8f,%.8f\t%.8f,%.8f\t%.3f m",
                        static_cast<long long>(id), source.lon, source.lat,
                        target.lon, target.lat, offset);
                    out << "  " << QString::fromUtf8(line, n) << '\n';
                    ++printedRows;
                }
                if (csvWanted) {
                    const int n = std::snprintf(
                        line, sizeof(line), "%s,%lld,%lld,%.8f,%.8f,%.8f,%.8f,%.3f\n",
                        fileName.constData(), static_cast<long long>(totalNodes),
                        static_cast<long long>(id), source.lon, source.lat,
                        target.lon, target.lat, offset);
                    if (!writeRow(line, n)) {
                        QTextStream(stderr) << "写出 CSV 文件失败: " << parser.value(csvOpt) << '\n';
                        return 1;
                    }
                }
            }
        }
        out << path << "：节点 " << fileNodes << " 个\n";
    }

    out << "汇总: 节点 " << totalNodes << " 个";
    if (toMercator) {
        out << "，纬度截断 " << totalClamped << " 个\n";
    } else if (totalNodes > 0) {
        // 全在境外时所有偏移都是 0，min 会停在初值上，用 max 兜住显示
        const double lo = minOffset > maxOffset ? maxOffset : minOffset;
        // 多字节字符不能写成 char 字面量（'–' 会被截断成乱码并吞掉后续排版），
        // 一律走 QStringLiteral
        out << "，偏移 " << QString::number(lo, 'f', 1) << QStringLiteral("–")
            << QString::number(maxOffset, 'f', 1) << " m（平均 "
            << QString::number(sumOffset / totalNodes, 'f', 1) << " m）\n";
    } else {
        out << '\n';
    }

    if (csvWanted) {
        if (!csvFile.commit()) {
            QTextStream(stderr) << "写出 CSV 文件失败: " << parser.value(csvOpt) << '\n';
            return 1;
        }
        out << "结果已写入: " << parser.value(csvOpt) << '\n';
    } else {
        out << "未指定 --csv，本次只做了统计，没有保存转换结果\n";
    }

    // 性能口径：耗时含解析/读取 + 转换 + 写 CSV + 提交；峰值内存为进程历史峰值
    out << "转换耗时: " << layerTimer.elapsed() << " ms\n";
    const qint64 peak = peakMemoryBytes();
    if (peak >= 0)
        out << "峰值内存: " << QString::number(peak / 1048576.0, 'f', 2) << " MB\n";
    else
        out << "峰值内存: 不可用\n";
    return 0;
}

} // namespace

int main(int argc, char *argv[])
{
#ifdef Q_OS_WIN
    // 将控制台输入/输出代码页设为 UTF-8，避免中文在默认 GBK 控制台下显示为乱码
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("osm_cli"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("OSM 数据解析命令行工具"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("input"),
                                 QStringLiteral("输入文件（.osm XML 或 .osmx 中间格式）"));
    const QCommandLineOption outputOpt({QStringLiteral("o"), QStringLiteral("output")},
                                       QStringLiteral("输出 .osmx 中间格式文件"), QStringLiteral("file"));
    const QCommandLineOption jsonOpt(QStringLiteral("json"),
                                     QStringLiteral("同时导出 JSON 调试文件"), QStringLiteral("file"));
    const QCommandLineOption statsOpt(QStringLiteral("stats"),
                                      QStringLiteral("打印统计信息（节点/路径/关系数、标签分布、耗时、峰值内存）"));
    const QCommandLineOption navOpt(
        QStringLiteral("nav"),
        QStringLiteral("导出标准化导航数据 .osmnav（路网 / POI / ID 与名称索引）"),
        QStringLiteral("file"));
    const QCommandLineOption topologyOpt(
        QStringLiteral("topology"),
        QStringLiteral("执行拓扑检查（悬挂边 / 孤立节点 / 重复节点）并打印问题清单"));
    const QCommandLineOption topologyCsvOpt(
        QStringLiteral("topology-csv"),
        QStringLiteral("把拓扑问题清单写成 CSV（可作为数据质量报告素材）"), QStringLiteral("file"));
    const QCommandLineOption cleanOpt(
        QStringLiteral("clean"),
        QStringLiteral("自动清洗拓扑问题（删除孤立节点 / 合并重复节点 / 吸附确认断链的悬挂端点），"
                       "结果用于后续 -o、--json 与 --stats 的输出"));
    const QCommandLineOption coordOpt(
        QStringLiteral("coord"),
        QStringLiteral("坐标转换：from:to，取值 wgs84/gcj02/bd09，如 wgs84:gcj02；"
                       "配 --input 时转换图层里的全部节点"),
        QStringLiteral("spec"));
    const QCommandLineOption projectOpt(
        QStringLiteral("project"),
        QStringLiteral("投影转换：to3857 经纬度→Web 墨卡托，to4326 反向"
                       "（to4326 只用于 --point/--points 点表）"),
        QStringLiteral("direction"));
    const QCommandLineOption inputOpt(
        QStringLiteral("input"),
        QStringLiteral("图层级批量转换的输入文件（.osm/.pbf/.osmx），可重复；"
                       "配合 --coord 或 --project 使用，结果用 --csv 保存"),
        QStringLiteral("file"));
    const QCommandLineOption pointOpt(
        QStringLiteral("point"),
        QStringLiteral("待转换坐标，可重复；--coord 与 --project to3857 时是经度,纬度，"
                       "to4326 时是 E,N"),
        QStringLiteral("a,b"));
    const QCommandLineOption pointsOpt(
        QStringLiteral("points"),
        QStringLiteral("批量坐标文件：每行 a,b，空行与 # 注释跳过"),
        QStringLiteral("file"));
    const QCommandLineOption convertCsvOpt(
        QStringLiteral("csv"),
        QStringLiteral("把转换结果写成 CSV（UTF-8 BOM）"), QStringLiteral("file"));
    parser.addOption(outputOpt);
    parser.addOption(jsonOpt);
    parser.addOption(navOpt);
    const QCommandLineOption geoOpt("geojson", "导出空间要素与标签到 GeoJSON", "file");
    const QCommandLineOption sqliteOpt("sqlite", "导出 SQLite 空间库，点层仅包含带标签节点", "file");
    const QCommandLineOption pgOpt("pg-schema", "导出到 PostGIS 新 schema（连接使用 PG 环境变量）", "schema");
    const QCommandLineOption exportTimingOpt("export-timing", "记录 SQLite 导出的分阶段耗时");
    parser.addOptions({geoOpt, sqliteOpt, pgOpt, exportTimingOpt});
    parser.addOption(statsOpt);
    parser.addOption(topologyOpt);
    parser.addOption(topologyCsvOpt);
    parser.addOption(cleanOpt);
    parser.addOptions({coordOpt, projectOpt, inputOpt, pointOpt, pointsOpt, convertCsvOpt});
    const QCommandLineOption qualityOpt(QStringLiteral("quality"), QStringLiteral("输出四维质量评分与时间覆盖率"));
    parser.addOption(qualityOpt);
    const QCommandLineOption qualityReportOpt(QStringLiteral("quality-report"),
        QStringLiteral("生成四维质量评分报告（.html 或 .json），可单独使用"), QStringLiteral("file"));
    parser.addOption(qualityReportOpt);
    const QCommandLineOption qualityProfileOpt(QStringLiteral("quality-profile"),
        QStringLiteral("业务属性方案：general / roads / buildings / poi；其余检查覆盖全量数据"), QStringLiteral("profile"), QStringLiteral("general"));
    const QCommandLineOption qualityRequiredOpt(QStringLiteral("quality-required"),
        QStringLiteral("必需属性组（; 分组，| 表示任选，如 name|ref;maxspeed）"), QStringLiteral("rules"));
    const QCommandLineOption qualityWeightsOpt(QStringLiteral("quality-weights"),
        QStringLiteral("四维正权重，以逗号分隔，自动归一化"), QStringLiteral("weights"));
    const QCommandLineOption qualityHalfLifeOpt(QStringLiteral("quality-half-life-days"),
        QStringLiteral("时效评分半衰期天数"), QStringLiteral("days"));
    const QCommandLineOption qualityAgeBinsOpt(QStringLiteral("quality-age-bins"),
        QStringLiteral("时间分布的近期、中间期上限天数，如 365,1095"), QStringLiteral("days"));
    const QCommandLineOption qualityAtOpt(QStringLiteral("quality-at"),
        QStringLiteral("固定评价时点（含 Z 或 ±HH:MM 时区的 ISO 时间，便于复核）"), QStringLiteral("timestamp"));
    parser.addOptions({qualityProfileOpt, qualityRequiredOpt, qualityWeightsOpt, qualityHalfLifeOpt, qualityAgeBinsOpt, qualityAtOpt});
    const QCommandLineOption evidenceOpt(QStringLiteral("quality-evidence"),
        QStringLiteral("离线参照与提取证据清单 JSON（不改变全量规则总分）"), QStringLiteral("file"));
    parser.addOption(evidenceOpt);
    // 帮助文本自己打印：QCommandLineParser::showHelp() 在 Windows 控制台上按本地
    // 代码页（GBK）输出，本程序其它输出都是 UTF-8，两边混着看就是乱码
    const QStringList rawArgs = app.arguments();
    if (rawArgs.contains(QStringLiteral("--help")) || rawArgs.contains(QStringLiteral("-h"))
        || rawArgs.contains(QStringLiteral("-?"))
        || rawArgs.contains(QStringLiteral("--help-all"))) {
        QTextStream(stdout) << parser.helpText();
        return 0;
    }
    parser.process(app);

    if (parser.isSet(inputOpt)) {
        // 图层模式与点表模式互斥：一个读文件里的全部节点，一个只读显式给出的坐标，
        // 混在一起「到底转换了哪些点」就说不清了
        if (parser.isSet(pointOpt) || parser.isSet(pointsOpt)) {
            QTextStream(stderr) << "--input 与 --point / --points 不能同时使用\n";
            return 2;
        }
        if (!parser.isSet(coordOpt) && !parser.isSet(projectOpt)) {
            QTextStream(stderr) << "--input 需要配合 --coord 或 --project 使用\n";
            return 2;
        }
        if (!parser.positionalArguments().isEmpty()) {
            QTextStream(stderr) << "图层模式请用 --input 指定文件，不要同时给位置参数\n";
            return 2;
        }
        return runLayerConversion(parser, inputOpt, coordOpt, projectOpt, convertCsvOpt);
    }
    if (parser.isSet(coordOpt) || parser.isSet(projectOpt))
        return runCoordinateConversion(parser, coordOpt, projectOpt, pointOpt,
                                       pointsOpt, convertCsvOpt);
    if (parser.isSet(pointOpt) || parser.isSet(pointsOpt) || parser.isSet(convertCsvOpt)) {
        QTextStream(stderr) << "--point / --points / --csv 只能与 --coord 或 --project 一起使用\n";
        return 2;
    }

    const QStringList args = parser.positionalArguments();
    if (args.size() != 1) {
        QTextStream(stderr) << parser.helpText();
        return 2;
    }

    const QString inputPath = args.first();
    // Validate the entire set before the first file or schema is created.
    const auto pathKey = [](const QString &path) {
        const QFileInfo info(path);
        QString key = info.canonicalFilePath();
        if (key.isEmpty()) {
            const QString parent = info.dir().canonicalPath();
            key = parent.isEmpty() ? info.absoluteFilePath() : QDir(parent).filePath(info.fileName());
        }
        key = QDir::cleanPath(key);
#ifdef Q_OS_WIN
        key = key.toCaseFolded();
#endif
        return key;
    };
    QSet<QString> usedPaths{pathKey(inputPath)};
    if (parser.isSet(evidenceOpt)) usedPaths.insert(pathKey(parser.value(evidenceOpt)));
    for (const auto &option : {outputOpt, jsonOpt, navOpt, geoOpt, sqliteOpt, topologyCsvOpt, qualityReportOpt}) {
        if (!parser.isSet(option)) continue;
        const QString path = parser.value(option);
        const QString key = pathKey(path);
        if (path.isEmpty() || usedPaths.contains(key)) {
            QTextStream(stderr) << "导出路径为空、与输入重合或被多个输出共用: " << path << '\n';
            return 2;
        }
        usedPaths.insert(key);
    }
    const QStringList profiles{QStringLiteral("general"), QStringLiteral("roads"), QStringLiteral("buildings"), QStringLiteral("poi")};
    const int profileIndex = profiles.indexOf(parser.value(qualityProfileOpt).toLower());
    if (profileIndex < 0) { QTextStream(stderr) << "未知评分方案\n"; return 2; }
    auto qualityOptions = osm::qa::qualityPreset(static_cast<osm::qa::QualityProfile>(profileIndex));
    if (parser.isSet(qualityAtOpt)) {
        const auto value = parser.value(qualityAtOpt);
        static const QRegularExpression timestampPattern(QStringLiteral(
            "^\\d{4}-\\d{2}-\\d{2}T(?:[01]\\d|2[0-3]):[0-5]\\d:[0-5]\\d(?:\\.\\d{1,3})?(?:Z|[+-](?:[01]\\d|2[0-3]):[0-5]\\d)$"));
        const auto at = QDateTime::fromString(value, Qt::ISODateWithMs);
        if (!timestampPattern.match(value).hasMatch() || !at.isValid()) {
            QTextStream(stderr) << "评价时点必须是含时区的有效 ISO 时间，例如 2026-11-13T00:00:00Z\n";
            return 2;
        }
        qualityOptions.evaluatedAt = at.toUTC();
    }
    if (parser.isSet(evidenceOpt)) qualityOptions.evidenceFile = QFileInfo(parser.value(evidenceOpt)).absoluteFilePath();
    if (parser.isSet(qualityRequiredOpt)) qualityOptions.requiredTagGroups = parser.value(qualityRequiredOpt).trimmed().isEmpty()
        ? QStringList{} : parser.value(qualityRequiredOpt).split(QLatin1Char(';'));
    const auto parseNumbers = [&](const QCommandLineOption &option, int count, double *values) {
        if (!parser.isSet(option)) return true;
        const auto parts = parser.value(option).split(QLatin1Char(','));
        if (parts.size() != count) return false;
        for (int i = 0; i < count; ++i) { bool ok = false; values[i] = parts[i].toDouble(&ok); if (!ok) return false; }
        return true;
    };
    double bins[]{qualityOptions.recentDays, qualityOptions.staleDays};
    if (!parseNumbers(qualityWeightsOpt, 4, qualityOptions.weights.data())
        || !parseNumbers(qualityHalfLifeOpt, 1, &qualityOptions.freshnessHalfLifeDays)
        || !parseNumbers(qualityAgeBinsOpt, 2, bins)) {
        QTextStream(stderr) << "评分参数的数值格式或数量无效\n"; return 2;
    }
    qualityOptions.recentDays = bins[0]; qualityOptions.staleDays = bins[1];
    const auto qualityError = osm::qa::validateQualityOptions(qualityOptions);
    if (!qualityError.isEmpty()) { QTextStream(stderr) << qualityError << '\n'; return 2; }
    const bool wantsQuality = parser.isSet(qualityOpt) || parser.isSet(qualityReportOpt) || parser.isSet(qualityProfileOpt)
        || parser.isSet(qualityRequiredOpt) || parser.isSet(qualityWeightsOpt) || parser.isSet(qualityHalfLifeOpt) || parser.isSet(qualityAgeBinsOpt)
        || parser.isSet(evidenceOpt) || parser.isSet(qualityAtOpt);
    QFile in(inputPath);
    if (!in.open(QIODevice::ReadOnly)) {
        QTextStream(stderr) << "无法打开输入文件: " << inputPath << '\n';
        return 1;
    }

    osm::OsmData data;
    QString error;
    QElapsedTimer timer;
    timer.start();

    if (QFileInfo(inputPath).suffix().compare(QL1S("osmx"), Qt::CaseInsensitive) == 0) {
        osm::io::OsmBinaryReader reader;
        if (!reader.read(in, data, &error)) {
            QTextStream(stderr) << "读取中间格式失败: " << error << '\n';
            return 1;
        }
    } else {
        auto osmParser = osm::OsmParser::createForPath(inputPath);
        if (!osmParser) {
            // [改动] 修改：提示文案支持 .pbf 二进制格式
            QTextStream(stderr) << "不支持的文件格式: " << inputPath << "（支持 .osm、.pbf 与 .osmx）\n";
            return 1;
        }
        if (!osmParser->parse(in, data, &error)) {
            QTextStream(stderr) << "解析失败: " << error << '\n';
            return 1;
        }
        // 解析器只拿到 QIODevice，不知道文件从哪来，源路径得由调用方回填；
        // 不回填的话导出的 .osmx / JSON 里 source_file 恒为空串。
        // （GUI 导出侧同样在 ExportWorker 里回填，两边保持一致）
        data.sourceFile = inputPath;
    }
    const qint64 elapsed = timer.elapsed();

    // --clean：先检查再清洗。清洗后的数据替换 data 本身，因此后续 -o / --json /
    // --stats 用的都是清洗结果——这个顺序不能反，否则导出的仍是脏数据
    if (parser.isSet(cleanOpt)) {
        // 明细上限放大到 20 万条：默认的 2 万条是给面板表格用的，省域数据一次
        // 就能报出七万多条悬挂边，沿用默认值只能洗掉前四分之一
        osm::qa::TopologyOptions checkOptions;
        checkOptions.maxIssuesPerType = 200000;
        const osm::qa::TopologyReport report = osm::qa::checkTopology(data, checkOptions);
        if (!report.ok()) {
            QTextStream(stderr) << "拓扑检查失败: " << report.error << '\n';
            return 1;
        }
        // 半径与检查口径对齐：吸附半径取检查的邻域半径（「确认断链」就是按这个
        // 半径判出来的），并点半径取重复阈值（否则吸附会在既有顶点旁插出一个
        // 立刻又被复检报成重复的节点）
        osm::cleaner::CleanOptions cleanOptions;
        cleanOptions.snapToleranceMeters = checkOptions.danglingNearbyMeters;
        cleanOptions.joinVertexMeters = checkOptions.duplicateToleranceMeters;
        auto cleaned = osm::cleaner::cleanTopology(data, report, cleanOptions);
        if (!cleaned.report.ok() || !cleaned.data) {
            QTextStream(stderr) << "自动清洗失败: " << cleaned.report.error << '\n';
            return 1;
        }
        data = std::move(*cleaned.data);

        QTextStream out(stdout);
        printClean(out, cleaned.report, timer.elapsed());

        // 复检不是装饰：清洗到底生效没有，只有再检查一次才能证明。剩下的
        // 悬挂边应全部是「待确认」的合法尽头路
        const osm::qa::TopologyReport remaining = osm::qa::checkTopology(data, checkOptions);
        if (!remaining.ok()) {
            QTextStream(stderr) << "清洗后复检失败: " << remaining.error << '\n';
            return 1;
        }
        out << "清洗后复检: 悬挂边 " << remaining.danglingCount << "（确认断链 "
            << remaining.danglingConfirmedCount << "）、孤立节点 " << remaining.isolatedCount
            << "、重复节点组 " << remaining.duplicateGroupCount << '\n';
    }

    if (parser.isSet(outputOpt)) {
        QSaveFile outFile(parser.value(outputOpt));
        if (!outFile.open(QIODevice::WriteOnly)) {
            QTextStream(stderr) << "无法写入输出文件: " << parser.value(outputOpt) << '\n';
            return 1;
        }
        osm::io::OsmBinaryWriter writer;
        if (!writer.write(outFile, data, &error)) {
            QTextStream(stderr) << "写入失败: " << error << '\n';
            return 1;
        }
        outFile.commit();
    }

    if (parser.isSet(jsonOpt)) {
        QSaveFile jsonFile(parser.value(jsonOpt));
        if (!jsonFile.open(QIODevice::WriteOnly)) {
            QTextStream(stderr) << "无法写入 JSON 文件: " << parser.value(jsonOpt) << '\n';
            return 1;
        }
        osm::io::OsmJsonExporter jsonExporter;
        if (!jsonExporter.write(jsonFile, data, &error)) {
            QTextStream(stderr) << "JSON 导出失败: " << error << '\n';
            return 1;
        }
        jsonFile.commit();
    }

    for (const auto &opt : {geoOpt, sqliteOpt, pgOpt}) {
        if (!parser.isSet(opt)) continue;
        osm::io::SpatialTarget target;
        target.path = parser.value(opt);
        if (opt.names() == pgOpt.names()) {
            target.kind = osm::io::SpatialTarget::Postgis;
            target.schema = target.path;
            target.host = qEnvironmentVariable("PGHOST", "localhost");
            target.port = qEnvironmentVariable("PGPORT", "5432").toInt();
            target.user = qEnvironmentVariable("PGUSER");
            target.database = qEnvironmentVariable("PGDATABASE");
            target.password = qEnvironmentVariable("PGPASSWORD");
        } else {
            target.kind = opt.names() == geoOpt.names() ? osm::io::SpatialTarget::GeoJson : osm::io::SpatialTarget::Spatialite;
        }
        try {
            std::atomic_bool cancel{false};
            const bool profile = parser.isSet(exportTimingOpt) && target.kind == osm::io::SpatialTarget::Spatialite;
            QElapsedTimer stageTimer;
            QTextStream timings(stderr);
            const auto recordStage = [&](const QString &name, double milliseconds) {
                timings << "SQLite timing\t" << name << '\t'
                        << QString::number(milliseconds, 'f', 1) << " ms\n";
                timings.flush();
            };
            if (profile) {
                recordStage(QStringLiteral("读取并解析源数据"), elapsed);
                if (parser.isSet(cleanOpt)) recordStage(QStringLiteral("读取、解析及后续处理累计"), timer.elapsed());
                stageTimer.start();
            }
            osm::io::SpatialExport writer(target, &cancel, profile);
            if (profile) recordStage(QStringLiteral("初始化临时库"), stageTimer.restart());
            writer.addLayer(inputPath, data);
            if (profile) {
                const double total = double(stageTimer.nsecsElapsed()) / 1000000.0;
                const double sqlite = double(writer.rowWriteNanoseconds()) / 1000000.0;
                recordStage(QStringLiteral("生成几何与整理数据"), total - sqlite);
                recordStage(QStringLiteral("SQLite 绑定及写入数据行"), sqlite);
                stageTimer.restart();
            }
            QString previousPhase;
            writer.finish([&](int percent, const QString &phase) {
                if (!profile) return;
                const qint64 previousMs = stageTimer.restart();
                if (!previousPhase.isEmpty()) recordStage(previousPhase, previousMs);
                previousPhase = phase;
                timings << "SQLite stage\t" << percent << "%\t" << phase << '\n';
                timings.flush();
            });
            if (profile && !previousPhase.isEmpty()) recordStage(previousPhase, stageTimer.elapsed());
            QTextStream(stdout) << writer.counts().summary() << '\n';
        } catch (const std::exception &e) {
            QTextStream(stderr) << QString::fromUtf8(e.what()) << '\n';
            return 1;
        }
    }
    if (parser.isSet(navOpt)) {
        osm::nav::NavDataset navData;
        osm::nav::NavBuildReport navReport;
        if (!osm::nav::buildNavDataset(data, navData, &navReport, &error)) {
            QTextStream(stderr) << "导航数据构建失败: " << error << '\n';
            return 1;
        }
        QSaveFile navFile(parser.value(navOpt));
        if (!navFile.open(QIODevice::WriteOnly)) {
            QTextStream(stderr) << "无法写入导航数据文件: " << parser.value(navOpt) << '\n';
            return 1;
        }
        osm::nav::NavWriter navWriter;
        if (!navWriter.write(navFile, navData, &error)) {
            QTextStream(stderr) << "导航数据导出失败: " << error << '\n';
            return 1;
        }
        if (!navFile.commit()) {
            QTextStream(stderr) << "导航数据保存失败: " << navFile.errorString() << '\n';
            return 1;
        }
        QTextStream(stdout) << "导航数据已写入: " << parser.value(navOpt)
                              << "（路网 " << navReport.emittedRoads
                              << "、POI " << navReport.emittedPois << "）\n";
    }

    if (parser.isSet(statsOpt)) {
        QTextStream out(stdout);
        printStats(out, osm::computeStats(data), elapsed);
    }

    // --topology-csv 单独给出时也要跑检查：导出清单本身就是目的，不该逼用户再
    // 多写一个 --topology
    if (parser.isSet(topologyOpt) || parser.isSet(topologyCsvOpt)) {
        const osm::qa::TopologyReport report = osm::qa::checkTopology(data);
        if (!report.ok()) {
            // checkTopology 失败的唯一原因是数据不可用（如汇总模式），这里直接
            // 报错退出，不打印任何计数——不能让「零问题」的假结论蒙混过去
            QTextStream(stderr) << "拓扑检查失败: " << report.error << '\n';
            return 1;
        }
        QTextStream out(stdout);
        if (parser.isSet(topologyOpt))
            printTopology(out, report, timer.elapsed());

        if (parser.isSet(topologyCsvOpt)) {
            const QString csvPath = parser.value(topologyCsvOpt);
            QSaveFile csvFile(csvPath);
            if (!csvFile.open(QIODevice::WriteOnly)) {
                QTextStream(stderr) << "无法写入 CSV 文件: " << csvPath << '\n';
                return 1;
            }
            if (!osm::qa::writeIssueCsv(report, csvFile, &error)) {
                QTextStream(stderr) << "写出问题清单失败: " << error << '\n';
                return 1;
            }
            csvFile.commit();
            out << "问题清单已写入: " << csvPath << '\n';
            if (report.truncated)
                out << "提示: 明细已被截断，该文件不含全部问题（计数见 --topology 的输出）\n";
        }
    }
    if (wantsQuality) {
        const auto topology = osm::qa::checkTopology(data);
        const auto attributes = osm::qa::checkAttributes(data);
        if (!parser.isSet(qualityAtOpt)) qualityOptions.evaluatedAt = QDateTime::currentDateTimeUtc();
        const auto quality = osm::qa::scoreQuality(data, topology, attributes, qualityOptions);
        if (!quality.ok()) { QTextStream(stderr) << "质量评分失败: " << quality.error << '\n'; return 1; }
        QTextStream out(stdout);
        out << "评价时点 UTC: " << quality.evaluatedAt.toString(Qt::ISODate) << '\n';
        for (const auto &dimension : quality.dimensions) {
            out << dimension.name << ": " << (dimension.available ? QString::number(dimension.score, 'f', 1) : QStringLiteral("N/A")) << '\n';
            for (const auto &metric : dimension.metrics)
                out << "  " << metric.name << ": 检查 " << metric.checked << ", 未通过 " << metric.failed << '\n';
        }
        out << "参考总分: " << QString::number(quality.total, 'f', 1)
            << " (" << quality.availableDimensions << "/4 维可评估)\n时间覆盖: " << quality.timestampCount
            << '/' << quality.elementCount << ", 未来时间: " << quality.futureTimestampCount << '\n';
        if (quality.provisional()) out << "部分数据参考分，不能代表完整四维评价\n";
        out << "准确性为规则符合率，未与实测真值比对\n";
        out << "业务属性方案: " << osm::qa::qualityProfileName(quality.profile) << "，适用对象 " << quality.profileElementCount
            << "（其余维度仍覆盖全量输入）\n可评估权重: " << quality.availableWeightPercent() << "%（不是置信度）\n";
        out << "时间分布 (≤" << quality.recentDays << " / ≤" << quality.staleDays << " 天 / 陈旧 / 未来 / 未知): ";
        for (qint64 count : quality.ageBuckets) out << count << ' ';
        out << '\n' << quality.evidenceNotes.join(QLatin1Char('\n')) << '\n';
        out << osm::qa::qualityEvidenceSummary(quality.externalEvidence) << '\n';
        if (parser.isSet(qualityReportOpt)) {
            if (!osm::qa::saveQualityReport(parser.value(qualityReportOpt), quality, inputPath, {}, &error)) {
                QTextStream(stderr) << "评分报告导出失败: " << error << '\n'; return 1;
            }
            out << "评分报告已写入: " << parser.value(qualityReportOpt) << '\n';
        }
    }
    return 0;
}
